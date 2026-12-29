//
// Created by Xomagat on 07.10.2026.
//

#pragma once
#include <memory>
#include <vector>

#include "Expression.h"
#include "FunctionalExpression.h"
#include "StructList.h"

class ListLiteralExpression : public Expression
{
private:
    std::vector<std::unique_ptr<Expression>> items;

public:
    explicit ListLiteralExpression() {}

    void add_item(std::unique_ptr<Expression> item) { items.push_back(std::move(item)); }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        if (items.empty())
            throw std::runtime_error("Empty list literal needs a type context: list<T> x = [];");

        std::vector<llvm::Value*> vals;
        std::string elem;

        for (auto& item : items)
        {
            if (item->is_null_literal())
                throw std::runtime_error("null inside a list literal needs a type context: list<T> x = [...];");

            llvm::Value* v = item->codegen(ctx);
            raii_release_expr(ctx, *item);
            vals.push_back(v);

            std::string t = type_of(ctx, v);
            if (elem.empty()) { elem = t; continue; }
            if (elem == t) continue;

            int a = numeric_rank(elem), b = numeric_rank(t);
            if (a && b) { if (b > a) elem = t; }
            else
                throw std::runtime_error("List literal has mixed element types: '" + elem + "' and '" + t + "'!");
        }

        std::string list_type = "list<" + elem + ">";
        llvm::Value* list = emit_list_new(ctx, list_type);

        StdlibFunctionInfo info{"fab_list_addend_" + elem, "void", {list_type, elem}};
        for (auto* v : vals)
        {
            emit_list_addend(ctx, list_type, list, v);
            if (is_rc_type(elem)) emit_drop_fresh(ctx, v);
        }

        return list;
    }

    llvm::Value* codegen_expected(CodegenContext& ctx, const std::string& expected) const override
    {
        if (!expected.starts_with("list<"))
            throw std::runtime_error("List literal can only initialize a list<T>!");

        std::string elem = list_elem(expected);
        llvm::Value* list = emit_list_new(ctx, expected);

        for (auto& item : items)
        {
            llvm::Value* v = item->is_null_literal()
                ? llvm::Constant::getNullValue(type_to_llvm(elem, ctx.builder))
                : item->codegen_expected(ctx, elem);
            if (!item->is_null_literal())
            {
                v = wrap_native_if_needed(ctx, v, elem, item.get());
                check_class_assign(ctx, v, elem);
            }
            raii_release_expr(ctx, *item);
            emit_list_addend(ctx, expected, list, v);
            if (!item->is_null_literal() && is_rc_type(elem)) emit_drop_fresh(ctx, v);
        }
        return list;
    }

    bool needs_type_context() const override { return true; }

    std::string to_str() const override
    {
        return "";
    }
};