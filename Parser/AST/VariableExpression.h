//
// Created by Xomagat on 07.08.2026.
//

#pragma once
#include <string>

#include "AssigementStatement.h"
#include "Expression.h"

class VariableExpression : public Expression
{
private:
    std::string name;

public:
    explicit VariableExpression(std::string name) : name(name) {}

    llvm::Value* codegen_addr(CodegenContext& ctx, std::string& type_out) const override
    {
        if (auto it = ctx.variables.find(name); it != ctx.variables.end())
        {
            const std::string& vt = ctx.var_types[name];
            if (is_reference(vt))
            {
                type_out = strip_type_const(referent(vt));
                auto* p = llvm::cast<llvm::LoadInst>(ctx.builder.CreateLoad(ctx.builder.getPtrTy(), it->second, name + ".ref"));
                p->setVolatile(ctx.volatile_locals);
                return p;
            }
            type_out = vt;
            return it->second;
        }
        std::string ft;
        if (auto* p = emit_this_field_ptr(ctx, name, ft)) { type_out = ft; return p; }
        if (auto* g = find_global(ctx, name)) { type_out = g->type; return g->gv; }
        return nullptr;
    }

    llvm::Value *codegen(CodegenContext &context) const override
    {
        auto it = context.variables.find(name);
        if (it == context.variables.end())
        {
            std::string ft;
            if (auto* p = emit_this_field_ptr(context, name, ft))
            {
                auto* v = context.builder.CreateLoad(type_to_llvm(ft, context.builder), p, name);
                context.value_types[v] = ft;
                return v;
            }
            if (auto* g = find_global(context, name))
            {
                auto* v = context.builder.CreateLoad(g->gv->getValueType(), g->gv, name);
                context.value_types[v] = g->type;
                return v;
            }
            auto lib = stdlib_vars.find(name);
            if (lib == stdlib_vars.end())
                throw std::runtime_error("Variable {" + name + "} not found!");

            if (lib->second.is_getter)
            {
                auto& b = context.builder;
                auto fn = context.module.getOrInsertFunction(lib->second.symbol,
                    llvm::FunctionType::get(type_to_llvm(lib->second.type, b), {}, false));
                llvm::Value* v = b.CreateCall(fn);
                context.value_types[v] = lib->second.type;
                return v;
            }
            if (lib->second.is_const)
                return emit_stdlib_const(context, lib->second);

            auto* g = stdlib_global(context, lib->second);
            auto* v = context.builder.CreateLoad(g->getValueType(), g, name);
            context.value_types[v] = lib->second.type;
            return v;
        }

        llvm::AllocaInst* alloc = it->second;
        const std::string& vt = context.var_types[name];
        if (is_reference(vt))
        {
            std::string rt = strip_type_const(referent(vt));
            auto* addr = llvm::cast<llvm::LoadInst>(context.builder.CreateLoad(context.builder.getPtrTy(), alloc, name + ".ref"));
            addr->setVolatile(context.volatile_locals);
            if (is_struct(rt))
            {
                context.value_types[addr] = rt;
                return addr;
            }
            auto* v = llvm::cast<llvm::LoadInst>(context.builder.CreateLoad(type_to_llvm(rt, context.builder), addr, name));
            v->setVolatile(context.volatile_locals);
            context.value_types[v] = rt;
            return v;
        }

        auto* v = context.builder.CreateLoad(alloc->getAllocatedType(), alloc, name);
        v->setVolatile(context.volatile_locals);
        context.value_types[v] = vt;
        return v;
    }

    std::string var_name() const override { return name; }

    std::string to_str() const override
    {
        return name;
    }
};