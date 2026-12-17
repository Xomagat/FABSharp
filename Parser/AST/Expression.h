//
// Created by Xomagat on 07.08.2026.
//

#pragma once
#include <string>

#include "../../CodeGen/CodegenContext.h"
#include "../Diagnostics.h"

class Expression
{
public:
    SrcLoc loc;

    virtual ~Expression() = default;

    virtual llvm::Value* codegen(CodegenContext& context) const
    {
        throw std::runtime_error("Codegen not implemented for this expression!");
    }

    virtual llvm::Value* codegen_expected(CodegenContext& context, const std::string& expected) const
    {
        return codegen(context);
    }
    
    virtual llvm::Value* codegen_addr(CodegenContext&, std::string& type_out) const { return nullptr; }

    virtual bool is_null_literal() const { return false; }

    virtual std::string var_name() const { return ""; }

    // True when the expression takes the address of storage owned by a local
    // variable. Used by `return` to reject pointers that would dangle.
    virtual bool borrows_local(CodegenContext&) const { return false; }

    // True when the lvalue refers to a const pointee (`*p` for `const T*`).
    virtual bool is_const_lvalue(CodegenContext&) const { return false; }

    virtual std::string to_str() const = 0;

    virtual bool needs_type_context() const { return is_null_literal(); }

    llvm::Value* gen(CodegenContext& c) const
        { return guard(loc, [&]{ return codegen(c); }); }
    llvm::Value* gen_expected(CodegenContext& c, const std::string& e) const
        { return guard(loc, [&]{ return codegen_expected(c, e); }); }
};

class RefExpression : public Expression
{
    const Expression* e;
public:
    explicit RefExpression(const Expression* e) : e(e) { loc = e->loc; }

    llvm::Value* codegen(CodegenContext& c) const override { return e->codegen(c); }
    llvm::Value* codegen_expected(CodegenContext& c, const std::string& t) const override
    { return e->codegen_expected(c, t); }
    llvm::Value* codegen_addr(CodegenContext& c, std::string& t) const override
    { return e->codegen_addr(c, t); }
    bool is_null_literal() const override       { return e->is_null_literal(); }
    bool needs_type_context() const override    { return e->needs_type_context(); }
    std::string var_name() const override       { return e->var_name(); }
    bool borrows_local(CodegenContext& c) const override { return e->borrows_local(c); }
    bool is_const_lvalue(CodegenContext& c) const override { return e->is_const_lvalue(c); }
    std::string to_str() const override         { return e->to_str(); }
};