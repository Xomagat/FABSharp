//
// Created by Xomagat on 25.08.2026.
//

#pragma once
#include <memory>

#include "Expression.h"
#include "Statement.h"

class ReturnStatement : public Statement
{
private:
    std::unique_ptr<Expression> expr;

public:
    explicit ReturnStatement(std::unique_ptr<Expression> expr) : expr(std::move(expr)) {}

    void codegen(CodegenContext &context) const override
    {
        if (context.builder.GetInsertBlock()->getTerminator()) return;
        if (expr)
        {
            if (expr->borrows_local(context))
                throw std::runtime_error("Cannot return the address of a local variable: the pointer would dangle");
            auto* it = type_to_llvm(context.current_ret, context.builder);
            llvm::Value* v = expr->is_null_literal() ? llvm::Constant::getNullValue(it)
                                                     : expr->codegen_expected(context, context.current_ret);
            if (!expr->is_null_literal())
            {
                v = wrap_native_if_needed(context, v, context.current_ret, expr.get());
                check_class_assign(context, v, context.current_ret);
            }
            v = coerceToType(v, it, context.builder);
            if (is_rc_type(context.current_ret) && !claim_fresh(context, v))
                emit_retain(context, v);
            emit_unwind_to(context, 0, 0, v);
            context.builder.CreateRet(v);
        }
        else
        {
            emit_unwind_to(context, 0, 0, nullptr);
            context.builder.CreateRetVoid();
        }
    }
};