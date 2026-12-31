//
// Created by Xomagat on 21.08.2026.
//

#pragma once
#include <memory>
#include <string>
#include <vector>

#include "FunctionalExpression.h"

#include "AssigementStatement.h"
#include "Statement.h"

inline void emit_function_body(CodegenContext& ctx, llvm::Function* fn, const std::string& this_class,
                               const std::vector<std::string>& arg_names,
                               const std::vector<std::string>& arg_types,
                               const std::string& ret, Statement& body,
                               bool is_static = false, bool has_try = false)
{
    auto* saved_bb   = ctx.builder.GetInsertBlock();
    auto saved_vars   = ctx.variables;
    auto saved_types  = ctx.var_types;
    auto saved_const  = ctx.const_vars;
    auto saved_owned  = ctx.var_owned;
    auto saved_scopes = std::move(ctx.scopes);
    auto saved_cols   = std::move(ctx.try_collectors);
    auto saved_cls    = ctx.current_class;
    auto saved_ret    = ctx.current_ret;
    auto saved_has_try = ctx.volatile_locals;
    auto saved_temps  = std::move(ctx.temps); ctx.temps.clear();

    ctx.variables.clear(); ctx.var_types.clear(); ctx.const_vars.clear();
    ctx.var_owned.clear(); ctx.scopes.clear(); ctx.try_collectors.clear();
    ctx.current_class = this_class;
    ctx.current_ret = ret;
    ctx.volatile_locals = has_try;
    raii_push_scope(ctx);

    ctx.builder.SetInsertPoint(llvm::BasicBlock::Create(ctx.context, "entry", fn));

    auto arg = fn->arg_begin();
    if (!this_class.empty() && !is_static)
    {
        arg->setName("this");
        auto* a = entry_alloca(ctx.builder, ctx.builder.getPtrTy(), "this");
        ctx.builder.CreateStore(&*arg, a);
        ctx.variables["this"] = a;
        ctx.var_types["this"] = this_class;
        ++arg;
    }
    for (size_t i = 0; i < arg_names.size(); ++i, ++arg)
    {
        arg->setName(arg_names[i]);
        auto* a = entry_alloca(ctx.builder, type_to_llvm(arg_types[i], ctx.builder), arg_names[i]);
        ctx.builder.CreateStore(&*arg, a);
        ctx.variables[arg_names[i]] = a;
        ctx.var_types[arg_names[i]] = arg_types[i];
    }

    body.codegen(ctx);
    release_temps(ctx, 0);
    raii_pop_scope(ctx);

    if (!ctx.builder.GetInsertBlock()->getTerminator())
    {
        if (ret == "void") ctx.builder.CreateRetVoid();
        else ctx.builder.CreateRet(llvm::Constant::getNullValue(type_to_llvm(ret, ctx.builder)));
    }

    ctx.variables = saved_vars; ctx.var_types = saved_types; ctx.const_vars = saved_const;
    ctx.var_owned = saved_owned; ctx.scopes = std::move(saved_scopes); ctx.try_collectors = std::move(saved_cols);
    ctx.current_class = saved_cls; ctx.current_ret = saved_ret; ctx.volatile_locals = saved_has_try;
    ctx.temps = std::move(saved_temps);
    if (saved_bb) ctx.builder.SetInsertPoint(saved_bb);
    else          ctx.builder.ClearInsertionPoint();
}

class FunctionStatement : public Statement
{
private:
    std::unique_ptr<Expression> expr;

public:
    explicit FunctionStatement(std::unique_ptr<Expression> expr) : expr(std::move(expr)) {}

    void codegen(CodegenContext &context) const override
    {
        expr->codegen(context);
    }
};

class FunctionDefineStatement : public Statement
{
private:
    std::string type;
    std::string name;
    std::vector<std::string> arg_names;
    std::vector<std::string> arg_types;
    std::shared_ptr<Statement> body;
    std::vector<std::shared_ptr<Expression>> defaults;
    std::vector<std::string> default_text;   // source text for generated manifests
    bool has_try = false;

public:
    explicit FunctionDefineStatement(std::string& type, std::string& name, std::vector<std::string>& arg_types, std::vector<std::string>& arg_names, std::unique_ptr<Statement> body)
        : type(type), name(name), arg_types(arg_types), arg_names(arg_names), body(std::move(body)) {}

    void set_defaults(std::vector<std::shared_ptr<Expression>> d) { defaults = std::move(d); }
    auto get_defaults() const { return defaults; }
    void set_default_text(std::vector<std::string> d) { default_text = std::move(d); }
    const std::vector<std::string>& get_default_text() const { return default_text; }
    void set_has_try(bool ht) { has_try = ht; }
    bool get_has_try() const { return has_try; }

    void codegen(CodegenContext &context) const override
    {
        auto defs = defaults;
        defs.resize(arg_types.size());

        std::vector<llvm::Type*> param_types;
        for (auto& arg_type : arg_types)
            param_types.push_back(type_to_llvm(arg_type, context.builder));

        bool is_main = (name == "main");

        llvm::FunctionType* fn_type;
        if (is_main)
        {
            fn_type = llvm::FunctionType::get(
                context.builder.getInt32Ty(),
                {context.builder.getInt32Ty(), context.builder.getPtrTy()},
                false);
        }
        else
        {
            std::vector<llvm::Type*> param_types;
            for (auto& arg_type : arg_types)
                param_types.push_back(type_to_llvm(arg_type, context.builder));
            fn_type = llvm::FunctionType::get(
                type_to_llvm(type, context.builder), param_types, false);
        }

        auto linkage = (context.lib_mode || is_main)
            ? llvm::Function::ExternalLinkage : llvm::Function::InternalLinkage;

        llvm::Function* function = llvm::Function::Create(
            fn_type, linkage, name, context.module);
        function->addFnAttr(llvm::Attribute::NoUnwind);

        context.functions[mangle_name(name, arg_types)] = function;
        context.func_ret[mangle_name(name, arg_types)]  = type;
        context.overloads[name].push_back({arg_types, arg_names, defs});

        size_t first_def = 0;
        for (size_t i = 0; i < defs.size(); ++i)
            if (!defs[i]) first_def = i + 1;

        for (size_t n = first_def; n < arg_types.size(); ++n)
        {
            std::vector<std::string> sub(arg_types.begin(), arg_types.begin() + n);
            auto k = mangle_name(name, sub);
            context.functions[k] = function;
            context.func_ret[k]  = type;
            context.func_defaults[k] = {arg_types, defs};
        }

        llvm::BasicBlock* entry = llvm::BasicBlock::Create(context.context, "entry", function);
        auto save_insert_block = context.builder.GetInsertBlock();
        context.builder.SetInsertPoint(entry);

        auto save_variables = context.variables;
        auto save_var_types = context.var_types;
        auto save_const     = context.const_vars;
        auto save_owned     = context.var_owned;
        auto save_scopes    = std::move(context.scopes);
        auto save_cols      = std::move(context.try_collectors);
        auto save_ret       = context.current_ret;
        auto save_class     = context.current_class;
        auto save_volatile  = context.volatile_locals;
        auto save_temps     = std::move(context.temps); context.temps.clear();

        context.variables.clear(); context.var_types.clear(); context.const_vars.clear();
        context.var_owned.clear(); context.scopes.clear(); context.try_collectors.clear();
        context.current_ret   = type;
        context.current_class = "";
        raii_push_scope(context);

        if (is_main)
        {
            if (arg_names.size() == 1 && arg_types[0] == "list<string>")
            {
                auto* argc = function->getArg(0);
                auto* argv = function->getArg(1);

                llvm::Value* list = emit_list_new(context, "list<string>");

                auto* loop_cond = llvm::BasicBlock::Create(context.context, "argv.cond", function);
                auto* loop_body = llvm::BasicBlock::Create(context.context, "argv.body", function);
                auto* loop_end  = llvm::BasicBlock::Create(context.context, "argv.end",  function);

                auto* idx_alloca = entry_alloca(context.builder, context.builder.getInt32Ty(), "argv.idx");
                context.builder.CreateStore(context.builder.getInt32(0), idx_alloca);
                context.builder.CreateBr(loop_cond);

                context.builder.SetInsertPoint(loop_cond);
                auto* i = context.builder.CreateLoad(context.builder.getInt32Ty(), idx_alloca);
                auto* cond = context.builder.CreateICmpSLT(i, argc);
                context.builder.CreateCondBr(cond, loop_body, loop_end);

                context.builder.SetInsertPoint(loop_body);
                auto* argp = context.builder.CreateGEP(context.builder.getPtrTy(), argv, i);
                auto* s = context.builder.CreateLoad(context.builder.getPtrTy(), argp);

                auto addend_fn = context.module.getOrInsertFunction(
                    "fab_list_addend_string",
                    llvm::FunctionType::get(
                        context.builder.getVoidTy(),
                        {context.builder.getPtrTy(), context.builder.getPtrTy()},
                        false));

                context.builder.CreateCall(addend_fn, {list, s});

                context.builder.CreateStore(
                    context.builder.CreateAdd(i, context.builder.getInt32(1)), idx_alloca);
                context.builder.CreateBr(loop_cond);

                context.builder.SetInsertPoint(loop_end);

                auto* a = entry_alloca(context.builder, type_to_llvm("list<string>", context.builder), arg_names[0]);
                context.builder.CreateStore(list, a);
                context.variables[arg_names[0]] = a;
                context.var_types[arg_names[0]] = "list<string>";
            }
        }
        else
        {
            int i = 0;
            for (auto& arg : function->args())
            {
                arg.setName(arg_names[i]);
                llvm::AllocaInst* alloc = entry_alloca(context.builder, param_types[i], arg_names[i]);
                context.builder.CreateStore(&arg, alloc);
                context.variables[arg_names[i]] = alloc;
                context.var_types[arg_names[i]] = arg_types[i];
                i++;
            }
        }

        if (is_main && context.init_fn)
            context.builder.CreateCall(context.init_fn);

        context.volatile_locals = has_try;
        body->codegen(context);
        release_temps(context, 0);
        raii_pop_scope(context);

        if (!context.builder.GetInsertBlock()->getTerminator())
        {
            if (type == "void")
                context.builder.CreateRetVoid();
            else
                context.builder.CreateRet(llvm::Constant::getNullValue(type_to_llvm(type, context.builder)));
        }

        context.volatile_locals = save_volatile;
        context.variables = save_variables;
        context.var_types = save_var_types;
        context.const_vars    = save_const;
        context.var_owned     = save_owned;
        context.scopes        = std::move(save_scopes);
        context.try_collectors = std::move(save_cols);
        context.current_ret   = save_ret;
        context.current_class = save_class;
        context.temps = std::move(save_temps);
        if (save_insert_block) context.builder.SetInsertPoint(save_insert_block);
        else                   context.builder.ClearInsertionPoint();
    }

    const std::string& get_type() const
    {
        return type;
    }

    const std::vector<std::string>& get_arg_types() const
    {
        return arg_types;
    }

    std::vector<std::string> get_arg_names()
    {
        return arg_names;
    }

    std::shared_ptr<Statement> get_body()
    {
        return body;
    }

    std::string get_name() const
    {
        return name;
    }
};