#include "Compile.h"
#include "../Parser/PathUtils.h"

#include <algorithm>
#include <fstream>
#include <map>

static std::unordered_set<const Statement*> declare_classes(CodegenContext& ctx, std::vector<std::unique_ptr<Statement>>& stmts)
{
    std::unordered_map<std::string, ClassDefineStatement*> by_name;
    for (auto& s : stmts)
        if (auto* c = dynamic_cast<ClassDefineStatement*>(s.get()))
            if (!by_name.emplace(c->get_name(), c).second)
                g_diags.push_back(FabError("Class '" + c->get_name() + "' is already defined", c->loc));

    std::unordered_set<const Statement*> declared;
    std::unordered_map<std::string, int> state; // 0 = new, 1 = on stack, 2 = done

    std::function<bool(ClassDefineStatement*)> go = [&](ClassDefineStatement* c) -> bool
    {
        int st = state[c->get_name()];
        if (st == 2) return declared.contains(c);
        if (st == 1)
        {
            g_diags.push_back(FabError("Cyclic inheritance involving '" + c->get_name() + "'", c->loc));
            return false;
        }
        state[c->get_name()] = 1;
        bool ok = true;
        for (auto& d : c->deps())
            if (auto it = by_name.find(d); it != by_name.end())
                if (!go(it->second)) ok = false;
        state[c->get_name()] = 2;
        if (!ok) return false;

        try { c->declare(ctx); declared.insert(c); return true; }
        catch (const FabError& e)           { g_diags.push_back(e); return false; }
        catch (const std::runtime_error& e) { g_diags.push_back(FabError(e.what(), c->loc)); return false; }
    };

    for (auto& s : stmts)
        if (auto* c = dynamic_cast<ClassDefineStatement*>(s.get()))
            if (by_name[c->get_name()] == c) go(c);
    return declared;
}

// Assign compact interface vtable slots right after the class-method slots
// (no 1024 gap), then rebuild every class vtable with its new interface slots.
static void compact_vtable_slots(CodegenContext& ctx)
{
    int class_limit = 2;
    for (const auto& [name, ci] : ctx.classes)
        if (!ci.is_struct)
            for (const auto& [k, cm] : ci.methods)
                if (cm.slot >= 0) class_limit = std::max(class_limit, cm.slot + 1);

    std::vector<std::string> names;
    for (const auto& [n, ii] : ctx.interfaces) names.push_back(n);
    std::sort(names.begin(), names.end());

    std::vector<std::string> order;
    std::unordered_map<std::string, bool> done;
    std::function<void(const std::string&)> visit = [&](const std::string& n)
    {
        if (done[n]) return;
        done[n] = true;
        auto it = ctx.interfaces.find(n);
        if (it != ctx.interfaces.end())
        {
            auto bases = it->second.bases;
            std::sort(bases.begin(), bases.end());
            for (const auto& b : bases)
                if (ctx.interfaces.contains(b)) visit(b);
        }
        order.push_back(n);
    };
    for (const auto& n : names) visit(n);

    int cur = class_limit;
    for (const auto& n : order)
    {
        auto& ii = ctx.interfaces.at(n);
        ii.base_slot = cur;
        for (const auto& base : ii.bases)
        {
            auto bit = ctx.interfaces.find(base);
            if (bit == ctx.interfaces.end()) continue;
            for (const auto& [bk, bmi] : bit->second.methods)
            {
                auto it = ii.methods.find(bk);
                if (it != ii.methods.end()) it->second.slot = bmi.slot;
            }
        }
        for (const auto& key : ii.own_keys)
            ii.methods[key].slot = cur++;
        if (!ii.own_keys.empty()) ii.base_slot = ii.methods[ii.own_keys[0]].slot;
    }
    ctx.next_iface_slot = (uint64_t)cur;

    llvm::IRBuilder<> ib(ctx.context);
    auto* ptrTy = ib.getPtrTy();
    auto* i64Ty = ib.getInt64Ty();

    for (auto& [name, ci] : ctx.classes)
    {
        if (ci.is_struct) continue;

        std::unordered_map<int, llvm::Function*> ifill;
        size_t max_slot = (size_t)std::max(1, class_limit - 1);

        std::unordered_set<std::string> ifaces_seen;
        std::vector<std::string> iface_stack = ci.interfaces;
        while (!iface_stack.empty())
        {
            std::string iface = iface_stack.back();
            iface_stack.pop_back();
            if (!ifaces_seen.insert(iface).second) continue;

            auto iit = ctx.interfaces.find(iface);
            if (iit == ctx.interfaces.end()) continue;
            for (const auto& b : iit->second.bases) iface_stack.push_back(b);

            for (const auto& [ikey, imi] : iit->second.methods)
            {
                if (imi.slot >= 0) max_slot = std::max(max_slot, (size_t)imi.slot);

                bool impl = false;
                llvm::Function* impl_fn = nullptr;
                auto mit = ci.methods.find(ikey);
                if (mit != ci.methods.end())
                {
                    int ms = mit->second.slot;
                    bool is_pure = (ms >= 0 && ms < (int)ci.pure_keys.size() && !ci.pure_keys[ms].empty());
                    if (!is_pure) { impl = true; impl_fn = mit->second.fn; }
                }
                if (impl && imi.slot >= 0) ifill[imi.slot] = impl_fn;
            }
        }

        std::vector<llvm::Constant*> vs(max_slot + 1, nullptr);
        vs[0] = ci.dtor;
        vs[1] = llvm::ConstantExpr::getIntToPtr(llvm::ConstantInt::get(i64Ty, ci.type_id), ptrTy);
        for (const auto& [k, cm] : ci.methods)
            if (cm.slot >= 0 && cm.fn && (size_t)cm.slot < vs.size())
                vs[(size_t)cm.slot] = cm.fn;
        for (const auto& [s, f] : ifill)
            if (s >= 0 && (size_t)s < vs.size())
                vs[(size_t)s] = f;

        for (auto& c : vs)
            if (!c) c = llvm::ConstantPointerNull::get(ptrTy);

        if (ci.vtable)
        {
            ci.vtable->setName("");
            ci.vtable->eraseFromParent();
        }

        auto* arrTy = llvm::ArrayType::get(ptrTy, vs.size());
        ci.vtable = new llvm::GlobalVariable(ctx.module, arrTy, true,
            llvm::GlobalValue::InternalLinkage, llvm::ConstantArray::get(arrTy, vs), name + ".vtable");
        ci.vslots = vs;
        ci.pure_keys.assign(vs.size(), "");
    }
}

// Build FAB RC wrapper types (vtable + dtor + interface method thunks) for native
// library types that declared `implements <lib_type> <iface>` in a manifest.
static void prepare_native_wraps(CodegenContext& ctx)
{
    if (native_iface_links.empty()) return;

    std::map<std::string, std::vector<std::string>> by_lib;
    for (const auto& [lt, raw_iface] : native_iface_links)
    {
        if (!lib_types.contains(lt))
        {
            g_diags.push_back(FabError("Unknown native type '" + lt + "' in implements"));
            continue;
        }
        std::string in;
        if (interface_names.contains(raw_iface))
            in = raw_iface;
        else
        {
            std::vector<std::string> matches;
            std::string suf = "::" + raw_iface;
            for (const auto& cand : interface_names)
                if (cand.size() >= suf.size()
                    && cand.compare(cand.size() - suf.size(), suf.size(), suf) == 0)
                    matches.push_back(cand);
            if (matches.size() == 1) in = matches[0];
            else if (matches.empty())
            {
                g_diags.push_back(FabError("Unknown interface '" + raw_iface
                                           + "' in implements for native type '" + lt + "'"));
                continue;
            }
            else
            {
                g_diags.push_back(FabError("Ambiguous interface '" + raw_iface
                                           + "' in implements for native type '" + lt + "'"));
                continue;
            }
        }
        by_lib[lt].push_back(in);
    }

    llvm::IRBuilder<> ib(ctx.context);
    auto* ptrTy = ib.getPtrTy();
    auto* i64Ty = ib.getInt64Ty();

    for (auto& [lt, ifaces] : by_lib)
    {
        std::sort(ifaces.begin(), ifaces.end());
        ifaces.erase(std::unique(ifaces.begin(), ifaces.end()), ifaces.end());

        NativeWrapInfo nw;
        nw.lib_type = lt;
        nw.ifaces = ifaces;
        nw.st = llvm::StructType::create(ctx.context, "fab.nativewrap." + lt);
        nw.st->setBody({ptrTy, i64Ty, ptrTy});
        nw.type_id = ++ctx.next_type_id;

        // Called by fab_release right before fab_obj_free(o); frees only the native handle.
        nw.dtor = llvm::Function::Create(
            llvm::FunctionType::get(ib.getVoidTy(), {ptrTy}, false),
            llvm::Function::InternalLinkage, "wrap.dtor." + lt, ctx.module);
        {
            auto* entry = llvm::BasicBlock::Create(ctx.context, "entry", nw.dtor);
            llvm::IRBuilder<> db(entry);
            llvm::Value* handle = db.CreateLoad(ptrTy, db.CreateStructGEP(nw.st, nw.dtor->getArg(0), 2));
            std::string fsym = lib_free_symbol(lt);
            if (!fsym.empty())
            {
                auto freeFn = ctx.module.getOrInsertFunction(fsym,
                    llvm::FunctionType::get(db.getVoidTy(), {ptrTy}, false));
                db.CreateCall(freeFn, {handle});
            }
            db.CreateRetVoid();
        }

        struct IfSlotGroup { MethodInfo mi{}; std::vector<int> slots; };
        std::map<std::string, IfSlotGroup> groups;
        std::unordered_set<std::string> visited_ifaces;
        std::vector<std::string> iface_stack = ifaces;
        while (!iface_stack.empty())
        {
            std::string in = iface_stack.back();
            iface_stack.pop_back();
            if (!visited_ifaces.insert(in).second) continue;
            auto iit = ctx.interfaces.find(in);
            if (iit == ctx.interfaces.end())
            {
                g_diags.push_back(FabError("Interface '" + in + "' in implements is not defined"));
                continue;
            }
            for (const auto& b : iit->second.bases) iface_stack.push_back(b);
            for (const auto& [ikey, imi] : iit->second.methods)
            {
                auto& g = groups[ikey];
                if (g.slots.empty()) g.mi = imi;
                else if (g.mi.ret != imi.ret)
                    g_diags.push_back(FabError("Native type '" + lt + "' has conflicting return types for '"
                                               + ikey + "' across implemented interfaces"));
                if (std::find(g.slots.begin(), g.slots.end(), imi.slot) == g.slots.end())
                    g.slots.push_back(imi.slot);
            }
        }

        std::map<std::string, llvm::Function*> thunks;
        for (auto& [ikey, g] : groups)
        {
            const MethodInfo& imi = g.mi;
            std::string mname = ikey.substr(0, ikey.find('#'));
            const StdlibFunctionInfo* info = find_lib_method(lt, mname, imi.args);
            if (!info || info->return_type != imi.ret || info->arg_types.size() != imi.args.size() + 1)
            {
                g_diags.push_back(FabError("Native type '" + lt + "' does not match interface method '"
                                           + mname + "' (expected return '" + imi.ret + "' with "
                                           + std::to_string(imi.args.size()) + " argument(s))"));
                continue;
            }

            llvm::Function* tf = llvm::Function::Create(imi.fty, llvm::Function::InternalLinkage,
                                                        "wrap." + lt + "." + ikey, ctx.module);
            auto* entry = llvm::BasicBlock::Create(ctx.context, "entry", tf);
            llvm::IRBuilder<> tb(entry);
            llvm::Value* handle = tb.CreateLoad(ptrTy, tb.CreateStructGEP(nw.st, tf->getArg(0), 2));

            std::vector<llvm::Type*> params;
            for (const auto& at : info->arg_types) params.push_back(type_to_llvm(at, tb));
            auto callee = ctx.module.getOrInsertFunction(info->symbol,
                llvm::FunctionType::get(type_to_llvm(info->return_type, tb), params, false));

            std::vector<llvm::Value*> cargs{handle};
            for (size_t i = 0; i < imi.args.size(); ++i)
                cargs.push_back(coerceToType(tf->getArg(i + 1), params[i + 1], tb));
            llvm::Value* r = tb.CreateCall(callee, cargs);
            if (imi.ret == "void") tb.CreateRetVoid();
            else tb.CreateRet(coerceToType(r, type_to_llvm(imi.ret, tb), tb));

            thunks[ikey] = tf;
        }

        int max_slot = 1;
        for (auto& [ikey, g] : groups)
            for (int s : g.slots) max_slot = std::max(max_slot, s);

        std::vector<llvm::Constant*> slots((size_t)max_slot + 1, llvm::ConstantPointerNull::get(ptrTy));
        slots[0] = nw.dtor;
        slots[1] = llvm::ConstantExpr::getIntToPtr(llvm::ConstantInt::get(i64Ty, nw.type_id), ptrTy);
        for (auto& [ikey, g] : groups)
        {
            auto tit = thunks.find(ikey);
            if (tit == thunks.end()) continue;
            for (int s : g.slots) slots[(size_t)s] = tit->second;
        }

        auto* arrTy = llvm::ArrayType::get(ptrTy, slots.size());
        nw.vtable = new llvm::GlobalVariable(ctx.module, arrTy, true,
            llvm::GlobalValue::InternalLinkage, llvm::ConstantArray::get(arrTy, slots),
            "vtable.native." + lt);
        ctx.native_wraps[lt] = std::move(nw);
    }
}

static void gen_all(CodegenContext& ctx, std::vector<std::unique_ptr<Statement>>& stmts,
                    const std::unordered_set<const Statement*>& declared)
{
    for (auto& stmt : stmts)
    {
        try
        {
            if (dynamic_cast<ClassDefineStatement*>(stmt.get()) && !declared.contains(stmt.get()))
                continue;
            stmt->gen(ctx);
        }
        catch (const FabError& e)           { g_diags.push_back(e); }
        catch (const std::runtime_error& e) { g_diags.push_back(FabError(e.what(), stmt->loc)); }
    }
}

static void write_lib_manifest(const std::vector<std::unique_ptr<Statement>>& statements,
                               const CompileOptions& opts)
{
    std::ofstream out(utf8_to_path(opts.manifest_path));
    if (!out.is_open())
        throw std::runtime_error("Cannot open manifest '" + opts.manifest_path + "'!");

    out << "# Generated by fab -c\n";

    // LLVM appends .1, .2, ... when functions with the same name are created.
    // Keep the manifest in sync with the symbols actually emitted into the object.
    std::unordered_map<std::string, int> seen;

    for (const auto& stmt : statements)
    {
        auto* fn = dynamic_cast<const FunctionDefineStatement*>(stmt.get());
        if (!fn) continue;

        const std::string& name = fn->get_name();
        std::string symbol = name;
        int& n = seen[name];
        if (n > 0) symbol += "." + std::to_string(n);
        ++n;

        auto args = fn->get_arg_types();
        const auto& defs = fn->get_default_text();

        out << name << ' ' << symbol << ' ' << fn->get_type() << " : ";
        for (size_t i = 0; i < args.size(); ++i)
        {
            if (i) out << ", ";
            out << args[i];
            if (i < defs.size() && !defs[i].empty()
                && defs[i].find_first_of(" \t\r\n#") == std::string::npos)
                out << '=' << defs[i];
        }
        out << '\n';
    }
}

void compile(std::vector<std::unique_ptr<Statement>>& statements,
             const std::string& obj_path, const CompileOptions& opts)
{
    llvm::LLVMContext context;
    llvm::Module module("fabsharp_module", context);
    llvm::IRBuilder<> builder(context);

    CodegenContext ctx{context, module, builder};
    ctx.lib_mode = opts.lib_mode;
    g_ctx = &ctx;

    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();

#ifdef _WIN32
    std::string targetTriple = "x86_64-w64-windows-gnu";
#else
    std::string targetTriple = "x86_64-unknown-linux-gnu";
#endif

    std::string error;
    auto target = llvm::TargetRegistry::lookupTarget(targetTriple, error);
    if (!target)
        throw std::runtime_error("Target lookup failed: " + error);

    std::string cpu = opts.cpu, features;
    if (cpu == "native")
    {
        cpu = llvm::sys::getHostCPUName().str();
        for (auto& f : llvm::sys::getHostCPUFeatures())
            features += (f.second ? "+" : "-") + f.first().str() + ",";
        if (!features.empty()) features.pop_back();
    }
#ifdef _WIN32
    auto reloc = llvm::Reloc::PIC_;
#else
    auto reloc = llvm::Reloc::Static;
#endif
    llvm::OptimizationLevel level = llvm::OptimizationLevel::O0;
    if      (opts.size_opt == 's') level = llvm::OptimizationLevel::Os;
    else if (opts.size_opt == 'z') level = llvm::OptimizationLevel::Oz;
    else switch (opts.opt_level)
    {
        case 0: level = llvm::OptimizationLevel::O0; break;
        case 1: level = llvm::OptimizationLevel::O1; break;
        case 2: level = llvm::OptimizationLevel::O2; break;
        case 3: level = llvm::OptimizationLevel::O3; break;
        default: break;
    }

    llvm::CodeGenOptLevel cgLevel = llvm::CodeGenOptLevel::Default;
    if      (level == llvm::OptimizationLevel::O0) cgLevel = llvm::CodeGenOptLevel::None;
    else if (level == llvm::OptimizationLevel::O1) cgLevel = llvm::CodeGenOptLevel::Less;
    else if (level == llvm::OptimizationLevel::O3) cgLevel = llvm::CodeGenOptLevel::Aggressive;

    llvm::TargetOptions topts;
    topts.FunctionSections = true;
    topts.DataSections = true;
    auto targetMachine = target->createTargetMachine(
        targetTriple, cpu, features, topts,
        std::optional<llvm::Reloc::Model>(reloc), std::nullopt, cgLevel);

    module.setDataLayout(targetMachine->createDataLayout());
    module.setTargetTriple(llvm::Triple(targetTriple));

    ctx.init_fn = llvm::Function::Create(
    llvm::FunctionType::get(builder.getVoidTy(), false),
    llvm::Function::InternalLinkage, "__fab_init_globals", module);
    ctx.init_tail = llvm::BasicBlock::Create(context, "entry", ctx.init_fn);

    bool has_user_main = false;

    auto declared = declare_classes(ctx, statements);
    if (!g_diags.empty()) return;

    compact_vtable_slots(ctx);

    prepare_native_wraps(ctx);
    if (!g_diags.empty()) return;

    for (auto& stmt : statements)
        if (auto fn = dynamic_cast<FunctionDefineStatement*>(stmt.get()))
            if (fn->get_name() == "main")
                has_user_main = true;

    if (opts.lib_mode)
    {
        // Module/object build: do not synthesize an entry point. Functions are
        // exported under their source names so the object can be linked/archived.
        gen_all(ctx, statements, declared);
        if (!g_diags.empty()) return;
    }
    else if (!has_user_main)
    {
        auto mainType = llvm::FunctionType::get(builder.getInt32Ty(), false);
        auto mainFunc = llvm::Function::Create(
            mainType, llvm::Function::ExternalLinkage, "main", module);
        auto entry = llvm::BasicBlock::Create(context, "entry", mainFunc);
        builder.SetInsertPoint(entry);

        builder.CreateCall(module.getOrInsertFunction("fab_out_init",
            llvm::FunctionType::get(builder.getVoidTy(), {}, false)));

        raii_push_scope(ctx);

        gen_all(ctx, statements, declared);

        if (!g_diags.empty()) return;

        raii_pop_scope(ctx);
        builder.CreateRet(builder.getInt32(0));
    }
    else
    {
        gen_all(ctx, statements, declared);

        if (!g_diags.empty()) return;
    }

    builder.SetInsertPoint(ctx.init_tail);
    builder.CreateRetVoid();

    if (llvm::verifyModule(module, &llvm::errs()))
        throw std::runtime_error("LLVM module verification failed!");

    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;

    llvm::PassBuilder PB(targetMachine);
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    llvm::ModulePassManager MPM = (level == llvm::OptimizationLevel::O0)
        ? PB.buildO0DefaultPipeline(level)
        : PB.buildPerModuleDefaultPipeline(level);

    if (opts.verbose) std::cout << "[fab] optimizing\n";
    MPM.run(module, MAM);

    std::error_code EC;

    if (!opts.ir_path.empty())
    {
        llvm::raw_fd_ostream ir(opts.ir_path, EC, llvm::sys::fs::OF_Text);
        if (EC) throw std::runtime_error("Cannot open " + opts.ir_path + ": " + EC.message());
        module.print(ir, nullptr);
    }

    auto emit = [&](const std::string& path, llvm::CodeGenFileType type)
    {
        std::error_code ec;
        llvm::raw_fd_ostream dest(path, ec, llvm::sys::fs::OF_None);
        if (ec) throw std::runtime_error("Cannot open " + path + ": " + ec.message());

        llvm::legacy::PassManager pass;
        if (targetMachine->addPassesToEmitFile(pass, dest, nullptr, type))
            throw std::runtime_error("Target cannot emit this file type!");
        pass.run(module);
        dest.flush();
    };

    if (!opts.asm_path.empty())
        emit(opts.asm_path, llvm::CodeGenFileType::AssemblyFile);

    if (!opts.skip_obj)
        emit(obj_path, llvm::CodeGenFileType::ObjectFile);

    if (!opts.manifest_path.empty())
        write_lib_manifest(statements, opts);
}