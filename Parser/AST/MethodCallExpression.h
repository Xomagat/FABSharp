//
// Created by Xomagat on 05.10.2026.
//

#include "Expression.h"

#pragma once
#include <memory>
#include <string>
#include <vector>

#include "Expression.h"
#include "FunctionalExpression.h"
#include "StructList.h"

inline const MethodInfo* pick_method_converted_with_defaults(
        const std::unordered_map<std::string, MethodInfo>& table,
        const std::string& name, const std::vector<std::string>& types)
{
    const MethodInfo* best = nullptr;
    int  best_cost = INT_MAX;
    bool tie = false;

    for (auto& [key, mi] : table)
    {
        if (!key.starts_with(name + "#")) continue;
        if (mi.args.size() < types.size()) continue;

        bool ok = true;
        for (size_t i = types.size(); i < mi.args.size() && ok; ++i)
            ok = i < mi.defaults.size() && mi.defaults[i];
        if (!ok) continue;

        int total = 0;
        for (size_t i = 0; i < types.size() && ok; ++i)
        {
            int c = conversion_cost(types[i], mi.args[i]);
            if (c < 0) ok = false; else total += c;
        }
        if (!ok) continue;

        if (total < best_cost)       { best = &mi; best_cost = total; tie = false; }
        else if (total == best_cost) tie = true;
    }
    if (tie) throw std::runtime_error("Ambiguous call to method '" + name + "'");
    return best;
}

class MethodCallExpression : public Expression
{
private:
    std::string name;
    std::unique_ptr<Expression> receiver;
    std::vector<std::unique_ptr<Expression>> args;
    std::vector<std::string> names;

    llvm::Value* emit_virtual(CodegenContext& ctx, llvm::Value* self, const MethodInfo& mi,
                          const std::vector<llvm::Value*>& cargs) const
    {
        return emit_virtual_call(ctx, self, mi, cargs, receiver->to_str() != "this", name);
    }

    bool has_arity(const ClassInfo& ci) const
    {
        std::string pre = name + "#" + std::to_string(args.size());
        for (auto& [k, v] : ci.methods)
            if (k.starts_with(pre) && (k.size() == pre.size() || k[pre.size()] == '_'))
                return true;
        return false;
    }

    llvm::Value* codegen_named(CodegenContext& ctx, llvm::Value* self,
                               const std::string& recv_type) const
    {
        std::vector<NamedCand> cands;
        std::string what = recv_type + "." + name;

        if (is_class(recv_type))
        {
            auto& ci = get_class(ctx, recv_type);
            for (auto& [key, mi] : ci.methods)
            {
                if (!key.starts_with(name + "#")) continue;

                NamedCand c = sig_cand(mi);
                const MethodInfo* mp = &mi;
                c.emit = [this, self, mp](CodegenContext& cx, std::vector<llvm::Value*>& v) -> llvm::Value*
                {
                    if (!can_access(cx, mp->owner, mp->is_public, mp->is_protected))
                        throw std::runtime_error("Method '" + name + "' is "
                                                 + (mp->is_protected ? "protected" : "private") + "!");
                    std::vector<llvm::Value*> cargs{self};
                    cargs.insert(cargs.end(), v.begin(), v.end());
                    return emit_virtual(cx, self, *mp, cargs);
                };
                cands.push_back(std::move(c));
            }
            return emit_named_call(ctx, args, names, cands, what);
        }

        if (is_interface(recv_type))
        {
            auto iit = ctx.interfaces.find(recv_type);
            if (iit == ctx.interfaces.end())
                throw std::runtime_error("Unknown interface '" + recv_type + "'");
            for (auto& [key, mi] : iit->second.methods)
            {
                if (!key.starts_with(name + "#")) continue;

                NamedCand c;
                c.types = mi.args;
                c.names = mi.names;
                c.names.resize(mi.args.size());
                c.has_default.assign(mi.args.size(), false);
                c.make_default = [](CodegenContext&, size_t) -> llvm::Value* { return nullptr; };

                MethodInfo mic = mi;
                std::string mname = name;
                c.emit = [self, mic, mname](CodegenContext& cx, std::vector<llvm::Value*>& v) -> llvm::Value*
                {
                    std::vector<llvm::Value*> cargs{self};
                    cargs.insert(cargs.end(), v.begin(), v.end());
                    return emit_virtual_call(cx, self, mic, cargs, true, mname);
                };
                cands.push_back(std::move(c));
            }
            if (cands.empty())
                throw std::runtime_error("Interface '" + recv_type + "' has no method '" + name + "'");
            return emit_named_call(ctx, args, names, cands, what);
        }

        if (recv_type.starts_with("list<") && is_struct(list_elem(recv_type)))
            throw std::runtime_error("Named arguments are not supported for list<" + list_elem(recv_type) + "> methods");
        if (recv_type.starts_with("dict<") && is_struct(dict_kv(recv_type).second))
            throw std::runtime_error("Named arguments are not supported for " + recv_type + " methods");

        std::set<std::string> seen;
        auto add = [&](const StdlibFunctionInfo& inf) {
            if (seen.insert(inf.symbol).second)
                cands.push_back(FunctionalExpression::lib_cand(inf, 1, self));
        };

        if (recv_type.starts_with("list<") || recv_type.starts_with("dict<") || recv_type.starts_with("set<"))
        {
            bool is_list = recv_type.starts_with("list<");
            bool is_set  = recv_type.starts_with("set<");
            std::unordered_map<std::string, std::string> subst;
            std::string suffix;
            std::string kind;
            if (is_list)      { kind = "list"; subst = {{"T", list_elem(recv_type)}}; suffix = "_" + list_sym(list_elem(recv_type)); }
            else if (is_set)  { kind = "set";  subst = {{"T", set_elem(recv_type)}};  suffix = "_" + list_sym(set_elem(recv_type)); }
            else { kind = "dict"; auto [k, v] = dict_kv(recv_type); subst = {{"K", k}, {"V", v}}; suffix = "_" + k + "_" + dict_sym(v); }

            auto fix = [&](std::string& t) {
                if (t == "list<T>" || t == "dict<K,V>" || t == "set<T>") t = recv_type;
                else if (auto s = subst.find(t); s != subst.end()) t = s->second;
            };

            std::string pre = kind + "::" + name + "#";
            for (auto& [key, inf] : stdlib_methods)
            {
                if (!key.starts_with(pre)) continue;
                StdlibFunctionInfo info = inf;
                info.symbol += suffix;
                for (auto& t : info.arg_types) fix(t);
                fix(info.return_type);
                add(info);
            }
            emit_null_check(ctx, self, "Null reference: method '" + name + "'");
            if (is_list) check_list_method(recv_type, name);
        }
        else
        {
            for (std::string t = recv_type; !t.empty(); )
            {
                std::string pre = t + "::" + name + "#";
                for (auto& [key, inf] : stdlib_methods)
                    if (key.starts_with(pre)) add(inf);

                auto lt = lib_types.find(t);
                if (lt == lib_types.end()) break;
                t = lt->second.parent;
            }
        }
        if ((recv_type.starts_with("list<") && (name == "addend" || name == "add" || name == "insert" || name == "set"))
            || (recv_type.starts_with("dict<") && name == "set")
            || (recv_type.starts_with("set<") && name == "add"))
            for (auto& a : args) raii_release_expr(ctx, *a);
        return emit_named_call(ctx, args, names, cands, what);
    }

public:
    explicit MethodCallExpression(std::string& name, std::unique_ptr<Expression> receiver)
        : name(name), receiver(std::move(receiver)) {}

    void add_arg(std::string n, std::unique_ptr<Expression> a)
    {
        names.resize(args.size());
        names.push_back(std::move(n));
        args.push_back(std::move(a));
    }
    void add_arg(std::unique_ptr<Expression> a) { add_arg("", std::move(a)); }
    bool has_named() const { return any_named(names); }

    llvm::Value* codegen(CodegenContext& ctx) const override
    {
        llvm::Value* self = receiver->codegen(ctx);
        std::string recv_type = strip_type_const(type_of(ctx, self));

        if (is_struct(recv_type)) throw std::runtime_error("Struct methods are not supported yet");

        if (has_named() || is_class(recv_type) || is_interface(recv_type)) return codegen_named(ctx, self, recv_type);

        std::vector<llvm::Value*> vals{self};
        std::vector<std::string> tail_types;
        for (auto& a : args)
        {
            if (a->is_null_literal() && (recv_type.starts_with("list<") || recv_type.starts_with("dict<")))
            {
                vals.push_back(llvm::ConstantPointerNull::get(ctx.builder.getPtrTy()));
                tail_types.push_back("null");
                continue;
            }
            vals.push_back(a->codegen(ctx));
            tail_types.push_back(type_of(ctx, vals.back()));
        }

        if (is_enum(recv_type))
        {
            if (!args.empty())
                throw std::runtime_error("Enum method '" + name + "' takes no arguments");
            if (name == "to_str") return emit_enum_to_str(ctx, self, recv_type);
            if (name == "to_int")
            {
                llvm::Value* r = ctx.builder.CreateFreeze(self);
                ctx.value_types[r] = "int";
                return r;
            }
            throw std::runtime_error("Enum '" + recv_type + "' has no method '" + name + "'");
        }

        if (recv_type.starts_with("list<") && is_struct(list_elem(recv_type)))
            if (auto* r = emit_struct_list_method(ctx, self, recv_type, name,
                                                  std::vector<llvm::Value*>(vals.begin() + 1, vals.end())))
                return r;
        if (recv_type.starts_with("dict<") && is_struct(dict_kv(recv_type).second))
            if (auto* r = emit_struct_dict_method(ctx, self, recv_type, name,
                                                  std::vector<llvm::Value*>(vals.begin() + 1, vals.end())))
                return r;

        const StdlibFunctionInfo* it = find_lib_method(recv_type, name, tail_types);
        if (recv_type.starts_with("list<") || recv_type.starts_with("dict<") || recv_type.starts_with("set<"))
        {
            auto find_generic = [&](const char* kind) {
                std::string prefix = std::string(kind) + "::" + name + "#" + std::to_string(tail_types.size());
                for (auto i = stdlib_methods.begin(); i != stdlib_methods.end(); ++i)
                    if (i->first.starts_with(prefix) &&
                        (i->first.size() == prefix.size() || i->first[prefix.size()] == '_'))
                        return i;
                return stdlib_methods.end();
            };

            bool is_list = recv_type.starts_with("list<");
            bool is_set  = recv_type.starts_with("set<");
            std::string kind = is_list ? "list" : (is_set ? "set" : "dict");
            auto git = find_generic(kind.c_str());
            if (git == stdlib_methods.end())
                throw std::runtime_error("Type '" + recv_type + "' has no method '" + name + "'");

            std::unordered_map<std::string, std::string> subst;
            std::string suffix;
            if (is_list)      { subst = {{"T", list_elem(recv_type)}}; suffix = "_" + list_sym(list_elem(recv_type)); }
            else if (is_set)  { subst = {{"T", set_elem(recv_type)}};  suffix = "_" + list_sym(set_elem(recv_type)); }
            else { auto [k, v] = dict_kv(recv_type); subst = {{"K", k}, {"V", v}}; suffix = "_" + k + "_" + dict_sym(v); }

            auto fix = [&](std::string& t) {
                if (t == "list<T>" || t == "dict<K,V>" || t == "set<T>") t = recv_type;
                else if (auto s = subst.find(t); s != subst.end()) t = s->second;
            };

            StdlibFunctionInfo info = git->second;
            info.symbol += suffix;
            for (auto& t : info.arg_types) fix(t);
            fix(info.return_type);

            emit_null_check(ctx, self, "Null reference: method '" + name + "'");
            if (is_list) check_list_method(recv_type, name);
            for (size_t i = 1; i < vals.size() && i < info.arg_types.size(); ++i)
                if (is_interface(info.arg_types[i]) && !llvm::isa<llvm::ConstantPointerNull>(vals[i]))
                {
                    vals[i] = wrap_native_if_needed(ctx, vals[i], info.arg_types[i],
                                                    (i - 1 < args.size()) ? args[i - 1].get() : nullptr);
                    check_class_assign(ctx, vals[i], info.arg_types[i]);
                }

            llvm::Value* r = FunctionalExpression::emit_stdlib_call(ctx, info, vals);
            if (is_list && is_rc_type(list_elem(recv_type))
                && (name == "addend" || name == "add" || name == "insert" || name == "set"))
                for (size_t i = 1; i < vals.size(); ++i)
                    if (is_rc_type(type_of(ctx, vals[i]))) emit_drop_fresh(ctx, vals[i]);
            if (!is_list && !is_set && name == "set" && vals.size() >= 3)
            {
                auto [k, v] = dict_kv(recv_type);
                if (is_rc_type(v)) emit_drop_fresh(ctx, vals[2]);
            }
            return r;
        }

        if (!it)
            throw std::runtime_error("Type '" + recv_type + "' has no method '" + name + "' with these arguments");

        return FunctionalExpression::emit_stdlib_call(ctx, *it, vals);
    }

    std::string to_str() const override
    {
        return receiver->to_str() + "." + name + "(...)";
    }
};
