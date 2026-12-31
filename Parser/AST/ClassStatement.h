//
// Created by Xomagat on 13.10.2026.
//

#pragma once
#include <optional>
#include "FunctionStatement.h"
#include "AssigementStatement.h"
#include "MethodCallExpression.h"

struct MethodDecl
{
    std::string ret, name;
    std::vector<std::string> arg_types, arg_names;
    std::shared_ptr<Statement> body;
    bool is_public;
    std::vector<std::shared_ptr<Expression>> base_args;
    bool is_static = false;
    std::vector<std::shared_ptr<Expression>> defaults;
    bool has_try = false;
    bool is_protected = false;
    bool is_abstract = false;
    bool is_override = false;
};

inline llvm::Value* emit_ctor_call(CodegenContext& ctx, const std::string& cls, llvm::Value* obj,
                                   const std::vector<std::unique_ptr<Expression>>& args,
                                   const std::vector<std::string>& names)
{
    auto& ci = get_class(ctx, cls);

    std::vector<NamedCand> cands;
    for (auto& c : ci.ctors)
    {
        NamedCand nc;
        nc.types = c.args;
        nc.names = c.names;  nc.names.resize(c.args.size());
        for (size_t p = 0; p < c.args.size(); ++p)
            nc.has_default.push_back(p < c.defaults.size() && c.defaults[p]);

        const CtorInfo* cp = &c;
        nc.make_default = [cp](CodegenContext& cx, size_t p) {
            return cp->defaults[p]->codegen_expected(cx, cp->args[p]);
        };
        nc.emit = [cp, obj](CodegenContext& cx, std::vector<llvm::Value*>& v) -> llvm::Value* {
            std::vector<llvm::Value*> all{obj};
            all.insert(all.end(), v.begin(), v.end());
            cx.builder.CreateCall(cp->fn, all);
            return obj;
        };
        cands.push_back(std::move(nc));
    }
    return emit_named_call(ctx, args, names, cands, "new " + cls);
}

inline void emit_default_ctor(CodegenContext& ctx, const std::string& cls, llvm::Value* obj)
{
    auto& ci = get_class(ctx, cls);
    if (ci.ctors.empty()) return;

    bool ok = false;
    for (auto& c : ci.ctors)
    {
        bool all = true;
        for (size_t p = 0; p < c.args.size(); ++p)
            if (p >= c.defaults.size() || !c.defaults[p]) all = false;
        if (all) { ok = true; break; }
    }
    if (!ok)
        throw std::runtime_error("Class '" + cls + "' has no default constructor: write new " + cls + "(...)");

    std::vector<std::unique_ptr<Expression>> none;
    emit_ctor_call(ctx, cls, obj, none, {});
}

class DtorBody : public Statement
{
    std::shared_ptr<Statement> user;
    std::string cls, parent;
public:
    DtorBody(std::shared_ptr<Statement> u, std::string c, std::string p)
        : user(std::move(u)), cls(std::move(c)), parent(std::move(p)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        if (user) user->codegen(ctx);

        auto& ci = get_class(ctx, cls);
        llvm::Value* self = b.CreateLoad(b.getPtrTy(), ctx.variables["this"]);

        for (size_t i = 0; i < ci.fields.size(); ++i)
        {
            auto& f = ci.fields[i];
            if (f.owner != cls) continue;
            auto* p = b.CreateStructGEP(ci.st, self, (unsigned)i + ci.off);
            if (is_container(f.type))
                emit_free_container(ctx, b.CreateLoad(b.getPtrTy(), p), f.type);
            else if (is_lib_type(f.type) && !lib_free_symbol(f.type).empty())
                emit_free_lib(ctx, b.CreateLoad(b.getPtrTy(), p), f.type);
            else if (is_rc_type(f.type))
                emit_release(ctx, b.CreateLoad(b.getPtrTy(), p));
        }
        if (!parent.empty())
            b.CreateCall(get_class(ctx, parent).dtor, {self});
    }
};

class InitBody : public Statement
{
    std::string cls, parent;
public:
    InitBody(std::string c, std::string p) : cls(std::move(c)), parent(std::move(p)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto& b  = ctx.builder;
        auto& ci = get_class(ctx, cls);
        llvm::Value* self = b.CreateLoad(b.getPtrTy(), ctx.variables["this"]);

        if (!parent.empty() && get_class(ctx, parent).needs_init)
            b.CreateCall(get_class(ctx, parent).init, {self});

        for (size_t i = 0; i < ci.fields.size(); ++i)
        {
            auto& f = ci.fields[i];
            if (f.owner != cls) continue;

            llvm::Type* lt = type_to_llvm(f.type, b);
            llvm::Value* v = nullptr;
            if (f.init && !f.init->is_null_literal())
            {
                v = f.init->gen_expected(ctx, f.type);
                v = wrap_native_if_needed(ctx, v, f.type, f.init.get());
                check_class_assign(ctx, v, f.type);
                v = coerceToType(v, lt, b);
            }
            else if (is_container(f.type)) v = emit_container_new(ctx, f.type);
            else if (is_struct(f.type))    v = emit_struct_default(ctx, f.type);
            else if (f.type == "string")   v = b.CreateGlobalStringPtr("");
            else if (is_rc_type(f.type))   v = llvm::ConstantPointerNull::get(b.getPtrTy());

            if (v)
            {
                if (is_rc_type(f.type))
                {
                    if (!claim_fresh(ctx, v)) emit_retain(ctx, v);
                }
                b.CreateStore(v, b.CreateStructGEP(ci.st, self, (unsigned)i + ci.off));
            }
        }
    }
};

class CtorBody : public Statement
{
    std::shared_ptr<Statement> user;
    std::string parent;
    std::vector<std::shared_ptr<Expression>> base_args;

public:
    CtorBody(std::shared_ptr<Statement> u, std::string p,
             std::vector<std::shared_ptr<Expression>> a)
        : user(std::move(u)), parent(std::move(p)), base_args(std::move(a)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;

        if (!parent.empty())
        {
            auto& pc = get_class(ctx, parent);
            if (!pc.ctors.empty())
            {
                llvm::Value* self = b.CreateLoad(b.getPtrTy(), ctx.variables["this"]);

                std::vector<std::unique_ptr<Expression>> a;
                for (auto& e : base_args) a.push_back(std::make_unique<RefExpression>(e.get()));

                emit_ctor_call(ctx, parent, self, a, {});
            }
            else if (!base_args.empty())
                throw std::runtime_error("Class '" + parent + "' has no constructor!");
        }
        user->codegen(ctx);
    }
};

class SuperCallStatement : public Statement
{
    std::vector<std::unique_ptr<Expression>> args;
public:
    void add_arg(std::unique_ptr<Expression> a) { args.push_back(std::move(a)); }

    void codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        auto& cur = get_class(ctx, ctx.current_class);
        if (cur.parent.empty()) throw std::runtime_error("'super' in a class without parent!");

        llvm::Value* self = b.CreateLoad(b.getPtrTy(), ctx.variables["this"]);
        emit_ctor_call(ctx, cur.parent, self, args, {});
    }
};

// Stub emitted for every abstract method: fails at runtime if called through
// a vtable slot that was never overridden by a concrete derived class.
class PureVirtualBody : public Statement
{
    std::string msg;

public:
    explicit PureVirtualBody(std::string m) : msg(std::move(m)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        auto putsFn = ctx.module.getOrInsertFunction("puts",
            llvm::FunctionType::get(b.getInt32Ty(), {b.getPtrTy()}, false));
        auto exitFn = ctx.module.getOrInsertFunction("exit",
            llvm::FunctionType::get(b.getVoidTy(), {b.getInt32Ty()}, false));
        b.CreateCall(putsFn, {b.CreateGlobalStringPtr("Pure virtual method called: " + msg)});
        auto* c = b.CreateCall(exitFn, {b.getInt32(1)});
        c->setDoesNotReturn();
        c->addFnAttr(llvm::Attribute::Cold);
        b.CreateUnreachable();
    }
};

class ClassDefineStatement : public Statement
{
    std::string name;
    std::string parent;
    std::shared_ptr<Statement> dtor_body;
    bool dtor_has_try = false;
    std::vector<FieldInfo> fields;
    std::vector<MethodDecl> methods;
    std::vector<MethodDecl> ctors;
    bool is_struct_;
    bool is_abstract_;
    bool is_interface_ = false;
    std::vector<std::string> interfaces;

public:
    explicit ClassDefineStatement(std::string name, std::string parent = "", bool st = false,
                                  bool ab = false)
        : name(std::move(name)), parent(std::move(parent)), is_struct_(st), is_abstract_(ab) {}
    void set_interface(bool v) { is_interface_ = v; }
    void set_interfaces(std::vector<std::string> v) { interfaces = std::move(v); }
    void set_dtor(std::shared_ptr<Statement> b, bool ht = false) { dtor_body = std::move(b); dtor_has_try = ht; }
    void add_field(FieldInfo f)   { fields.push_back(std::move(f)); }
    void add_method(MethodDecl m) { methods.push_back(std::move(m)); }
    void add_ctor(MethodDecl m)   { ctors.push_back(std::move(m)); }
    const std::string& get_name() const { return name; }

    std::vector<std::string> deps() const
    {
        std::vector<std::string> d;
        if (!parent.empty()) d.push_back(parent);
        for (const auto& i : interfaces) d.push_back(i);
        auto add = [&](const std::string& t) { if (is_struct(t)) d.push_back(t); };
        for (auto& f : fields)  add(f.type);
        for (auto& m : methods) { add(m.ret); for (auto& a : m.arg_types) add(a); }
        for (auto& c : ctors) for (auto& a : c.arg_types) add(a);
        return d;
    }

    void declare(CodegenContext& ctx) const
    {
        auto& b = ctx.builder;

        if (is_interface_)
        {
            InterfaceInfo ii;
            ii.bases = interfaces;
            for (const auto& base : interfaces)
            {
                auto bit = ctx.interfaces.find(base);
                if (bit == ctx.interfaces.end())
                    throw std::runtime_error("Unknown base interface '" + base + "' of '" + name + "'");
                for (const auto& [k, bmi] : bit->second.methods)
                {
                    auto it = ii.methods.find(k);
                    if (it != ii.methods.end())
                    {
                        if (it->second.ret != bmi.ret)
                            throw std::runtime_error("Interface '" + name + "' inherits incompatible return types for '" + k + "'");
                        continue;
                    }
                    ii.methods[k] = bmi;
                }
            }

            std::vector<std::string> new_keys;
            for (const auto& m : methods)
            {
                std::string key = mangle_name(m.name, m.arg_types);
                if (std::find(ii.own_keys.begin(), ii.own_keys.end(), key) != ii.own_keys.end()
                    || std::find(new_keys.begin(), new_keys.end(), key) != new_keys.end())
                    throw std::runtime_error("Duplicate method '" + m.name + "' with these parameter types in interface '" + name + "'");
                auto it = ii.methods.find(key);
                if (it != ii.methods.end())
                {
                    if (it->second.ret != m.ret)
                        throw std::runtime_error("Interface '" + name + "' redeclares method '" + m.name
                                                 + "' with a different return type ('" + m.ret + "' vs '"
                                                 + it->second.ret + "')");
                    continue;
                }
                new_keys.push_back(key);
                ii.own_keys.push_back(key);

                MethodInfo mi{};
                mi.fn = nullptr;
                mi.ret = m.ret;
                mi.args = m.arg_types;
                mi.is_public = true;
                mi.slot = -1;
                mi.is_static = false;
                mi.names = m.arg_names;
                mi.owner = name;
                std::vector<llvm::Type*> params{b.getPtrTy()};
                for (const auto& t : m.arg_types) params.push_back(type_to_llvm(t, b));
                mi.fty = llvm::FunctionType::get(type_to_llvm(m.ret, b), params, false);
                ii.methods[key] = mi;
            }

            ii.base_slot = (int)ctx.next_iface_slot;
            uint64_t block = 1;
            while (block < (uint64_t)std::max<size_t>(size_t(1), new_keys.size())) block <<= 1;
            ctx.next_iface_slot += block;
            for (size_t i = 0; i < new_keys.size(); ++i)
                ii.methods[new_keys[i]].slot = ii.base_slot + (int)i;

            ctx.interfaces[name] = std::move(ii);
            return;
        }

        ClassInfo ci;
        ci.st = llvm::StructType::create(ctx.context, name);
        ci.parent = parent;
        ci.is_struct = is_struct_;
        ci.is_abstract = is_abstract_;
        ci.off = is_struct_ ? 0 : 2;
        if (!is_struct_) ci.type_id = ++ctx.next_type_id;
        auto* typeid_const = llvm::ConstantExpr::getIntToPtr(
            llvm::ConstantInt::get(b.getInt64Ty(), ci.type_id), b.getPtrTy());

        if (!parent.empty())
        {
            auto& p = get_class(ctx, parent);
            ci.fields    = p.fields;
            ci.methods   = p.methods;
            ci.vslots    = p.vslots;
            ci.pure_keys = p.pure_keys;
            ci.statics   = p.statics;
            ci.ctors     = p.ctors;
            if (!is_struct_ && ci.vslots.size() > 1) ci.vslots[1] = typeid_const;
        }
        else if (!is_struct_)
        {
            ci.vslots.push_back(nullptr);
            ci.vslots.push_back(typeid_const);
            ci.pure_keys.push_back("");
            ci.pure_keys.push_back("");
        }

        ci.interfaces = interfaces;
        if (!parent.empty())
            for (const auto& pi : get_class(ctx, parent).interfaces)
                if (std::find(ci.interfaces.begin(), ci.interfaces.end(), pi) == ci.interfaces.end())
                    ci.interfaces.push_back(pi);

        for (auto f : fields)
        {
            if (is_struct_ && (is_container(f.type) || is_lib_type(f.type)))
                throw std::runtime_error("Struct field '" + f.name + "' cannot be '" + f.type
                                         + "': only numbers, bool, char, string, class refs and other structs");
            if (is_struct_ && f.type == name)
                throw std::runtime_error("Struct '" + name + "' cannot contain itself");
            f.owner = name; ci.fields.push_back(f);
        }

        std::vector<llvm::Type*> ft;
        if (!is_struct_) { ft.push_back(b.getPtrTy()); ft.push_back(b.getInt64Ty()); }
        for (auto& f : ci.fields) ft.push_back(type_to_llvm(f.type, b));
        ci.st->setBody(ft);

        if (is_struct_)
        {
            ctx.classes[name] = std::move(ci);
            return;
        }

        ci.init = llvm::Function::Create(
            llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false),
               llvm::Function::InternalLinkage, name + ".init", ctx.module);
               ci.init->addFnAttr(llvm::Attribute::NoUnwind
        );

        ci.needs_init = !parent.empty() && get_class(ctx, parent).needs_init;
        for (auto& f : fields)
            if ((f.init && !f.init->is_null_literal()) || is_container(f.type)
                || f.type == "string" || is_struct(f.type))
                ci.needs_init = true;

        auto make = [&](const MethodDecl& m, const std::string& sym) {
            std::vector<llvm::Type*> p;
            if (!m.is_static) p.push_back(b.getPtrTy());
            for (auto& t : m.arg_types) p.push_back(type_to_llvm(t, b));
            auto* fty = llvm::FunctionType::get(type_to_llvm(m.ret, b), p, false);
            auto* f = llvm::Function::Create(fty, llvm::Function::InternalLinkage, sym, ctx.module);
            f->addFnAttr(llvm::Attribute::NoUnwind);
            return f;
        };

        ci.dtor = llvm::Function::Create(
            llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false),
            llvm::Function::ExternalLinkage, name + ".dtor", ctx.module);
        ci.vslots[0] = ci.dtor;

        if (!ctors.empty())
        {
            ci.ctors.clear();
            std::unordered_set<std::string> seen;
            for (auto& c : ctors)
            {
                std::string key = mangle_name("new", c.arg_types);
                if (!seen.insert(key).second)
                    throw std::runtime_error("Class '" + name + "' already has a constructor with these parameter types");

                ci.ctors.push_back({ make(c, name + "." + key), c.arg_types, c.arg_names, c.defaults });
            }
        }

        std::unordered_set<int> used_cslots;
        for (auto& [k, cm] : ci.methods)
            if (cm.slot >= 0) used_cslots.insert(cm.slot);

        for (auto& m : methods)
        {
            auto key = mangle_name(m.name, m.arg_types);
            if (m.is_static)
            {
                if (m.is_abstract)
                    throw std::runtime_error("Static method '" + m.name + "' cannot be abstract!");
                if (m.is_override)
                    throw std::runtime_error("Static method '" + m.name + "' cannot be 'override'!");
                auto* fn = make(m, name + ".static." + key);
                ci.statics[key] = {fn, m.ret, m.arg_types, m.is_public, -1, true, m.arg_names, m.defaults};
                ci.statics[key].owner = name;
                ci.statics[key].is_protected = m.is_protected;
                continue;
            }
            if (m.is_override && !ci.methods.contains(key))
            {
                bool in_iface = false;
                for (const auto& iface : ci.interfaces)
                    if (ctx.interfaces.contains(iface) && ctx.interfaces.at(iface).methods.contains(key))
                    { in_iface = true; break; }
                if (!in_iface)
                    throw std::runtime_error("Method '" + m.name + "' marked 'override' does not override anything!");
            }

            // Abstract methods get a stub function in the vtable slot. A concrete
            // override replaces the stub and clears the corresponding pure key.
            auto* fn = m.is_abstract ? make(m, name + ".pure." + key)
                                     : make(m, name + "." + key);
            int slot;
            auto it = ci.methods.find(key);
            if (it != ci.methods.end())
            {
                if (it->second.ret != m.ret)
                    throw std::runtime_error("Override of '" + m.name + "' changes return type!");
                if (access_rank(m.is_public, m.is_protected)
                        < access_rank(it->second.is_public, it->second.is_protected))
                    throw std::runtime_error("Override of '" + m.name + "' cannot reduce access");
                slot = it->second.slot;
                ci.vslots[slot] = fn;
                if (slot >= 0 && slot < (int)ci.pure_keys.size())
                    ci.pure_keys[slot] = m.is_abstract ? key : "";
            }
            else
            {
                slot = 2;
                while (used_cslots.contains(slot)) ++slot;
                used_cslots.insert(slot);
                if ((size_t)slot >= ci.vslots.size())
                {
                    ci.vslots.resize((size_t)slot + 1, nullptr);
                    ci.pure_keys.resize((size_t)slot + 1, "");
                }
                ci.vslots[slot] = fn;
                ci.pure_keys[slot] = m.is_abstract ? key : "";
            }

            ci.methods[key] = {fn, m.ret, m.arg_types, m.is_public, slot, false, m.arg_names, m.defaults};
            ci.methods[key].owner = name;
            ci.methods[key].is_protected = m.is_protected;
        }

        std::vector<std::string> missing;
        for (auto& k : ci.pure_keys)
            if (!k.empty()) missing.push_back(k);
        if (!missing.empty() && !is_abstract_)
        {
            std::string list;
            for (size_t i = 0; i < missing.size(); ++i)
            {
                auto key = missing[i];
                auto hash = key.find('#');
                if (hash != std::string::npos) key.resize(hash);
                list += (i ? ", " : "") + key;
            }
            throw std::runtime_error("Class '" + name + "' must be 'abstract' or implement: " + list);
        }

        // Fill interface vtable slots (global deterministic slots >= next_iface_slot).
        // Walk the transitive base interfaces too: a flat interface map keeps one
        // slot per signature, whereas unrelated bases (IC : IA, IB) may give the
        // same signature different slots. All such slots point to one method.
        std::unordered_map<int, llvm::Function*> ifill;
        std::vector<std::string> missing_iface;
        std::unordered_set<std::string> seen_missing_iface;
        size_t max_islot = ci.vslots.size();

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
                if (imi.slot >= 0) max_islot = std::max(max_islot, (size_t)imi.slot + 1);

                bool impl = false;
                llvm::Function* impl_fn = nullptr;
                auto mit = ci.methods.find(ikey);
                if (mit != ci.methods.end())
                {
                    if (mit->second.ret != imi.ret)
                        throw std::runtime_error("Method implementing interface '" + iface + "' has return type '"
                                                 + mit->second.ret + "', expected '" + imi.ret + "'");
                    int ms = mit->second.slot;
                    bool is_pure = (ms >= 0 && ms < (int)ci.pure_keys.size() && !ci.pure_keys[ms].empty());
                    if (!is_pure) { impl = true; impl_fn = mit->second.fn; }
                }
                if (impl)
                {
                    if (imi.slot >= 0) ifill[imi.slot] = impl_fn;
                }
                else if (!is_abstract_ && seen_missing_iface.insert(ikey).second)
                {
                    std::string mname = ikey.substr(0, ikey.find('#'));
                    missing_iface.push_back(mname);
                }
            }
        }
        if (!missing_iface.empty())
        {
            std::string list;
            for (size_t i = 0; i < missing_iface.size(); ++i)
                list += (i ? ", " : "") + missing_iface[i];
            throw std::runtime_error("Class '" + name + "' must be 'abstract' or implement interface method(s): " + list);
        }
        if (ci.vslots.size() < max_islot)
        {
            ci.vslots.resize(max_islot, nullptr);
            ci.pure_keys.resize(max_islot, "");
        }
        for (auto& [s, f] : ifill) ci.vslots[s] = f;

        auto* arrTy = llvm::ArrayType::get(b.getPtrTy(), ci.vslots.size());
        std::vector<llvm::Constant*> init(ci.vslots.begin(), ci.vslots.end());
        for (auto& c : init)
            if (!c) c = llvm::ConstantPointerNull::get(b.getPtrTy());
        ci.vtable = new llvm::GlobalVariable(ctx.module, arrTy, true,
            llvm::GlobalValue::InternalLinkage, llvm::ConstantArray::get(arrTy, init), name + ".vtable");

        ctx.classes[name] = std::move(ci);
    }

    void codegen(CodegenContext& ctx) const override
    {
        if (is_struct_ || is_interface_) return;

        auto& ci = ctx.classes.at(name);

        for (size_t i = 0; i < ctors.size(); ++i)
        {
            CtorBody cb(ctors[i].body, parent, ctors[i].base_args);
            emit_function_body(ctx, ci.ctors[i].fn, name, ctors[i].arg_names, ctors[i].arg_types,
                               "void", cb, false, ctors[i].has_try);
        }
        DtorBody db(dtor_body, name, parent);
        emit_function_body(ctx, ci.dtor, name, {}, {}, "void", db, false, dtor_has_try);
        
        InitBody ib(name, parent);
        emit_function_body(ctx, ci.init, name, {}, {}, "void", ib);

        for (auto& m : methods)
        {
            auto key = mangle_name(m.name, m.arg_types);
            auto& mi = m.is_static ? ci.statics.at(key) : ci.methods.at(key);
            if (m.is_abstract)
            {
                PureVirtualBody stub(name + "." + m.name);
                emit_function_body(ctx, mi.fn, name, m.arg_names, m.arg_types, m.ret, stub);
            }
            else
                emit_function_body(ctx, mi.fn, name, m.arg_names, m.arg_types, m.ret,
                                   *m.body, m.is_static, m.has_try);
        }
    }
};

class NewExpression : public Expression
{
    std::string cls;
    std::vector<std::unique_ptr<Expression>> args;
    std::vector<std::string> names;

public:
    explicit NewExpression(std::string cls) : cls(std::move(cls)) {}
    void add_arg(std::string n, std::unique_ptr<Expression> a)
    { names.resize(args.size()); names.push_back(std::move(n)); args.push_back(std::move(a)); }
    bool has_named() const { return any_named(names); }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        if (is_interface(cls)) throw std::runtime_error("Cannot instantiate interface '" + cls + "'");
        if (is_struct(cls)) throw std::runtime_error("Struct '" + cls + "' is a value: create it as Name(...), no 'new'");

        auto& ci = get_class(ctx, cls);
        if (ci.is_abstract)
            throw std::runtime_error("Cannot create an instance of abstract class '" + cls + "'");
        llvm::Value* obj = emit_object_alloc(ctx, cls);
        note_owned_rc(ctx, obj, cls);

        if (ci.ctors.empty())
        {
            if (!args.empty()) throw std::runtime_error("Class '" + cls + "' has no constructor!");
            return obj;
        }
        emit_ctor_call(ctx, cls, obj, args, names);
        return obj;
    }

    std::string to_str() const override { return "new " + cls; }
};

class FieldExpression : public Expression
{
    std::unique_ptr<Expression> target;
    std::string name;

public:
    FieldExpression(std::unique_ptr<Expression> t, std::string n) : target(std::move(t)), name(std::move(n)) {}

    const Expression& target_expr() const { return *target; }
    const std::string& field_name() const { return name; }

    bool borrows_local(CodegenContext& ctx) const override { return target->borrows_local(ctx); }
    bool is_const_lvalue(CodegenContext& ctx) const override { return target->is_const_lvalue(ctx); }

    llvm::Value* codegen_ptr(CodegenContext& ctx, std::string& ftype, bool* in_struct = nullptr) const
    {
        std::string cls;
        llvm::Value* obj = emit_base(ctx, *target, cls);
        std::string real_cls = strip_type_const(cls);
        if (is_lib_type(real_cls))
            throw std::runtime_error("Type '" + real_cls + "' property '" + name + "' has no address");
        if (!is_class(real_cls)) throw std::runtime_error("Type '" + real_cls + "' has no fields!");
        if (in_struct) *in_struct = is_struct(real_cls);
        llvm::Value* r = emit_field_ptr(ctx, obj, real_cls, name, ftype, is_struct(real_cls));
        if (is_const_qualified(cls) && !is_const_qualified(ftype)) ftype = "const " + ftype;
        return r;
    }

    llvm::Value* codegen_addr(CodegenContext& ctx, std::string& type_out) const override
    {
        return codegen_ptr(ctx, type_out);
    }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        std::string cls;
        llvm::Value* obj = emit_base(ctx, *target, cls);
        std::string real_cls = strip_type_const(cls);
        if (is_lib_type(real_cls))
        {
            auto* p = find_lib_prop(real_cls, name);
            if (!p) throw std::runtime_error("Type '" + real_cls + "' has no property '" + name + "'");
            if (p->getter.empty()) throw std::runtime_error("Property '" + cls + "." + name + "' is write-only");
            auto& b = ctx.builder;
            llvm::Type* rt = type_to_llvm(p->type, b);
            auto fn = ctx.module.getOrInsertFunction(p->getter,
                llvm::FunctionType::get(rt, {b.getPtrTy()}, false));
            llvm::Value* r = b.CreateCall(fn, {obj});
            ctx.value_types[r] = p->type;
            return r;
        }
        if (!is_class(real_cls)) throw std::runtime_error("Type '" + real_cls + "' has no fields!");
        std::string ft;
        llvm::Value* ptr = emit_field_ptr(ctx, obj, real_cls, name, ft, is_struct(real_cls));
        std::string vt = strip_type_const(ft);
        llvm::Value* v = ctx.builder.CreateLoad(type_to_llvm(vt, ctx.builder), ptr);
        ctx.value_types[v] = vt;
        return v;
    }

    std::string to_str() const override { return target->to_str() + "." + name; }
};

class FieldAssignStatement : public Statement
{
    std::unique_ptr<Expression> target, value;

public:
    FieldAssignStatement(std::unique_ptr<Expression> t, std::unique_ptr<Expression> v)
        : target(std::move(t)), value(std::move(v)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto* fe = dynamic_cast<const FieldExpression*>(target.get());
        if (target->is_const_lvalue(ctx))
            throw std::runtime_error("Cannot assign to a field through a pointer to const");

        // Lib type property setter: main.title = "..." 
        {
            std::string cls;
            llvm::Value* obj = emit_base(ctx, fe->target_expr(), cls);
            if (is_lib_type(cls))
            {
                auto* p = find_lib_prop(cls, fe->field_name());
                if (!p) throw std::runtime_error("Type '" + cls + "' has no property '" + fe->field_name() + "'");
                if (p->setter.empty()) throw std::runtime_error("Property '" + cls + "." + fe->field_name() + "' is read-only");
                auto& b = ctx.builder;
                llvm::Type* vt = type_to_llvm(p->type, b);
                llvm::Value* v = value->is_null_literal() ? llvm::Constant::getNullValue(vt)
                                                          : value->codegen_expected(ctx, p->type);
                v = coerceToType(v, vt, b);
                auto fn = ctx.module.getOrInsertFunction(p->setter,
                    llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy(), vt}, false));
                b.CreateCall(fn, {obj, v});
                return;
            }
        }

        std::string ft;
        bool in_struct = false;
        llvm::Value* ptr = fe->codegen_ptr(ctx, ft, &in_struct);
        llvm::Type* lt = type_to_llvm(ft, ctx.builder);
        llvm::Value* v = value->is_null_literal() ? llvm::Constant::getNullValue(lt)
                                                  : value->codegen_expected(ctx, ft);
        v = wrap_native_if_needed(ctx, v, ft, value.get());
        if (!value->is_null_literal()) check_class_assign(ctx, v, ft);
        v = coerceToType(v, lt, ctx.builder);

        if (is_rc_type(ft))
        {
            if (!in_struct) { emit_store_ref(ctx, ptr, v); return; }
            if (!claim_fresh(ctx, v)) emit_retain(ctx, v);
        }
        raii_release_expr(ctx, *value);
        ctx.builder.CreateStore(v, ptr);
    }
};

class DeleteStatement : public Statement
{
    std::vector<std::string> names;

public:
    explicit DeleteStatement(std::vector<std::string> n) : names(std::move(n)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;

        for (auto name : names)
        {
            llvm::Value* slot = nullptr;
            std::string type;
            bool is_local = false;
            auto it = ctx.variables.find(name);
            if (it != ctx.variables.end()) { slot = it->second; type = ctx.var_types[name]; is_local = true; }
            else if (auto* fp = emit_this_field_ptr(ctx, name, type)) { slot = fp; }
            else if (auto* g = find_global(ctx, name)) { slot = g->gv; type = g->type; }
            if (!slot) throw std::runtime_error("Variable {" + name + "} not found!");
            if (is_struct(type)) throw std::runtime_error("Struct is a value type, 'delete' is not needed");

            bool vol = is_local && (ctx.volatile_locals || !ctx.try_collectors.empty());
            auto* v = b.CreateLoad(b.getPtrTy(), slot);
            if (vol) v->setVolatile(true);

            if (is_pointer(type))
            {
                std::string pt = pointee(type);

                if (is_rc_type(pt))
                {
                    // Pointer to a class reference: release the reference.
                    emit_release(ctx, v);
                }
                else
                {
                    // Owning raw pointer from `new T(...)`. The ownership flag
                    // distinguishes owned heap pointers from &x/field addresses.
                    auto oit = ctx.var_owned.find(name);
                    if (oit != ctx.var_owned.end())
                    {
                        auto* is_own = b.CreateLoad(b.getInt1Ty(), oit->second);
                        is_own->setVolatile(vol);
                        auto* nonnull = b.CreateIsNotNull(v);
                        auto* del_now = b.CreateAnd(nonnull, is_own);
                        emit_fail_if(ctx, b.CreateAnd(nonnull, b.CreateNot(is_own)),
                            "Invalid delete: pointer is not an owned heap pointer (or was already deleted)");

                        // Free only when it is an owned, non-null pointer.
                        llvm::Function* fn_cur = b.GetInsertBlock()->getParent();
                        auto* doBB   = llvm::BasicBlock::Create(ctx.context, "ptr.del", fn_cur);
                        auto* contBB = llvm::BasicBlock::Create(ctx.context, "ptr.del.cont", fn_cur);
                        b.CreateCondBr(del_now, doBB, contBB);
                        b.SetInsertPoint(doBB);
                        emit_ptr_delete_checked(ctx, v,
                            "Invalid delete: pointer was not allocated by 'new' (or was already deleted)");
                        b.CreateBr(contBB);
                        b.SetInsertPoint(contBB);
                        b.CreateStore(b.getFalse(), oit->second)->setVolatile(vol);
                    }
                    else
                    {
                        // Non-local/legacy: check at runtime.
                        emit_ptr_delete_checked(ctx, v,
                            "Invalid delete: pointer was not allocated by 'new' (or was already deleted)");
                    }
                }

                // Keep the variable usable: it now holds null and owns nothing.
                b.CreateStore(llvm::ConstantPointerNull::get(b.getPtrTy()), slot)->setVolatile(vol);
                continue;
            }


            if (is_interface(type) || (!is_container(type) && !is_lib_type(type) && !is_class(type)))
                throw std::runtime_error("Cannot delete a value of type '" + type + "'!");

            if (is_local) raii_release_var(ctx, name);
            b.CreateStore(llvm::Constant::getNullValue(b.getPtrTy()), slot)->setVolatile(vol);
            emit_destroy_value(ctx, v, type);
        }
    }
};

class StaticCallExpression : public Expression
{
    std::string cls, name;
    std::vector<std::unique_ptr<Expression>> args;
    std::vector<std::string> names;

public:
    StaticCallExpression(std::string c, std::string n) : cls(std::move(c)), name(std::move(n)) {}
    void add_arg(std::string n, std::unique_ptr<Expression> a)
    { names.resize(args.size()); names.push_back(std::move(n)); args.push_back(std::move(a)); }
    bool has_named() const { return any_named(names); }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        if (has_named())
        {
            std::vector<NamedCand> cands;

            if (static_classes.contains(cls) && !ctx.classes.contains(cls))
            {
                std::set<std::string> seen;
                for (auto& [k, inf] : stdlib_statics)
                    if (k.starts_with(cls + "::" + name + "#") && seen.insert(inf.symbol).second)
                        cands.push_back(FunctionalExpression::lib_cand(inf, 0, nullptr));
            }
            else
            {
                auto& ci = get_class(ctx, cls);
                for (auto& [k, mi] : ci.statics)
                {
                    if (!k.starts_with(name + "#")) continue;

                    NamedCand c = sig_cand(mi);
                    const MethodInfo* mp = &mi;
                    c.emit = [this, mp](CodegenContext& cx, std::vector<llvm::Value*>& v) -> llvm::Value*
                    {
                        if (!can_access(cx, mp->owner, mp->is_public, mp->is_protected))
                            throw std::runtime_error("Static method '" + name + "' is "
                                                     + (mp->is_protected ? "protected" : "private") + "!");
                        llvm::Value* r = cx.builder.CreateCall(mp->fn, v);
                        if (mp->ret != "void") cx.value_types[r] = mp->ret;
                        note_owned_rc(cx, r, mp->ret);
                        return r;
                    };
                    cands.push_back(std::move(c));
                }
            }
            return emit_named_call(ctx, args, names, cands, cls + "." + name);
        }
        if (static_classes.contains(cls) && !ctx.classes.contains(cls))
        {
            std::vector<llvm::Value*> vals;
            std::vector<std::string> types;
            for (auto& a : args)
            {
                vals.push_back(a->codegen(ctx));
                types.push_back(type_of(ctx, vals.back()));
            }

            const StdlibFunctionInfo* info = nullptr;
            auto it = stdlib_statics.find(mangle_method(cls, name, types));
            if (it != stdlib_statics.end()) info = &it->second;
            else info = find_static_with_conversion(cls, name, types);

            if (!info)
                throw std::runtime_error("'" + cls + "' has no static method '" + name + "' with these arguments");

            return FunctionalExpression::emit_stdlib_call(ctx, *info, vals);
        }

        auto& ci = get_class(ctx, cls);

        std::vector<llvm::Value*> vals;
        std::vector<std::string> types;

        for (auto& a : args)
        {
            vals.push_back(a->codegen(ctx));
            types.push_back(type_of(ctx, vals.back()));
        }

        const MethodInfo* mi = nullptr;
        if (auto m = ci.statics.find(mangle_name(name, types)); m != ci.statics.end())
            mi = &m->second;
        else
            mi = pick_method_converted_with_defaults(ci.statics, name, types);

        if (!mi)
            throw std::runtime_error("Class '" + cls + "' has no static method '" + name + "' with these arguments");
        if (!can_access(ctx, mi->owner, mi->is_public, mi->is_protected))
            throw std::runtime_error("Static method '" + name + "' is "
                                     + (mi->is_protected ? "protected" : "private") + "!");

        const size_t actual_count = vals.size();

        for (size_t i = 0; i < actual_count; ++i)
        {
            if (!args[i]->is_null_literal()) check_class_assign(ctx, vals[i], mi->args[i]);
        }

        for (size_t i = 0; i < actual_count; ++i)
            vals[i] = coerceToType(vals[i], type_to_llvm(mi->args[i], ctx.builder), ctx.builder);

        for (size_t i = actual_count; i < mi->args.size(); ++i)
        {
            llvm::Value* v = mi->defaults[i]->codegen_expected(ctx, mi->args[i]);
            v = coerceToType(v, type_to_llvm(mi->args[i], ctx.builder), ctx.builder);
            vals.push_back(v);
        }

        llvm::Value* r = ctx.builder.CreateCall(mi->fn, vals);
        if (mi->ret != "void") ctx.value_types[r] = mi->ret;
        note_owned_rc(ctx, r, mi->ret);
        return r;
    }

    std::string to_str() const override { return cls + "." + name + "(...)"; }
};

inline llvm::Value* try_implicit_this_call(CodegenContext& ctx, const std::string& name,
        const std::vector<std::unique_ptr<Expression>>& args,
        const std::vector<std::string>& names)
{
    if (ctx.current_class.empty()) return nullptr;
    if (name.find("::") != std::string::npos) return nullptr;

    auto& ci = get_class(ctx, ctx.current_class);
    bool named = any_named(names);
    bool in_instance = ctx.variables.contains("this");
    auto nm = [&](size_t i) { return i < names.size() ? names[i] : std::string(); };

    if (has_callable(ci.methods, name, args.size(), named))
    {
        if (!in_instance)
            throw std::runtime_error("Cannot call instance method '" + name
                                     + "' from a static method");
        std::string n = name;      // конструктор берёт std::string& (не const)
        MethodCallExpression call(n, std::make_unique<VariableExpression>("this"));
        for (size_t i = 0; i < args.size(); ++i)
            call.add_arg(nm(i), std::make_unique<RefExpression>(args[i].get()));
        return call.codegen(ctx);
    }

    if (has_callable(ci.statics, name, args.size(), named))
    {
        StaticCallExpression call(ctx.current_class, name);
        for (size_t i = 0; i < args.size(); ++i)
            call.add_arg(nm(i), std::make_unique<RefExpression>(args[i].get()));
        return call.codegen(ctx);
    }
    return nullptr;
}