//
// Created by Xomagat on 07.08.2026.
//

#pragma once
#include <memory>
#include <string>

#include "AssigementStatement.h"

#include "Expression.h"

class BinExpression : public Expression
{
private:
    std::unique_ptr<Expression> expr1, expr2;
    char op;

public:
    explicit BinExpression(char op, std::unique_ptr<Expression> expr1, std::unique_ptr<Expression> expr2) : op(op), expr1(std::move(expr1)), expr2(std::move(expr2))
    {

    }

    llvm::Value *codegen(CodegenContext &context) const override
    {
        auto& b = context.builder;

        llvm::Value* left = expr1->codegen(context);
        llvm::Value* right = expr2->codegen(context);

        llvm::Type* fp_type = fp_result_type(left, right, b);

        std::string lt = type_of(context, left), rt = type_of(context, right);
        bool lptr = left->getType()->isPointerTy() && is_pointer(lt);
        bool rptr = right->getType()->isPointerTy() && is_pointer(rt);

        if (left->getType()->isPointerTy() || right->getType()->isPointerTy())
        {
            if (lt == "string" && rt == "string")
            {
                if (op != '+')
                    throw std::runtime_error("Only '+' is supported for strings!");

                auto fn = context.module.getOrInsertFunction("fab_concat2",
                    llvm::FunctionType::get(b.getPtrTy(), {b.getPtrTy(), b.getPtrTy()}, false));
                if (auto* f = llvm::dyn_cast<llvm::Function>(fn.getCallee())) f->setDoesNotThrow();

                llvm::Value* r = b.CreateCall(fn, {left, right});
                context.value_types[r] = "string";
                return r;
            }

            if (lptr && rptr)
            {
                // pointer - pointer -> number of elements between them
                if (op != '-')
                    throw std::runtime_error("Only '-' is supported between two pointers");
                if (lt != rt)
                    throw std::runtime_error("Cannot subtract pointers of different types ('"
                                             + lt + "' and '" + rt + "')");

                llvm::Type* et = pointee_llvm(context, lt);
                uint64_t esize = context.module.getDataLayout().getTypeAllocSize(et);
                if (esize == 0) esize = 1;

                llvm::Value* a = b.CreatePtrToInt(left, b.getInt64Ty());
                llvm::Value* c = b.CreatePtrToInt(right, b.getInt64Ty());
                llvm::Value* d = b.CreateSub(a, c);
                return tag(context, b.CreateSDiv(d, b.getInt64((int64_t)esize)), "long");
            }

            if (lptr || rptr)
            {
                // pointer +/- integer, integer + pointer
                llvm::Value* p    = lptr ? left  : right;
                llvm::Value* iv   = lptr ? right : left;
                std::string pt    = lptr ? lt    : rt;
                std::string it    = lptr ? rt    : lt;

                if (!iv->getType()->isIntegerTy())
                    throw std::runtime_error("Pointer arithmetic needs an integer index, got '" + it + "'");
                if (op != '+' && !(op == '-' && lptr))
                    throw std::runtime_error("Unsupported operator '" + std::string(1, op)
                                             + "' for pointer type '" + pt + "'");

                llvm::Value* idx = coerceToType(iv, b.getInt64Ty(), b);
                if (op == '-') idx = b.CreateNeg(idx, "ptr.neg");
                llvm::Value* r = emit_ptr_gep(context, p, pt, idx, "ptr.arith");
                return tag(context, r, pt);
            }

            if (op != '+')
                throw std::runtime_error("Only '+' is supported for strings!");
            throw std::runtime_error("'+' needs a string on both sides: use $\"...{x}...\" or x.to_str()");
        }

        if (left->getType()->isFloatingPointTy() || right->getType()->isFloatingPointTy())
        {
            left  = coerceToType(left,  fp_type, b);
            right = coerceToType(right, fp_type, b);

            switch (op)
            {
            case '+': return b.CreateFAdd(left, right);
            case '-': return b.CreateFSub(left, right);
            case '*': return b.CreateFMul(left, right);
            case '/': return b.CreateFDiv(left, right);
            case '%': return b.CreateFRem(left, right);
            default: throw std::runtime_error("Codegen for this operator not implemented yet!");
            }
        }

        if (!left->getType()->isIntegerTy() || !right->getType()->isIntegerTy())
            throw std::runtime_error("Codegen only supports integer/float arithmetic for now!");

        unsigned lw = left->getType()->getIntegerBitWidth();
        unsigned rw = right->getType()->getIntegerBitWidth();

        unsigned w = std::max({lw, rw, 32u});
        bool un = (is_unsigned(lt) && lw == w) || (is_unsigned(rt) && rw == w);
        std::string res = un ? (w == 64 ? "unlong" : "unint")
                             : (w == 64 ? "long"   : "int");

        llvm::Type* wide = llvm::Type::getIntNTy(context.context, w);
        left  = coerceToType(left,  wide, b);
        right = coerceToType(right, wide, b);

        switch (op)
        {
        case '+': return tag(context, b.CreateAdd(left, right), res);
        case '-': return tag(context, b.CreateSub(left, right), res);
        case '*': return tag(context, b.CreateMul(left, right), res);
        case '/':
        case '%':
        {
            emit_fail_if(context, b.CreateICmpEQ(right, llvm::ConstantInt::get(wide, 0)),
                         "Division by zero");

            if (un)
                return tag(context, op == '/' ? b.CreateUDiv(left, right)
                                              : b.CreateURem(left, right), res);

            llvm::Value* isM1 = b.CreateICmpEQ(right, llvm::ConstantInt::getSigned(wide, -1));
            llvm::Value* safe = b.CreateSelect(isM1, llvm::ConstantInt::get(wide, 1), right);

            if (op == '/')
                return b.CreateSelect(isM1, b.CreateNeg(left), b.CreateSDiv(left, safe));
            return b.CreateSelect(isM1, llvm::ConstantInt::get(wide, 0), b.CreateSRem(left, safe));
        }
        default: throw std::runtime_error("Codegen for this operator not implemented yet!");
        }
    }

    std::string to_str() const override
    {
        return expr1->to_str() + " " + op + " " + expr2->to_str();
    }
};