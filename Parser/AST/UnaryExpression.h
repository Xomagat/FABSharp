//
// Created by Xomagat on 07.08.2026.
//

#pragma once
#include <memory>
#include <string>

#include "AssigementStatement.h"
#include "Expression.h"

class UnaryExpression : public Expression
{
private:
    std::unique_ptr<Expression> expr;
    char op;

public:
    explicit UnaryExpression(char op, std::unique_ptr<Expression> expr) : op(op), expr(std::move(expr)) {}

    llvm::Value* checked_ptr(CodegenContext& ctx, std::string& pointee_out) const
    {
        llvm::Value* ptr = expr->codegen(ctx);
        std::string t = type_of(ctx, ptr);
        if (!is_pointer(t))
            throw std::runtime_error("Cannot dereference a value of type '" + t + "': it is not a pointer");
        emit_null_check(ctx, ptr, "Null pointer dereference");
        pointee_out = pointee(t);
        if (strip_type_const(pointee_out) == "void")
            throw std::runtime_error("Cannot dereference a 'void*' pointer: its pointed-to type is unknown");
        return ptr;
    }

    bool borrows_local(CodegenContext& ctx) const override
    {
        if (op != '&') return false;
        std::string n = expr->var_name();
        if (!n.empty() && ctx.variables.contains(n)) return true;
        return expr->borrows_local(ctx);
    }

    bool is_const_lvalue(CodegenContext& ctx) const override
    {
        if (op != '*') return false;
        std::string n = expr->var_name();
        if (n.empty()) return false;
        auto it = ctx.var_types.find(n);
        return it != ctx.var_types.end() && is_const_pointee(it->second);
    }

    // '*p' is an lvalue: its address is the pointer value itself. A class is
    // represented by its reference already, so '*p' has no separate storage.
    llvm::Value* codegen_addr(CodegenContext& ctx, std::string& type_out) const override
    {
        if (op != '*') return nullptr;

        std::string pt;
        llvm::Value* ptr = checked_ptr(ctx, pt);
        if (is_rc_type(pt)) return nullptr;

        type_out = pt;
        return ptr;
    }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        if (op == '*')
        {
            std::string t;
            llvm::Value* ptr = checked_ptr(ctx, t);
            std::string vt = strip_type_const(t);
            if (is_rc_type(vt)) return tag(ctx, ptr, vt);

            auto* v = ctx.builder.CreateLoad(type_to_llvm(vt, ctx.builder), ptr);
            v->setVolatile(ctx.volatile_locals);
            return tag(ctx, v, vt);
        }

        if (op == '&')
        {
            std::string t;
            llvm::Value* addr = expr->codegen_addr(ctx, t);
            if (!addr)
                throw std::runtime_error("Cannot take the address of this expression: it has no storage");
            if (is_rc_type(t))
                throw std::runtime_error("Cannot take the address of a class reference: class values are already references");
            return tag(ctx, addr, t + "*");
        }

        llvm::Value* val = expr->codegen(ctx);

        switch (op)
        {
        case '-':
            if (val->getType()->isFloatingPointTy())
                return ctx.builder.CreateFNeg(val);
            if (val->getType()->isIntegerTy())
                return tag(ctx, ctx.builder.CreateNeg(val), type_of(ctx, val));
            throw std::runtime_error("Codegen unary '-' not supported for this type!");

        case '+':
            if (val->getType()->isFloatingPointTy() || val->getType()->isIntegerTy())
                return val;
            throw std::runtime_error("Codegen unary '+' not supported for this type!");

        case '!':
            return ctx.builder.CreateNot(to_bool(val, ctx.builder));

        default:
            throw std::runtime_error("Codegen for this unary operator not implemented yet!");
        }
    }

    std::string to_str() const override
    {
        return op + expr->to_str();
    }
};
