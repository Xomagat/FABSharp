#include "Compile.h"

static std::unordered_set<const Statement*> declare_classes(CodegenContext& ctx, std::vector<std::unique_ptr<Statement>>& stmts)
{
    std::unordered_map<std::string, ClassDefineStatement*> by_name;
    for (auto& s : stmts)
        if (auto* c = dynamic_cast<ClassDefineStatement*>(s.get()))
            if (!by_name.emplace(c->get_name(), c).second)
                g_diags.push_back(FabError("Class '" + c->get_name() + "' is already defined", c->loc));

    std::unordered_set<const Statement*> declared;
    std::unordered_set<std::string> visited;

    std::function<void(ClassDefineStatement*)> go = [&](ClassDefineStatement* c)
    {
        if (!visited.insert(c->get_name()).second) return;
        for (auto& d : c->deps())
            if (auto it = by_name.find(d); it != by_name.end()) go(it->second);
        try { c->declare(ctx); declared.insert(c); }
        catch (const FabError& e)           { g_diags.push_back(e); }
        catch (const std::runtime_error& e) { g_diags.push_back(FabError(e.what(), c->loc)); }
    };

    for (auto& s : stmts)
        if (auto* c = dynamic_cast<ClassDefineStatement*>(s.get()))
            if (by_name[c->get_name()] == c) go(c);
    return declared;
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

void compile(std::vector<std::unique_ptr<Statement>>& statements,
             const std::string& obj_path, const CompileOptions& opts)
{
    llvm::LLVMContext context;
    llvm::Module module("fabsharp_module", context);
    llvm::IRBuilder<> builder(context);

    CodegenContext ctx{ context, module, builder };
    struct CtxReset { ~CtxReset() { g_ctx = nullptr; } } ctx_reset;
    g_ctx = &ctx;

    ctx.init_fn = llvm::Function::Create(
    llvm::FunctionType::get(builder.getVoidTy(), false),
    llvm::Function::InternalLinkage, "__fab_init_globals", module);
    ctx.init_tail = llvm::BasicBlock::Create(context, "entry", ctx.init_fn);

    bool has_user_main = false;

    auto declared = declare_classes(ctx, statements);
    if (!g_diags.empty()) return;

    for (auto& stmt : statements)
        if (auto fn = dynamic_cast<FunctionDefineStatement*>(stmt.get()))
            if (fn->get_name() == "main")
                has_user_main = true;

    if (!has_user_main)
    {
        auto mainType = llvm::FunctionType::get(builder.getInt32Ty(), false);
        auto mainFunc = llvm::Function::Create(
            mainType, llvm::Function::ExternalLinkage, "main", module);
        auto entry = llvm::BasicBlock::Create(context, "entry", mainFunc);
        builder.SetInsertPoint(entry);

        builder.CreateCall(module.getOrInsertFunction("fab_out_init",
            llvm::FunctionType::get(builder.getVoidTy(), {}, false)));
        builder.CreateCall(ctx.init_fn);

        ctx.current_ret = "int";
        raii_push_scope(ctx);

        gen_all(ctx, statements, declared);

        if (!g_diags.empty()) return;

        raii_pop_scope(ctx);
        if (!builder.GetInsertBlock()->getTerminator())
            builder.CreateRet(builder.getInt32(0));
    }
    else
    {
        gen_all(ctx, statements, declared);

        if (!g_diags.empty()) return;
    }

    builder.SetInsertPoint(ctx.init_tail);
    builder.CreateRetVoid();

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
    std::unique_ptr<llvm::TargetMachine> targetMachine(target->createTargetMachine(
        targetTriple, cpu, features, llvm::TargetOptions(),
        std::optional<llvm::Reloc::Model>(reloc)));
    if (!targetMachine)
        throw std::runtime_error("Failed to create TargetMachine!");

    module.setDataLayout(targetMachine->createDataLayout());
    module.setTargetTriple(llvm::Triple(targetTriple));

    if (llvm::verifyModule(module, &llvm::errs()))
        throw std::runtime_error("LLVM module verification failed!");

    llvm::LoopAnalysisManager LAM;
    llvm::FunctionAnalysisManager FAM;
    llvm::CGSCCAnalysisManager CGAM;
    llvm::ModuleAnalysisManager MAM;

    llvm::PassBuilder PB(targetMachine.get());
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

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
}