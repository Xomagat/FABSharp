//
// Created by Xomagat on 07.08.2026.
//

#pragma once
#include <memory>
#include <optional>
#include <string>

#include <llvm/IR/Constants.h>
#include <llvm/IR/GlobalVariable.h>

#include "AssigementStatement.h"
#include "FunctionalExpression.h"

#include "Expression.h"

class ConditionalExpression : public Expression
{
private:
    std::unique_ptr<Expression> expr1, expr2;
    std::string op;

public:
    explicit ConditionalExpression(std::string op,
        std::unique_ptr<Expression> expr1,
        std::unique_ptr<Expression> expr2) : op(op), expr1(std::move(expr1)), expr2(std::move(expr2))
    {

    }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        if (op == "&&" || op == "||")
            return codegen_logical(ctx);

        bool left_null  = expr1->is_null_literal();
        bool right_null = expr2->is_null_literal();

        llvm::Value* left  = left_null  ? nullptr : expr1->codegen(ctx);
        llvm::Value* right = right_null ? nullptr : expr2->codegen(ctx);

        if (left_null || right_null)
        {
            llvm::Value* other = left ? left : right;
            if (!other || !other->getType()->isPointerTy())
                throw std::runtime_error("'null' can only be compared with a pointer or an object");
            auto* nullv = llvm::ConstantPointerNull::get(llvm::cast<llvm::PointerType>(other->getType()));
            if (left_null) left = nullv; else right = nullv;
        }

        std::string lt = type_of(ctx, left), rt = type_of(ctx, right);
        bool lptr = left->getType()->isPointerTy() && is_pointer(lt);
        bool rptr = right->getType()->isPointerTy() && is_pointer(rt);

        if (left->getType()->isStructTy() || right->getType()->isStructTy())
            throw std::runtime_error("Structs cannot be compared with ==/<: compare fields");

        auto is_str = [&](llvm::Value* v) {
            return v->getType()->isPointerTy() && type_of(ctx, v) == "string";
        };
        if (is_str(left) && is_str(right))
        {
            auto& b = ctx.builder;

            // Both operands are compile-time string literals (e.g. type(T) == "int").
            // Fold right away so `if` can discard the dead branch during codegen.
            auto const_str = [](llvm::Value* v) -> std::optional<std::string> {
                llvm::GlobalVariable* gv = llvm::dyn_cast<llvm::GlobalVariable>(v);
                if (!gv)
                {
                    auto* ce = llvm::dyn_cast<llvm::ConstantExpr>(v);
                    if (!ce || ce->getOpcode() != llvm::Instruction::GetElementPtr) return std::nullopt;
                    gv = llvm::dyn_cast<llvm::GlobalVariable>(ce->getOperand(0));
                }
                if (!gv || !gv->hasInitializer()) return std::nullopt;
                auto* arr = llvm::dyn_cast<llvm::ConstantDataArray>(gv->getInitializer());
                if (!arr || !arr->isString()) return std::nullopt;
                return arr->getAsString().str();
            };
            auto ls = const_str(left), rs = const_str(right);
            if (ls && rs)
            {
                if (op == "==") return b.getInt1(*ls == *rs);
                if (op == "!=") return b.getInt1(*ls != *rs);
                if (op == "<")  return b.getInt1(*ls <  *rs);
                if (op == ">")  return b.getInt1(*ls >  *rs);
                if (op == "<=") return b.getInt1(*ls <= *rs);
                if (op == ">=") return b.getInt1(*ls >= *rs);
            }

            auto fn = ctx.module.getOrInsertFunction("fab_compare",
                llvm::FunctionType::get(b.getInt32Ty(), {b.getPtrTy(), b.getPtrTy()}, false));
            if (auto* f = llvm::dyn_cast<llvm::Function>(fn.getCallee())) rt_apply_attrs(f);

            llvm::Value* c = b.CreateCall(fn, {left, right});
            llvm::Value* z = b.getInt32(0);

            if (op == "==") return b.CreateICmpEQ(c, z);
            if (op == "!=") return b.CreateICmpNE(c, z);
            if (op == "<")  return b.CreateICmpSLT(c, z);
            if (op == ">")  return b.CreateICmpSGT(c, z);
            if (op == "<=") return b.CreateICmpSLE(c, z);
            if (op == ">=") return b.CreateICmpSGE(c, z);
        }

        if (lptr || rptr)
        {
            auto& b = ctx.builder;
            bool lnull = llvm::isa<llvm::ConstantPointerNull>(left);
            bool rnull = llvm::isa<llvm::ConstantPointerNull>(right);
            if (lptr && rptr && lt != rt && !lnull && !rnull)
                throw std::runtime_error("Cannot compare pointers of different types ('"
                                         + lt + "' and '" + rt + "')");

            if (op == "==") return b.CreateICmpEQ(left, right);
            if (op == "!=") return b.CreateICmpNE(left, right);

            // Ordering is defined on unsigned integer representations of addresses.
            llvm::Value* a = b.CreatePtrToInt(left, b.getInt64Ty());
            llvm::Value* c = b.CreatePtrToInt(right, b.getInt64Ty());
            if (op == "<")  return b.CreateICmpULT(a, c);
            if (op == ">")  return b.CreateICmpUGT(a, c);
            if (op == "<=") return b.CreateICmpULE(a, c);
            if (op == ">=") return b.CreateICmpUGE(a, c);
            throw std::runtime_error("Codegen for this conditional operator not implemented yet!");
        }

        bool isFloat = left->getType()->isFloatingPointTy() || right->getType()->isFloatingPointTy();
        llvm::Type* fp_type = fp_result_type(left, right, ctx.builder);

        if (isFloat)
        {
            left  = coerceToType(left,  fp_type, ctx.builder);
            right = coerceToType(right, fp_type, ctx.builder);

            if (op == "==") return ctx.builder.CreateFCmpOEQ(left, right);
            if (op == "!=") return ctx.builder.CreateFCmpONE(left, right);
            if (op == "<")  return ctx.builder.CreateFCmpOLT(left, right);
            if (op == ">")  return ctx.builder.CreateFCmpOGT(left, right);
            if (op == "<=") return ctx.builder.CreateFCmpOLE(left, right);
            if (op == ">=") return ctx.builder.CreateFCmpOGE(left, right);
            throw std::runtime_error("Codegen for this conditional operator not implemented yet!");
        }

        if (left->getType()->isIntegerTy() && right->getType()->isIntegerTy())
        {
            unsigned lw = left->getType()->getIntegerBitWidth();
            unsigned rw = right->getType()->getIntegerBitWidth();
            unsigned w  = std::max(lw, rw);                     // здесь 32 не добавляем, как и раньше
            bool un = (is_unsigned(lt) && lw == w) || (is_unsigned(rt) && rw == w);

            llvm::Type* wide = llvm::Type::getIntNTy(ctx.context, w);
            left  = coerceToType(left,  wide, ctx.builder);
            right = coerceToType(right, wide, ctx.builder);

            if (op == "==") return ctx.builder.CreateICmpEQ(left, right);
            if (op == "!=") return ctx.builder.CreateICmpNE(left, right);
            if (op == "<")  return un ? ctx.builder.CreateICmpULT(left, right) : ctx.builder.CreateICmpSLT(left, right);
            if (op == ">")  return un ? ctx.builder.CreateICmpUGT(left, right) : ctx.builder.CreateICmpSGT(left, right);
            if (op == "<=") return un ? ctx.builder.CreateICmpULE(left, right) : ctx.builder.CreateICmpSLE(left, right);
            if (op == ">=") return un ? ctx.builder.CreateICmpUGE(left, right) : ctx.builder.CreateICmpSGE(left, right);
        }

        if (op == "==") return ctx.builder.CreateICmpEQ(left, right);
        if (op == "!=") return ctx.builder.CreateICmpNE(left, right);
        if (op == "<")  return ctx.builder.CreateICmpSLT(left, right);
        if (op == ">")  return ctx.builder.CreateICmpSGT(left, right);
        if (op == "<=") return ctx.builder.CreateICmpSLE(left, right);
        if (op == ">=") return ctx.builder.CreateICmpSGE(left, right);
        throw std::runtime_error("Codegen for this conditional operator not implemented yet!");
    }

    llvm::Value* codegen_logical(CodegenContext& ctx) const
    {
        auto& b = ctx.builder;

        llvm::Function* func = b.GetInsertBlock()->getParent();

        llvm::Value* expr = to_bool(expr1->codegen(ctx), b);
        llvm::BasicBlock* block = b.GetInsertBlock();

        auto rhsBB = llvm::BasicBlock::Create(ctx.context, "logic.rhs", func);
        auto endBB = llvm::BasicBlock::Create(ctx.context, "logic.end", func);

        if (op == "&&") b.CreateCondBr(expr, rhsBB, endBB);
        else            b.CreateCondBr(expr, endBB, rhsBB);

        b.SetInsertPoint(rhsBB);
        llvm::Value* rhs = to_bool(expr2->codegen(ctx), b);
        llvm::BasicBlock* block2 = b.GetInsertBlock();
        b.CreateBr(endBB);

        b.SetInsertPoint(endBB);
        auto* phi = b.CreatePHI(b.getInt1Ty(), 2, "logic.res");
        phi->addIncoming(b.getInt1(op == "||"), block);
        phi->addIncoming(rhs, block2);
        return phi;
    }

    std::string to_str() const override
    {
        return expr1->to_str() + " " + op + " " + expr2->to_str();
    }
};