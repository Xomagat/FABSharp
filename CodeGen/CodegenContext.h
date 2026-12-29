//
// Created by Xomagat on 07.09.2026.
//

#pragma once
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/MDBuilder.h"

class Expression;
class Statement;

struct GlobalInfo { llvm::GlobalVariable* gv; std::string type; bool is_const; bool is_static = false; };

struct CtorInfo
{
    llvm::Function* fn = nullptr;
    std::vector<std::string> args, names;
    std::vector<std::shared_ptr<Expression>> defaults;
};

struct ScopeVar
{
    llvm::AllocaInst* slot;
    llvm::AllocaInst* owned;
    std::string type;
};

struct TryScope { const Statement* fin; size_t scope_depth = 0; };

struct LoopTargets
{
    llvm::BasicBlock* continueTarget;
    llvm::BasicBlock* breakTarget;
    size_t try_depth = 0;
    size_t scope_depth = 0;
    bool is_switch = false;
};

struct FieldInfo  { std::string name, type; bool is_public; std::string owner;
    std::shared_ptr<Expression> init;
    bool is_protected = false; };

struct MethodInfo { llvm::Function* fn; std::string ret; std::vector<std::string> args;
    bool is_public; int slot = -1; bool is_static = false;
    std::vector<std::string> names;
    std::vector<std::shared_ptr<Expression>> defaults;
    std::string owner;
    bool is_protected = false;
    llvm::FunctionType* fty = nullptr; };

struct FuncSig
{
    std::vector<std::string> types, names;
    std::vector<std::shared_ptr<Expression>> defaults;
};

struct ClassInfo
{
    llvm::StructType* st = nullptr;
    std::string parent;
    std::vector<FieldInfo> fields;
    std::unordered_map<std::string, MethodInfo> methods;
    std::unordered_map<std::string, MethodInfo> statics;
    std::vector<CtorInfo> ctors;
    llvm::Function* dtor = nullptr;
    std::vector<llvm::Constant*> vslots;
    std::vector<std::string> pure_keys; // parallel to vslots; non-empty = unimplemented abstract method
    std::vector<std::string> interfaces;
    uint64_t type_id = 0;
    llvm::GlobalVariable* vtable = nullptr;

    llvm::Function* init = nullptr;
    bool needs_init = false;

    bool is_struct = false;
    bool is_abstract = false;
    int  off = 1;

    int field_index(const std::string& n) const
    {
        for (size_t i = 0; i < fields.size(); ++i)
            if (fields[i].name == n) return (int)i;
        return -1;
    }
};

struct InterfaceInfo
{
    std::unordered_map<std::string, MethodInfo> methods; // flat, includes inherited methods with their slots
    std::vector<std::string> own_keys;                   // keys declared directly by this interface
    std::vector<std::string> bases;
    int base_slot = 0;
};

struct NativeWrapInfo
{
    llvm::StructType* st = nullptr;
    llvm::GlobalVariable* vtable = nullptr;
    llvm::Function* dtor = nullptr;
    uint64_t type_id = 0;
    std::string lib_type;
    std::vector<std::string> ifaces;
};

class Expression;

struct FuncDefaults
{
    std::vector<std::string> arg_types;
    std::vector<std::shared_ptr<Expression>> defaults;
};

struct CodegenContext
{
    llvm::LLVMContext& context;
    llvm::Module& module;
    llvm::IRBuilder<>& builder;
    std::unordered_map<std::string, llvm::AllocaInst*> variables;
    std::unordered_map<std::string, llvm::Function*> functions;
    std::unordered_map<std::string, FuncDefaults> func_defaults;
    std::vector<LoopTargets> loop_stack;
    std::unordered_set<std::string> const_vars;
    std::unordered_map<std::string, llvm::Function*> methods;

    std::unordered_map<std::string, std::vector<FuncSig>> overloads;

    std::unordered_map<std::string, std::string> var_types;
    std::unordered_map<llvm::Value*, std::string> value_types;

    std::vector<TryScope> try_stack;
    bool volatile_locals = false;

    std::unordered_map<std::string, ClassInfo> classes;
    std::unordered_map<std::string, InterfaceInfo> interfaces;
    std::unordered_map<std::string, NativeWrapInfo> native_wraps;
    uint64_t next_iface_slot = 1024;
    uint64_t next_type_id = 0;
    std::unordered_map<std::string, std::string> func_ret;
    std::string current_class;
    std::string current_ret;
    std::string current_ns;
    std::unordered_map<std::string, std::vector<std::string>> usings;

    std::unordered_map<std::string, GlobalInfo> globals;
    std::string       current_file;
    llvm::Function*   init_fn   = nullptr;
    llvm::BasicBlock* init_tail = nullptr;

    std::vector<ScopeVar> temps;
    std::unordered_map<llvm::Value*, llvm::AllocaInst*> temp_flags;
    std::vector<std::vector<ScopeVar>> scopes;
    std::unordered_map<std::string, llvm::AllocaInst*> var_owned;
    std::unordered_set<llvm::Value*> owned_values;
    std::vector<std::vector<ScopeVar>*> try_collectors;

    // Library build (.fab -> .obj -> .lib): export functions and emit no main.
    bool lib_mode = false;
};

