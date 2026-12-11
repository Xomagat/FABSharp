//
// Created by Xomagat on 11.12.2026.
//

#pragma once
#include <memory>
#include <vector>

#include "Expression.h"
#include "FunctionalExpression.h"
#include "StructList.h"

class SetLiteralExpression : public Expression
{
private:
    std::vector<std::unique_ptr<Expression>> items;

public:
    explicit SetLiteralExpression() {}

    void add_item(std::unique_ptr<Expression> item) { items.push_back(std::move(item)); }

    llvm::Value* codegen(CodegenContext&) const override
    {
        throw std::runtime_error("Set literal needs a type context: set<T> x = { ... };");
    }

    llvm::Value* codegen_expected(CodegenContext& ctx, const std::string& expected) const override
    {
        if (!expected.starts_with("set<"))
            throw std::runtime_error("Set literal { ... } can only initialize a set<T>!");

        std::string elem = set_elem(expected);
        check_elem("set element", elem, false);
        llvm::Value* s = emit_container_new(ctx, expected);

        StdlibFunctionInfo info{"fab_set_add_" + list_sym(elem), "bool", {expected, elem}};
        for (auto& item : items)
        {
            if (item->is_null_literal())
                throw std::runtime_error("null cannot be used in set<" + elem + "> literal");

            llvm::Value* v = item->codegen_expected(ctx, elem);
            raii_release_expr(ctx, *item);
            FunctionalExpression::emit_stdlib_call(ctx, info, {s, v});
        }
        return s;
    }

    bool needs_type_context() const override { return true; }

    std::string to_str() const override { return "{...}"; }
};
