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