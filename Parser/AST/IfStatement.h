//
// Created by Xomagat on 10.08.2026.
//

#pragma once
#include <memory>

#include "AssigementStatement.h"
#include "Expression.h"
#include "Statement.h"

class IfStatement : public Statement
{
private:
    std::unique_ptr<Expression> condition;
    std::unique_ptr<Statement> if_statement, else_statement;

public:
    explicit IfStatement(std::unique_ptr<Expression> condition,
        std::unique_ptr<Statement> if_statement,
        std::unique_ptr<Statement> else_statement) : condition(std::move(condition)),
                                                     if_statement(std::move(if_statement)),
                                                     else_statement(std::move(else_statement))
    {

    }

    void codegen(CodegenContext &context) const override
    {
        size_t cm = context.temps.size();
        auto condVal = condition->codegen(context);

        condVal = to_bool(condVal, context.builder);
        release_temps(context, cm);

        // Compile-time constant condition (e.g. `if type(T) == "int"` in a
        // template): generate only the taken branch so invalid operations in
        // the dead branch never reach codegen.
        if (auto* ci = llvm::dyn_cast<llvm::ConstantInt>(condVal))
        {
            llvm::Function* function = context.builder.GetInsertBlock()->getParent();
            llvm::BasicBlock* takenBB = llvm::BasicBlock::Create(context.context, "if.const", function);
            llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(context.context, "ifcont", function);
            context.builder.CreateBr(takenBB);
            context.builder.SetInsertPoint(takenBB);
            size_t bm = context.temps.size();
            if (ci->isZero())
            {
                if (else_statement) else_statement->codegen(context);
            }
            else
            {
                if_statement->codegen(context);
            }
            release_temps(context, bm);
            if (!context.builder.GetInsertBlock()->getTerminator())
                context.builder.CreateBr(mergeBB);
            context.builder.SetInsertPoint(mergeBB);
            return;
        }

        llvm::Function* function = context.builder.GetInsertBlock()->getParent();

        llvm::BasicBlock* thenBB = llvm::BasicBlock::Create(context.context, "then", function);
        llvm::BasicBlock* elseBB = llvm::BasicBlock::Create(context.context, "else", function);
        llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(context.context, "ifcont", function);

        context.builder.CreateCondBr(condVal, thenBB, elseBB);

        context.builder.SetInsertPoint(thenBB);
        {
            size_t bm = context.temps.size();
            if_statement->codegen(context);
            release_temps(context, bm);
        }
        if (!context.builder.GetInsertBlock()->getTerminator())
            context.builder.CreateBr(mergeBB);

        context.builder.SetInsertPoint(elseBB);
        {
            size_t bm = context.temps.size();
            if (else_statement)
                else_statement->codegen(context);
            release_temps(context, bm);
        }
        if (!context.builder.GetInsertBlock()->getTerminator())
            context.builder.CreateBr(mergeBB);

        context.builder.SetInsertPoint(mergeBB);
    }
};

class TernaryExpression : public Expression
{
private:
    std::unique_ptr<Expression> condition;
    std::unique_ptr<Expression> true_expr;
    std::unique_ptr<Expression> false_expr;

public:
    explicit TernaryExpression(std::unique_ptr<Expression> condition,
                               std::unique_ptr<Expression> true_expr,
                               std::unique_ptr<Expression> false_expr)
        : condition(std::move(condition)),
          true_expr(std::move(true_expr)),
          false_expr(std::move(false_expr))
    {
    }

    llvm::Value* emit_ternary(CodegenContext& context, const std::string& expected) const
    {
        size_t cm = context.temps.size();
        auto condVal = condition->codegen(context);

        condVal = to_bool(condVal, context.builder);
        release_temps(context, cm);

        llvm::Function* function = context.builder.GetInsertBlock()->getParent();

        llvm::BasicBlock* thenBB = llvm::BasicBlock::Create(context.context, "tern.then", function);
        llvm::BasicBlock* elseBB = llvm::BasicBlock::Create(context.context, "tern.else", function);
        llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(context.context, "tern.cont", function);

        context.builder.CreateCondBr(condVal, thenBB, elseBB);

        bool has_exp = !expected.empty() && expected != "auto";

        context.builder.SetInsertPoint(thenBB);
        llvm::Value* thenVal = has_exp ? true_expr->codegen_expected(context, expected)
                                       : true_expr->codegen(context);
        std::string thenType = type_of(context, thenVal);
        thenBB = context.builder.GetInsertBlock();
        bool thenFlows = !thenBB->getTerminator();
        if (thenFlows) context.builder.CreateBr(mergeBB);

        context.builder.SetInsertPoint(elseBB);
        llvm::Value* elseVal = has_exp ? false_expr->codegen_expected(context, expected)
                                       : false_expr->codegen(context);
        std::string elseType = type_of(context, elseVal);
        elseBB = context.builder.GetInsertBlock();
        bool elseFlows = !elseBB->getTerminator();
        if (elseFlows) context.builder.CreateBr(mergeBB);

        context.builder.SetInsertPoint(mergeBB);

        if (thenVal->getType() != elseVal->getType())
        {
            throw std::runtime_error("Ternary branches must have the same type!");
        }

        llvm::PHINode* phi = context.builder.CreatePHI(thenVal->getType(), 2, "terntmp");
        if (thenFlows) phi->addIncoming(thenVal, thenBB);
        if (elseFlows) phi->addIncoming(elseVal, elseBB);

        std::string resType = has_exp ? expected : thenType;
        context.value_types[phi] = resType;

        // Branch temporaries stay registered in temps/scopes/try-collectors with
        // runtime 'own' flags, so exactly the temp from the taken branch is cleaned
        // by statement/scope/unwind cleanup. The PHI result itself is borrowed:
        // consumers storing it into an owning slot retain it as usual. This also
        // handles mixed branches like `cond ? local_var : make_fresh()`.
        return phi;
    }

    llvm::Value* codegen(CodegenContext &context) const override
    {
        return emit_ternary(context, "");
    }

    llvm::Value* codegen_expected(CodegenContext& context, const std::string& expected) const override
    {
        return emit_ternary(context, expected);
    }

    bool borrows_local(CodegenContext& ctx) const override
    {
        return true_expr->borrows_local(ctx) || false_expr->borrows_local(ctx);
    }

    std::string to_str() const override
    {
        return condition->to_str() + " ? " + true_expr->to_str() + " : " + false_expr->to_str();
    }
};

class BlockStatement : public Statement
{
private:
    std::vector<std::unique_ptr<Statement>> statements;

public:
    explicit BlockStatement(std::vector<std::unique_ptr<Statement>> statements) : statements(std::move(statements)) {}

    void codegen(CodegenContext &context) const override
    {
        auto saveVar = context.variables;
        auto saveConst = context.const_vars;
        auto save_var_types = context.var_types;
        auto save_owned = context.var_owned;
        raii_push_scope(context);

        for (auto& s : statements)
        {
            if (context.builder.GetInsertBlock()->getTerminator()) break;
            try { s->gen(context); }
            catch (const FabError& e) { g_diags.push_back(e); }
        }

        raii_pop_scope(context);
        context.variables = saveVar;
        context.var_types = save_var_types;
        context.const_vars = saveConst;
        context.var_owned = save_owned;
    }
};