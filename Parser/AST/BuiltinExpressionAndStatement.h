//
// Created by Xomagat on 21.10.2026.
//

#pragma once
#include <limits>
#include <memory>
#include <string>
#include <vector>

#include "llvm/IR/InlineAsm.h"

#include "Expression.h"
#include "FunctionalExpression.h"

#include "Statement.h"
#include "AssigementStatement.h"

inline llvm::Value* emit_size_of(CodegenContext& ctx, llvm::Type* t)
{
    const llvm::DataLayout& dl = ctx.module.getDataLayout();
    uint64_t bytes = dl.getTypeAllocSize(t).getFixedValue();
    return ctx.builder.getInt64(bytes);
}

inline int exc_type_id(const std::string& t)
{
    uint32_t h = 2166136261u;
    for (unsigned char c : t) { h ^= c; h *= 16777619u; }
    int id = (int)(h & 0x7fffffffu);
    return id ? id : 1;
}

class NewValueExpression : public Expression
{
private:
    std::string type;
    std::unique_ptr<Expression> init;

public:
    explicit NewValueExpression(std::string t, std::unique_ptr<Expression> i = nullptr)
        : type(std::move(t)), init(std::move(i)) {}

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        llvm::Type* t = type_to_llvm(type, b);
        uint64_t bytes = ctx.module.getDataLayout().getTypeAllocSize(t);

        auto fn = ctx.module.getOrInsertFunction("fab_ptr_new",
            llvm::FunctionType::get(b.getPtrTy(), {b.getInt64Ty()}, false));
        llvm::Value* p = b.CreateCall(fn, {b.getInt64(bytes)});

        if (init)
        {
            llvm::Value* v = init->codegen_expected(ctx, type);
            v = coerceToType(v, t, b);
            b.CreateStore(v, p);
        }

        // Mark as an owned heap allocation so RAII can clean it up and so
        // double/invalid deletes can be diagnosed.
        ctx.owned_values.insert(p);
        return tag(ctx, p, type + "*");
    }

    std::string to_str() const override { return "new " + type; }
};

// `new T[n]` allocates zero-initialized heap storage for n elements and
// returns an owning T* that can be indexed or deleted with `delete p`.
class NewArrayExpression : public Expression
{
private:
    std::string type;
    std::unique_ptr<Expression> count;

public:
    NewArrayExpression(std::string t, std::unique_ptr<Expression> n)
        : type(std::move(t)), count(std::move(n)) {}

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        llvm::Type* et = type_to_llvm(type, b);
        uint64_t esize = ctx.module.getDataLayout().getTypeAllocSize(et);
        if (esize == 0) esize = 1;

        llvm::Value* n = coerceToType(count->codegen(ctx), b.getInt64Ty(), b);
        emit_fail_if(ctx, b.CreateICmpSLT(n, b.getInt64(0)), "Array size cannot be negative");
        uint64_t max_elems = (uint64_t)std::numeric_limits<int64_t>::max() / esize;
        emit_fail_if(ctx, b.CreateICmpUGT(n, b.getInt64((int64_t)max_elems)), "Array is too large");

        llvm::Value* bytes = b.CreateMul(n, b.getInt64((int64_t)esize), "array.bytes");
        auto fn = ctx.module.getOrInsertFunction("fab_ptr_new",
            llvm::FunctionType::get(b.getPtrTy(), {b.getInt64Ty()}, false));
        llvm::Value* p = b.CreateCall(fn, {bytes});

        ctx.owned_values.insert(p);
        return tag(ctx, p, type + "*");
    }

    std::string to_str() const override { return "new " + type + "[...]"; }
};

class SizeOfExpression : public Expression
{
    std::string type_name;
    std::unique_ptr<Expression> expr;

public:
    explicit SizeOfExpression(std::string t) : type_name(std::move(t)) {}
    explicit SizeOfExpression(std::unique_ptr<Expression> e) : expr(std::move(e)) {}

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        std::string t = type_name;
        if (expr) t = type_of(ctx, expr->codegen(ctx));

        if (t == "void")
            throw std::runtime_error("size_of(void) is not allowed!");

        return emit_size_of(ctx, type_to_llvm(t, ctx.builder));
    }

    std::string to_str() const override { return "size_of(...)"; }
};

class TypeOfExpression : public Expression
{
    std::unique_ptr<Expression> expr;
    std::string direct_type;
    bool full = false;

public:
    explicit TypeOfExpression(std::unique_ptr<Expression> e, bool full = false) : expr(std::move(e)), full(full) {}
    explicit TypeOfExpression(std::string t) : direct_type(std::move(t)) {}

    void set_full(bool v) { full = v; }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        if (!direct_type.empty())
            return ctx.builder.CreateGlobalStringPtr(direct_type);

        if (full)
        {
            std::string name = expr->var_name();
            if (!name.empty())
            {
                auto it = ctx.variables.find(name);
                if (it != ctx.variables.end())
                {
                    auto vt = ctx.var_types.find(name);
                    std::string t = vt != ctx.var_types.end() ? vt->second : "unknown";
                    bool is_const = ctx.const_vars.contains(name) || is_const_qualified(t);
                    if (is_const && !is_const_qualified(t)) t = "const " + t;
                    return ctx.builder.CreateGlobalStringPtr(t);
                }

                auto self = ctx.variables.find("this");
                if (self != ctx.variables.end())
                {
                    auto vtThis = ctx.var_types.find("this");
                    if (vtThis != ctx.var_types.end())
                    {
                        auto& ci = get_class(ctx, vtThis->second);
                        int idx = ci.field_index(name);
                        if (idx >= 0)
                            return ctx.builder.CreateGlobalStringPtr(ci.fields[idx].type);
                    }
                }

                auto* g = find_global(ctx, name);
                if (g)
                {
                    std::string t = g->type;
                    bool is_const = g->is_const || is_const_qualified(t);
                    if (is_const && !is_const_qualified(t)) t = "const " + t;
                    if (g->is_static) t = "static " + t;
                    return ctx.builder.CreateGlobalStringPtr(t);
                }
            }
        }

        llvm::Value* v = expr->codegen(ctx);
        return ctx.builder.CreateGlobalStringPtr(type_of(ctx, v));
    }

    std::string to_str() const override { return "type(...)"; }
};

class AsmStatement : public Statement
{
    std::string code, constraints;
    std::vector<std::unique_ptr<Expression>> args;

public:
    AsmStatement(std::string c, std::string k) : code(std::move(c)), constraints(std::move(k)) {}
    void add_arg(std::unique_ptr<Expression> a) { args.push_back(std::move(a)); }

    void codegen(CodegenContext& ctx) const override
    {
        std::vector<llvm::Value*> vals;
        std::vector<llvm::Type*> types;
        for (auto& a : args)
        {
            vals.push_back(a->codegen(ctx));
            types.push_back(vals.back()->getType());
        }

        auto* fty = llvm::FunctionType::get(ctx.builder.getVoidTy(), types, false);
        auto* ia  = llvm::InlineAsm::get(fty, code, constraints,
                                         true,
                                         false,
                                         llvm::InlineAsm::AD_ATT);
        ctx.builder.CreateCall(fty, ia, vals);
    }
};

class AsmExpression : public Expression
{
    std::string ret_type_name;
    std::string code, constraints;
    std::vector<std::unique_ptr<Expression>> args;

public:
    AsmExpression(std::string ret_type_name, std::string c, std::string k)
        : ret_type_name(std::move(ret_type_name)), code(std::move(c)), constraints(std::move(k)) {}

    void add_arg(std::unique_ptr<Expression> a) { args.push_back(std::move(a)); }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        std::vector<llvm::Value*> vals;
        std::vector<llvm::Type*> types;
        for (auto& a : args)
        {
            vals.push_back(a->codegen(ctx));
            types.push_back(vals.back()->getType());
        }

        llvm::Type* ret_ty = type_to_llvm(ret_type_name, ctx.builder);
        auto* fty = llvm::FunctionType::get(ret_ty, types, false);
        auto* ia  = llvm::InlineAsm::get(fty, code, constraints,
                                         true,
                                         false,
                                         llvm::InlineAsm::AD_ATT);
        llvm::Value* r = ctx.builder.CreateCall(fty, ia, vals);
        ctx.value_types[r] = ret_type_name;
        return r;
    }

    std::string to_str() const override { return "asm(" + ret_type_name + ", ...)"; }
};

class ToStrExpression : public Expression
{
    std::unique_ptr<Expression> expr;

public:
    explicit ToStrExpression(std::unique_ptr<Expression> e) : expr(std::move(e)) {}

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        llvm::Value* v = expr->codegen(ctx);
        std::string t = type_of(ctx, v);

        if (is_enum(t)) return emit_enum_to_str(ctx, v, t);
        if (t == "string") return v;
        if (auto* s = try_object_to_str(ctx, v, t)) return s;

        const StdlibFunctionInfo* info = find_lib_method(t, "to_str", {});
        if (!info)
            throw std::runtime_error(is_class(t)
                ? "Class '" + t + "' has no to_str(): add 'define to_str() -> string'"
                : "Cannot put a value of type '" + t + "' into an f-string!");

        llvm::Value* r = FunctionalExpression::emit_stdlib_call(ctx, *info, {v});
        ctx.value_types[r] = "string";
        return r;
    }

    std::string to_str() const override { return "to_str(" + expr->to_str() + ")"; }
};

class ConcatExpression : public Expression
{
    std::vector<std::unique_ptr<Expression>> parts;

public:
    void add(std::unique_ptr<Expression> e) { parts.push_back(std::move(e)); }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        auto* arrTy = llvm::ArrayType::get(b.getPtrTy(), parts.size());
        auto* arr   = entry_alloca(b, arrTy, "concat.parts");

        for (size_t i = 0; i < parts.size(); ++i)
            b.CreateStore(parts[i]->codegen(ctx), b.CreateConstGEP2_32(arrTy, arr, 0, (unsigned)i));

        auto fn = ctx.module.getOrInsertFunction("fab_concat_n",
            llvm::FunctionType::get(b.getPtrTy(), {b.getPtrTy(), b.getInt32Ty()}, false));
        llvm::Value* r = b.CreateCall(fn, {arr, b.getInt32((unsigned)parts.size())});
        ctx.value_types[r] = "string";
        return r;
    }

    std::string to_str() const override { return "concat(...)"; }
};

inline llvm::Value* emit_rt(CodegenContext& ctx, const char* name, llvm::Type* ret,
                            std::vector<llvm::Type*> pt, std::vector<llvm::Value*> args,
                            bool noreturn = false)
{
    auto& b = ctx.builder;
    auto fn = ctx.module.getOrInsertFunction(name, llvm::FunctionType::get(ret, pt, false));
    if (noreturn)
        if (auto* f = llvm::dyn_cast<llvm::Function>(fn.getCallee())) f->setDoesNotReturn();
    return b.CreateCall(fn, args);
}

inline void emit_try_pop(CodegenContext& ctx)
{
    emit_rt(ctx, "fab_try_pop", ctx.builder.getVoidTy(), {}, {});
}

inline void emit_unwind_to(CodegenContext& ctx, size_t depth,
                           size_t scope_depth = 0, llvm::Value* keep = nullptr)
{
    auto saved = ctx.try_stack;
    size_t cur_scope = ctx.scopes.size();
    for (size_t i = saved.size(); i > depth; --i)
    {
        if (cur_scope > saved[i - 1].scope_depth)
        {
            for (size_t s = cur_scope; s > saved[i - 1].scope_depth; --s)
                raii_cleanup_list(ctx, ctx.scopes[s - 1], keep);
            cur_scope = saved[i - 1].scope_depth;
        }
        ctx.try_stack.resize(i - 1);
        emit_try_pop(ctx);
        if (saved[i - 1].fin) saved[i - 1].fin->codegen(ctx);
    }
    for (size_t s = cur_scope; s > scope_depth; --s)
        raii_cleanup_list(ctx, ctx.scopes[s - 1], keep);
    ctx.try_stack = saved;
}

constexpr unsigned FAB_TRY_BYTES = 512;

inline llvm::Value* emit_setjmp(CodegenContext& ctx, llvm::Value* rec)
{
    auto& b = ctx.builder;
    llvm::FunctionCallee fn;
    std::vector<llvm::Value*> args{rec};

#ifdef _WIN32
    fn = ctx.module.getOrInsertFunction("_setjmp",
        llvm::FunctionType::get(b.getInt32Ty(), {b.getPtrTy(), b.getPtrTy()}, false));
    args.push_back(llvm::ConstantPointerNull::get(b.getPtrTy()));
#else
    fn = ctx.module.getOrInsertFunction("_setjmp",
        llvm::FunctionType::get(b.getInt32Ty(), {b.getPtrTy()}, false));
#endif

    if (auto* f = llvm::dyn_cast<llvm::Function>(fn.getCallee()))
        f->addFnAttr(llvm::Attribute::ReturnsTwice);

    auto* call = b.CreateCall(fn, args);
    call->addFnAttr(llvm::Attribute::ReturnsTwice);
    return call;
}

inline llvm::AllocaInst* emit_try_enter(CodegenContext& ctx, llvm::BasicBlock* normal,
                                        llvm::BasicBlock* thrown)
{
    auto& b = ctx.builder;
    auto* rec = entry_alloca(b, llvm::ArrayType::get(b.getInt8Ty(), FAB_TRY_BYTES), "try.rec");
    rec->setAlignment(llvm::Align(16));

    emit_rt(ctx, "fab_try_push", b.getVoidTy(), {b.getPtrTy()}, {rec});

    llvm::Value* r = emit_setjmp(ctx, rec);
    b.CreateCondBr(b.CreateICmpEQ(r, b.getInt32(0)), normal, thrown);
    return rec;
}

class ThrowStatement : public Statement
{
private:
    std::unique_ptr<Expression> expr;

public:
    explicit ThrowStatement(std::unique_ptr<Expression> e) : expr(std::move(e)) {}

    void codegen(CodegenContext& context) const override
    {
        auto& b = context.builder;

        if (expr->is_null_literal())
            throw std::runtime_error("Cannot throw null!");

        llvm::Value* v = expr->codegen(context);
        std::string t = type_of(context, v);
        if (t == "void")
            throw std::runtime_error("Cannot throw a void value!");

        // Compute the message before moving the reference out of a local variable.
        llvm::Value* msg;

        if (t == "string") msg = v;
        else if (auto* s = try_object_to_str(context, v, t)) msg = s;
        else if (const StdlibFunctionInfo* info = find_lib_method(t, "to_str", {}))
            msg = FunctionalExpression::emit_stdlib_call(context, *info, {v});
        else
            msg = context.builder.CreateGlobalStringPtr("");

        // The exception owns one RC reference to the thrown object.
        // For a local owning variable transfer its reference (move) and disarm
        // the slot: longjmp may skip this frame's cleanup entirely, so retaining
        // and relying on unwinding would leak. Fresh +1 values move as-is;
        // borrowed values get an extra retain.
        bool is_rc = is_rc_type(t);
        bool moved_local = false;
        if (is_rc)
        {
            std::string vname = expr->var_name();
            auto vit = context.variables.find(vname);
            if (!vname.empty() && vit != context.variables.end() && context.var_owned.count(vname))
            {
                if (auto* ai = llvm::dyn_cast<llvm::AllocaInst>(vit->second);
                    ai && raii_slot_depth(context, ai) >= 0)
                {
                    bool vol = context.volatile_locals || !context.try_collectors.empty();
                    raii_release_var(context, vname);
                    context.builder.CreateStore(llvm::ConstantPointerNull::get(b.getPtrTy()), ai)
                        ->setVolatile(vol);
                    moved_local = true;
                }
            }
            if (!moved_local && !claim_fresh(context, v)) emit_retain(context, v);
        }
        raii_release_expr(context, *expr);

        auto mallocFn = context.module.getOrInsertFunction("malloc",
            llvm::FunctionType::get(b.getPtrTy(), {b.getInt64Ty()}, false));
        llvm::Value* payload = b.CreateCall(mallocFn,
            {emit_size_of(context, type_to_llvm(t, b))}, "exc.payload");
        b.CreateStore(v, payload);

        llvm::Value* typeId = b.getInt32(exc_type_id(t));

        auto throwFn = context.module.getOrInsertFunction("fab_throw",
            llvm::FunctionType::get(b.getVoidTy(),
                {b.getInt32Ty(), b.getPtrTy(), b.getPtrTy(), b.getInt32Ty()}, false));
        if (auto* f = llvm::dyn_cast<llvm::Function>(throwFn.getCallee()))
        {
            f->setDoesNotReturn();
            f->addFnAttr(llvm::Attribute::Cold);
        }

        auto* call = b.CreateCall(throwFn, {typeId, payload, msg, b.getInt32(is_rc ? 1 : 0)});
        call->setDoesNotReturn();
        b.CreateUnreachable();
    }
};

class CastExpression : public Expression
{
private:
    std::string type;
    std::unique_ptr<Expression> expr;

public:
    explicit CastExpression(std::string type, std::unique_ptr<Expression> e)
        : type(std::move(type)), expr(std::move(e)) {}

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        if (type == "void" || type == "auto")
            throw std::runtime_error("Cannot convert to " + type + " type!");

        auto& b = ctx.builder;
        llvm::Type* dst = type_to_llvm(type, b);

        if (expr->is_null_literal())
        {
            if (!dst->isPointerTy())
                throw std::runtime_error("Cannot cast null to non-pointer type '" + type + "'!");
            llvm::Value* n = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(dst));
            ctx.value_types[n] = type;
            return n;
        }

        llvm::Value* val = expr->codegen(ctx);
        std::string src  = type_of(ctx, val);
        llvm::Type* st   = val->getType();

        if (src == "void")
            throw std::runtime_error("Cannot cast a void value!");
        else if (src == "string" && is_enum(type))
            throw std::runtime_error("Cannot cast string to enum '" + type + "'!");

        if (src == type) return val;

        std::string tg = strip_type_const(type);
        std::string s_src = strip_type_const(src);

        if (is_interface(tg) || (is_class(tg) && !is_struct(tg)))
        {
            llvm::Value* v = wrap_native_if_needed(ctx, val, tg, expr.get());
            std::string vsrc = strip_type_const(type_of(ctx, v));
            if (is_lib_type(vsrc) || (!is_class(vsrc) && !is_interface(vsrc)))
                throw std::runtime_error("Cannot cast '" + src + "' to '" + type + "'!");

            llvm::Value* ok = emit_ref_is_instance(ctx, v, tg, true);
            emit_fail_if(ctx, b.CreateNot(ok), "Invalid cast: cannot cast '" + src + "' to '" + type + "'");
            return tag(ctx, v, tg);
        }

        if (is_lib_type(tg) && (is_interface(s_src) || is_lib_type(s_src)))
        {
            if (is_lib_type(s_src))
            {
                if (lib_is_a(s_src, tg)) return val;
                throw std::runtime_error("Cannot cast '" + src + "' to '" + type + "'!");
            }

            llvm::Value* ok = emit_ref_is_instance(ctx, val, tg, true);
            emit_fail_if(ctx, b.CreateNot(ok), "Invalid cast: cannot cast '" + src + "' to '" + type + "'");

            llvm::Function* fn = b.GetInsertBlock()->getParent();
            auto* nnBB  = llvm::BasicBlock::Create(ctx.context, "unwrap.nonnull", fn);
            auto* nlBB  = llvm::BasicBlock::Create(ctx.context, "unwrap.null", fn);
            auto* endBB = llvm::BasicBlock::Create(ctx.context, "unwrap.end", fn);
            b.CreateCondBr(b.CreateIsNull(val), nlBB, nnBB);

            b.SetInsertPoint(nnBB);
            // Field 2 in {ptr vtable; i64 rc; ptr handle} is at byte offset 16.
            llvm::Value* h = b.CreateLoad(b.getPtrTy(), b.CreateConstGEP1_32(b.getInt8Ty(), val, 16));
            llvm::BasicBlock* nnEnd = b.GetInsertBlock();
            b.CreateBr(endBB);

            b.SetInsertPoint(nlBB);
            llvm::Value* hn = llvm::ConstantPointerNull::get(b.getPtrTy());
            b.CreateBr(endBB);

            b.SetInsertPoint(endBB);
            auto* phi = b.CreatePHI(b.getPtrTy(), 2, "handle");
            phi->addIncoming(h, nnEnd);
            phi->addIncoming(hn, nlBB);
            return tag(ctx, phi, tg);
        }

        bool dst_num = dst->isIntegerTy() || dst->isFloatingPointTy();
        bool src_num = st->isIntegerTy()  || st->isFloatingPointTy();

        llvm::Value* r = nullptr;

        if (type == "string" && is_enum(src))
            r = emit_enum_to_str(ctx, val, src);
        else if (type == "string")
        {
            if (auto* s = try_object_to_str(ctx, val, src)) r = s;
            else
            {
                const StdlibFunctionInfo* info = find_lib_method(src, "to_str", {});
                if (!info)
                    throw std::runtime_error("Cannot cast '" + src + "' to string!");
                r = FunctionalExpression::emit_stdlib_call(ctx, *info, {val});
            }
        }
        else if (src == "string" && dst_num)
        {
            std::string m = type == "bool" ? "to_bool"
                          : type == "long" ? "to_long"
                          : (type == "float" || type == "double" || type == "ldouble") ? "to_double"
                          : "to_int";                       // char, short, int
            const StdlibFunctionInfo* info = find_lib_method("string", m, {});
            if (!info)
                throw std::runtime_error("Cannot cast string to '" + type + "'!");
            llvm::Value* v = FunctionalExpression::emit_stdlib_call(ctx, *info, {val});
            r = coerceToType(v, dst, b);
        }
        else if (dst_num && src_num)
        {
            if (st->isFloatingPointTy() && dst->isIntegerTy() && !dst->isIntegerTy(1) && is_unsigned(type))
                r = b.CreateIntrinsic(llvm::Intrinsic::fptoui_sat, {dst, st}, {val});
            else
                r = coerceToType(val, dst, b);
        }
        else if (dst->isIntegerTy(1))
        {
            r = to_bool(val, b);
        }
        else
            throw std::runtime_error("Cannot cast '" + src + "' to '" + type + "'!");

        if (r == val || llvm::isa<llvm::Constant>(r)) r = b.CreateFreeze(r);
        ctx.value_types[r] = type;
        return r;
    }

    std::string to_str() const override { return "cast<" + type + ">(" + expr->to_str() + ")"; }
};

struct CatchClause
{
    std::string type, name;
    std::shared_ptr<Statement> body;
};

class TryStatement : public Statement
{
    std::shared_ptr<Statement> body, fin;
    std::vector<CatchClause> catches;

public:
    TryStatement(std::shared_ptr<Statement> b, std::vector<CatchClause> c, std::shared_ptr<Statement> f)
        : body(std::move(b)), fin(std::move(f)), catches(std::move(c)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        llvm::Function* fn = b.GetInsertBlock()->getParent();
        fn->addFnAttr(llvm::Attribute::NoInline);

        auto mk = [&](const char* n) { return llvm::BasicBlock::Create(ctx.context, n, fn); };
        auto* endBB = mk("try.end");
        size_t base_tmark = ctx.temps.size();

        llvm::AllocaInst* outer = nullptr;
        llvm::BasicBlock* outerThrown = nullptr;
        std::vector<ScopeVar> outer_vars;
        size_t outer_tmark = base_tmark;
        if (fin)
        {
            auto* outerBody = mk("try.outer");
            outerThrown = mk("try.fin.throw");
            outer = emit_try_enter(ctx, outerBody, outerThrown);
            b.SetInsertPoint(outerBody);
            ctx.try_stack.push_back({fin.get(), ctx.scopes.size()});
            ctx.try_collectors.push_back(&outer_vars);
        }

        if (catches.empty())
        {
            outer_tmark = ctx.temps.size();
            body->codegen(ctx);
            release_temps(ctx, outer_tmark);
        }
        else
        {
            auto* tryBB  = mk("try.body");
            auto* dispBB = mk("try.dispatch");
            auto* after  = mk("try.after");
            llvm::AllocaInst* rec = emit_try_enter(ctx, tryBB, dispBB);

            std::vector<ScopeVar> try_vars;
            b.SetInsertPoint(tryBB);
            ctx.try_stack.push_back({nullptr, ctx.scopes.size()});
            ctx.try_collectors.push_back(&try_vars);
            size_t try_tmark = ctx.temps.size();
            body->codegen(ctx);
            ctx.try_collectors.pop_back();
            ctx.try_stack.pop_back();
            release_temps(ctx, try_tmark);
            if (!b.GetInsertBlock()->getTerminator())
            {
                emit_try_pop(ctx);
                b.CreateBr(after);
            }

            b.SetInsertPoint(dispBB);
            raii_cleanup_list(ctx, try_vars);
            ctx.temps.resize(try_tmark);
            std::vector<llvm::BasicBlock*> cbb;
            for (size_t i = 0; i < catches.size(); ++i) cbb.push_back(mk("catch.body"));
            auto* noMatch = mk("catch.nomatch");

            llvm::Value* id = emit_rt(ctx, "fab_exc_type", b.getInt32Ty(), {b.getPtrTy()}, {rec});
            for (size_t i = 0; i < catches.size(); ++i)
            {
                if (catches[i].type.empty()) { b.CreateBr(cbb[i]); break; }
                auto* next = (i + 1 < catches.size()) ? mk("catch.test") : noMatch;
                b.CreateCondBr(b.CreateICmpEQ(id, b.getInt32(exc_type_id(catches[i].type))),
                               cbb[i], next);
                if (next != noMatch) b.SetInsertPoint(next);
            }

            b.SetInsertPoint(noMatch);
            emit_rt(ctx, "fab_rethrow", b.getVoidTy(), {b.getPtrTy()}, {rec}, true);
            b.CreateUnreachable();

            for (size_t i = 0; i < catches.size(); ++i)
            {
                auto& c = catches[i];
                b.SetInsertPoint(cbb[i]);

                auto sv_vars = ctx.variables; auto sv_types = ctx.var_types;
                auto sv_const = ctx.const_vars; auto sv_owned = ctx.var_owned;
                size_t saved_cols_n = ctx.try_collectors.size();
                size_t saved_stack_n = ctx.try_stack.size();

                auto* catchBody = mk("catch.exec");
                auto* catchThrown = mk("catch.thrown");
                llvm::AllocaInst* catchRec = emit_try_enter(ctx, catchBody, catchThrown);
                b.SetInsertPoint(catchBody);

                size_t c_tmark = ctx.temps.size();
                size_t saved_scopes_n = ctx.scopes.size();
                raii_push_scope(ctx);
                std::vector<ScopeVar> catch_vars;
                ctx.try_collectors.push_back(&catch_vars);
                ctx.try_stack.push_back({nullptr, saved_scopes_n});

                std::string vt = c.type.empty() ? "string" : c.type;
                llvm::Value* val;
                llvm::Value* payload_ptr = emit_rt(ctx, "fab_exc_payload", b.getPtrTy(), {b.getPtrTy()}, {rec});
                if (c.type.empty())
                {
                    llvm::Value* is_rc = emit_rt(ctx, "fab_exc_payload_is_rc", b.getInt32Ty(), {b.getPtrTy()}, {rec});
                    auto* relBB  = mk("catch.relrc");
                    auto* contBB = mk("catch.relcont");
                    b.CreateCondBr(b.CreateICmpNE(is_rc, b.getInt32(0)), relBB, contBB);
                    b.SetInsertPoint(relBB);
                    emit_release(ctx, b.CreateLoad(b.getPtrTy(), payload_ptr));
                    b.CreateBr(contBB);
                    b.SetInsertPoint(contBB);

                    val = emit_rt(ctx, "fab_exc_msg", b.getPtrTy(), {b.getPtrTy()}, {rec});
                    emit_rt(ctx, "free", b.getVoidTy(), {b.getPtrTy()}, {payload_ptr});
                }
                else
                {
                    val = b.CreateLoad(type_to_llvm(vt, b), payload_ptr);
                    emit_rt(ctx, "free", b.getVoidTy(), {b.getPtrTy()}, {payload_ptr});
                }

                llvm::AllocaInst* slot = nullptr;
                llvm::AllocaInst* own = nullptr;
                if (is_rc_type(vt))
                {
                    bool vol = ctx.volatile_locals || !ctx.try_collectors.empty();
                    slot = raii_entry_init(ctx, b.getPtrTy(), c.name, llvm::ConstantPointerNull::get(b.getPtrTy()));
                    own  = raii_entry_init(ctx, b.getInt1Ty(), c.name + ".own", b.getFalse());
                    b.CreateStore(val, slot)->setVolatile(vol);
                    b.CreateStore(b.getTrue(), own)->setVolatile(vol);
                    raii_register(ctx, slot, own, vt);
                }
                else
                {
                    slot = entry_alloca(b, type_to_llvm(vt, b), c.name);
                    b.CreateStore(val, slot);
                }
                ctx.variables[c.name] = slot;
                ctx.var_types[c.name] = vt;
                ctx.const_vars.erase(c.name);
                if (own) ctx.var_owned[c.name] = own;
                else     ctx.var_owned.erase(c.name);

                c.body->codegen(ctx);

                if (b.GetInsertBlock()->getTerminator())
                {
                    // Path already unwound/returned/thrown via our RAII-aware emitters.
                    // Keep compiler state consistent for the next catch branch.
                    ctx.try_collectors.resize(saved_cols_n);
                    ctx.try_stack.resize(saved_stack_n);
                    ctx.scopes.resize(saved_scopes_n);
                    ctx.temps.resize(c_tmark);
                    ctx.variables = sv_vars; ctx.var_types = sv_types;
                    ctx.const_vars = sv_const; ctx.var_owned = sv_owned;
                }
                else
                {
                    ctx.try_collectors.pop_back();
                    ctx.try_stack.pop_back();
                    release_temps(ctx, c_tmark);
                    raii_pop_scope(ctx);
                    if (!b.GetInsertBlock()->getTerminator())
                    {
                        emit_try_pop(ctx); // pop catchRec
                        b.CreateBr(after);
                    }
                    ctx.try_collectors.resize(saved_cols_n);
                    ctx.try_stack.resize(saved_stack_n);
                    ctx.scopes.resize(saved_scopes_n);
                    ctx.temps.resize(c_tmark);
                    ctx.variables = sv_vars; ctx.var_types = sv_types;
                    ctx.const_vars = sv_const; ctx.var_owned = sv_owned;
                }

                b.SetInsertPoint(catchThrown);
                ctx.try_collectors.push_back(&catch_vars);
                raii_cleanup_list(ctx, catch_vars);
                ctx.try_collectors.pop_back();
                ctx.temps.resize(c_tmark);
                emit_rt(ctx, "fab_rethrow", b.getVoidTy(), {b.getPtrTy()}, {catchRec}, true);
                b.CreateUnreachable();
            }
            b.SetInsertPoint(after);
        }

        if (fin)
        {
            ctx.try_collectors.pop_back();
            ctx.try_stack.pop_back();
            if (!b.GetInsertBlock()->getTerminator())
            {
                emit_try_pop(ctx);
                size_t ftmark = ctx.temps.size();
                fin->codegen(ctx);
                release_temps(ctx, ftmark);
                if (!b.GetInsertBlock()->getTerminator()) b.CreateBr(endBB);
            }

            b.SetInsertPoint(outerThrown);
            raii_cleanup_list(ctx, outer_vars);
            ctx.temps.resize(outer_tmark);
            size_t otmark = ctx.temps.size();
            fin->codegen(ctx);
            release_temps(ctx, otmark);
            if (!b.GetInsertBlock()->getTerminator())
            {
                emit_rt(ctx, "fab_rethrow", b.getVoidTy(), {b.getPtrTy()}, {outer}, true);
                b.CreateUnreachable();
            }
        }
        else if (!b.GetInsertBlock()->getTerminator())
            b.CreateBr(endBB);

        ctx.temps.resize(base_tmark);
        b.SetInsertPoint(endBB);
    }
};

class AwaitExpression : public Expression
{
    std::unique_ptr<Expression> target;

public:
    explicit AwaitExpression(std::unique_ptr<Expression> t) : target(std::move(t)) {}

    static llvm::Value* emit_wait(CodegenContext& ctx, const Expression& target, const std::string& want)
    {
        auto& b = ctx.builder;
        if (target.is_null_literal())
            throw std::runtime_error("Cannot await null!");

        llvm::Value* th = target.codegen(ctx);
        std::string t = type_of(ctx, th);
        if (t != "thread")
            throw std::runtime_error("await needs a thread, not '" + t + "'!");

        llvm::Value* w = want.empty()
            ? (llvm::Value*)llvm::ConstantPointerNull::get(b.getPtrTy())
            : b.CreateGlobalStringPtr(want);

        return emit_rt(ctx, "fab_thread_await", b.getPtrTy(),
                       {b.getPtrTy(), b.getPtrTy()}, {th, w});
    }

    llvm::Value* codegen_expected(CodegenContext& ctx, const std::string& expected) const override
    {
        if (expected == "void" || expected == "auto" || is_struct(expected))
            throw std::runtime_error("await: cannot take a result of type '" + expected + "'!");

        llvm::Value* slot = emit_wait(ctx, *target, expected);
        llvm::Value* v = ctx.builder.CreateLoad(type_to_llvm(expected, ctx.builder), slot);
        ctx.value_types[v] = expected;
        note_owned_rc(ctx, v, expected); // +1 transferred from thread result slot
        return v;
    }

    llvm::Value* codegen(CodegenContext&) const override
    {
        throw std::runtime_error("await needs a type context: int x = await t;");
    }

    bool needs_type_context() const override { return true; }

    std::string to_str() const override { return "await " + target->to_str(); }
};

class AwaitStatement : public Statement
{
    std::unique_ptr<Expression> target;

public:
    explicit AwaitStatement(std::unique_ptr<Expression> t) : target(std::move(t)) {}

    void codegen(CodegenContext& ctx) const override
    {
        AwaitExpression::emit_wait(ctx, *target, "");
    }
};

class EnumDefineStatement : public Statement
{
public:
    void codegen(CodegenContext&) const override {}
};

class EnumValueExpression : public Expression
{
    std::string en, member;

public:
    EnumValueExpression(std::string e, std::string m) : en(std::move(e)), member(std::move(m)) {}

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        auto it = enum_table.find(en);
        if (it == enum_table.end())
            throw std::runtime_error("Unknown enum '" + en + "'!");

        int i = it->second.index_of(member);
        if (i < 0)
            throw std::runtime_error("Enum '" + en + "' has no member '" + member + "'!");

        llvm::Value* v = ctx.builder.CreateFreeze(ctx.builder.getInt32((uint32_t)it->second.values[i]));
        ctx.value_types[v] = en;
        return v;
    }

    std::string to_str() const override { return en + "." + member; }
};