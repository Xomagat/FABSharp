//
// Created by Xomagat on 07.08.2026.
//

#pragma once
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>

#include "../../libs/STDLibInfo.h"

#include "Statement.h"
#include "Expression.h"

inline llvm::Value* to_bool(llvm::Value* v, llvm::IRBuilder<>& b)
{
    llvm::Type* t = v->getType();
    if (t->isIntegerTy(1)) return v;
    if (t->isFloatingPointTy())
        return b.CreateFCmpUNE(v, llvm::ConstantFP::get(t, 0.0));
    return b.CreateIsNotNull(v);
}

inline CodegenContext* g_ctx = nullptr;

inline bool value_is_unsigned(llvm::Value* v)
{
    if (!g_ctx || llvm::isa<llvm::Constant>(v)) return false;
    auto it = g_ctx->value_types.find(v);
    return it != g_ctx->value_types.end() && is_unsigned(it->second);
}

inline llvm::Value* tag(CodegenContext& ctx, llvm::Value* v, const std::string& t)
{
    if (!llvm::isa<llvm::Constant>(v)) ctx.value_types[v] = t;
    return v;
}

inline llvm::Value* coerceToType(llvm::Value* val, llvm::Type* targetType, llvm::IRBuilder<>& builder)
{
    llvm::Type* srcType = val->getType();
    if (srcType == targetType) return val;

    if (srcType->isIntegerTy(1) && targetType->isIntegerTy())
        return builder.CreateZExt(val, targetType);
    if (srcType->isIntegerTy(1) && targetType->isFloatingPointTy())
        return builder.CreateUIToFP(val, targetType);

    if (targetType->isIntegerTy(1) && srcType->isIntegerTy())
        return builder.CreateICmpNE(val, llvm::ConstantInt::get(srcType, 0));
    if (targetType->isIntegerTy(1) && srcType->isFloatingPointTy())
        return builder.CreateFCmpUNE(val, llvm::ConstantFP::get(srcType, 0.0));

    if (srcType->isIntegerTy() && targetType->isIntegerTy())
        return builder.CreateIntCast(val, targetType, !value_is_unsigned(val));

    if (srcType->isIntegerTy() && targetType->isFloatingPointTy())
        return value_is_unsigned(val) ? builder.CreateUIToFP(val, targetType)
                                      : builder.CreateSIToFP(val, targetType);

    if (srcType->isIntegerTy() && targetType->isFloatingPointTy())
        return builder.CreateSIToFP(val, targetType);

    if (srcType->isFloatingPointTy() && targetType->isIntegerTy())
        return builder.CreateIntrinsic(llvm::Intrinsic::fptosi_sat, {targetType, srcType}, {val});

    if (srcType->isFloatingPointTy() && targetType->isFloatingPointTy())
        return srcType->getPrimitiveSizeInBits() < targetType->getPrimitiveSizeInBits()
            ? builder.CreateFPExt(val, targetType)
            : builder.CreateFPTrunc(val, targetType);

    throw std::runtime_error("Cannot coerce between these types in codegen!");
}

inline llvm::Type* fp_result_type(llvm::Value* l, llvm::Value* r, llvm::IRBuilder<>& b)
{
    if (l->getType()->isX86_FP80Ty() || r->getType()->isX86_FP80Ty())
        return llvm::Type::getX86_FP80Ty(b.getContext());
    if (l->getType()->isDoubleTy() || r->getType()->isDoubleTy())
        return b.getDoubleTy();
    return b.getFloatTy();
}

inline std::string list_elem(const std::string& t)
{
    return t.substr(5, t.size() - 6);
}

inline std::string set_elem(const std::string& t)
{
    return t.substr(4, t.size() - 5);
}

inline bool is_container(const std::string& t)
{
    return t.starts_with("list<") || t.starts_with("dict<") || t.starts_with("set<");
}

inline bool is_class(const std::string& t) { return class_names.contains(strip_type_const(t)); }

inline bool is_rc_type(const std::string& t) { return (is_class(t) || is_interface(t)) && !is_struct(t); }

inline void track_rc_temp(CodegenContext& ctx, llvm::Value* v, const std::string& type);
inline void note_owned_rc(CodegenContext& ctx, llvm::Value* v, const std::string& type);

inline void emit_rc_call(CodegenContext& ctx, const char* fn, llvm::Value* v)
{
    if (llvm::isa<llvm::ConstantPointerNull>(v)) return;
    auto& b = ctx.builder;
    auto callee = ctx.module.getOrInsertFunction(fn,
        llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false));
    if (auto* f = llvm::dyn_cast<llvm::Function>(callee.getCallee())) f->setDoesNotThrow();
    b.CreateCall(callee, {v});
}
inline void emit_retain(CodegenContext& ctx, llvm::Value* v)  { emit_rc_call(ctx, "fab_retain",  v); }
inline void emit_release(CodegenContext& ctx, llvm::Value* v) { emit_rc_call(ctx, "fab_release", v); }

inline bool claim_fresh(CodegenContext& ctx, llvm::Value* v)
{
    if (!ctx.owned_values.contains(v)) return false;
    if (auto it = ctx.temp_flags.find(v); it != ctx.temp_flags.end())
    {
        bool vol = ctx.volatile_locals || !ctx.try_collectors.empty();
        ctx.builder.CreateStore(ctx.builder.getFalse(), it->second)->setVolatile(vol);
    }
    return true;
}

inline void emit_store_ref(CodegenContext& ctx, llvm::Value* slot, llvm::Value* v)
{
    auto& b = ctx.builder;
    if (!claim_fresh(ctx, v)) emit_retain(ctx, v);
    llvm::Value* old = b.CreateLoad(b.getPtrTy(), slot);
    b.CreateStore(v, slot);
    emit_release(ctx, old);
}

inline void emit_drop_fresh(CodegenContext& ctx, llvm::Value* v)
{ if (claim_fresh(ctx, v)) emit_release(ctx, v); }

inline std::string list_sym(const std::string& elem)
{
    if (is_rc_type(elem)) return "obj";
    if (is_class(elem) || is_container(elem) || is_lib_type(elem)) return "ptr";
    return elem;
}
inline std::string dict_sym(const std::string& v)
{
    if (is_rc_type(v)) return "obj";
    if (is_class(v) || is_interface(v) || is_container(v) || is_lib_type(v)) return "ptr";
    return v;
}

inline void check_elem(const std::string& what, const std::string& t, bool key)
{
    static const std::unordered_set<std::string> vals = {"int","long","short","char","float","double","string","bool"};
    static const std::unordered_set<std::string> keys = {"int","long","short","char","string"};
    static const std::unordered_set<std::string> set_elems = {"int","long","short","char","string"};

    if ((what == "list element" || what == "dict value")
    && (is_class(t) || is_interface(t) || is_container(t) || is_lib_type(t))) return;

    if (what == "set element")
    {
        if (!set_elems.contains(t))
            throw std::runtime_error("set element: type '" + t + "' is not supported (supported: int, long, short, char, string)");
        return;
    }

    if (!(key ? keys : vals).contains(t))
        throw std::runtime_error(what + ": type '" + t + "' is not supported");
}

inline llvm::Value* emit_list_new(CodegenContext& ctx, const std::string& list_type)
{
    check_elem("list element", list_elem(list_type), false);
    auto& b = ctx.builder;
    llvm::Type* ptr = b.getInt8Ty()->getPointerTo();
    auto fn = ctx.module.getOrInsertFunction(
    "fab_list_new_" + list_sym(list_elem(list_type)),
        llvm::FunctionType::get(ptr, {}, false));
    llvm::Value* v = b.CreateCall(fn);
    ctx.value_types[v] = list_type;
    ctx.owned_values.insert(v);
    return v;
}

inline std::pair<std::string, std::string> dict_kv(const std::string& t)
{
    std::string in = t.substr(5, t.size() - 6);
    int depth = 0;
    for (size_t i = 0; i < in.size(); ++i)
    {
        if      (in[i] == '<') depth++;
        else if (in[i] == '>') depth--;
        else if (in[i] == ',' && depth == 0)
            return {in.substr(0, i), in.substr(i + 1)};
    }
    throw std::runtime_error("Bad dict type: " + t);
}

inline llvm::Value* emit_container_new(CodegenContext& ctx, const std::string& t)
{
    if (t.starts_with("list<")) return emit_list_new(ctx, t);
    if (t.starts_with("set<"))
    {
        std::string e = set_elem(t);
        check_elem("set element", e, false);
        auto& b = ctx.builder;
        auto fn = ctx.module.getOrInsertFunction(
            "fab_set_new_" + list_sym(e),
            llvm::FunctionType::get(b.getPtrTy(), {}, false));
        llvm::Value* r = b.CreateCall(fn);
        ctx.value_types[r] = t;
        ctx.owned_values.insert(r);
        return r;
    }

    auto [k, v] = dict_kv(t);
    check_elem("dict key", k, true); check_elem("dict value", v, false);
    auto& b = ctx.builder;
    auto fn = ctx.module.getOrInsertFunction(
    "fab_dict_new_" + k + "_" + dict_sym(v),
        llvm::FunctionType::get(b.getPtrTy(), {}, false));
    llvm::Value* r = b.CreateCall(fn);
    ctx.value_types[r] = t;
    ctx.owned_values.insert(r);
    return r;
}

inline bool emit_container_print(CodegenContext& ctx, llvm::Value* val, const std::string& t)
{
    auto& b = ctx.builder;
    std::string sym;
    if (t.starts_with("list<"))
    {
        std::string e = list_elem(t);
        if (is_struct(e))
            throw std::runtime_error("Cannot print list<" + e + ">: print the fields in a foreach loop");
        sym = "fab_list_print_" + list_sym(e);
    }
    else if (t.starts_with("set<"))
    {
        std::string e = set_elem(t);
        if (is_struct(e))
            throw std::runtime_error("Cannot print set<" + e + ">: print the fields in a foreach loop");
        sym = "fab_set_print_" + list_sym(e);
    }
    else if (t.starts_with("dict<"))
    {
        auto [k, v] = dict_kv(t);
        if (is_struct(v))
            throw std::runtime_error("Cannot print " + t + ": print the fields in a foreach loop");
        sym = "fab_dict_print_" + k + "_" + dict_sym(v);
    }
    else return false;

    auto fn = ctx.module.getOrInsertFunction(sym,
        llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false));
    b.CreateCall(fn, {val});
    return true;
}

inline bool class_is_a(CodegenContext& ctx, std::string from, const std::string& to_)
{
    std::string to = strip_type_const(to_);
    from = strip_type_const(from);
    if (to.empty()) return false;

    if (is_interface(to))
    {
        if (is_interface(from)) return interface_is_a(from, to);
        std::unordered_set<std::string> seen;
        while (!from.empty() && seen.insert(from).second)
        {
            auto it = ctx.classes.find(from);
            if (it != ctx.classes.end())
            {
                for (const auto& iface : it->second.interfaces)
                    if (interface_is_a(iface, to)) return true;
                from = it->second.parent;
            }
            else
            {
                auto ci = class_interfaces.find(from);
                if (ci != class_interfaces.end())
                    for (const auto& iface : ci->second)
                        if (interface_is_a(iface, to)) return true;
                from = class_parent.count(from) ? class_parent.at(from) : "";
            }
        }
        return false;
    }

    if (is_interface(from)) return false;
    while (!from.empty())
    {
        if (from == to) return true;
        auto it = ctx.classes.find(from);
        if (it != ctx.classes.end()) { from = it->second.parent; continue; }
        if (class_parent.count(from)) { from = class_parent.at(from); continue; }
        break;
    }
    return false;
}

inline bool can_access(CodegenContext& ctx, const std::string& owner,
                       bool is_public, bool is_protected)
{
    if (is_public) return true;
    if (ctx.current_class == owner) return true;
    return is_protected && class_is_a(ctx, ctx.current_class, owner);
}

inline int access_rank(bool is_public, bool is_protected)
{ return is_public ? 2 : is_protected ? 1 : 0; }

inline ClassInfo& get_class(CodegenContext& ctx, const std::string& n)
{
    auto it = ctx.classes.find(n);
    if (it == ctx.classes.end()) throw std::runtime_error("Unknown class '" + n + "'!");
    return it->second;
}

inline void emit_fail_if(CodegenContext& ctx, llvm::Value* cond, const std::string& msg)
{
    if (auto* c = llvm::dyn_cast<llvm::ConstantInt>(cond))
    {
        if (c->isZero()) return;
        warn(msg + " (this will always fail at runtime)");
    }

    auto& b = ctx.builder;
    llvm::Function* fn = b.GetInsertBlock()->getParent();
    auto* bad = llvm::BasicBlock::Create(ctx.context, "chk.bad", fn);
    auto* ok  = llvm::BasicBlock::Create(ctx.context, "chk.ok", fn);

    llvm::MDBuilder md(ctx.context);
    b.CreateCondBr(cond, bad, ok, md.createBranchWeights(1, 2000));

    b.SetInsertPoint(bad);
    std::string full = msg;
    if (g_cur_loc.valid() && g_cur_loc.file >= 0 && g_cur_loc.file < (int)g_sources.size())
        full += " (" + g_sources[g_cur_loc.file].path + ":" +
                std::to_string(g_cur_loc.line) + ":" + std::to_string(g_cur_loc.col) + ")";
    full += "\n";

    llvm::Value* errStream = nullptr;
#ifdef _WIN32
    auto iobFn = ctx.module.getOrInsertFunction("__acrt_iob_func",
        llvm::FunctionType::get(b.getPtrTy(), {b.getInt32Ty()}, false));
    if (auto* f = llvm::dyn_cast<llvm::Function>(iobFn.getCallee())) f->setDoesNotThrow();
    errStream = b.CreateCall(iobFn, {b.getInt32(2)});
#else
    auto* stderrGV = ctx.module.getOrInsertGlobal("stderr", b.getPtrTy());
    errStream = b.CreateLoad(b.getPtrTy(), stderrGV);
#endif
    auto fputsFn = ctx.module.getOrInsertFunction("fputs",
        llvm::FunctionType::get(b.getInt32Ty(), {b.getPtrTy(), b.getPtrTy()}, false));
    if (auto* f = llvm::dyn_cast<llvm::Function>(fputsFn.getCallee())) f->setDoesNotThrow();
    b.CreateCall(fputsFn, {b.CreateGlobalStringPtr(full), errStream});
    auto exitFn = ctx.module.getOrInsertFunction("exit",
        llvm::FunctionType::get(b.getVoidTy(), {b.getInt32Ty()}, false));
    if (auto* f = llvm::dyn_cast<llvm::Function>(exitFn.getCallee()))
    {
        f->setDoesNotReturn();
        f->addFnAttr(llvm::Attribute::Cold);
    }
    auto* c = b.CreateCall(exitFn, {b.getInt32(1)});
    c->setDoesNotReturn();
    c->addFnAttr(llvm::Attribute::Cold);
    b.CreateUnreachable();

    b.SetInsertPoint(ok);
}

inline void emit_list_bounds(CodegenContext& ctx, llvm::Value* list, llvm::Value* idx64)
{
    if (auto* ci = llvm::dyn_cast<llvm::ConstantInt>(idx64))
        if (ci->isNegative()) warn("Index out of range: negative index");

    auto& b = ctx.builder;
    llvm::Value* lenp = b.CreateGEP(b.getInt8Ty(), list, b.getInt64(8));
    llvm::Value* len  = b.CreateZExt(b.CreateLoad(b.getInt32Ty(), lenp), b.getInt64Ty());
    emit_fail_if(ctx, b.CreateICmpUGE(idx64, len), "Index out of range");
}

inline void emit_null_check(CodegenContext& ctx, llvm::Value* obj, const std::string& msg)
{
    emit_fail_if(ctx, ctx.builder.CreateIsNull(obj), msg);
}

inline llvm::Value* emit_virtual_call(CodegenContext& ctx, llvm::Value* self, const MethodInfo& mi,
                                      const std::vector<llvm::Value*>& cargs,
                                      bool check_null, const std::string& name)
{
    auto& b = ctx.builder;
    if (check_null) emit_null_check(ctx, self, "Null reference: method '" + name + "'");

    llvm::Value* vptr = b.CreateLoad(b.getPtrTy(), self);
    llvm::Value* fp   = b.CreateLoad(b.getPtrTy(),
                            b.CreateConstGEP1_32(b.getPtrTy(), vptr, mi.slot));
    llvm::FunctionType* ft = mi.fty ? mi.fty : mi.fn->getFunctionType();
    llvm::Value* r = b.CreateCall(ft, fp, cargs);
    if (mi.ret != "void") ctx.value_types[r] = mi.ret;
    note_owned_rc(ctx, r, mi.ret);
    return r;
}

inline llvm::Value* try_object_to_str(CodegenContext& ctx, llvm::Value* obj, const std::string& t)
{
    if ((!is_class(t) && !is_interface(t)) || is_struct(t)) return nullptr;

    std::string tkey = mangle_name("to_str", {});
    std::optional<MethodInfo> found;
    if (is_interface(t))
    {
        auto iit = ctx.interfaces.find(strip_type_const(t));
        if (iit != ctx.interfaces.end())
        {
            auto it = iit->second.methods.find(tkey);
            if (it != iit->second.methods.end()) found = it->second;
        }
    }
    else
    {
        auto& ci = get_class(ctx, t);
        auto it = ci.methods.find(tkey);
        if (it != ci.methods.end()) found = it->second;
    }
    if (!found) return nullptr;

    const MethodInfo& mi = *found;
    if (mi.ret != "string")
        throw std::runtime_error("'" + t + ".to_str()' must return string, not '" + mi.ret + "'");
    if (!mi.is_public)
        throw std::runtime_error("'" + t + ".to_str()' must be public to be used in output and f-strings");

    auto& b = ctx.builder;
    llvm::Function* fn = b.GetInsertBlock()->getParent();
    auto* callBB = llvm::BasicBlock::Create(ctx.context, "tostr.call", fn);
    auto* nullBB = llvm::BasicBlock::Create(ctx.context, "tostr.null", fn);
    auto* endBB  = llvm::BasicBlock::Create(ctx.context, "tostr.end",  fn);
    b.CreateCondBr(b.CreateIsNull(obj), nullBB, callBB);

    b.SetInsertPoint(callBB);
    llvm::Value* s = emit_virtual_call(ctx, obj, mi, {obj}, false, "to_str");
    callBB = b.GetInsertBlock();
    b.CreateBr(endBB);

    b.SetInsertPoint(nullBB);
    llvm::Value* n = b.CreateGlobalStringPtr("null");
    b.CreateBr(endBB);

    b.SetInsertPoint(endBB);
    auto* phi = b.CreatePHI(b.getPtrTy(), 2, "tostr");
    phi->addIncoming(s, callBB);
    phi->addIncoming(n, nullBB);
    ctx.value_types[phi] = "string";
    return phi;
}

inline llvm::Value* emit_field_ptr(CodegenContext& ctx, llvm::Value* obj, const std::string& cls,
                                   const std::string& field, std::string& type_out, bool nonnull = false)
{
    auto& ci = get_class(ctx, cls);
    int i = ci.field_index(field);
    if (i < 0)
        throw std::runtime_error("Class '" + cls + "' has no field '" + field + "'!");
    auto& fi = ci.fields[i];
    if (!can_access(ctx, fi.owner, fi.is_public, fi.is_protected))
        throw std::runtime_error("Field '" + field + "' of class '" + fi.owner + "' is "
                                 + (fi.is_protected ? "protected" : "private") + "!");

    type_out = ci.fields[i].type;
    if (!nonnull) emit_null_check(ctx, obj, "Null reference: field '" + field + "' of " + cls);
    return ctx.builder.CreateStructGEP(ci.st, obj, i + ci.off, field);
}

inline llvm::Value* emit_this_field_ptr(CodegenContext& ctx, const std::string& name, std::string& ftype)
{
    auto self = ctx.variables.find("this");
    if (self == ctx.variables.end()) return nullptr;

    const std::string& cls = ctx.var_types["this"];
    if (get_class(ctx, cls).field_index(name) < 0) return nullptr;

    llvm::Value* obj = ctx.builder.CreateLoad(ctx.builder.getPtrTy(), self->second);
    return emit_field_ptr(ctx, obj, cls, name, ftype, true);
}

inline void emit_free_container(CodegenContext& ctx, llvm::Value* v, const std::string& t)
{
    auto& b = ctx.builder;
    std::string sym;
    if (t.starts_with("list<"))
        sym = "fab_list_free_" + list_sym(list_elem(t));
    else if (t.starts_with("set<"))
        sym = "fab_set_free_" + list_sym(set_elem(t));
    else
    {
        auto [k, val] = dict_kv(t);
        sym = is_struct(val) ? "fab_sdict_free_" + k
                             : "fab_dict_free_" + k + "_" + dict_sym(val);
    }
    auto fn = ctx.module.getOrInsertFunction(sym,
        llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false));
    b.CreateCall(fn, {v});
}

inline llvm::Type* type_to_llvm(std::string type, llvm::IRBuilder<>& builder)
{
    type = strip_type_const(type);
    if (is_reference(type))
    {
        type_to_llvm(referent(type), builder);   // validate the referent type
        return builder.getPtrTy();
    }
    if (is_pointer(type))
    {
        type_to_llvm(pointee(type), builder);   // validate the pointee type
        return builder.getPtrTy();
    }
    if (is_unsigned(type)) return type_to_llvm(signed_of(type), builder);
    if (type == "void")     return builder.getVoidTy();
    if (type == "int")      return builder.getInt32Ty();
    if (type == "short")    return builder.getInt16Ty();
    if (type == "long")     return builder.getInt64Ty();
    if (type == "char")     return builder.getInt8Ty();
    if (type == "double")   return builder.getDoubleTy();
    if (type == "float")    return builder.getFloatTy();
    if (type == "bool")     return builder.getInt1Ty();
    if (type == "string")   return builder.getInt8Ty()->getPointerTo();
    if (type == "ldouble")  return llvm::Type::getX86_FP80Ty(builder.getContext());
    if (is_container(type)) return builder.getPtrTy();
    if (is_enum(type))      return builder.getInt32Ty();
    if (is_struct(type))
    {
        auto* st = llvm::StructType::getTypeByName(builder.getContext(), type);
        if (!st) throw std::runtime_error("Struct '" + type + "' is used before its definition");
        return st;
    }
    if (is_class(type) || is_interface(type)) return builder.getPtrTy();
    if (is_lib_type(type))  return builder.getPtrTy();

    throw std::runtime_error("Unknown type for codegen: " + type);
}

inline std::string llvm_to_type(llvm::Type* t)
{
    if (t->isVoidTy())                 return "void";
    if (t->isIntegerTy(1))      return "bool";
    if (t->isIntegerTy(8))      return "char";
    if (t->isIntegerTy(16))     return "short";
    if (t->isIntegerTy(32))     return "int";
    if (t->isIntegerTy(64))     return "long";
    if (t->isFloatTy())                return "float";
    if (t->isDoubleTy())               return "double";
    if (t->isX86_FP80Ty())             return "ldouble";
    if (t->isPointerTy())              return "string";
    if (t->isStructTy()) return t->getStructName().str();

    throw std::runtime_error("Cannot demangle llvm type for overload resolution!");
}

inline llvm::Value* emit_struct_default(CodegenContext& ctx, const std::string& name)
{
    auto& b = ctx.builder;
    auto& ci = get_class(ctx, name);
    llvm::Value* v = llvm::Constant::getNullValue(ci.st);

    for (size_t i = 0; i < ci.fields.size(); ++i)
    {
        auto& f = ci.fields[i];
        llvm::Value* init = nullptr;

        if (f.init && !f.init->is_null_literal())
            init = coerceToType(f.init->codegen_expected(ctx, f.type), type_to_llvm(f.type, b), b);
        else if (is_struct(f.type)) init = emit_struct_default(ctx, f.type);
        else if (f.type == "string") init = b.CreateGlobalStringPtr("");

        if (init)
        {
            if (is_rc_type(f.type))
            {
                if (!claim_fresh(ctx, init)) emit_retain(ctx, init);
            }
            v = b.CreateInsertValue(v, init, {(unsigned)i});
        }
    }
    ctx.value_types[v] = name;
    return v;
}

inline llvm::Value* emit_object_alloc(CodegenContext& ctx, const std::string& cls)
{
    auto& b = ctx.builder;
    auto& cl = get_class(ctx, cls);
    if (cl.is_abstract)
        throw std::runtime_error("Cannot instantiate abstract class '" + cls + "'");

    auto* nullp = llvm::ConstantPointerNull::get(b.getPtrTy());
    auto* size = b.CreatePtrToInt(b.CreateGEP(cl.st, nullp, {b.getInt32(1)}), b.getInt64Ty());

    auto allocFn = ctx.module.getOrInsertFunction("fab_obj_alloc",
        llvm::FunctionType::get(b.getPtrTy(), {b.getInt64Ty()}, false));
    llvm::Value* obj = b.CreateCall(allocFn, {size});
    ctx.value_types[obj] = cls;
    ctx.owned_values.insert(obj);
    b.CreateStore(cl.vtable, b.CreateStructGEP(cl.st, obj, 0));
    b.CreateStore(b.getInt64(1), b.CreateStructGEP(cl.st, obj, 1));

    if (cl.needs_init) b.CreateCall(cl.init, {obj});
    return obj;
}

inline void emit_default_ctor(CodegenContext& ctx, const std::string& cls, llvm::Value* obj);

inline llvm::Value* emit_stdlib_const(CodegenContext& ctx, const StdlibVarInfo& v)
{
    auto& b = ctx.builder;
    llvm::Type* t = type_to_llvm(v.type, b);
    std::string s = v.value;

    if (v.type == "string" || v.type == "char")
    {
        if (s.size() >= 2 && (s.front() == '"' || s.front() == '\''))
            s = s.substr(1, s.size() - 2);

        std::string text;
        for (size_t i = 0; i < s.size(); ++i)
        {
            if (s[i] == '\\' && i + 1 < s.size())
            {
                char c = s[++i];
                text.push_back(c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c);
            }
            else text.push_back(s[i]);
        }

        if (v.type == "string") return b.CreateGlobalStringPtr(text);
        return llvm::ConstantInt::get(t, text.empty() ? 0 : (unsigned char)text[0]);
    }
    if (v.type == "bool")
        return b.getInt1(s == "true" || s == "1");
    if (t->isFloatingPointTy())
        return llvm::ConstantFP::get(t, llvm::StringRef(s));
    if (t->isIntegerTy())
        return is_unsigned(v.type)
            ? llvm::ConstantInt::get(t, std::stoull(s), false)
            : llvm::ConstantInt::get(t, std::stoll(s), true);

    throw std::runtime_error("Unsupported library const type: " + v.type);
}

inline llvm::AllocaInst* entry_alloca(llvm::IRBuilder<>& b, llvm::Type* t, const std::string& name)
{
    llvm::Function* fn = b.GetInsertBlock()->getParent();
    llvm::IRBuilder<> tmp(&fn->getEntryBlock(), fn->getEntryBlock().begin());
    return tmp.CreateAlloca(t, nullptr, name);
}

inline llvm::GlobalVariable* stdlib_global(CodegenContext& ctx, const StdlibVarInfo& v)
{
    llvm::Type* t = type_to_llvm(v.type, ctx.builder);
    return llvm::cast<llvm::GlobalVariable>(ctx.module.getOrInsertGlobal(v.symbol, t));
}

inline std::string type_of(CodegenContext& ctx, llvm::Value* v)
{
    auto it = ctx.value_types.find(v);
    if (it != ctx.value_types.end()) return it->second;
    return llvm_to_type(v->getType());
}

// Runtime type check for reference values (classes, interfaces and native wrappers).
// Reads type_id from vtable[1]; never dereferences a null reference. When null_ok is
// true, null satisfies the check (used by cast<T>, where null is a valid result).
inline llvm::Value* emit_ref_is_instance(CodegenContext& ctx, llvm::Value* obj,
                                         std::string target, bool null_ok)
{
    auto& b = ctx.builder;
    target = strip_type_const(target);
    if (llvm::isa<llvm::ConstantPointerNull>(obj)) return b.getInt1(null_ok);

    llvm::Function* fn = b.GetInsertBlock()->getParent();
    auto* nonnullBB = llvm::BasicBlock::Create(ctx.context, "is.nonnull", fn);
    auto* nullBB    = llvm::BasicBlock::Create(ctx.context, "is.null", fn);
    auto* endBB     = llvm::BasicBlock::Create(ctx.context, "is.end", fn);

    b.CreateCondBr(b.CreateIsNull(obj), nullBB, nonnullBB);

    b.SetInsertPoint(nonnullBB);
    std::vector<uint64_t> ids;
    if (is_interface(target) || (is_class(target) && !is_struct(target)))
    {
        for (auto& [cname, ci] : ctx.classes)
            if (!ci.is_struct && ci.type_id && class_is_a(ctx, cname, target))
                ids.push_back(ci.type_id);
        for (auto& [k, nw] : ctx.native_wraps)
            for (const auto& nw_if : nw.ifaces)
                if (interface_is_a(nw_if, target)) { ids.push_back(nw.type_id); break; }
    }
    else if (is_lib_type(target))
    {
        for (auto& [k, nw] : ctx.native_wraps)
            if (lib_is_a(nw.lib_type, target)) ids.push_back(nw.type_id);
    }

    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());

    llvm::Value* cond = nullptr;
    if (!ids.empty())
    {
        llvm::Value* vptr = b.CreateLoad(b.getPtrTy(), obj);
        llvm::Value* tidp = b.CreateLoad(b.getPtrTy(), b.CreateConstGEP1_32(b.getPtrTy(), vptr, 1));
        for (uint64_t id : ids)
        {
            auto* tid = llvm::ConstantExpr::getIntToPtr(llvm::ConstantInt::get(b.getInt64Ty(), id), b.getPtrTy());
            llvm::Value* c = b.CreateICmpEQ(tidp, tid);
            cond = cond ? b.CreateOr(cond, c) : c;
        }
    }
    if (!cond) cond = b.getInt1(false);
    llvm::BasicBlock* nonnullEnd = b.GetInsertBlock();
    b.CreateBr(endBB);

    b.SetInsertPoint(nullBB);
    b.CreateBr(endBB);

    b.SetInsertPoint(endBB);
    auto* phi = b.CreatePHI(b.getInt1Ty(), 2, "is.res");
    phi->addIncoming(b.getInt1(null_ok), nullBB);
    phi->addIncoming(cond, nonnullEnd);
    return phi;
}

// If a native library handle value is assigned/passed to an interface it implements
// (per 'implements' manifest entries), box it into a small FAB RC wrapper object whose
// vtable contains the interface method thunks and whose destructor frees the handle.
inline llvm::Value* wrap_native_if_needed(CodegenContext& ctx, llvm::Value* v,
                                          const std::string& target,
                                          const Expression* orig = nullptr)
{
    if (!is_interface(target) || !v || llvm::isa<llvm::ConstantPointerNull>(v)) return v;
    std::string st = strip_type_const(type_of(ctx, v));
    if (!is_lib_type(st)) return v;

    std::string nw_key;
    std::string tg = strip_type_const(target);
    for (std::string p = st; !p.empty(); )
    {
        auto wit = ctx.native_wraps.find(p);
        if (wit != ctx.native_wraps.end())
        {
            for (const auto& nw_if : wit->second.ifaces)
                if (interface_is_a(nw_if, tg)) { nw_key = p; break; }
            if (!nw_key.empty()) break;
        }
        auto it = lib_types.find(p);
        if (it == lib_types.end()) break;
        p = it->second.parent;
    }
    if (nw_key.empty()) return v;

    auto& nw = ctx.native_wraps.at(nw_key);
    auto& b = ctx.builder;
    auto* nullp = llvm::ConstantPointerNull::get(b.getPtrTy());
    auto* size = b.CreatePtrToInt(b.CreateGEP(nw.st, nullp, {b.getInt32(1)}), b.getInt64Ty());
    auto allocFn = ctx.module.getOrInsertFunction("fab_obj_alloc",
        llvm::FunctionType::get(b.getPtrTy(), {b.getInt64Ty()}, false));
    llvm::Value* w = b.CreateCall(allocFn, {size});
    b.CreateStore(nw.vtable, b.CreateStructGEP(nw.st, w, 0));
    b.CreateStore(b.getInt64(1), b.CreateStructGEP(nw.st, w, 1));
    b.CreateStore(v, b.CreateStructGEP(nw.st, w, 2));

    // Transfer ownership of the native handle from the source to the wrapper.
    claim_fresh(ctx, v);
    ctx.owned_values.erase(v);
    if (orig)
    {
        std::string n = orig->var_name();
        if (!n.empty())
        {
            auto vo = ctx.var_owned.find(n);
            if (vo != ctx.var_owned.end())
                b.CreateStore(b.getFalse(), vo->second)->setVolatile(ctx.volatile_locals || !ctx.try_collectors.empty());
        }
    }

    ctx.value_types[w] = strip_type_const(target);
    ctx.owned_values.insert(w);
    track_rc_temp(ctx, w, target);
    return w;
}

inline llvm::Value* emit_enum_to_str(CodegenContext& ctx, llvm::Value* v, const std::string& en)
{
    auto& b = ctx.builder;
    auto& info = enum_table.at(en);
    v = coerceToType(v, b.getInt32Ty(), b);

    llvm::Value* r = b.CreateGlobalStringPtr("<?>");
    for (size_t i = info.names.size(); i-- > 0; )
        r = b.CreateSelect(b.CreateICmpEQ(v, b.getInt32((uint32_t)info.values[i])),
                           b.CreateGlobalStringPtr(info.names[i]), r);
    return tag(ctx, r, "string");
}

inline void check_enum_assign(CodegenContext& ctx, llvm::Value* v, const std::string& target)
{
    std::string src = type_of(ctx, v);
    if ((is_enum(src) || is_enum(target)) && src != target)
        throw std::runtime_error("Cannot convert '" + src + "' to '" + target
                                 + "': use cast<" + target + ">(...)");
}

inline void check_class_assign(CodegenContext& ctx, llvm::Value* v, const std::string& target)
{
    std::string tg = strip_type_const(target);
    if (!is_class(tg) && !is_interface(tg)) return;
    if (llvm::isa<llvm::ConstantPointerNull>(v)) return;
    std::string src = strip_type_const(type_of(ctx, v));

    if (is_interface(tg))
    {
        if (is_interface(src) && interface_is_a(src, tg)) return;
        if (is_class(src) && !is_struct(src) && class_is_a(ctx, src, tg)) return;

        std::string msg = "Cannot convert '" + src + "' to '" + target + "'";
        if (is_interface(src) && interface_is_a(tg, src))
            msg += " (implicit downcast is not allowed, use cast<" + target + ">(...))";
        throw std::runtime_error(msg);
    }

    if (is_class(src) && !is_struct(src) && class_distance(src, tg) >= 0) return;

    std::string msg = "Cannot convert '" + src + "' to '" + target + "'";
    if (class_distance(tg, src) > 0)
        msg += ": '" + target + "' is derived from '" + src + "' (implicit downcast is not allowed)";
    throw std::runtime_error(msg);
}

inline void check_ptr_const_assign(CodegenContext& ctx, llvm::Value* v, const std::string& target)
{
    if (!is_pointer(target)) return;
    std::string src = type_of(ctx, v);
    if (!is_pointer(src)) return;
    if (is_const_pointee(src) && !is_const_pointee(target))
        throw std::runtime_error("Cannot convert '" + src + "' to '" + target
                                 + "': it would discard const");
}

inline bool has_callable(const std::unordered_map<std::string, MethodInfo>& table,
                         const std::string& name, size_t argc, bool named)
{
    for (auto& [key, mi] : table)
    {
        if (!key.starts_with(name + "#")) continue;
        if (named) return true;
        if (mi.args.size() < argc) continue;
        bool ok = true;
        for (size_t i = argc; i < mi.args.size() && ok; ++i)
            ok = i < mi.defaults.size() && mi.defaults[i];
        if (ok) return true;
    }
    return false;
}

inline llvm::Value* emit_base(CodegenContext& ctx, const Expression& e, std::string& type)
{
    auto& b = ctx.builder;
    if (llvm::Value* a = e.codegen_addr(ctx, type))
    {
        if (is_struct(type)) return a;
        auto* v = b.CreateLoad(type_to_llvm(type, b), a);
        v->setVolatile(ctx.volatile_locals);
        ctx.value_types[v] = type;
        return v;
    }
    llvm::Value* v = e.codegen(ctx);
    type = type_of(ctx, v);
    if (is_struct(type))
    {
        auto* tmp = entry_alloca(b, v->getType(), "struct.tmp");
        b.CreateStore(v, tmp);
        return tmp;
    }
    return v;
}

inline void emit_free_lib(CodegenContext& ctx, llvm::Value* v, const std::string& t)
{
    std::string sym = lib_free_symbol(t);
    if (sym.empty())
        throw std::runtime_error("Type '" + t + "' cannot be deleted!");

    auto& b = ctx.builder;
    auto fn = ctx.module.getOrInsertFunction(sym,
        llvm::FunctionType::get(b.getVoidTy(), {b.getPtrTy()}, false));
    b.CreateCall(fn, {v});
}

inline bool is_raw_ptr_type(const std::string& t)
{
    return is_pointer(t) && !is_rc_type(pointee(t));
}

inline bool is_raii_type(const std::string& t)
{
    if (is_struct(t)) return false;
    // Raw pointers (new T / &x) are tracked with an ownership flag so owned
    // heap pointers are freed automatically and invalid frees are diagnosed.
    if (is_raw_ptr_type(t)) return true;
    return is_class(t) || is_interface(t) || is_container(t) || (is_lib_type(t) && !lib_free_symbol(t).empty());
}

inline void emit_ptr_delete_checked(CodegenContext& ctx, llvm::Value* v, const std::string& msg)
{
    auto& b = ctx.builder;
    auto fn = ctx.module.getOrInsertFunction("fab_ptr_delete",
        llvm::FunctionType::get(b.getInt32Ty(), {b.getPtrTy()}, false));
    if (auto* f = llvm::dyn_cast<llvm::Function>(fn.getCallee())) f->setDoesNotThrow();
    auto* r = b.CreateCall(fn, {v});
    emit_fail_if(ctx, b.CreateICmpEQ(r, b.getInt32(0)), msg);
}

inline void emit_destroy_value(CodegenContext& ctx, llvm::Value* v, const std::string& type)
{
    auto& b = ctx.builder;
    if (is_container(type))
        emit_free_container(ctx, v, type);
    else if (is_lib_type(type))
        emit_free_lib(ctx, v, type);
    else if ((is_class(type) || is_interface(type)) && !is_struct(type))
        emit_release(ctx, v);
    else if (is_pointer(type))
        emit_ptr_delete_checked(ctx, v, "Invalid delete: pointer is not an owned heap pointer (or was already deleted)");
}

inline llvm::Type* pointee_llvm(CodegenContext& ctx, const std::string& t)
{
    if (!is_pointer(t))
        throw std::runtime_error("Type '" + t + "' is not a pointer");
    std::string pt = strip_type_const(pointee(t));
    if (pt == "void")
        throw std::runtime_error("Arithmetic on 'void*' is not allowed: its pointed-to type is unknown");
    return type_to_llvm(pt, ctx.builder);
}

// Shared GEP helper for pointer arithmetic and indexing. The index is always
// scaled by the pointed-to type; no bounds checks are performed because raw
// pointers may point into buffers of unknown length.
inline llvm::Value* emit_ptr_gep(CodegenContext& ctx, llvm::Value* ptr,
                                 const std::string& ptr_type, llvm::Value* idx,
                                 const char* name)
{
    emit_null_check(ctx, ptr, "Null pointer dereference");
    llvm::Type* et = pointee_llvm(ctx, ptr_type);
    llvm::Value* i64 = coerceToType(idx, ctx.builder.getInt64Ty(), ctx.builder);
    return ctx.builder.CreateGEP(et, ptr, i64, name);
}

inline llvm::AllocaInst* raii_entry_init(CodegenContext& ctx, llvm::Type* ty,
                                         const std::string& name, llvm::Constant* init)
{
    llvm::Function* fn = ctx.builder.GetInsertBlock()->getParent();
    auto& entry = fn->getEntryBlock();
    llvm::IRBuilder<> tmp(&entry, entry.begin());
    auto* a = tmp.CreateAlloca(ty, nullptr, name);
    if (auto* next = a->getNextNode()) tmp.SetInsertPoint(next);
    else                               tmp.SetInsertPoint(&entry);
    tmp.CreateStore(init, a);
    return a;
}

inline void emit_raii_cleanup_var(CodegenContext& ctx, const ScopeVar& sv, llvm::Value* keep = nullptr)
{
    auto& b = ctx.builder;
    if (b.GetInsertBlock()->getTerminator()) return;

    bool vol = ctx.volatile_locals || !ctx.try_collectors.empty();
    auto* is_own = b.CreateLoad(b.getInt1Ty(), sv.owned);
    is_own->setVolatile(vol);
    auto* val = b.CreateLoad(b.getPtrTy(), sv.slot);
    val->setVolatile(vol);

    llvm::Value* cond = b.CreateAnd(is_own, b.CreateIsNotNull(val));
    if (keep && keep->getType()->isPointerTy() && !is_rc_type(sv.type))
        cond = b.CreateAnd(cond, b.CreateICmpNE(val, keep));

    llvm::Function* fn = b.GetInsertBlock()->getParent();
    auto* dropBB = llvm::BasicBlock::Create(ctx.context, "raii.drop", fn);
    auto* nextBB = llvm::BasicBlock::Create(ctx.context, "raii.next", fn);
    b.CreateCondBr(cond, dropBB, nextBB);

    b.SetInsertPoint(dropBB);
    b.CreateStore(b.getFalse(), sv.owned)->setVolatile(vol);
    b.CreateStore(llvm::ConstantPointerNull::get(b.getPtrTy()), sv.slot)->setVolatile(vol);
    emit_destroy_value(ctx, val, sv.type);
    if (!b.GetInsertBlock()->getTerminator())
        b.CreateBr(nextBB);

    b.SetInsertPoint(nextBB);
}

inline void release_temps(CodegenContext& ctx, size_t mark)
{
    if (!ctx.builder.GetInsertBlock()) { ctx.temps.resize(mark); return; }
    while (ctx.temps.size() > mark)
    {
        ScopeVar sv = ctx.temps.back();
        ctx.temps.pop_back();
        emit_raii_cleanup_var(ctx, sv);
    }
}

inline void raii_push_scope(CodegenContext& ctx)
{
    ctx.scopes.emplace_back();
}

inline void adopt_fresh(CodegenContext& ctx, llvm::Value* v, const std::string& type);

inline void raii_register(CodegenContext& ctx, llvm::AllocaInst* slot,
                          llvm::AllocaInst* owned, const std::string& type)
{
    ScopeVar sv{slot, owned, type};
    if (!ctx.scopes.empty()) ctx.scopes.back().push_back(sv);
    for (auto* col : ctx.try_collectors) col->push_back(sv);
}

inline void adopt_fresh(CodegenContext& ctx, llvm::Value* v, const std::string& type)
{
    ctx.owned_values.insert(v);
    // Track temporaries that need cleanup (RC objects and owning raw pointers).
    // Non-pointer RAII types (containers/lib handles) are handled by statement
    // codegen paths that create explicit slots; raw pointers need temp tracking
    // so `new T(...)` as an expression doesn't leak.
    if (!(is_rc_type(type) || is_raw_ptr_type(type))) return;
    auto& b = ctx.builder;
    bool vol = ctx.volatile_locals || !ctx.try_collectors.empty();
    auto* slot = raii_entry_init(ctx, b.getPtrTy(), "tmp", llvm::ConstantPointerNull::get(b.getPtrTy()));
    auto* own  = raii_entry_init(ctx, b.getInt1Ty(), "tmp.own", b.getFalse());
    b.CreateStore(v, slot)->setVolatile(vol);
    b.CreateStore(b.getTrue(), own)->setVolatile(vol);
    raii_register(ctx, slot, own, type);
    ctx.temps.push_back({slot, own, type});
    ctx.temp_flags[v] = own;
}

inline void track_rc_temp(CodegenContext& ctx, llvm::Value* v, const std::string& type)
{
    // Only RC class/interface objects get automatic temp ownership. Raw pointers
    // (T*) are not claimed by VarDecl and must not be temp-tracked, or we'd
    // double-release with the variable's own slot. Lib/container handles keep
    // their explicit codegen-managed RAII paths.
    if (!v || llvm::isa<llvm::Constant>(v) || !is_rc_type(type)) return;
    ctx.owned_values.insert(v);
    if (ctx.temp_flags.contains(v)) return;
    auto* bb = ctx.builder.GetInsertBlock();
    if (!bb || bb->getTerminator()) return;
    adopt_fresh(ctx, v, type);
}

inline void note_owned_rc(CodegenContext& ctx, llvm::Value* v, const std::string& type)
{
    if (!v || !is_rc_type(type)) return;
    ctx.owned_values.insert(v);
    track_rc_temp(ctx, v, type);
}

inline void raii_cleanup_list(CodegenContext& ctx, const std::vector<ScopeVar>& vars,
                              llvm::Value* keep = nullptr)
{
    for (size_t i = vars.size(); i-- > 0; )
        emit_raii_cleanup_var(ctx, vars[i], keep);
}

inline void raii_pop_scope(CodegenContext& ctx, llvm::Value* keep = nullptr)
{
    if (ctx.scopes.empty()) return;
    auto vars = std::move(ctx.scopes.back());
    ctx.scopes.pop_back();
    raii_cleanup_list(ctx, vars, keep);
}

inline int raii_slot_depth(const CodegenContext& ctx, llvm::AllocaInst* slot)
{
    for (size_t s = ctx.scopes.size(); s-- > 0; )
        for (const auto& sv : ctx.scopes[s])
            if (sv.slot == slot) return (int)s;
    return -1;
}

inline void raii_release_var(CodegenContext& ctx, const std::string& name)
{
    auto it = ctx.var_owned.find(name);
    if (it == ctx.var_owned.end()) return;
    bool vol = ctx.volatile_locals || !ctx.try_collectors.empty();
    ctx.builder.CreateStore(ctx.builder.getFalse(), it->second)->setVolatile(vol);
}

inline void raii_release_expr(CodegenContext& ctx, const Expression& e)
{
    std::string n = e.var_name();
    if (n.empty()) return;
    auto t = ctx.var_types.find(n);
    if (t != ctx.var_types.end() && is_rc_type(t->second)) return;
    raii_release_var(ctx, n);
}

inline std::vector<std::string> ns_candidates(CodegenContext& ctx, const std::string& name)
{
    std::vector<std::string> out;
    std::string ns = ctx.current_ns;
    while (!ns.empty())
    {
        out.push_back(ns + "::" + name);
        auto p = ns.rfind("::");
        ns = (p == std::string::npos) ? "" : ns.substr(0, p);
    }
    for (auto& u : ctx.usings[ctx.current_file]) out.push_back(u + "::" + name);
    out.push_back(name);
    return out;
}
inline GlobalInfo* find_global(CodegenContext& ctx, const std::string& name)
{
    for (auto& q : ns_candidates(ctx, name))
    {
        auto it = ctx.globals.find(ctx.current_file + "::" + q);
        if (it != ctx.globals.end()) return &it->second;
        it = ctx.globals.find(q);
        if (it != ctx.globals.end()) return &it->second;
    }
    return nullptr;
}

class AssigementStatement : public Statement
{
private:
    std::string type, name;
    std::unique_ptr<Expression> expression;
    bool is_const;

    bool is_global = false, is_static = false;
public:
    bool is_declaration() const { return !type.empty(); }
    void make_global(bool st) { is_global = true; is_static = st; }

private:
    llvm::Value* init_value(CodegenContext& ctx, const std::string& t, llvm::Type* lt) const
    {
        auto& b = ctx.builder;
        if (is_struct(t) && (!expression || expression->is_null_literal()))
            return emit_struct_default(ctx, t);
        if (!expression && is_class(t) && !is_interface(t))
        {
            llvm::Value* obj = emit_object_alloc(ctx, t);
            emit_default_ctor(ctx, t, obj);
            return obj;
        }
        if (!expression) return llvm::Constant::getNullValue(lt);
        if (expression->is_null_literal())
            return is_container(t) ? emit_container_new(ctx, t) : llvm::Constant::getNullValue(lt);
        llvm::Value* v = expression->codegen_expected(ctx, t);
        v = wrap_native_if_needed(ctx, v, t, expression.get());
        check_class_assign(ctx, v, t);
        return coerceToType(v, lt, b);
    }

    void codegen_global(CodegenContext& ctx) const
    {
        std::string qn  = ctx.current_ns.empty() ? name : ctx.current_ns + "::" + name;
        std::string key = is_static ? ctx.current_file + "::" + qn : qn;
        if (ctx.globals.contains(key)) throw std::runtime_error("Global '" + qn + "' is already defined!");

        auto& b = ctx.builder;
        if (type == "void") throw std::runtime_error("Cannot declare a variable of type 'void'!");
        if (is_reference(type))
            throw std::runtime_error("Global references are not supported yet!");
        std::string other = is_static ? qn : ctx.current_file + "::" + qn;
        if (ctx.globals.contains(other))
            throw std::runtime_error("Global '" + qn + "' is already defined (as "
                                     + std::string(is_static ? "non-static" : "static") + ")!");

        llvm::BasicBlock* saved = b.GetInsertBlock();
        if (!saved) b.SetInsertPoint(ctx.init_tail);

        std::string real = type;
        llvm::Value* val;
        if (type == "auto")
        {
            if (!expression || expression->is_null_literal())
                throw std::runtime_error("'auto' needs an initializer: auto x = ...;");
            val  = expression->codegen(ctx);
            real = type_of(ctx, val);
        }
        else
            val = init_value(ctx, type, type_to_llvm(type, b));

        check_ptr_const_assign(ctx, val, real);
        if (is_rc_type(real) && !llvm::isa<llvm::Constant>(val))
        {
            if (!claim_fresh(ctx, val)) emit_retain(ctx, val);
        }
        llvm::Type* lt = type_to_llvm(real, b);
        auto* gv = new llvm::GlobalVariable(ctx.module, lt, false, llvm::GlobalValue::InternalLinkage, llvm::Constant::getNullValue(lt), qn);


        if (auto* c = llvm::dyn_cast<llvm::Constant>(val))
        {
            gv->setInitializer(c);
            gv->setConstant(is_const);
        }
        else
            b.CreateStore(val, gv);

        ctx.globals[key] = {gv, real, is_const, is_static};

        if (!saved) { ctx.init_tail = b.GetInsertBlock(); b.ClearInsertionPoint(); }
    }
public:
    explicit AssigementStatement(std::string type, std::string name, std::unique_ptr<Expression> expr, bool is_const = false)
    : type(std::move(type)), name(std::move(name)), expression(std::move(expr)), is_const(is_const) {}

    void codegen(CodegenContext &context) const override
    {
        if (type == "void")
            throw std::runtime_error("Cannot declare a variable of type 'void'!");

        if (is_global && !type.empty()) { codegen_global(context); return; }

        bool vol = context.volatile_locals || !context.try_collectors.empty();

        if (type == "auto")
        {
            if (!expression || expression->is_null_literal())
                throw std::runtime_error("'auto' needs an initializer: auto x = ...;");

            llvm::Value* val = expression->codegen(context);
            std::string real = type_of(context, val);
            auto& b = context.builder;

            llvm::AllocaInst* alloc;
            if (is_raii_type(real))
            {
                alloc = raii_entry_init(context, b.getPtrTy(), name, llvm::ConstantPointerNull::get(b.getPtrTy()));
                auto* own = raii_entry_init(context, b.getInt1Ty(), name + ".own", b.getFalse());
                bool fresh = claim_fresh(context, val);
                if (is_rc_type(real) && !fresh) emit_retain(context, val);
                b.CreateStore(val, alloc)->setVolatile(vol);
                bool owns = is_rc_type(real) || fresh || context.owned_values.contains(val);
                // For raw pointers, only values produced by `new` (marked owned) are
                // deletable. Addresses like &x are stored but not owned.
                b.CreateStore(b.getInt1(owns), own)->setVolatile(vol);
                context.var_owned[name] = own;
                raii_register(context, alloc, own, real);
            }
            else
            {
                alloc = entry_alloca(b, type_to_llvm(real, b), name);
                b.CreateStore(val, alloc)->setVolatile(context.volatile_locals);
                context.var_owned.erase(name);
            }

            context.variables[name] = alloc;
            context.var_types[name] = real;
            if (is_const) context.const_vars.insert(name);
            return;
        }

        if (type.empty())
        {
            if (context.const_vars.contains(name))
                throw std::runtime_error("Cannot assign to const variable '" + name + "'!");

            auto it = context.variables.find(name);
            if (it == context.variables.end())
            {
                std::string ft;
                if (auto* p = emit_this_field_ptr(context, name, ft))
                {
                    llvm::Type* lt = type_to_llvm(ft, context.builder);
                    llvm::Value* val = expression->is_null_literal()
                        ? (is_container(ft) ? emit_container_new(context, ft)
                                            : llvm::Constant::getNullValue(lt))
                        : expression->codegen_expected(context, ft);
                    val = wrap_native_if_needed(context, val, ft, expression.get());
                    if (!expression->is_null_literal()) check_class_assign(context, val, ft);
                    if (is_rc_type(ft))
                    {
                        emit_store_ref(context, p, coerceToType(val, lt, context.builder));
                        return;
                    }
                    raii_release_expr(context, *expression);
                    context.builder.CreateStore(coerceToType(val, lt, context.builder), p);
                    return;
                }
                if (auto* g = find_global(context, name))
                {
                    if (g->is_const) throw std::runtime_error("Cannot assign to const variable '" + name + "'!");
                    llvm::Value* val = expression->is_null_literal()
                        ? llvm::Constant::getNullValue(g->gv->getValueType())
                        : expression->codegen_expected(context, g->type);
                    val = wrap_native_if_needed(context, val, g->type, expression.get());
                    if (!expression->is_null_literal()) check_class_assign(context, val, g->type);
                    if (is_rc_type(g->type))
                    {
                        emit_store_ref(context, g->gv, coerceToType(val, g->gv->getValueType(), context.builder));
                        return;
                    }
                    raii_release_expr(context, *expression);
                    context.builder.CreateStore(coerceToType(val, g->gv->getValueType(), context.builder), g->gv);
                    return;
                }
                auto lib = stdlib_vars.find(name);
                if (lib == stdlib_vars.end())
                    throw std::runtime_error("Variable " + name + " not found!");
                if (lib->second.is_getter)
                    throw std::runtime_error("Library variable '" + name + "' is read-only!");
                if (lib->second.is_const)
                    throw std::runtime_error("Cannot assign to library const '" + name + "'!");

                auto* g = stdlib_global(context, lib->second);
                llvm::Value* val = expression->codegen_expected(context, lib->second.type);
                val = coerceToType(val, g->getValueType(), context.builder);
                context.builder.CreateStore(val, g);
                return;
            }

            const std::string& vt = context.var_types[name];
            if (is_reference(vt))
            {
                std::string ref_t;
                auto* target = llvm::cast<llvm::LoadInst>(context.builder.CreateLoad(context.builder.getPtrTy(), it->second, name + ".ref"));
                target->setVolatile(vol);
                llvm::Value* val = expression->is_null_literal()
                    ? llvm::Constant::getNullValue(type_to_llvm(referent(vt), context.builder))
                    : expression->codegen_expected(context, referent(vt));
                val = wrap_native_if_needed(context, val, referent(vt), expression.get());
                if (!expression->is_null_literal())
                {
                    check_enum_assign(context, val, referent(vt));
                    check_class_assign(context, val, referent(vt));
                    check_ptr_const_assign(context, val, referent(vt));
                }
                if (is_rc_type(referent(vt)))
                {
                    emit_store_ref(context, target, coerceToType(val, type_to_llvm(referent(vt), context.builder), context.builder));
                    return;
                }
                raii_release_expr(context, *expression);
                context.builder.CreateStore(coerceToType(val, type_to_llvm(referent(vt), context.builder), context.builder), target)->setVolatile(vol);
                return;
            }
            llvm::Value* val = expression->is_null_literal()
                ? (is_container(vt) ? emit_container_new(context, vt)
                                    : llvm::Constant::getNullValue(it->second->getAllocatedType()))
                : expression->codegen_expected(context, vt);
            val = wrap_native_if_needed(context, val, vt, expression.get());
            if (!expression->is_null_literal())
            {
                check_enum_assign(context, val, vt);
                check_class_assign(context, val, vt);
                check_ptr_const_assign(context, val, vt);
            }
            val = coerceToType(val, it->second->getAllocatedType(), context.builder);

            auto oit = context.var_owned.find(name);
            if (oit != context.var_owned.end())
            {
                if (is_rc_type(vt))
                {
                    auto& b = context.builder;
                    if (expression->var_name() == name) return;
                    if (!claim_fresh(context, val)) emit_retain(context, val);
                    emit_raii_cleanup_var(context, {it->second, oit->second, vt});
                    b.CreateStore(val, it->second)->setVolatile(vol);
                    b.CreateStore(b.getTrue(), oit->second)->setVolatile(vol);
                    return;
                }

                auto& b = context.builder;
                std::string src_name = expression->var_name();
                if (src_name == name) return;
                bool fresh = claim_fresh(context, val);
                llvm::Value* new_own = b.getFalse();
                if (fresh || context.owned_values.contains(val))
                    new_own = b.getTrue();
                else
                {
                    if (!src_name.empty() && src_name != name)
                    {
                        auto sit = context.variables.find(src_name);
                        auto soit = context.var_owned.find(src_name);
                        if (sit != context.variables.end() && soit != context.var_owned.end())
                        {
                            // Move ownership when assigning from another tracked slot.
                            // For raw pointers this prevents double-free of `new`-owned
                            // pointers; for borrowed (&x) pointers ownership stays false.
                            int dst_d = raii_slot_depth(context, it->second);
                            int src_d = raii_slot_depth(context, sit->second);
                            if (dst_d >= 0 && (src_d > dst_d || is_raw_ptr_type(vt)))
                            {
                                auto* ld = b.CreateLoad(b.getInt1Ty(), soit->second);
                                ld->setVolatile(vol);
                                new_own = ld;
                                b.CreateStore(b.getFalse(), soit->second)->setVolatile(vol);
                            }
                        }
                    }
                }
                emit_raii_cleanup_var(context, {it->second, oit->second, vt}, val);
                b.CreateStore(val, it->second)->setVolatile(vol);
                b.CreateStore(new_own, oit->second)->setVolatile(vol);
                return;
            }

            // Raw pointers are managed via the same RAII ownership flag as other
            // owning types. This makes '&x' (non-owning) safe to assign and
            // ensures 'new T(...)' pointers are freed on reassignment/scope exit.
            raii_release_expr(context, *expression);
            context.builder.CreateStore(val, it->second)->setVolatile(context.volatile_locals);
            return;
        }

        llvm::Type* llvmType = type_to_llvm(type, context.builder);
        auto& b = context.builder;
        bool raii = is_raii_type(type);
        llvm::AllocaInst* own = nullptr;
        llvm::AllocaInst* alloc = nullptr;

        if (is_reference(type))
        {
            if (!expression)
                throw std::runtime_error("Reference '" + name + "' must be initialized!");
            std::string ref_t;
            llvm::Value* addr = expression->codegen_addr(context, ref_t);
            std::string want = referent(type);
            if (!addr)
                throw std::runtime_error("Cannot bind non-lvalue to reference '" + name + "' of type '" + type + "'");
            if (strip_type_const(ref_t) != strip_type_const(want))
                throw std::runtime_error("Cannot bind '" + ref_t + "' to reference of type '" + type + "'");
            if (is_const_qualified(want) == false && is_const_qualified(ref_t))
                throw std::runtime_error("Cannot bind const '" + ref_t + "' to non-const reference '" + type + "'");
            alloc = entry_alloca(b, b.getPtrTy(), name);
            b.CreateStore(addr, alloc)->setVolatile(context.volatile_locals);
            context.var_owned.erase(name);
            context.variables[name] = alloc;
            context.var_types[name] = type;
            if (is_const)
                context.const_vars.insert(name);
            return;
        }

        if (raii)
        {
            alloc = raii_entry_init(context, llvmType, name, llvm::ConstantPointerNull::get(b.getPtrTy()));
            own   = raii_entry_init(context, b.getInt1Ty(), name + ".own", b.getFalse());
            context.var_owned[name] = own;
            raii_register(context, alloc, own, type);
        }
        else
        {
            alloc = entry_alloca(b, llvmType, name);
            context.var_owned.erase(name);
        }

        context.variables[name] = alloc;
        context.var_types[name] = type;

        if (!expression && is_struct(type))
            b.CreateStore(emit_struct_default(context, type), alloc)->setVolatile(context.volatile_locals);
        else if (!expression && is_class(type) && !is_interface(type))
        {
            llvm::Value* obj = emit_object_alloc(context, type);
            emit_default_ctor(context, type, obj);
            b.CreateStore(obj, alloc)->setVolatile(vol);
            if (own) b.CreateStore(b.getTrue(), own)->setVolatile(vol);
        }
        else if (expression)
        {
            llvm::Value* val;
            if (expression->is_null_literal())
                val = is_container(type)
                    ? emit_container_new(context, type)
                    : llvm::Constant::getNullValue(llvmType);
            else
            {
                val = expression->codegen_expected(context, type);
                val = wrap_native_if_needed(context, val, type, expression.get());
                check_enum_assign(context, val, type);
                check_class_assign(context, val, type);
                check_ptr_const_assign(context, val, type);
            }

            val = coerceToType(val, llvmType, b);
            if (is_rc_type(type) && !claim_fresh(context, val)) emit_retain(context, val);
            b.CreateStore(val, alloc)->setVolatile(raii ? vol : context.volatile_locals);
            if (own) b.CreateStore(b.getInt1(is_rc_type(type) || context.owned_values.contains(val)), own)
                         ->setVolatile(vol);
        }

        if (is_const)
            context.const_vars.insert(name);
    }
};

class DeclListStatement : public Statement
{
    std::vector<std::unique_ptr<AssigementStatement>> decls;

public:
    explicit DeclListStatement(std::vector<std::unique_ptr<AssigementStatement>> d)
        : decls(std::move(d)) {}

    void make_global(bool st)
    {
        for (auto& d : decls) d->make_global(st);
    }

    void codegen(CodegenContext& ctx) const override
    {
        for (auto& d : decls) d->codegen(ctx);
    }
};