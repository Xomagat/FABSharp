//
// Created by Xomagat on 12.12.2026.
//

#pragma once
#include <memory>
#include <string>

#include "AssigementStatement.h"
#include "Expression.h"

class IsExpression : public Expression
{
    std::unique_ptr<Expression> expr;
    std::string target;

    static std::string norm(std::string t)
    {
        if (t == "long double") return "ldouble";
        return t;
    }

public:
    IsExpression(std::unique_ptr<Expression> e, std::string t)
        : expr(std::move(e)), target(std::move(t)) {}

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        auto& b = ctx.builder;

        if (expr->is_null_literal())
            return b.getInt1(false);

        llvm::Value* v = expr->codegen(ctx);
        std::string src = type_of(ctx, v);

        if (is_class(target))
        {
            if (!is_class(src))
                return b.getInt1(false);

            if (llvm::isa<llvm::ConstantPointerNull>(v))
                return b.getInt1(false);

            return b.getInt1(class_is_a(ctx, src, target));
        }

        return b.getInt1(norm(src) == norm(target));
    }

    std::string to_str() const override { return expr->to_str() + " is " + target; }
};