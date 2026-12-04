//
// Created by Xomagat on 04.12.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#include "../alloc.h"

extern "C" void* fab_list_new_string();
extern "C" void  fab_list_addend_string(void* l, const char* v);
extern "C" void* fab_list_new_ptr();
extern "C" void  fab_list_addend_ptr(void* l, void* v);

enum JKind { J_NULL, J_BOOL, J_INT, J_DOUBLE, J_STRING, J_ARRAY, J_OBJECT };

// One node = one JSON value. Fields are shared between kinds to keep the code simple.
struct JNode
{
    int       kind;
    long long i;      // J_BOOL (0/1) and J_INT
    double    d;      // J_DOUBLE
    char*     s;      // J_STRING (malloc'ed, the node owns it)
    JNode**   v;      // J_ARRAY items / J_OBJECT values
    char**    k;      // J_OBJECT keys (malloc'ed), k[i] belongs to v[i]
    int       len, cap;
};

#define JN(h) ((JNode*)(h))

static JNode g_null_node;                          // zero-initialized -> kind == J_NULL
static thread_local char g_err[200] = "";

static inline const char* S(const char* x) { return x ? x : ""; }

// A null handle (failed parse) is treated as a JSON null everywhere
static inline int kind_of(void* h) { return h ? JN(h)->kind : J_NULL; }

// Copy for the tree: malloc, because the tree is freed by node_free
static char* dup_n(const char* s, size_t n)
{
    char* r = (char*)fab_xmalloc(n + 1);
    memcpy(r, s, n);
    r[n] = '\0';
    return r;
}

// Copy for FAB# code: bump allocator, never freed (like all strings in the lib)
static char* out_str(const char* s, size_t n)
{
    char* r = (char*)bump_alloc(n + 1);
    memcpy(r, s, n);
    r[n] = '\0';
    return r;
}

static JNode* node_new(int kind)
{
    auto* n = (JNode*)fab_xmalloc(sizeof(JNode));
    memset(n, 0, sizeof(JNode));
    n->kind = kind;
    return n;
}

static void node_free(JNode* n)
{
    if (!n) return;
    if (n->kind == J_STRING) free(n->s);
    if (n->kind == J_ARRAY || n->kind == J_OBJECT)
    {
        for (int i = 0; i < n->len; ++i)
        {
            node_free(n->v[i]);
            if (n->kind == J_OBJECT) free(n->k[i]);
        }
        free(n->v);
        free(n->k);
    }
    free(n);
}

// Room for `need` items (and keys, for an object)
static void reserve(JNode* n, int need)
{
    if (need <= n->cap) return;
    if (n->cap > INT_MAX / 2) fab_oom();
    int c = n->cap ? n->cap * 2 : 4;
    if (c < need) c = need;
    n->v = (JNode**)fab_xrealloc(n->v, (size_t)c * sizeof(JNode*));
    if (n->kind == J_OBJECT) n->k = (char**)fab_xrealloc(n->k, (size_t)c * sizeof(char*));
    n->cap = c;
}

static void arr_push(JNode* a, JNode* x)
{
    reserve(a, a->len + 1);
    a->v[a->len++] = x;
}

static int obj_find(const JNode* o, const char* key)
{
    for (int i = 0; i < o->len; ++i)
        if (strcmp(o->k[i], key) == 0) return i;
    return -1;
}

// Takes ownership of x, the key is copied. An existing key is replaced.
static void obj_put(JNode* o, const char* key, JNode* x)
{
    int e = obj_find(o, key);
    if (e >= 0) { node_free(o->v[e]); o->v[e] = x; return; }
    reserve(o, o->len + 1);
    o->k[o->len] = dup_n(key, strlen(key));
    o->v[o->len++] = x;
}

static void remove_idx(JNode* n, int i)
{
    node_free(n->v[i]);
    if (n->kind == J_OBJECT)
    {
        free(n->k[i]);
        memmove(n->k + i, n->k + i + 1, (size_t)(n->len - i - 1) * sizeof(char*));
    }
    memmove(n->v + i, n->v + i + 1, (size_t)(n->len - i - 1) * sizeof(JNode*));
    n->len--;
}

static JNode* node_copy(const JNode* n)
{
    JNode* r = node_new(n->kind);
    r->i = n->i;
    r->d = n->d;
    if (n->kind == J_STRING) r->s = dup_n(n->s, strlen(n->s));
    if (n->kind == J_ARRAY || n->kind == J_OBJECT)
    {
        reserve(r, n->len);
        for (int i = 0; i < n->len; ++i)
        {
            if (n->kind == J_OBJECT) r->k[i] = dup_n(n->k[i], strlen(n->k[i]));
            r->v[i] = node_copy(n->v[i]);
        }
        r->len = n->len;
    }
    return r;
}

// Deep equality. 1 == 1.0, the order of object keys does not matter.
static bool node_eq(const JNode* a, const JNode* b)
{
    if (a == b) return true;

    bool an = a->kind == J_INT || a->kind == J_DOUBLE;
    bool bn = b->kind == J_INT || b->kind == J_DOUBLE;
    if (an && bn)
    {
        if (a->kind == J_INT && b->kind == J_INT) return a->i == b->i;
        double x = a->kind == J_INT ? (double)a->i : a->d;
        double y = b->kind == J_INT ? (double)b->i : b->d;
        return x == y;
    }
    if (a->kind != b->kind) return false;

    switch (a->kind)
    {
    case J_NULL:   return true;
    case J_BOOL:   return a->i == b->i;
    case J_STRING: return strcmp(a->s, b->s) == 0;
    case J_ARRAY:
        if (a->len != b->len) return false;
        for (int i = 0; i < a->len; ++i)
            if (!node_eq(a->v[i], b->v[i])) return false;
        return true;
    case J_OBJECT:
        if (a->len != b->len) return false;
        for (int i = 0; i < a->len; ++i)
        {
            int e = obj_find(b, a->k[i]);
            if (e < 0 || !node_eq(a->v[i], b->v[e])) return false;
        }
        return true;
    }
    return false;
}

// ---------- parser: recursive descent, strict RFC 8259 ----------
struct JParser { const char* src; const char* p; int depth; };

static bool fail(JParser& ps, const char* msg)
{
    int line = 1, col = 1;
    for (const char* c = ps.src; c < ps.p; ++c)
    {
        if (*c == '\n') { ++line; col = 1; }
        else ++col;
    }
    snprintf(g_err, sizeof g_err, "json: line %d, column %d: %s", line, col, msg);
    return false;
}

static void skip_ws(JParser& ps)
{
    while (*ps.p == ' ' || *ps.p == '\t' || *ps.p == '\n' || *ps.p == '\r') ++ps.p;
}

// 4 hex digits -> value, or -1. Stops at the first bad character, so it never reads past '\0'.
static int hex4(const char* p)
{
    int v = 0;
    for (int i = 0; i < 4; ++i)
    {
        char c = p[i];
        int d;
        if      (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return -1;
        v = v * 16 + d;
    }
    return v;
}

static size_t put_utf8(char* o, unsigned cp)
{
    if (cp < 0x80)  { o[0] = (char)cp; return 1; }
    if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000)
    {
        o[0] = (char)(0xE0 | (cp >> 12));
        o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (cp >> 18));
    o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    o[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

// ps.p stands on the opening quote. On success: *out is a malloc'ed string, ps.p is after the closing quote.
static bool parse_string(JParser& ps, char** out)
{
    const char* q = ps.p + 1;

    // The decoded text is never longer than the raw text, so one buffer is enough
    const char* e = q;
    while (*e && *e != '"') { if (*e == '\\' && e[1]) ++e; ++e; }
    if (*e != '"') { ps.p = e; return fail(ps, "unterminated string"); }

    char* buf = (char*)fab_xmalloc((size_t)(e - q) + 1);
    size_t n = 0;
    auto bad = [&](const char* at, const char* msg) { free(buf); ps.p = at; return fail(ps, msg); };

    while (*q != '"')
    {
        unsigned char c = (unsigned char)*q;
        if (c < 0x20) return bad(q, "control character in a string (write \\n, \\t, ...)");
        if (c != '\\') { buf[n++] = (char)c; ++q; continue; }

        ++q;                                           // the character after the backslash
        switch (*q)
        {
        case '"':  buf[n++] = '"';  ++q; break;
        case '\\': buf[n++] = '\\'; ++q; break;
        case '/':  buf[n++] = '/';  ++q; break;
        case 'b':  buf[n++] = '\b'; ++q; break;
        case 'f':  buf[n++] = '\f'; ++q; break;
        case 'n':  buf[n++] = '\n'; ++q; break;
        case 'r':  buf[n++] = '\r'; ++q; break;
        case 't':  buf[n++] = '\t'; ++q; break;
        case 'u':
        {
            int u = hex4(q + 1);
            if (u < 0) return bad(q, "bad \\u escape");
            q += 5;
            unsigned cp = (unsigned)u;

            if (cp >= 0xD800 && cp <= 0xDBFF)          // high surrogate: the low one must follow
            {
                int lo = (q[0] == '\\' && q[1] == 'u') ? hex4(q + 2) : -1;
                if (lo < 0xDC00 || lo > 0xDFFF) return bad(q, "lone surrogate in a \\u escape");
                cp = 0x10000 + ((cp - 0xD800) << 10) + ((unsigned)lo - 0xDC00);
                q += 6;
            }
            else if (cp >= 0xDC00 && cp <= 0xDFFF)
                return bad(q, "lone surrogate in a \\u escape");

            if (cp == 0) return bad(q, "\\u0000 is not supported: a FAB# string ends at the zero byte");
            n += put_utf8(buf + n, cp);
            break;
        }
        default: return bad(q, "unknown escape sequence");
        }
    }

    buf[n] = '\0';
    ps.p = q + 1;
    *out = buf;
    return true;
}

static inline bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool parse_number(JParser& ps, JNode** out)
{
    const char* s = ps.p;
    const char* p = s;

    // JSON grammar: -? (0 | [1-9][0-9]*) (. [0-9]+)? ([eE] [+-]? [0-9]+)?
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
        bool neg = (*d == '-');
        if (neg) ++d;

        unsigned long long m = 0;
        bool over = false;
        for (; d < p; ++d)
        {
            unsigned dg = (unsigned)(*d - '0');
            if (m > (ULLONG_MAX - dg) / 10) { over = true; break; }
            m = m * 10 + dg;
        }
        if (!over && (neg ? m <= 9223372036854775808ULL : m <= 9223372036854775807ULL))
        {
            JNode* n = node_new(J_INT);
            n->i = neg ? (long long)(0ULL - m) : (long long)m;
            *out = n;
            return true;
        }
        // does not fit into long long: fall through and keep it as a double
    }

    // strtod gets a copy of exactly the validated text: on the original it could eat "0x1F" or "inf"
    char* tmp = dup_n(s, (size_t)(p - s));
    double v = strtod(tmp, nullptr);
    free(tmp);
    if (v - v != 0.0) { ps.p = s; return fail(ps, "number is out of range"); }

    JNode* n = node_new(J_DOUBLE);
    n->d = v;
    *out = n;
    return true;
}

static bool parse_value(JParser& ps, JNode** out);

static bool parse_array(JParser& ps, JNode** out)
{
    if (++ps.depth > 512) return fail(ps, "nesting is too deep (limit is 512)");
    ++ps.p;                                            // '['
    JNode* a = node_new(J_ARRAY);

    skip_ws(ps);
    if (*ps.p == ']') ++ps.p;
    else for (;;)
    {
        JNode* x;
        if (!parse_value(ps, &x)) { node_free(a); return false; }
        arr_push(a, x);

        skip_ws(ps);
        if (*ps.p == ',') { ++ps.p; continue; }
        if (*ps.p == ']') { ++ps.p; break; }
        node_free(a);
        return fail(ps, "',' or ']' expected");
    }

    --ps.depth;
    *out = a;
    return true;
}

static bool parse_object(JParser& ps, JNode** out)
{
    if (++ps.depth > 512) return fail(ps, "nesting is too deep (limit is 512)");
    ++ps.p;                                            // '{'
    JNode* o = node_new(J_OBJECT);

    skip_ws(ps);
    if (*ps.p == '}') ++ps.p;
    else for (;;)
    {
        skip_ws(ps);
        if (*ps.p != '"') { node_free(o); return fail(ps, "string key expected"); }

        char* key;
        if (!parse_string(ps, &key)) { node_free(o); return false; }

        skip_ws(ps);
        if (*ps.p != ':') { free(key); node_free(o); return fail(ps, "':' expected"); }
        ++ps.p;

        JNode* x;
        if (!parse_value(ps, &x)) { free(key); node_free(o); return false; }
        obj_put(o, key, x);                            // duplicate keys: the last one wins
        free(key);

        skip_ws(ps);
        if (*ps.p == ',') { ++ps.p; continue; }
        if (*ps.p == '}') { ++ps.p; break; }
        node_free(o);
        return fail(ps, "',' or '}' expected");
    }

    --ps.depth;
    *out = o;
    return true;
}

static bool parse_value(JParser& ps, JNode** out)
{
    skip_ws(ps);
    char c = *ps.p;

    if (c == '{') return parse_object(ps, out);
    if (c == '[') return parse_array(ps, out);

    if (c == '"')
    {
        char* s;
        if (!parse_string(ps, &s)) return false;
        JNode* n = node_new(J_STRING);
        n->s = s;
        *out = n;
        return true;
    }
    if (c == '-' || is_digit(c)) return parse_number(ps, out);

    if (strncmp(ps.p, "true", 4) == 0)  { ps.p += 4; *out = node_new(J_BOOL); (*out)->i = 1; return true; }
    if (strncmp(ps.p, "false", 5) == 0) { ps.p += 5; *out = node_new(J_BOOL); return true; }
    if (strncmp(ps.p, "null", 4) == 0)  { ps.p += 4; *out = node_new(J_NULL); return true; }

    return fail(ps, c == '\0' ? "unexpected end of text" : "unexpected character");
}

// ---------- writer ----------
struct Buf { char* d; size_t len, cap; };

static void b_reserve(Buf& b, size_t add)
{
    if (b.len + add + 1 <= b.cap) return;
    size_t c = b.cap ? b.cap : 128;
    while (c < b.len + add + 1) c *= 2;
    b.d = (char*)fab_xrealloc(b.d, c);
    b.cap = c;
}
static void b_put(Buf& b, const char* s, size_t n) { b_reserve(b, n); memcpy(b.d + b.len, s, n); b.len += n; }
static void b_ch(Buf& b, char c)                   { b_put(b, &c, 1); }

static void put_quoted(Buf& b, const char* s)
{
    b_ch(b, '"');
    const char* run = s;                               // start of the part that needs no escaping
    for (const char* p = s; ; ++p)
    {
        unsigned char c = (unsigned char)*p;
        if (c >= 0x20 && c != '"' && c != '\\') continue;

        b_put(b, run, (size_t)(p - run));
        if (c == 0) break;

        switch (c)
        {
        case '"':  b_put(b, "\\\"", 2); break;
        case '\\': b_put(b, "\\\\", 2); break;
        case '\n': b_put(b, "\\n", 2);  break;
        case '\r': b_put(b, "\\r", 2);  break;
        case '\t': b_put(b, "\\t", 2);  break;
        case '\b': b_put(b, "\\b", 2);  break;
        case '\f': b_put(b, "\\f", 2);  break;
        default:
        {
            char t[8];
            snprintf(t, sizeof t, "\\u%04x", c);
            b_put(b, t, 6);
        }
        }
        run = p + 1;
    }
    b_ch(b, '"');
}

// The shortest text that reads back to the same double: 15, 16 or 17 digits
static void put_double(Buf& b, double v)
{
    if (v != v || v - v != 0.0) { b_put(b, "null", 4); return; }   // JSON has no NaN / inf

    char t[40];
    int n = 0;
    for (int prec = 15; prec <= 17; ++prec)
    {
        n = snprintf(t, sizeof t, "%.*g", prec, v);
        if (strtod(t, nullptr) == v) break;
    }
    bool plain = true;
    for (int i = 0; i < n; ++i)
        if (t[i] == '.' || t[i] == 'e' || t[i] == 'E') plain = false;

    b_put(b, t, (size_t)n);
    if (plain) b_put(b, ".0", 2);                      // 3.0 stays a double after a round trip
}

static void put_nl(Buf& b, int indent, int level)
{
    if (indent <= 0) return;
    b_ch(b, '\n');
    size_t n = (size_t)indent * (size_t)level;
    b_reserve(b, n);
    memset(b.d + b.len, ' ', n);
    b.len += n;
}

static void write_node(Buf& b, const JNode* n, int indent, int level)
{
    switch (n->kind)
    {
    case J_NULL:   b_put(b, "null", 4); break;
    case J_BOOL:   if (n->i) b_put(b, "true", 4); else b_put(b, "false", 5); break;
    case J_INT:
    {
        char t[24];
        int k = snprintf(t, sizeof t, "%lld", n->i);
        b_put(b, t, (size_t)k);
        break;
    }
    case J_DOUBLE: put_double(b, n->d); break;
    case J_STRING: put_quoted(b, n->s); break;

    case J_ARRAY:
        if (n->len == 0) { b_put(b, "[]", 2); break; }
        b_ch(b, '[');
        for (int i = 0; i < n->len; ++i)
        {
            if (i) b_ch(b, ',');
            put_nl(b, indent, level + 1);
            write_node(b, n->v[i], indent, level + 1);
        }
        put_nl(b, indent, level);
        b_ch(b, ']');
        break;

    case J_OBJECT:
        if (n->len == 0) { b_put(b, "{}", 2); break; }
        b_ch(b, '{');
        for (int i = 0; i < n->len; ++i)
        {
            if (i) b_ch(b, ',');
            put_nl(b, indent, level + 1);
            put_quoted(b, n->k[i]);
            b_ch(b, ':');
            if (indent > 0) b_ch(b, ' ');
            write_node(b, n->v[i], indent, level + 1);
        }
        put_nl(b, indent, level);
        b_ch(b, '}');
        break;
    }
}

static int clamp_indent(int x) { return x < 0 ? 0 : (x > 16 ? 16 : x); }

static const char* dump(const JNode* n, int indent)
{
    Buf b{};
    write_node(b, n ? n : &g_null_node, clamp_indent(indent), 0);
    b_reserve(b, 0);
    char* r = out_str(b.d, b.len);
    free(b.d);
    return r;
}

// ---------- exports: create ----------
extern "C" void* fab_json_object() { return node_new(J_OBJECT); }
extern "C" void* fab_json_array()  { return node_new(J_ARRAY); }
extern "C" void* fab_json_null()   { return node_new(J_NULL); }

// Bool arrives from the compiler as i1: the upper bits are not defined, so mask with & 1
extern "C" void* fab_json_from_bool(unsigned char x)  { auto* n = node_new(J_BOOL);   n->i = x & 1; return n; }
extern "C" void* fab_json_from_int(int x)             { auto* n = node_new(J_INT);    n->i = x;     return n; }
extern "C" void* fab_json_from_long(long long x)      { auto* n = node_new(J_INT);    n->i = x;     return n; }
extern "C" void* fab_json_from_double(double x)       { auto* n = node_new(J_DOUBLE); n->d = x;     return n; }
extern "C" void* fab_json_from_str(const char* s)
{
    auto* n = node_new(J_STRING);
    n->s = dup_n(S(s), strlen(S(s)));
    return n;
}

extern "C" void fab_json_free(void* h) { node_free(JN(h)); }

// ---------- parse / load / save ----------
extern "C" void* fab_json_parse(const char* text)
{
    text = S(text);
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
        text += 3;                                     // UTF-8 BOM, Windows editors like to add it

    JParser ps{text, text, 0};
    JNode* root;
    if (!parse_value(ps, &root)) return nullptr;

    skip_ws(ps);
    if (*ps.p) { node_free(root); fail(ps, "unexpected text after the value"); return nullptr; }

    g_err[0] = '\0';
    return root;
}

extern "C" bool fab_json_valid(const char* text)
{
    void* r = fab_json_parse(text);
    node_free(JN(r));
    return r != nullptr;
}

extern "C" const char* fab_json_error() { return out_str(g_err, strlen(g_err)); }

extern "C" void* fab_json_load(const char* path)
{
    FILE* f = fopen(S(path), "rb");
    if (!f) { snprintf(g_err, sizeof g_err, "json: cannot open '%s'", S(path)); return nullptr; }

    size_t cap = 4096, len = 0;
    char* buf = (char*)fab_xmalloc(cap);
    for (;;)
    {
        if (len + 1 >= cap) { cap *= 2; buf = (char*)fab_xrealloc(buf, cap); }
        size_t n = fread(buf + len, 1, cap - len - 1, f);
        if (n == 0) break;
        len += n;
    }
    fclose(f);
    buf[len] = '\0';

    void* r = fab_json_parse(buf);
    free(buf);
    return r;
}

extern "C" bool fab_json_save(void* h, const char* path, int indent)
{
    Buf b{};
    indent = clamp_indent(indent);
    write_node(b, h ? JN(h) : &g_null_node, indent, 0);
    if (indent > 0) b_ch(b, '\n');

    FILE* f = fopen(S(path), "wb");
    if (!f) { free(b.d); snprintf(g_err, sizeof g_err, "json: cannot write '%s'", S(path)); return false; }
    bool ok = fwrite(b.d, 1, b.len, f) == b.len;
    if (fclose(f) != 0) ok = false;
    free(b.d);
    return ok;
}

extern "C" const char* fab_json_quote(const char* s)
{
    Buf b{};
    put_quoted(b, S(s));
    b_reserve(b, 0);
    char* r = out_str(b.d, b.len);
    free(b.d);
    return r;
}

// ---------- kind ----------
extern "C" bool fab_json_is_valid(void* h)  { return h != nullptr; }   // false only after a failed parse
extern "C" bool fab_json_is_null(void* h)   { return kind_of(h) == J_NULL; }
extern "C" bool fab_json_is_bool(void* h)   { return kind_of(h) == J_BOOL; }
extern "C" bool fab_json_is_int(void* h)    { return kind_of(h) == J_INT; }
extern "C" bool fab_json_is_double(void* h) { return kind_of(h) == J_DOUBLE; }
extern "C" bool fab_json_is_number(void* h) { int k = kind_of(h); return k == J_INT || k == J_DOUBLE; }
extern "C" bool fab_json_is_string(void* h) { return kind_of(h) == J_STRING; }
extern "C" bool fab_json_is_array(void* h)  { return kind_of(h) == J_ARRAY; }
extern "C" bool fab_json_is_object(void* h) { return kind_of(h) == J_OBJECT; }

extern "C" const char* fab_json_type(void* h)
{
    static const char* T[] = {"null", "bool", "int", "double", "string", "array", "object"};
    return T[kind_of(h)];
}

// ---------- values ----------
static bool as_ll(void* h, long long* out)
{
    if (kind_of(h) == J_INT) { *out = JN(h)->i; return true; }
    if (kind_of(h) == J_DOUBLE)
    {
        double d = JN(h)->d;
        if (d != d) return false;
        if (d >= 9223372036854775807.0)       *out = LLONG_MAX;
        else if (d <= -9223372036854775808.0) *out = LLONG_MIN;
        else                                  *out = (long long)d;   // truncation, like cast<int>
        return true;
    }
    return false;
}

extern "C" const char* fab_json_as_str(void* h, const char* fb)
{
    if (kind_of(h) == J_STRING) return out_str(JN(h)->s, strlen(JN(h)->s));
    return S(fb);
}
extern "C" long long fab_json_as_long(void* h, long long fb)
{
    long long v;
    return as_ll(h, &v) ? v : fb;
}
extern "C" int fab_json_as_int(void* h, int fb)
{
    long long v;
    if (!as_ll(h, &v)) return fb;
    return v > INT_MAX ? INT_MAX : (v < INT_MIN ? INT_MIN : (int)v);
}
extern "C" double fab_json_as_double(void* h, double fb)
{
    if (kind_of(h) == J_INT)    return (double)JN(h)->i;
    if (kind_of(h) == J_DOUBLE) return JN(h)->d;
    return fb;
}
extern "C" bool fab_json_as_bool(void* h, unsigned char fb)
{
    if (kind_of(h) == J_BOOL) return JN(h)->i != 0;
    return (fb & 1) != 0;
}

// ---------- access ----------
// The "ref" prefix matters: the compiler must NOT free what these return (see the patch below)
extern "C" void* fab_json_ref_key(void* h, const char* key)
{
    if (kind_of(h) != J_OBJECT) return nullptr;
    int e = obj_find(JN(h), S(key));
    return e >= 0 ? JN(h)->v[e] : nullptr;
}

// Array element, or the i-th value of an object (in insertion order)
extern "C" void* fab_json_ref_index(void* h, int i)
{
    int k = kind_of(h);
    if ((k != J_ARRAY && k != J_OBJECT) || i < 0 || i >= JN(h)->len) return nullptr;
    return JN(h)->v[i];
}

// "user.tags[2].name": keys through '.', array indexes through [n]
extern "C" void* fab_json_ref_path(void* h, const char* path)
{
    JNode* cur = JN(h);
    const char* p = S(path);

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
            if (cur->kind != J_ARRAY || idx >= cur->len) return nullptr;
            cur = cur->v[idx];
        }
        else
        {
            const char* e = p;
            while (*e && *e != '.' && *e != '[') ++e;
            if (cur->kind != J_OBJECT) return nullptr;

            size_t n = (size_t)(e - p);
            int f = -1;
            for (int i = 0; i < cur->len; ++i)
                if (strncmp(cur->k[i], p, n) == 0 && cur->k[i][n] == '\0') { f = i; break; }
            if (f < 0) return nullptr;

            cur = cur->v[f];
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

extern "C" bool fab_json_has(void* h, const char* key) { return fab_json_ref_key(h, key) != nullptr; }

extern "C" void* fab_json_keys(void* h)
{
    void* l = fab_list_new_string();
    if (kind_of(h) == J_OBJECT)
        for (int i = 0; i < JN(h)->len; ++i)
            fab_list_addend_string(l, out_str(JN(h)->k[i], strlen(JN(h)->k[i])));
    return l;
}

// A new list that holds borrowed children. Freeing the list does not touch the nodes.
extern "C" void* fab_json_items(void* h)
{
    void* l = fab_list_new_ptr();
    int k = kind_of(h);
    if (k == J_ARRAY || k == J_OBJECT)
        for (int i = 0; i < JN(h)->len; ++i)
            fab_list_addend_ptr(l, JN(h)->v[i]);
    return l;
}

extern "C" const char* fab_json_key_at(void* h, int i)
{
    if (kind_of(h) != J_OBJECT || i < 0 || i >= JN(h)->len) return "";
    return out_str(JN(h)->k[i], strlen(JN(h)->k[i]));
}

extern "C" int fab_json_length(void* h)
{
    int k = kind_of(h);
    if (k == J_ARRAY || k == J_OBJECT) return JN(h)->len;
    if (k == J_STRING) return (int)strlen(JN(h)->s);
    return 0;
}
extern "C" bool fab_json_empty(void* h) { return fab_json_length(h) == 0; }

// ---------- change ----------
static bool put_obj(void* h, const char* key, JNode* x)
{
    if (kind_of(h) != J_OBJECT) { node_free(x); return false; }
    obj_put(JN(h), S(key), x);
    return true;
}
static bool put_arr(void* h, JNode* x)
{
    if (kind_of(h) != J_ARRAY) { node_free(x); return false; }
    arr_push(JN(h), x);
    return true;
}

// A json argument is copied first, then the receiver is changed:
// that is why  o.set("me", o)  and  a.addend(a.get(0))  are safe.
static JNode* copy_of(void* v) { return v ? node_copy(JN(v)) : node_new(J_NULL); }

extern "C" bool fab_json_set_json(void* h, const char* k, void* v)   { return put_obj(h, k, copy_of(v)); }
extern "C" bool fab_json_set_null(void* h, const char* k)            { return put_obj(h, k, node_new(J_NULL)); }
extern "C" bool fab_json_set_str(void* h, const char* k, const char* s)
{
    auto* n = node_new(J_STRING); n->s = dup_n(S(s), strlen(S(s)));
    return put_obj(h, k, n);
}
extern "C" bool fab_json_set_int(void* h, const char* k, int x)       { auto* n = node_new(J_INT);    n->i = x;     return put_obj(h, k, n); }
extern "C" bool fab_json_set_long(void* h, const char* k, long long x){ auto* n = node_new(J_INT);    n->i = x;     return put_obj(h, k, n); }
extern "C" bool fab_json_set_double(void* h, const char* k, double x) { auto* n = node_new(J_DOUBLE); n->d = x;     return put_obj(h, k, n); }
extern "C" bool fab_json_set_bool(void* h, const char* k, unsigned char x) { auto* n = node_new(J_BOOL); n->i = x & 1; return put_obj(h, k, n); }

extern "C" bool fab_json_addend_json(void* h, void* v)   { return put_arr(h, copy_of(v)); }
extern "C" bool fab_json_addend_null(void* h)            { return put_arr(h, node_new(J_NULL)); }
extern "C" bool fab_json_addend_str(void* h, const char* s)
{
    auto* n = node_new(J_STRING); n->s = dup_n(S(s), strlen(S(s)));
    return put_arr(h, n);
}
extern "C" bool fab_json_addend_int(void* h, int x)       { auto* n = node_new(J_INT);    n->i = x; return put_arr(h, n); }
extern "C" bool fab_json_addend_long(void* h, long long x){ auto* n = node_new(J_INT);    n->i = x; return put_arr(h, n); }
extern "C" bool fab_json_addend_double(void* h, double x) { auto* n = node_new(J_DOUBLE); n->d = x; return put_arr(h, n); }
extern "C" bool fab_json_addend_bool(void* h, unsigned char x) { auto* n = node_new(J_BOOL); n->i = x & 1; return put_arr(h, n); }

extern "C" bool fab_json_insert_json(void* h, int i, void* v)
{
    if (kind_of(h) != J_ARRAY || i < 0 || i > JN(h)->len) return false;
    JNode* a = JN(h);
    JNode* x = copy_of(v);
    reserve(a, a->len + 1);
    memmove(a->v + i + 1, a->v + i, (size_t)(a->len - i) * sizeof(JNode*));
    a->v[i] = x;
    a->len++;
    return true;
}

extern "C" bool fab_json_remove(void* h, const char* key)
{
    if (kind_of(h) != J_OBJECT) return false;
    int e = obj_find(JN(h), S(key));
    if (e < 0) return false;
    remove_idx(JN(h), e);
    return true;
}

extern "C" bool fab_json_remove_at(void* h, int i)
{
    int k = kind_of(h);
    if ((k != J_ARRAY && k != J_OBJECT) || i < 0 || i >= JN(h)->len) return false;
    remove_idx(JN(h), i);
    return true;
}

extern "C" void fab_json_clear(void* h)
{
    int k = kind_of(h);
    if (k != J_ARRAY && k != J_OBJECT) return;
    JNode* n = JN(h);
    for (int i = 0; i < n->len; ++i)
    {
        node_free(n->v[i]);
        if (k == J_OBJECT) free(n->k[i]);
    }
    n->len = 0;
}

// ---------- output, copy, compare ----------
extern "C" const char* fab_json_to_str(void* h)             { return dump(JN(h), 0); }
extern "C" const char* fab_json_pretty(void* h, int indent) { return dump(JN(h), indent); }
extern "C" void* fab_json_copy(void* h)                     { return h ? node_copy(JN(h)) : nullptr; }

extern "C" bool fab_json_equals(void* a, void* b)
{
    return node_eq(a ? JN(a) : &g_null_node, b ? JN(b) : &g_null_node);
}