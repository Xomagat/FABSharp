//
// Created by Xomagat on 26.09.2026.
//

#pragma once
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct StdlibFunctionInfo
{
    std::string symbol;
    std::string return_type;
    std::vector<std::string> arg_types;
    std::vector<std::string> defaults;
    std::vector<std::string> names;
};

struct StdlibVarInfo
{
    std::string symbol;
    std::string type;
    std::string value;
    bool is_const;
    bool is_getter = false;
};

inline std::unordered_set<std::string> class_names;
inline std::unordered_set<std::string> namespace_names;

inline std::unordered_set<std::string> struct_names;

// A leading 'const ' qualifies the pointee (`const T*` / `const T&`), not the
// variable itself. Strip it before looking types up in the various type tables.
inline std::string strip_type_const(std::string t)
{
    if (t.starts_with("const ")) t.erase(0, 6);
    return t;
}

inline bool is_const_qualified(const std::string& t) { return t.starts_with("const "); }

inline bool is_struct(const std::string& t) { return struct_names.contains(strip_type_const(t)); }

inline std::unordered_set<std::string> interface_names;
inline std::unordered_map<std::string, std::vector<std::string>> interface_bases;
inline std::unordered_map<std::string, std::vector<std::string>> class_interfaces;

struct IfaceSig { std::string name, ret; std::vector<std::string> args; };
inline std::unordered_map<std::string, std::vector<IfaceSig>> interface_method_sigs;
inline std::vector<std::pair<std::string, std::string>> native_iface_links;

inline bool is_interface(const std::string& t) { return interface_names.contains(strip_type_const(t)); }

inline std::unordered_map<std::string, StdlibVarInfo> stdlib_vars;

inline std::unordered_map<std::string, StdlibFunctionInfo> stdlib_symbols;
inline std::unordered_map<std::string, StdlibFunctionInfo> stdlib_methods;

inline std::unordered_set<std::string> static_classes;
inline std::unordered_map<std::string, StdlibFunctionInfo> stdlib_statics;

inline std::unordered_set<std::string> loaded_libs;
inline std::unordered_set<std::string> loaded_fab_modules;

inline std::string mangle_name(const std::string& name, const std::vector<std::string>& arg_types)
{
    std::string key = name + "#" + std::to_string(arg_types.size());
    for (auto& t : arg_types)
        key += "_" + t;
    return key;
}

inline std::string mangle_method(const std::string& type, const std::string& name,
                                 const std::vector<std::string>& args_without_receiver)
{
    return type + "::" + mangle_name(name, args_without_receiver);
}

struct LibTypeInfo
{
    std::string name;
    std::string parent;
    std::string free_symbol;
    std::string ctor;
};

inline std::unordered_map<std::string, LibTypeInfo> lib_types;
inline std::unordered_map<std::string, std::string> class_parent;

struct LibPropInfo
{
    std::string type;
    std::string getter; // (recv) -> type
    std::string setter; // (recv, value) -> void
};
inline std::unordered_map<std::string, LibPropInfo> lib_props; // key: Type::prop

inline const LibPropInfo* find_lib_prop(std::string type, const std::string& name)
{
    for (;;)
    {
        auto it = lib_props.find(type + "::" + name);
        if (it != lib_props.end()) return &it->second;
        auto lt = lib_types.find(type);
        if (lt == lib_types.end() || lt->second.parent.empty()) break;
        type = lt->second.parent;
    }
    return nullptr;
}

inline int class_distance(std::string from, const std::string& to)
{
    if (from == to) return 0;
    for (int d = 1; d <= 256; ++d)
    {
        auto it = class_parent.find(from);
        if (it == class_parent.end()) return -1;
        from = it->second;
        if (from == to) return d;
    }
    return -1;
}

inline bool is_lib_type(const std::string& t) { return lib_types.contains(strip_type_const(t)); }

inline bool lib_is_a(std::string from, const std::string& to)
{
    while (lib_types.contains(from))
    {
        if (from == to) return true;
        from = lib_types.at(from).parent;
    }
    return false;
}

inline std::string lib_free_symbol(std::string t)
{
    while (lib_types.contains(t))
    {
        auto& i = lib_types.at(t);
        if (!i.free_symbol.empty()) return i.free_symbol;
        t = i.parent;
    }
    return "";
}

inline const StdlibFunctionInfo* find_lib_method(const std::string& type, const std::string& name,
                                                 const std::vector<std::string>& tail)
{
    for (std::string t = type; !t.empty(); )
    {
        auto it = stdlib_methods.find(mangle_method(t, name, tail));
        if (it != stdlib_methods.end()) return &it->second;

        auto lt = lib_types.find(t);
        if (lt == lib_types.end()) break;
        t = lt->second.parent;
    }
    return nullptr;
}

inline bool interface_is_a(std::string from, std::string to)
{
    from = strip_type_const(from);
    to = strip_type_const(to);
    if (from.empty() || to.empty()) return false;

    std::vector<std::string> stack{from};
    std::unordered_set<std::string> visited;
    while (!stack.empty())
    {
        std::string cur = stack.back();
        stack.pop_back();
        if (cur == to) return true;
        if (!visited.insert(cur).second) continue;
        auto it = interface_bases.find(cur);
        if (it != interface_bases.end())
            for (auto& b : it->second) stack.push_back(b);
    }
    return false;
}

inline void collect_iface_sigs(const std::string& iface, std::vector<IfaceSig>& out,
                               std::unordered_set<std::string>& visited)
{
    if (!visited.insert(iface).second) return;
    auto it = interface_method_sigs.find(iface);
    if (it != interface_method_sigs.end())
        out.insert(out.end(), it->second.begin(), it->second.end());
    auto bit = interface_bases.find(iface);
    if (bit != interface_bases.end())
        for (const auto& b : bit->second) collect_iface_sigs(b, out, visited);
}

inline bool lib_implements_iface(const std::string& lib_type, const std::string& iface)
{
    std::vector<IfaceSig> sigs;
    std::unordered_set<std::string> visited;
    collect_iface_sigs(iface, sigs, visited);

    for (const auto& s : sigs)
    {
        const StdlibFunctionInfo* info = find_lib_method(lib_type, s.name, s.args);
        if (!info || info->return_type != s.ret || info->arg_types.size() != s.args.size() + 1)
            return false;
    }
    return true;
}

// Distance for implicit reference upcasts (class -> interface, interface -> base interface).
// Returns 0 for identical types, positive distance on upcast, -1 when not implicitly convertible.
inline int ref_upcast_distance(const std::string& from, const std::string& to)
{
    std::string f = strip_type_const(from), t = strip_type_const(to);
    if (f.empty() || t.empty()) return -1;
    if (f == t) return 0;

    if (is_interface(t))
    {
        if (is_interface(f))
        {
            std::vector<std::string> cur{f};
            std::unordered_set<std::string> seen{f};
            for (int d = 1; d <= 256 && !cur.empty(); ++d)
            {
                std::vector<std::string> nxt;
                for (const auto& c : cur)
                {
                    auto it = interface_bases.find(c);
                    if (it == interface_bases.end()) continue;
                    for (const auto& b : it->second)
                    {
                        if (b == t) return d;
                        if (seen.insert(b).second) nxt.push_back(b);
                    }
                }
                cur = std::move(nxt);
            }
            return -1;
        }
        if (class_names.contains(f) && !is_struct(f))
        {
            int base_d = 1;
            for (std::string c = f; !c.empty(); c = class_parent.count(c) ? class_parent.at(c) : "")
            {
                auto it = class_interfaces.find(c);
                if (it != class_interfaces.end())
                    for (const auto& iface : it->second)
                        if (interface_is_a(iface, t)) return base_d;
                if (class_parent.find(c) == class_parent.end()) break;
                ++base_d;
            }
            return -1;
        }
        if (is_lib_type(f)) return lib_implements_iface(f, t) ? 1 : -1;
        return -1;
    }
    return -1;
}

inline bool is_pointer(const std::string& t)
{
    return !t.empty() && t.back() == '*';
}

inline std::string pointee(const std::string& t)
{
    if (!is_pointer(t)) return "";
    return t.substr(0, t.size() - 1);
}

inline bool is_const_pointee(const std::string& t)
{
    return is_pointer(t) && is_const_qualified(pointee(t));
}

inline bool is_reference(const std::string& t)
{
    return !t.empty() && t.back() == '&';
}

inline std::string referent(const std::string& t)
{
    if (!is_reference(t)) return "";
    return t.substr(0, t.size() - 1);
}

inline bool is_const_referent(const std::string& t)
{
    return is_reference(t) && is_const_qualified(referent(t));
}

inline bool is_unsigned(const std::string& t)
{
    std::string b = strip_type_const(t);
    return b == "unint" || b == "unshort" || b == "unlong" || b == "unchar";
}

inline std::string signed_of(const std::string& t)
{
    std::string b = strip_type_const(t);
    if (b == "unint")   return "int";
    if (b == "unshort") return "short";
    if (b == "unlong")  return "long";
    if (b == "unchar")  return "char";
    return b;
}

struct EnumInfo
{
    std::vector<std::string> names;
    std::vector<long long>   values;

    int index_of(const std::string& n) const
    {
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i] == n) return (int)i;
        return -1;
    }
};

inline std::unordered_set<std::string> enum_names;
inline std::unordered_map<std::string, EnumInfo> enum_table;
inline bool is_enum(const std::string& t) { return enum_names.contains(strip_type_const(t)); }