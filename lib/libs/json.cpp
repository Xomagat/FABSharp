//
// Created by Xomagat on 04.12.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include "fab_cpp.h"

extern "C" void* fab_list_new_string();
extern "C" void  fab_list_addend_string(void* l, const char* v);
extern "C" void* fab_list_new_ptr();
extern "C" void  fab_list_addend_ptr(void* l, void* v);

namespace
{

enum class JKind : int { Null, Bool, Int, Double, String, Array, Object };

struct JNode;
using JNodePtr = fab::UniquePtr<JNode>;

struct JNode
{
    JKind                     kind = JKind::Null;
    long long                 i    = 0;
    double                    d    = 0.0;
    fab::CString              s{};
    fab::Buffer<JNodePtr>     v{};
    fab::Buffer<fab::CString> k{};

    explicit JNode(JKind kd = JKind::Null) noexcept : kind(kd) {}
};

char g_err[200] = "";

inline JKind kind_of(void* h) noexcept { return h ? static_cast<JNode*>(h)->kind : JKind::Null; }

JNodePtr node_new(JKind kind) { return fab::make_unique<JNode>(kind); }

int obj_find(const JNode* o, std::string_view key) noexcept
{
    for (std::size_t i = 0; i < o->k.size(); ++i)
        if (std::string_view(o->k[i].get()) == key) return static_cast<int>(i);
    return -1;
}

void arr_push(JNode* a, JNodePtr x)
{
    if (a->v.size() >= static_cast<std::size_t>(INT_MAX)) fab_oom();
    a->v.push_back(std::move(x));
}

void obj_put(JNode* o, std::string_view key, JNodePtr x)
{
    const int e = obj_find(o, key);
    if (e >= 0) { o->v[static_cast<std::size_t>(e)] = std::move(x); return; }
    if (o->v.size() >= static_cast<std::size_t>(INT_MAX)) fab_oom();
    o->k.push_back(fab::heap_dup(key));
    o->v.push_back(std::move(x));
}

void remove_idx(JNode* n, std::size_t i)
{
    if (n->kind == JKind::Object) n->k.erase_at(i);
    n->v.erase_at(i);
}

JNodePtr node_copy(const JNode* n)
{
    auto r = node_new(n->kind);
    r->i = n->i;
    r->d = n->d;
    if (n->kind == JKind::String) r->s = fab::heap_dup(n->s ? n->s.get() : "");
    if (n->kind == JKind::Array || n->kind == JKind::Object)
    {
        r->v.reserve(n->v.size());
        if (n->kind == JKind::Object) r->k.reserve(n->k.size());
        for (std::size_t i = 0; i < n->v.size(); ++i)
        {
            if (n->kind == JKind::Object) r->k.push_back(fab::heap_dup(n->k[i].get()));
            r->v.push_back(node_copy(n->v[i].get()));
        }
    }
    return r;
}

bool node_eq(const JNode* a, const JNode* b) noexcept
{
    if (a == b) return true;

    const bool an = (a->kind == JKind::Int || a->kind == JKind::Double);
    const bool bn = (b->kind == JKind::Int || b->kind == JKind::Double);
    if (an && bn)
    {
        if (a->kind == JKind::Int && b->kind == JKind::Int) return a->i == b->i;
        const double x = (a->kind == JKind::Int) ? static_cast<double>(a->i) : a->d;
        const double y = (b->kind == JKind::Int) ? static_cast<double>(b->i) : b->d;
        return x == y;
    }
    if (a->kind != b->kind) return false;

    switch (a->kind)
    {
    case JKind::Null:   return true;
    case JKind::Bool:   return a->i == b->i;
    case JKind::String: return std::strcmp(a->s.get(), b->s.get()) == 0;
    case JKind::Array:
        if (a->v.size() != b->v.size()) return false;
        for (std::size_t i = 0; i < a->v.size(); ++i)
            if (!node_eq(a->v[i].get(), b->v[i].get())) return false;
        return true;
    case JKind::Object:
        if (a->v.size() != b->v.size()) return false;
        for (std::size_t i = 0; i < a->v.size(); ++i)
        {
            const int e = obj_find(b, a->k[i].get());
            if (e < 0 || !node_eq(a->v[i].get(), b->v[static_cast<std::size_t>(e)].get())) return false;
        }
        return true;
    default:
        return false;
    }
}

struct JParser { const char* src; const char* p; int depth; };

bool fail(JParser& ps, const char* msg) noexcept
{
    int line = 1, col = 1;
    for (const char* c = ps.src; c < ps.p; ++c)
    {
        if (*c == '\n') { ++line; col = 1; }
        else ++col;
    }
    std::snprintf(g_err, sizeof(g_err), "json: line %d, column %d: %s", line, col, msg);
    return false;
}

void skip_ws(JParser& ps) noexcept
{
    while (*ps.p == ' ' || *ps.p == '\t' || *ps.p == '\n' || *ps.p == '\r') ++ps.p;
}

constexpr bool is_digit(char c) noexcept { return c >= '0' && c <= '9'; }

int hex4(const char* p) noexcept
{
    int v = 0;
    for (int i = 0; i < 4; ++i)
    {
        const char c = p[i];
        int d = -1;
        if      (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return -1;
        v = v * 16 + d;
    }
    return v;
}

std::size_t put_utf8(char* o, unsigned cp) noexcept
{
    if (cp < 0x80)  { o[0] = static_cast<char>(cp); return 1; }
    if (cp < 0x800) { o[0] = static_cast<char>(0xC0 | (cp >> 6)); o[1] = static_cast<char>(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000)
    {
        o[0] = static_cast<char>(0xE0 | (cp >> 12));
        o[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        o[2] = static_cast<char>(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = static_cast<char>(0xF0 | (cp >> 18));
    o[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    o[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    o[3] = static_cast<char>(0x80 | (cp & 0x3F));
    return 4;
}

bool parse_string(JParser& ps, fab::CString& out)
{
    const char* q = ps.p + 1;
    const char* e = q;
    while (*e && *e != '"') { if (*e == '\\' && e[1]) ++e; ++e; }
    if (*e != '"') { ps.p = e; return fail(ps, "unterminated string"); }

    fab::CString buf(static_cast<char*>(fab::checked_malloc(static_cast<std::size_t>(e - q) + 1)));
    std::size_t n = 0;
    auto bad = [&](const char* at, const char* msg) { ps.p = at; return fail(ps, msg); };

    while (*q != '"')
    {
        const auto c = static_cast<unsigned char>(*q);
        if (c < 0x20) return bad(q, "control character in a string (write \\n, \\t, ...)");
        if (c != '\\') { buf.get()[n++] = static_cast<char>(c); ++q; continue; }

        ++q;
        switch (*q)
        {
        case '"':  buf.get()[n++] = '"';  ++q; break;
        case '\\': buf.get()[n++] = '\\'; ++q; break;
        case '/':  buf.get()[n++] = '/';  ++q; break;
        case 'b':  buf.get()[n++] = '\b'; ++q; break;
        case 'f':  buf.get()[n++] = '\f'; ++q; break;
        case 'n':  buf.get()[n++] = '\n'; ++q; break;
        case 'r':  buf.get()[n++] = '\r'; ++q; break;
        case 't':  buf.get()[n++] = '\t'; ++q; break;
        case 'u':
        {
            const int u = hex4(q + 1);
            if (u < 0) return bad(q, "bad \\u escape");
            q += 5;
            unsigned cp = static_cast<unsigned>(u);
            if (cp >= 0xD800 && cp <= 0xDBFF)
            {
                const int lo = (q[0] == '\\' && q[1] == 'u') ? hex4(q + 2) : -1;
                if (lo < 0xDC00 || lo > 0xDFFF) return bad(q, "lone surrogate in a \\u escape");
                cp = 0x10000 + ((cp - 0xD800) << 10) + (static_cast<unsigned>(lo) - 0xDC00);
                q += 6;
            }
            else if (cp >= 0xDC00 && cp <= 0xDFFF)
                return bad(q, "lone surrogate in a \\u escape");

            if (cp == 0) return bad(q, "\\u0000 is not supported: a FAB# string ends at the zero byte");
            n += put_utf8(buf.get() + n, cp);
            break;
        }
        default: return bad(q, "unknown escape sequence");
        }
    }
    buf.get()[n] = '\0';
    ps.p = q + 1;
    out = std::move(buf);
    return true;
}

bool parse_number(JParser& ps, JNodePtr& out)
{
    const char* s = ps.p;
    const char* p = s;

    if (*p == '-') ++p;
    if (*p == '0') ++p;
    else if (*p >= '1' && *p <= '9') while (is_digit(*p)) ++p;
    else { ps.p = p; return fail(ps, "invalid number"); }

    bool is_int = true;
    if (*p == '.')
    {
        is_int = false; ++p;
        if (!is_digit(*p)) { ps.p = p; return fail(ps, "digits expected after '.'"); }
        while (is_digit(*p)) ++p;
    }
    if (*p == 'e' || *p == 'E')
    {
        is_int = false; ++p;
        if (*p == '+' || *p == '-') ++p;
        if (!is_digit(*p)) { ps.p = p; return fail(ps, "digits expected in the exponent"); }
        while (is_digit(*p)) ++p;
    }
    ps.p = p;

    if (is_int)
    {
        const char* d = s;
        const bool neg = (*d == '-');
        if (neg) ++d;

        unsigned long long m = 0;
        bool over = false;
        for (; d < p; ++d)
        {
            const unsigned dg = static_cast<unsigned>(*d - '0');
            if (m > (ULLONG_MAX - dg) / 10) { over = true; break; }
            m = m * 10 + dg;
        }
        if (!over && (neg ? m <= 9223372036854775808ULL : m <= 9223372036854775807ULL))
        {
            auto n = node_new(JKind::Int);
            n->i = neg ? static_cast<long long>(0ULL - m) : static_cast<long long>(m);
            out = std::move(n);
            return true;
        }
    }

    fab::CString tmp = fab::heap_dup(std::string_view(s, static_cast<std::size_t>(p - s)));
    const double v = fab::strtod_c(tmp.get(), nullptr);
    if ((v - v) != 0.0) { ps.p = s; return fail(ps, "number is out of range"); }

    auto n = node_new(JKind::Double);
    n->d = v;
    out = std::move(n);
    return true;
}

bool parse_value(JParser& ps, JNodePtr& out);

bool parse_array(JParser& ps, JNodePtr& out)
{
    if (++ps.depth > 512) return fail(ps, "nesting is too deep (limit is 512)");
    ++ps.p;
    auto a = node_new(JKind::Array);

    skip_ws(ps);
    if (*ps.p == ']') ++ps.p;
    else for (;;)
    {
        JNodePtr x;
        if (!parse_value(ps, x)) return false;
        arr_push(a.get(), std::move(x));

        skip_ws(ps);
        if (*ps.p == ',') { ++ps.p; continue; }
        if (*ps.p == ']') { ++ps.p; break; }
        return fail(ps, "',' or ']' expected");
    }
    --ps.depth;
    out = std::move(a);
    return true;
}

bool parse_object(JParser& ps, JNodePtr& out)
{
    if (++ps.depth > 512) return fail(ps, "nesting is too deep (limit is 512)");
    ++ps.p;
    auto o = node_new(JKind::Object);

    skip_ws(ps);
    if (*ps.p == '}') ++ps.p;
    else for (;;)
    {
        skip_ws(ps);
        if (*ps.p != '"') return fail(ps, "string key expected");

        fab::CString key;
        if (!parse_string(ps, key)) return false;

        skip_ws(ps);
        if (*ps.p != ':') return fail(ps, "':' expected");
        ++ps.p;

        JNodePtr x;
        if (!parse_value(ps, x)) return false;
        obj_put(o.get(), key.get(), std::move(x));

        skip_ws(ps);
        if (*ps.p == ',') { ++ps.p; continue; }
        if (*ps.p == '}') { ++ps.p; break; }
        return fail(ps, "',' or '}' expected");
    }
    --ps.depth;
    out = std::move(o);
    return true;
}

bool parse_value(JParser& ps, JNodePtr& out)
{
    skip_ws(ps);
    const char c = *ps.p;

    if (c == '{') return parse_object(ps, out);
    if (c == '[') return parse_array(ps, out);
    if (c == '"')
    {
        fab::CString s;
        if (!parse_string(ps, s)) return false;
        auto n = node_new(JKind::String);
        n->s = std::move(s);
        out = std::move(n);
        return true;
    }
    if (c == '-' || is_digit(c)) return parse_number(ps, out);

    if (std::strncmp(ps.p, "true", 4) == 0)  { ps.p += 4; out = node_new(JKind::Bool); out->i = 1; return true; }
    if (std::strncmp(ps.p, "false", 5) == 0) { ps.p += 5; out = node_new(JKind::Bool); return true; }
    if (std::strncmp(ps.p, "null", 4) == 0)  { ps.p += 4; out = node_new(JKind::Null); return true; }

    return fail(ps, c == '\0' ? "unexpected end of text" : "unexpected character");
}

void put_quoted(fab::StringBuilder& sb, std::string_view sv)
{
    sb.push_back('"');
    const char* run = sv.data();
    const char* end = sv.data() + sv.size();
    for (const char* p = sv.data(); ; ++p)
    {
        const unsigned char c = (p < end) ? static_cast<unsigned char>(*p) : 0;
        if (p < end && c >= 0x20 && c != '"' && c != '\\') continue;

        if (p > run) sb.append(std::string_view(run, static_cast<std::size_t>(p - run)));
        if (p == end) break;

        switch (c)
        {
        case '"':  sb.append("\\\""); break;
        case '\\': sb.append("\\\\"); break;
        case '\n': sb.append("\\n");  break;
        case '\r': sb.append("\\r");  break;
        case '\t': sb.append("\\t");  break;
        case '\b': sb.append("\\b");  break;
        case '\f': sb.append("\\f");  break;
        default:
        {
            char t[8];
            std::snprintf(t, sizeof(t), "\\u%04x", c);
            sb.append(std::string_view(t, 6));
        }
        }
        run = p + 1;
    }
    sb.push_back('"');
}

void put_double(fab::StringBuilder& sb, double v)
{
    if ((v - v) != 0.0) { sb.append("null"); return; }

    char t[48];
    int n = 0;
    for (int prec = 15; prec <= 17; ++prec)
    {
        char fmt[8];
        std::snprintf(fmt, sizeof(fmt), "%%.%dg", prec);
        n = fab::format_fp_c(t, sizeof(t), fmt, v);
        t[n] = '\0';
        if (fab::strtod_c(t, nullptr) == v) break;
    }
    bool plain = true;
    for (int i = 0; i < n; ++i)
        if (t[i] == '.' || t[i] == 'e' || t[i] == 'E') { plain = false; break; }

    sb.append(std::string_view(t, static_cast<std::size_t>(n)));
    if (plain) sb.append(".0");
}

void put_nl(fab::StringBuilder& sb, int indent, int level)
{
    if (indent <= 0) return;
    sb.push_back('\n');
    sb.append_fill(' ', static_cast<std::size_t>(indent) * static_cast<std::size_t>(level));
}

void write_node(fab::StringBuilder& sb, const JNode* n, int indent, int level)
{
    switch (n->kind)
    {
    case JKind::Null: sb.append("null"); break;
    case JKind::Bool: sb.append(n->i ? "true" : "false"); break;
    case JKind::Int:
    {
        char t[24];
        const int k = std::snprintf(t, sizeof(t), "%lld", n->i);
        if (k > 0) sb.append(std::string_view(t, static_cast<std::size_t>(k)));
        break;
    }
    case JKind::Double: put_double(sb, n->d); break;
    case JKind::String: put_quoted(sb, n->s ? n->s.get() : ""); break;
    case JKind::Array:
        if (n->v.empty()) { sb.append("[]"); break; }
        sb.push_back('[');
        for (std::size_t i = 0; i < n->v.size(); ++i)
        {
            if (i) sb.push_back(',');
            put_nl(sb, indent, level + 1);
            write_node(sb, n->v[i].get(), indent, level + 1);
        }
        put_nl(sb, indent, level);
        sb.push_back(']');
        break;
    case JKind::Object:
        if (n->v.empty()) { sb.append("{}"); break; }
        sb.push_back('{');
        for (std::size_t i = 0; i < n->v.size(); ++i)
        {
            if (i) sb.push_back(',');
            put_nl(sb, indent, level + 1);
            put_quoted(sb, n->k[i].get());
            sb.push_back(':');
            if (indent > 0) sb.push_back(' ');
            write_node(sb, n->v[i].get(), indent, level + 1);
        }
        put_nl(sb, indent, level);
        sb.push_back('}');
        break;
    }
}

constexpr int clamp_indent(int x) noexcept { return std::clamp(x, 0, 16); }

const char* dump(const JNode* n, int indent)
{
    fab::StringBuilder sb(128);
    const JNode null_node{JKind::Null};
    write_node(sb, n ? n : &null_node, clamp_indent(indent), 0);
    return sb.to_bump();
}

bool as_ll(void* h, long long& out) noexcept
{
    if (kind_of(h) == JKind::Int) { out = static_cast<JNode*>(h)->i; return true; }
    if (kind_of(h) == JKind::Double)
    {
        const double d = static_cast<JNode*>(h)->d;
        if (fab::is_nan(d)) return false;
        if (d >= 9223372036854775807.0)       out = LLONG_MAX;
        else if (d <= -9223372036854775808.0) out = LLONG_MIN;
        else                                  out = static_cast<long long>(d);
        return true;
    }
    return false;
}

bool put_obj(void* h, const char* key, JNodePtr x)
{
    if (kind_of(h) != JKind::Object) return false;
    obj_put(static_cast<JNode*>(h), fab::safe_sv(key), std::move(x));
    return true;
}

bool put_arr(void* h, JNodePtr x)
{
    if (kind_of(h) != JKind::Array) return false;
    arr_push(static_cast<JNode*>(h), std::move(x));
    return true;
}

JNodePtr copy_of(void* v) { return v ? node_copy(static_cast<JNode*>(v)) : node_new(JKind::Null); }

} // namespace

extern "C" void* fab_json_object() { return node_new(JKind::Object).release(); }
extern "C" void* fab_json_array()  { return node_new(JKind::Array).release(); }
extern "C" void* fab_json_null()   { return node_new(JKind::Null).release(); }

extern "C" void* fab_json_from_bool(unsigned char x) { auto n = node_new(JKind::Bool);   n->i = x & 1u; return n.release(); }
extern "C" void* fab_json_from_int(int x)            { auto n = node_new(JKind::Int);    n->i = x;      return n.release(); }
extern "C" void* fab_json_from_long(long long x)     { auto n = node_new(JKind::Int);    n->i = x;      return n.release(); }
extern "C" void* fab_json_from_double(double x)      { auto n = node_new(JKind::Double); n->d = x;      return n.release(); }
extern "C" void* fab_json_from_str(const char* s)
{
    auto n = node_new(JKind::String);
    n->s = fab::heap_dup(fab::safe_sv(s));
    return n.release();
}

extern "C" void fab_json_free(void* h) { JNodePtr guard(static_cast<JNode*>(h)); }

extern "C" void* fab_json_parse(const char* text)
{
    text = fab::safe_cstr(text);
    if (static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text += 3;

    JParser ps{text, text, 0};
    JNodePtr root;
    if (!parse_value(ps, root)) return nullptr;

    skip_ws(ps);
    if (*ps.p) { fail(ps, "unexpected text after the value"); return nullptr; }

    g_err[0] = '\0';
    return root.release();
}

extern "C" bool fab_json_valid(const char* text)
{
    JNodePtr r(static_cast<JNode*>(fab_json_parse(text)));
    return r != nullptr;
}

extern "C" const char* fab_json_error() { return fab::bump_dup(g_err); }

extern "C" void* fab_json_load(const char* path)
{
    const char* p = fab::safe_cstr(path);
    fab::FilePtr f(std::fopen(p, "rb"));
    if (!f) { std::snprintf(g_err, sizeof(g_err), "json: cannot open '%s'", p); return nullptr; }

    fab::StringBuilder sb(4096);
    char chunk[2048];
    for (;;)
    {
        const std::size_t n = std::fread(chunk, 1, sizeof(chunk), f.get());
        if (n > 0) sb.append(std::string_view(chunk, n));
        if (n < sizeof(chunk))
        {
            if (std::ferror(f.get()))
            {
                std::snprintf(g_err, sizeof(g_err), "json: read error on '%s'", p);
                return nullptr;
            }
            break;
        }
    }
    return fab_json_parse(sb.c_str());
}

extern "C" bool fab_json_save(void* h, const char* path, int indent)
{
    const char* p = fab::safe_cstr(path);
    fab::StringBuilder sb(128);
    indent = clamp_indent(indent);
    const JNode null_node{JKind::Null};
    write_node(sb, h ? static_cast<JNode*>(h) : &null_node, indent, 0);
    if (indent > 0) sb.push_back('\n');

    fab::FilePtr f(std::fopen(p, "wb"));
    if (!f) { std::snprintf(g_err, sizeof(g_err), "json: cannot write '%s'", p); return false; }
    bool ok = std::fwrite(sb.c_str(), 1, sb.size(), f.get()) == sb.size();
    if (std::fclose(f.release()) != 0) ok = false;
    return ok;
}

extern "C" const char* fab_json_quote(const char* s)
{
    fab::StringBuilder sb(64);
    put_quoted(sb, fab::safe_sv(s));
    return sb.to_bump();
}

extern "C" bool fab_json_is_valid(void* h)  { return h != nullptr; }
extern "C" bool fab_json_is_null(void* h)   { return kind_of(h) == JKind::Null; }
extern "C" bool fab_json_is_bool(void* h)   { return kind_of(h) == JKind::Bool; }
extern "C" bool fab_json_is_int(void* h)    { return kind_of(h) == JKind::Int; }
extern "C" bool fab_json_is_double(void* h) { return kind_of(h) == JKind::Double; }
extern "C" bool fab_json_is_number(void* h) { const auto k = kind_of(h); return k == JKind::Int || k == JKind::Double; }
extern "C" bool fab_json_is_string(void* h) { return kind_of(h) == JKind::String; }
extern "C" bool fab_json_is_array(void* h)  { return kind_of(h) == JKind::Array; }
extern "C" bool fab_json_is_object(void* h) { return kind_of(h) == JKind::Object; }

extern "C" const char* fab_json_type(void* h)
{
    static constexpr const char* T[] = {"null", "bool", "int", "double", "string", "array", "object"};
    return T[static_cast<int>(kind_of(h))];
}

extern "C" const char* fab_json_as_str(void* h, const char* fb)
{
    if (kind_of(h) == JKind::String)
    {
        auto* n = static_cast<JNode*>(h);
        return fab::bump_dup(n->s ? n->s.get() : "");
    }
    return fab::safe_cstr(fb);
}

extern "C" long long fab_json_as_long(void* h, long long fb)
{
    long long v = 0;
    return as_ll(h, v) ? v : fb;
}

extern "C" int fab_json_as_int(void* h, int fb)
{
    long long v = 0;
    if (!as_ll(h, v)) return fb;
    return static_cast<int>(std::clamp<long long>(v, INT_MIN, INT_MAX));
}

extern "C" double fab_json_as_double(void* h, double fb)
{
    if (kind_of(h) == JKind::Int)    return static_cast<double>(static_cast<JNode*>(h)->i);
    if (kind_of(h) == JKind::Double) return static_cast<JNode*>(h)->d;
    return fb;
}

extern "C" bool fab_json_as_bool(void* h, unsigned char fb)
{
    if (kind_of(h) == JKind::Bool) return static_cast<JNode*>(h)->i != 0;
    return (fb & 1u) != 0;
}

extern "C" void* fab_json_ref_key(void* h, const char* key)
{
    if (kind_of(h) != JKind::Object) return nullptr;
    auto* n = static_cast<JNode*>(h);
    const int e = obj_find(n, fab::safe_sv(key));
    return e >= 0 ? n->v[static_cast<std::size_t>(e)].get() : nullptr;
}

extern "C" void* fab_json_ref_index(void* h, int i)
{
    const auto k = kind_of(h);
    if (k != JKind::Array && k != JKind::Object) return nullptr;
    auto* n = static_cast<JNode*>(h);
    if (i < 0 || static_cast<std::size_t>(i) >= n->v.size()) return nullptr;
    return n->v[static_cast<std::size_t>(i)].get();
}

extern "C" void* fab_json_ref_path(void* h, const char* path)
{
    auto* cur = static_cast<JNode*>(h);
    const char* p = fab::safe_cstr(path);

    while (cur && *p)
    {
        if (*p == '.') { ++p; continue; }
        if (*p == '[')
        {
            ++p;
            if (!is_digit(*p)) return nullptr;
            long long idx = 0;
            while (is_digit(*p)) { idx = idx * 10 + (*p - '0'); if (idx > INT_MAX) return nullptr; ++p; }
            if (*p != ']') return nullptr;
            ++p;
            if (cur->kind != JKind::Array || static_cast<std::size_t>(idx) >= cur->v.size()) return nullptr;
            cur = cur->v[static_cast<std::size_t>(idx)].get();
        }
        else
        {
            const char* e = p;
            while (*e && *e != '.' && *e != '[') ++e;
            if (cur->kind != JKind::Object) return nullptr;
            const int f = obj_find(cur, std::string_view(p, static_cast<std::size_t>(e - p)));
            if (f < 0) return nullptr;
            cur = cur->v[static_cast<std::size_t>(f)].get();
            p = e;
        }
    }
    return cur;
}

extern "C" const char* fab_json_get_str(void* h, const char* k, const char* fb)    { return fab_json_as_str(fab_json_ref_key(h, k), fb); }
extern "C" int         fab_json_get_int(void* h, const char* k, int fb)            { return fab_json_as_int(fab_json_ref_key(h, k), fb); }
extern "C" long long   fab_json_get_long(void* h, const char* k, long long fb)     { return fab_json_as_long(fab_json_ref_key(h, k), fb); }
extern "C" double      fab_json_get_double(void* h, const char* k, double fb)      { return fab_json_as_double(fab_json_ref_key(h, k), fb); }
extern "C" bool        fab_json_get_bool(void* h, const char* k, unsigned char fb) { return fab_json_as_bool(fab_json_ref_key(h, k), fb); }
extern "C" bool        fab_json_has(void* h, const char* key)                      { return fab_json_ref_key(h, key) != nullptr; }

extern "C" void* fab_json_keys(void* h)
{
    void* l = fab_list_new_string();
    if (kind_of(h) == JKind::Object)
    {
        auto* n = static_cast<JNode*>(h);
        for (std::size_t i = 0; i < n->k.size(); ++i)
            fab_list_addend_string(l, fab::bump_dup(n->k[i].get()));
    }
    return l;
}

extern "C" void* fab_json_items(void* h)
{
    void* l = fab_list_new_ptr();
    const auto k = kind_of(h);
    if (k == JKind::Array || k == JKind::Object)
    {
        auto* n = static_cast<JNode*>(h);
        for (std::size_t i = 0; i < n->v.size(); ++i)
            fab_list_addend_ptr(l, n->v[i].get());
    }
    return l;
}

extern "C" const char* fab_json_key_at(void* h, int i)
{
    if (kind_of(h) != JKind::Object) return "";
    auto* n = static_cast<JNode*>(h);
    if (i < 0 || static_cast<std::size_t>(i) >= n->k.size()) return "";
    return fab::bump_dup(n->k[static_cast<std::size_t>(i)].get());
}

extern "C" int fab_json_length(void* h)
{
    const auto k = kind_of(h);
    auto* n = static_cast<JNode*>(h);
    if (k == JKind::Array || k == JKind::Object) return static_cast<int>(n->v.size());
    if (k == JKind::String) return static_cast<int>(std::strlen(n->s ? n->s.get() : ""));
    return 0;
}
extern "C" bool fab_json_empty(void* h) { return fab_json_length(h) == 0; }

extern "C" bool fab_json_set_json(void* h, const char* k, void* v)        { return put_obj(h, k, copy_of(v)); }
extern "C" bool fab_json_set_null(void* h, const char* k)                 { return put_obj(h, k, node_new(JKind::Null)); }
extern "C" bool fab_json_set_str(void* h, const char* k, const char* s)   { auto n = node_new(JKind::String); n->s = fab::heap_dup(fab::safe_sv(s)); return put_obj(h, k, std::move(n)); }
extern "C" bool fab_json_set_int(void* h, const char* k, int x)           { auto n = node_new(JKind::Int);    n->i = x;      return put_obj(h, k, std::move(n)); }
extern "C" bool fab_json_set_long(void* h, const char* k, long long x)    { auto n = node_new(JKind::Int);    n->i = x;      return put_obj(h, k, std::move(n)); }
extern "C" bool fab_json_set_double(void* h, const char* k, double x)     { auto n = node_new(JKind::Double); n->d = x;      return put_obj(h, k, std::move(n)); }
extern "C" bool fab_json_set_bool(void* h, const char* k, unsigned char x){ auto n = node_new(JKind::Bool);   n->i = x & 1u; return put_obj(h, k, std::move(n)); }

extern "C" bool fab_json_addend_json(void* h, void* v)          { return put_arr(h, copy_of(v)); }
extern "C" bool fab_json_addend_null(void* h)                   { return put_arr(h, node_new(JKind::Null)); }
extern "C" bool fab_json_addend_str(void* h, const char* s)     { auto n = node_new(JKind::String); n->s = fab::heap_dup(fab::safe_sv(s)); return put_arr(h, std::move(n)); }
extern "C" bool fab_json_addend_int(void* h, int x)             { auto n = node_new(JKind::Int);    n->i = x;      return put_arr(h, std::move(n)); }
extern "C" bool fab_json_addend_long(void* h, long long x)      { auto n = node_new(JKind::Int);    n->i = x;      return put_arr(h, std::move(n)); }
extern "C" bool fab_json_addend_double(void* h, double x)       { auto n = node_new(JKind::Double); n->d = x;      return put_arr(h, std::move(n)); }
extern "C" bool fab_json_addend_bool(void* h, unsigned char x)  { auto n = node_new(JKind::Bool);   n->i = x & 1u; return put_arr(h, std::move(n)); }

extern "C" bool fab_json_insert_json(void* h, int i, void* v)
{
    if (kind_of(h) != JKind::Array) return false;
    auto* a = static_cast<JNode*>(h);
    if (i < 0 || static_cast<std::size_t>(i) > a->v.size()) return false;
    if (a->v.size() >= static_cast<std::size_t>(INT_MAX)) fab_oom();
    auto x = copy_of(v);
    a->v.insert_at(static_cast<std::size_t>(i), std::move(x));
    return true;
}

extern "C" bool fab_json_remove(void* h, const char* key)
{
    if (kind_of(h) != JKind::Object) return false;
    auto* n = static_cast<JNode*>(h);
    const int e = obj_find(n, fab::safe_sv(key));
    if (e < 0) return false;
    remove_idx(n, static_cast<std::size_t>(e));
    return true;
}

extern "C" bool fab_json_remove_at(void* h, int i)
{
    const auto k = kind_of(h);
    if (k != JKind::Array && k != JKind::Object) return false;
    auto* n = static_cast<JNode*>(h);
    if (i < 0 || static_cast<std::size_t>(i) >= n->v.size()) return false;
    remove_idx(n, static_cast<std::size_t>(i));
    return true;
}

extern "C" void fab_json_clear(void* h)
{
    const auto k = kind_of(h);
    if (k != JKind::Array && k != JKind::Object) return;
    auto* n = static_cast<JNode*>(h);
    n->v.clear();
    if (k == JKind::Object) n->k.clear();
}

extern "C" const char* fab_json_to_str(void* h)             { return dump(static_cast<JNode*>(h), 0); }
extern "C" const char* fab_json_pretty(void* h, int indent) { return dump(static_cast<JNode*>(h), indent); }
extern "C" void*       fab_json_copy(void* h)               { return h ? node_copy(static_cast<JNode*>(h)).release() : nullptr; }

extern "C" bool fab_json_equals(void* a, void* b)
{
    const JNode null_node{JKind::Null};
    return node_eq(a ? static_cast<JNode*>(a) : &null_node,
                   b ? static_cast<JNode*>(b) : &null_node);
}

#ifdef _MSC_VER
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#endif