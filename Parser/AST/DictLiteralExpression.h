//
// Created by Xomagat on 07.10.2026.
//

#pragma once
#include <memory>
#include <vector>

#include "Expression.h"
#include "FunctionalExpression.h"
#include "StructList.h"

class DictLiteralExpression : public Expression
{
private:
    using Pair = std::pair<std::unique_ptr<Expression>, std::unique_ptr<Expression>>;
    std::vector<Pair> pairs;

public:
    explicit DictLiteralExpression() {}

    void add_pair(std::unique_ptr<Expression> key, std::unique_ptr<Expression> val)
    {
        pairs.emplace_back(std::move(key), std::move(val));
    }

    llvm::Value* codegen_expected(CodegenContext& ctx, const std::string& expected) const override
    {
        if (expected.starts_with("set<"))
        {
            if (!pairs.empty())
                throw std::runtime_error("Set literal uses {a, b, c} syntax (no ':' pairs)!");
            return emit_container_new(ctx, expected); // empty set
        }

        if (!expected.starts_with("dict<"))
            throw std::runtime_error("Brace literal can only initialize a dict<K,V> or an empty set<T>!");

        auto [k, v] = dict_kv(expected);
        llvm::Value* d = emit_container_new(ctx, expected);

        for (auto& [key, val] : pairs)
        {
            llvm::Value* kv = key->codegen_expected(ctx, k);
            llvm::Value* vv = val->is_null_literal()
                ? llvm::Constant::getNullValue(type_to_llvm(v, ctx.builder))
                : val->codegen_expected(ctx, v);
            if (!val->is_null_literal())
            {
                vv = wrap_native_if_needed(ctx, vv, v, val.get());
                check_class_assign(ctx, vv, v);
            }
            raii_release_expr(ctx, *val);
            emit_dict_set(ctx, expected, d, kv, vv);
        }
        return d;
    }

    llvm::Value* codegen(CodegenContext&) const override
    {
        throw std::runtime_error("Dict literal needs a type context: dict<K,V> x = {...};");
    }

    bool needs_type_context() const override { return true; }

    std::string to_str() const override
    {
        return "";
    }
};