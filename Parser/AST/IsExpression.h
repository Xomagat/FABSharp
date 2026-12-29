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
        std::string src = strip_type_const(type_of(ctx, v));
        std::string tgt = strip_type_const(target);

        if (is_interface(tgt) || (is_class(tgt) && !is_struct(tgt)))
        {
            if (llvm::isa<llvm::ConstantPointerNull>(v))
                return b.getInt1(false);

            // A raw native library handle is not a FAB object with a vtable.
            if (is_lib_type(src))
            {
                bool ok = false;
                if (is_interface(tgt))
                    for (std::string p = src; !p.empty() && lib_types.contains(p); p = lib_types.at(p).parent)
                        if (lib_implements_iface(p, tgt)) { ok = true; break; }
                return b.getInt1(ok);
            }

            if (!is_class(src) && !is_interface(src))
                return b.getInt1(false);

            return emit_ref_is_instance(ctx, v, tgt, false);
        }

        if (is_lib_type(tgt))
        {
            if (llvm::isa<llvm::ConstantPointerNull>(v)) return b.getInt1(false);
            if (is_lib_type(src)) return b.getInt1(lib_is_a(src, tgt));
            if (is_interface(src)) return emit_ref_is_instance(ctx, v, tgt, false);
            return b.getInt1(false);
        }

        return b.getInt1(norm(src) == norm(target));
    }

    std::string to_str() const override { return expr->to_str() + " is " + target; }
};