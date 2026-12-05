//
// Created by Xomagat on 07.08.2026.
//

#pragma once
#include "../../CodeGen/CodegenContext.h"
#include "../Diagnostics.h"

inline void release_temps(CodegenContext& ctx, size_t mark);

class Statement
{
private:
public:
    SrcLoc loc;

    virtual ~Statement() = default;

    virtual void codegen(CodegenContext& context) const {
        throw std::runtime_error("Codegen not implemented for this statement!");
    }

    void gen(CodegenContext& c) const
    {
        LocScope s(loc);
        guard(loc, [&]{ size_t mark = c.temps.size(); codegen(c); release_temps(c, mark); });
    }
};