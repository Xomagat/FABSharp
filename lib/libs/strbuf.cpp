//
// Created by Xomagat on 07.11.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include "fab_cpp.h"

extern "C" int         fab_list_length_string(void* l);
extern "C" const char* fab_list_get_string(void* l, int i);
extern "C" bool        fab_file_put(void* f, const char* s);

namespace
{

struct FabSb
{
    fab::StringBuilder sb;
    explicit FabSb(std::size_t cap = 64) : sb(cap) {}
};

void sb_put_i64(FabSb* s, long long x)
{
    if (!s) return;
    char buf[24];
    char* e = buf + sizeof(buf);
    const bool neg = x < 0;
    unsigned long long u = neg ? (0ULL - static_cast<unsigned long long>(x))
                               : static_cast<unsigned long long>(x);
    do { *--e = static_cast<char>('0' + (u % 10)); u /= 10; } while (u);
    if (neg) *--e = '-';
    s->sb.append(std::string_view(e, static_cast<std::size_t>(buf + sizeof(buf) - e)));
}

void sb_put_fp(FabSb* s, const char* fmt, double v)
{
    if (!s) return;
    char buf[48];
    const int n = fab::format_fp_c(buf, sizeof(buf), fmt, v);
    if (n > 0) s->sb.append(std::string_view(buf, static_cast<std::size_t>(n)));
}

} // namespace

extern "C" void* fab_sb_new() { return fab::make_unique<FabSb>(64).release(); }

extern "C" void fab_sb_append(void* h, const char* t)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || !t) return;
    s->sb.append(t);
}

extern "C" void fab_sb_append_char(void* h, char c)
{
    auto* s = static_cast<FabSb*>(h);
    if (s) s->sb.push_back(c);
}

extern "C" int  fab_sb_length(void* h) { return h ? static_cast<int>(static_cast<FabSb*>(h)->sb.size()) : 0; }
extern "C" void fab_sb_clear(void* h)  { if (h) static_cast<FabSb*>(h)->sb.clear(); }

extern "C" const char* fab_sb_to_str(void* h)
{
    auto* s = static_cast<FabSb*>(h);
    return s ? s->sb.to_bump() : "";
}

extern "C" void fab_sb_free(void* h) { fab::UniquePtr<FabSb> guard(static_cast<FabSb*>(h)); }

extern "C" void* fab_sb_from(const char* t)
{
    auto s = fab::make_unique<FabSb>(64);
    if (t) s->sb.append(t);
    return s.release();
}

extern "C" void* fab_sb_with_capacity(int n)
{
    const std::size_t cap = (n > 64) ? (static_cast<std::size_t>(n) + 1) : 64;
    return fab::make_unique<FabSb>(cap).release();
}

extern "C" void* fab_sb_copy(void* h)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s) return nullptr;
    auto r = fab::make_unique<FabSb>(s->sb.size() + 1);
    r->sb.append(s->sb.view());
    return r.release();
}

extern "C" void fab_sb_append_short(void* h, short x)      { sb_put_i64(static_cast<FabSb*>(h), x); }
extern "C" void fab_sb_append_int(void* h, int x)          { sb_put_i64(static_cast<FabSb*>(h), x); }
extern "C" void fab_sb_append_long(void* h, long long x)   { sb_put_i64(static_cast<FabSb*>(h), x); }
extern "C" void fab_sb_append_float(void* h, float x)      { sb_put_fp(static_cast<FabSb*>(h), "%.9g", static_cast<double>(x)); }
extern "C" void fab_sb_append_double(void* h, double x)    { sb_put_fp(static_cast<FabSb*>(h), "%.17g", x); }

extern "C" void fab_sb_append_bool(void* h, unsigned char x)
{
    auto* s = static_cast<FabSb*>(h);
    if (s) s->sb.append((x & 1u) ? "true" : "false");
}

extern "C" void fab_sb_append_line(void* h, const char* t)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s) return;
    if (t) s->sb.append(t);
    s->sb.push_back('\n');
}

extern "C" void fab_sb_append_repeat(void* h, const char* t, int n)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || !t || n <= 0) return;
    const std::string_view sv(t);
    if (sv.empty()) return;

    fab::CString copy = fab::heap_dup(sv);
    const auto cnt = static_cast<std::size_t>(n);
    if (cnt > (std::numeric_limits<std::size_t>::max() - s->sb.size() - 1) / sv.size()) return;
    s->sb.reserve_extra(sv.size() * cnt);
    const std::string_view safe(copy.get(), sv.size());
    for (int i = 0; i < n; ++i) s->sb.append(safe);
}

extern "C" void fab_sb_append_char_repeat(void* h, char c, int n)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || n <= 0) return;
    s->sb.append_fill(c, static_cast<std::size_t>(n));
}

extern "C" void fab_sb_append_join(void* h, void* list, const char* sep)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || !list) return;
    const std::string_view sp = fab::safe_sv(sep);
    const int n = fab_list_length_string(list);
    for (int i = 0; i < n; ++i)
    {
        if (i && !sp.empty()) s->sb.append(sp);
        const char* t = fab_list_get_string(list, i);
        if (t) s->sb.append(t);
    }
}

extern "C" void fab_sb_insert(void* h, int pos, const char* t)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || !t || pos < 0) return;
    s->sb.insert(static_cast<std::size_t>(pos), t);
}

extern "C" void fab_sb_remove(void* h, int pos, int len)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || pos < 0 || len <= 0) return;
    s->sb.remove(static_cast<std::size_t>(pos), static_cast<std::size_t>(len));
}

extern "C" void fab_sb_truncate(void* h, int n)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || n < 0) return;
    s->sb.truncate(static_cast<std::size_t>(n));
}

extern "C" void fab_sb_reverse(void* h)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || s->sb.size() < 2) return;
    fab::reverse_chars(s->sb.data(), s->sb.size());
}

extern "C" void fab_sb_set_at(void* h, int i, char c)
{
    auto* s = static_cast<FabSb*>(h);
    if (s && i >= 0 && static_cast<std::size_t>(i) < s->sb.size())
        s->sb.data()[i] = c;
}

extern "C" int fab_sb_replace(void* h, const char* from, const char* to)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || !from || !*from) return 0;
    const std::string_view sf(from);
    const std::string_view st = fab::safe_sv(to);
    const std::string_view src = s->sb.view();

    std::size_t cnt = 0;
    std::size_t pos = 0;
    while ((pos = fab::sv_find(src, sf, pos)) != std::string_view::npos)
    {
        ++cnt;
        pos += sf.size();
    }
    if (cnt == 0) return 0;

    const std::size_t base_len = src.size() - cnt * sf.size();
    if (!st.empty() && cnt > (std::numeric_limits<std::size_t>::max() - base_len - 1) / st.size())
        fab_oom();

    fab::StringBuilder out(std::max<std::size_t>(64, base_len + cnt * st.size() + 1));
    std::size_t cur = 0;
    while ((pos = fab::sv_find(src, sf, cur)) != std::string_view::npos)
    {
        out.append(fab::subview(src, cur, pos - cur));
        out.append(st);
        cur = pos + sf.size();
    }
    out.append(fab::subview(src, cur));
    s->sb = std::move(out);
    return static_cast<int>(cnt);
}

extern "C" bool fab_sb_is_empty(void* h) { return !h || static_cast<FabSb*>(h)->sb.empty(); }
extern "C" int  fab_sb_capacity(void* h) { return h ? static_cast<int>(static_cast<FabSb*>(h)->sb.capacity()) : 0; }

extern "C" char fab_sb_at(void* h, int i)
{
    auto* s = static_cast<FabSb*>(h);
    return (s && i >= 0 && static_cast<std::size_t>(i) < s->sb.size()) ? s->sb.c_str()[i] : '\0';
}

extern "C" int fab_sb_find(void* h, const char* t)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || !t) return -1;
    const std::size_t p = fab::sv_find(s->sb.view(), t);
    return p == std::string_view::npos ? -1 : static_cast<int>(p);
}

extern "C" bool fab_sb_contains(void* h, const char* t)    { return fab_sb_find(h, t) >= 0; }
extern "C" bool fab_sb_starts_with(void* h, const char* t) { return h && t && static_cast<FabSb*>(h)->sb.view().starts_with(t); }
extern "C" bool fab_sb_ends_with(void* h, const char* t)   { return h && t && static_cast<FabSb*>(h)->sb.view().ends_with(t); }

extern "C" const char* fab_sb_substr(void* h, int start, int len)
{
    auto* s = static_cast<FabSb*>(h);
    if (!s || start < 0 || len <= 0 || static_cast<std::size_t>(start) >= s->sb.size())
        return "";
    return fab::bump_dup(fab::subview(s->sb.view(), static_cast<std::size_t>(start), static_cast<std::size_t>(len)));
}

extern "C" void fab_sb_print(void* h)
{
    auto* s = static_cast<FabSb*>(h);
    if (s && !s->sb.empty()) std::fwrite(s->sb.c_str(), 1, s->sb.size(), stdout);
}

extern "C" void fab_sb_println(void* h) { fab_sb_print(h); std::fputc('\n', stdout); }

extern "C" bool fab_sb_write_to(void* h, void* file)
{
    auto* s = static_cast<FabSb*>(h);
    return s && fab_file_put(file, s->sb.c_str());
}
