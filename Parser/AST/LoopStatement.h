//
// Created by Xomagat on 13.08.2026.
//

#pragma once
#include "FunctionalExpression.h"
#include "Expression.h"
#include "Statement.h"

#include "NamedCall.h"

class WhileStatement : public Statement
{
private:
    std::unique_ptr<Expression> condition;
    std::unique_ptr<Statement> while_statement;

public:
    explicit WhileStatement(std::unique_ptr<Expression> condition, std::unique_ptr<Statement> while_statement) : condition(std::move(condition)), while_statement(std::move(while_statement)) {}

    void codegen(CodegenContext &context) const override
    {
        llvm::Function* function = context.builder.GetInsertBlock()->getParent();

        llvm::BasicBlock* condBB = llvm::BasicBlock::Create(context.context, "loopcond", function);
        llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(context.context, "loopbody", function);
        llvm::BasicBlock* endBB  = llvm::BasicBlock::Create(context.context, "loopend", function);

        context.builder.CreateBr(condBB);

        context.builder.SetInsertPoint(condBB);
        size_t cm = context.temps.size();
        llvm::Value* condVal = to_bool(condition->codegen(context), context.builder);
        release_temps(context, cm);
        context.builder.CreateCondBr(condVal, bodyBB, endBB);

        context.builder.SetInsertPoint(bodyBB);
        size_t body_scope = context.scopes.size();
        raii_push_scope(context);
        context.loop_stack.push_back({condBB, endBB, context.try_stack.size(), body_scope});
        size_t bm = context.temps.size();
        while_statement->codegen(context);
        release_temps(context, bm);
        context.loop_stack.pop_back();
        raii_pop_scope(context);

        if (!context.builder.GetInsertBlock()->getTerminator())
            context.builder.CreateBr(condBB);

        context.builder.SetInsertPoint(endBB);
    }
};

class DoWhileStatement : public Statement
{
private:
    std::unique_ptr<Expression> condition;
    std::unique_ptr<Statement> while_statement;

public:
    explicit DoWhileStatement(std::unique_ptr<Expression> condition, std::unique_ptr<Statement> while_statement) : condition(std::move(condition)), while_statement(std::move(while_statement)) {}

    void codegen(CodegenContext& context) const override
    {
        llvm::Function* function = context.builder.GetInsertBlock()->getParent();

        llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(context.context, "loopbody", function);
        llvm::BasicBlock* condBB = llvm::BasicBlock::Create(context.context, "loopcond", function);
        llvm::BasicBlock* endBB  = llvm::BasicBlock::Create(context.context, "loopend", function);

        context.builder.CreateBr(bodyBB);

        context.builder.SetInsertPoint(bodyBB);
        size_t body_scope = context.scopes.size();
        raii_push_scope(context);
        context.loop_stack.push_back({condBB, endBB, context.try_stack.size(), body_scope});
        size_t bm = context.temps.size();
        while_statement->codegen(context);
        release_temps(context, bm);
        context.loop_stack.pop_back();
        raii_pop_scope(context);

        if (!context.builder.GetInsertBlock()->getTerminator())
            context.builder.CreateBr(condBB);

        context.builder.SetInsertPoint(condBB);
        size_t cm = context.temps.size();
        llvm::Value* condVal = to_bool(condition->codegen(context), context.builder);
        release_temps(context, cm);
        context.builder.CreateCondBr(condVal, bodyBB, endBB);

        context.builder.SetInsertPoint(endBB);
    }
};

class ForStatement : public Statement
{
private:
    std::unique_ptr<Statement> initialization;
    std::unique_ptr<Expression> condition;
    std::unique_ptr<Statement> increment;
    std::unique_ptr<Statement> for_statement;

public:
    explicit ForStatement(std::unique_ptr<Statement> initialization, std::unique_ptr<Expression> condition,
        std::unique_ptr<Statement> increment, std::unique_ptr<Statement> for_statement) : initialization(std::move(initialization)),
                                                                                          condition(std::move(condition)),
                                                                                          increment(std::move(increment)),
                                                                                          for_statement(std::move(for_statement)) {}

    void codegen(CodegenContext& context) const override
    {
        auto save_vars  = context.variables;
        auto save_types = context.var_types;
        auto save_const = context.const_vars;
        auto save_owned = context.var_owned;
        raii_push_scope(context);

        if (initialization)
        {
            size_t im = context.temps.size();
            initialization->codegen(context);
            release_temps(context, im);
        }

        llvm::Function* function = context.builder.GetInsertBlock()->getParent();

        llvm::BasicBlock* condBB = llvm::BasicBlock::Create(context.context, "loopcond", function);
        llvm::BasicBlock* bodyBB = llvm::BasicBlock::Create(context.context, "loopbody", function);
        llvm::BasicBlock* incrBB = llvm::BasicBlock::Create(context.context, "loopincr", function);
        llvm::BasicBlock* endBB  = llvm::BasicBlock::Create(context.context, "loopend", function);

        context.builder.CreateBr(condBB);

        context.builder.SetInsertPoint(condBB);
        if (condition)
        {
            size_t cm = context.temps.size();
            llvm::Value* condVal = to_bool(condition->codegen(context), context.builder);
            release_temps(context, cm);
            context.builder.CreateCondBr(condVal, bodyBB, endBB);
        }
        else
            context.builder.CreateBr(bodyBB);

        context.builder.SetInsertPoint(bodyBB);
        size_t body_scope = context.scopes.size();
        raii_push_scope(context);
        context.loop_stack.push_back({incrBB, endBB, context.try_stack.size(), body_scope});
        size_t bm = context.temps.size();
        for_statement->codegen(context);
        release_temps(context, bm);
        context.loop_stack.pop_back();
        raii_pop_scope(context);

        if (!context.builder.GetInsertBlock()->getTerminator())
            context.builder.CreateBr(incrBB);

        context.builder.SetInsertPoint(incrBB);
        if (increment)
        {
            size_t im2 = context.temps.size();
            increment->codegen(context);
            release_temps(context, im2);
        }
        context.builder.CreateBr(condBB);

        context.builder.SetInsertPoint(endBB);
        raii_pop_scope(context);
        context.variables  = save_vars;
        context.var_types  = save_types;
        context.const_vars = save_const;
        context.var_owned  = save_owned;
    }
};

class ForEachStatement : public Statement
{
private:
    std::string type, name;
    std::unique_ptr<Expression> coll_expr;
    std::unique_ptr<Statement> body;

public:
    ForEachStatement(std::string type, std::string name,
                     std::unique_ptr<Expression> coll_expr, std::unique_ptr<Statement> body)
        : type(std::move(type)), name(std::move(name)),
          coll_expr(std::move(coll_expr)), body(std::move(body)) {}

    void codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;
        llvm::Type* i64 = b.getInt64Ty();

        llvm::Value* coll = coll_expr->codegen(ctx);
        std::string ct = type_of(ctx, coll);

        if (ct.starts_with("dict<"))
        {
            auto [k, v] = dict_kv(ct);
            emit_null_check(ctx, coll, "Null reference: foreach over dict");
            StdlibFunctionInfo info{"fab_dict_keys_" + k + "_" + dict_sym(v), "list<" + k + ">", {ct}};
            coll = FunctionalExpression::emit_stdlib_call(ctx, info, {coll});
            ct = "list<" + k + ">";
        }
        else if (ct.starts_with("set<"))
        {
            std::string e = set_elem(ct);
            emit_null_check(ctx, coll, "Null reference: foreach over set");
            StdlibFunctionInfo info{"fab_set_values_" + list_sym(e), "list<" + e + ">", {ct}};
            coll = FunctionalExpression::emit_stdlib_call(ctx, info, {coll});
            ct = "list<" + e + ">";
        }

        bool is_str = (ct == "string");
        if (!is_str && !ct.starts_with("list<"))
            throw std::runtime_error("foreach works only with list, dict, set and string, not '" + ct + "'!");

        if (!is_str) emit_null_check(ctx, coll, "Null reference: foreach over list");

        std::string elem = is_str ? "char" : list_elem(ct);
        std::string declared = strip_type_const(type);
        bool is_ref = is_reference(declared);
        std::string want = is_ref ? referent(declared) : declared;
        std::string vt = type;
        if (want == "auto")
            vt = (is_const_qualified(type) && is_ref ? "const " : "")
               + elem + (is_ref ? "&" : "");
        // String characters are stored in read-only literals and cannot be
        // assigned through an index, so a reference to one is always const.
        if (is_ref && is_str && !is_const_qualified(referent(vt)))
            vt = "const " + referent(vt) + "&";

        if (is_ref)
        {
            std::string ref_t = strip_type_const(referent(vt));
            bool ok = ref_t == elem || class_is_a(ctx, elem, ref_t);
            if (!ok)
                throw std::runtime_error("foreach: cannot bind '" + vt + "' to element type '" + elem + "'!");
        }
        else
        {
            bool ok = vt == elem
                   || class_is_a(ctx, elem, vt)
                   || (numeric_rank(vt) && numeric_rank(elem))
                   || (elem == "char" && numeric_rank(vt) >= 2);
            if (!ok)
                throw std::runtime_error("foreach: cannot convert element type '" + elem + "' to '" + vt + "'!");
        }

        llvm::Type* elt = type_to_llvm(elem, b);
        llvm::Type* vlt = type_to_llvm(vt, b);

        llvm::AllocaInst* idx = entry_alloca(b, i64, "foreach.i");
        b.CreateStore(b.getInt64(0), idx);

        llvm::Value* str_len = nullptr;
        if (is_str)
        {
            StdlibFunctionInfo li{"fab_length", "int", {"string"}};
            str_len = b.CreateSExt(FunctionalExpression::emit_stdlib_call(ctx, li, {coll}), i64);
        }

        bool vol = ctx.volatile_locals || !ctx.try_collectors.empty();

        raii_push_scope(ctx);
        if (!is_str && ctx.owned_values.contains(coll))
        {
            auto* cslot = raii_entry_init(ctx, b.getPtrTy(), "foreach.coll", llvm::ConstantPointerNull::get(b.getPtrTy()));
            auto* cown  = raii_entry_init(ctx, b.getInt1Ty(), "foreach.own", b.getFalse());
            b.CreateStore(coll, cslot)->setVolatile(vol);
            b.CreateStore(b.getTrue(), cown)->setVolatile(vol);
            raii_register(ctx, cslot, cown, ct);
        }

        auto save_vars  = ctx.variables;
        auto save_types = ctx.var_types;
        auto save_const = ctx.const_vars;
        auto save_owned = ctx.var_owned;

        llvm::AllocaInst* var = entry_alloca(b, vlt, name);
        ctx.variables[name] = var;
        ctx.var_types[name] = vt;
        ctx.const_vars.erase(name);
        if (is_const_qualified(type) || is_const_referent(vt)) ctx.const_vars.insert(name);
        ctx.var_owned.erase(name);

        llvm::Function* fn = b.GetInsertBlock()->getParent();
        auto* condBB = llvm::BasicBlock::Create(ctx.context, "feach.cond", fn);
        auto* bodyBB = llvm::BasicBlock::Create(ctx.context, "feach.body", fn);
        auto* incrBB = llvm::BasicBlock::Create(ctx.context, "feach.incr", fn);
        auto* endBB  = llvm::BasicBlock::Create(ctx.context, "feach.end",  fn);

        b.CreateBr(condBB);

        b.SetInsertPoint(condBB);
        llvm::Value* len = is_str
            ? str_len
            : b.CreateZExt(b.CreateLoad(b.getInt32Ty(),
                              b.CreateGEP(b.getInt8Ty(), coll, b.getInt64(8))), i64);
        llvm::Value* cur = b.CreateLoad(i64, idx);
        b.CreateCondBr(b.CreateICmpULT(cur, len), bodyBB, endBB);

        b.SetInsertPoint(bodyBB);
        llvm::Value* i = b.CreateLoad(i64, idx);
        llvm::Value* ep = is_str
            ? b.CreateGEP(elt, coll, i)
            : b.CreateGEP(elt, b.CreateLoad(b.getPtrTy(), coll, "list.data"), i);
        if (is_ref)
            b.CreateStore(ep, var)->setVolatile(vol);
        else
        {
            llvm::Value* v = b.CreateLoad(elt, ep);
            ctx.value_types[v] = elem;
            b.CreateStore(coerceToType(v, vlt, b), var);
        }

        size_t body_scope = ctx.scopes.size();
        raii_push_scope(ctx);
        ctx.loop_stack.push_back({incrBB, endBB, ctx.try_stack.size(), body_scope});
        size_t bm = ctx.temps.size();
        body->codegen(ctx);
        release_temps(ctx, bm);
        ctx.loop_stack.pop_back();
        raii_pop_scope(ctx);

        if (!b.GetInsertBlock()->getTerminator())
            b.CreateBr(incrBB);

        b.SetInsertPoint(incrBB);
        b.CreateStore(b.CreateAdd(b.CreateLoad(i64, idx), b.getInt64(1)), idx);
        b.CreateBr(condBB);

        b.SetInsertPoint(endBB);
        raii_pop_scope(ctx);

        ctx.variables  = save_vars;
        ctx.var_types  = save_types;
        ctx.const_vars = save_const;
        ctx.var_owned  = save_owned;
    }
};