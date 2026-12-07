//
// Created by Xomagat on 07.12.2026.
//

#pragma once
#include <memory>
#include <unordered_map>

#include "Statement.h"
#include "Expression.h"

class SwitchStatement : public Statement
{
private:
    std::unique_ptr<Expression> expr;
    std::unordered_map<std::unique_ptr<Expression>, std::unique_ptr<Statement>> cases;
    std::unique_ptr<Statement> defaultc;

public:
    explicit SwitchStatement(std::unique_ptr<Expression> expr, std::unordered_map<std::unique_ptr<Expression>, std::unique_ptr<Statement>> cases, std::unique_ptr<Statement> defaultc)
                                        : expr(std::move(expr)), cases(std::move(cases)), defaultc(std::move(defaultc)) {}

    void codegen(CodegenContext &context) const override
    {
        llvm::Value *condVal = expr->codegen(context);
        if (!condVal) return;

        llvm::Function *func = context.builder.GetInsertBlock()->getParent();

        llvm::BasicBlock *mergeBB = llvm::BasicBlock::Create(context.context, "switch.end");

        llvm::BasicBlock *defaultBB = defaultc
            ? llvm::BasicBlock::Create(context.context, "switch.default")
            : mergeBB;

        llvm::SwitchInst *switchInst = context.builder.CreateSwitch(condVal, defaultBB, cases.size());

        context.loop_stack.push_back({
            nullptr,
            mergeBB,
            context.try_stack.size(),
            context.scopes.size(),
            true
        });

        for (const auto &[caseExpr, caseStmt] : cases) {
            llvm::Value *caseValRaw = caseExpr->codegen(context);
            auto *caseVal = llvm::dyn_cast_or_null<llvm::ConstantInt>(caseValRaw);
            if (!caseVal) {
                continue;
            }

            llvm::BasicBlock *caseBB = llvm::BasicBlock::Create(context.context, "switch.case", func);
            switchInst->addCase(caseVal, caseBB);

            context.builder.SetInsertPoint(caseBB);
            if (caseStmt) {
                caseStmt->codegen(context);
            }

            if (!context.builder.GetInsertBlock()->getTerminator()) {
                context.builder.CreateBr(mergeBB);
            }
        }

        if (defaultc) {
            defaultBB->insertInto(func);
            context.builder.SetInsertPoint(defaultBB);
            defaultc->codegen(context);

            if (!context.builder.GetInsertBlock()->getTerminator()) {
                context.builder.CreateBr(mergeBB);
            }
        }

        context.loop_stack.pop_back();

        mergeBB->insertInto(func);
        context.builder.SetInsertPoint(mergeBB);
    }
};