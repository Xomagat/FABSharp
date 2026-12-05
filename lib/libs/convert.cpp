//
// Created by Xomagat on 24.11.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#include "fab_cpp.h"

namespace
{

constexpr const char DIGITS[] = "0123456789abcdefghijklmnopqrstuvwxyz";
constexpr const char B64[]    = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

constexpr int digit_of(char c) noexcept
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'z') return c - 'a' + 10;
    if (c >= 'A' && c <= 'Z') return c - 'A' + 10;
    return -1;
}

bool ieq(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool parse_mag(const char* raw, int base, bool& neg, unsigned long long& mag) noexcept
{
    std::string_view s = fab::safe_sv(raw);
    if (base < 2 || base > 36 || s.empty()) return false;

    neg = false;
    if (s.front() == '-' || s.front() == '+')
    {
        neg = (s.front() == '-');
        s.remove_prefix(1);
    }

    if (s.size() >= 2 && s[0] == '0')
    {
        const char p = static_cast<char>(std::tolower(static_cast<unsigned char>(s[1])));
        if ((base == 16 && p == 'x') || (base == 2 && p == 'b') || (base == 8 && p == 'o'))
            s.remove_prefix(2);
    }
    if (s.empty()) return false;

    unsigned long long v = 0;
    const auto ubase = static_cast<unsigned long long>(base);
    for (char ch : s)
    {
        const int d = digit_of(ch);
        if (d < 0 || d >= base) return false;
        const auto ud = static_cast<unsigned long long>(d);
        if (v > (ULLONG_MAX - ud) / ubase) return false;
        v = v * ubase + ud;
    }
    mag = v;
    return true;
}

bool parse_i64(const char* s, int base, long long& out) noexcept
{
    bool neg = false;
    unsigned long long m = 0;
    if (!parse_mag(s, base, neg, m)) return false;

    if (neg)
    {
        if (m > 9223372036854775808ULL) return false;
        out = static_cast<long long>(0ULL - m);
    }
    else
    {
        if (m > 9223372036854775807ULL) return false;
        out = static_cast<long long>(m);
    }
    return true;
}

bool parse_unsigned(const char* s, int base, unsigned long long& out) noexcept
{
    bool neg = false;
    unsigned long long m = 0;
    if (!parse_mag(s, base, neg, m) || (neg && m != 0)) return false;
    out = m;
    return true;
}

char* fmt_base(unsigned long long mag, bool neg, int base)
{
    char buf[72];
    char* p = buf + sizeof(buf);
    const auto ubase = static_cast<unsigned long long>(base);
    do { *--p = DIGITS[mag % ubase]; mag /= ubase; } while (mag);
    if (neg) *--p = '-';
    return fab::bump_dup(std::string_view(p, static_cast<std::size_t>(buf + sizeof(buf) - p)));
}

bool parse_dbl(const char* raw, double& out) noexcept
{
    const std::string_view s = fab::safe_sv(raw);
    if (s.empty()) return false;
    for (char ch : s)
    {
        if (!((ch >= '0' && ch <= '9') || ch == '+' || ch == '-' || ch == '.' || ch == 'e' || ch == 'E'))
            return false;
    }
    char* end = nullptr;
    const double v = fab::strtod_c(s.data(), &end);
    if (end == s.data() || !end || *end != '\0') return false;
    out = v;
    return true;
}

int bool_of(const char* raw) noexcept
{
    const std::string_view s = fab::safe_sv(raw);
    static constexpr std::string_view T[] = {"true", "1", "yes", "on", "y"};
    static constexpr std::string_view F[] = {"false", "0", "no", "off", "n"};
    for (auto t : T) if (ieq(s, t)) return 1;
    for (auto f : F) if (ieq(s, f)) return 0;
    return -1;
}

constexpr int b64_val(char c) noexcept
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int roman_val(char c) noexcept
{
    switch (std::tolower(static_cast<unsigned char>(c)))
    {
        case 'i': return 1;    case 'v': return 5;   case 'x': return 10;
        case 'l': return 50;   case 'c': return 100; case 'd': return 500;
        case 'm': return 1000;
        default:  return 0;
    }
}

struct FabNum
{
    unsigned long long v = 0;
    int radix = 16;
};

inline unsigned long long nv(void* h) noexcept { return h ? static_cast<FabNum*>(h)->v : 0ULL; }
inline int nr(void* h) noexcept                { return h ? static_cast<FabNum*>(h)->radix : 16; }
constexpr int shift_of(int radix) noexcept     { return radix == 16 ? 4 : (radix == 8 ? 3 : 1); }

FabNum* num_make(unsigned long long v, int radix)
{
    return fab::make_unique<FabNum>(FabNum{v, radix}).release();
}

void* num_parse(const char* s, int base, int radix)
{
    unsigned long long m = 0;
    return parse_unsigned(s, base, m) ? num_make(m, radix) : nullptr;
}

char* num_format(void* h, int width, bool prefix, bool upper)
{
    unsigned long long v = nv(h);
    const int radix = nr(h);
    const int sh    = shift_of(radix);
    const char* D   = upper ? "0123456789ABCDEF" : "0123456789abcdef";

    char tmp[64];
    int n = 0;
    do { tmp[n++] = D[v & static_cast<unsigned long long>(radix - 1)]; v >>= sh; } while (v);

    width = std::clamp(width, 0, 1024);
    const int digits = std::max(n, width);
    const std::size_t pre = prefix ? 2 : 0;

    auto* r = static_cast<char*>(bump_alloc(pre + static_cast<std::size_t>(digits) + 1));
    char* p = r;
    if (pre) { *p++ = '0'; *p++ = (radix == 16 ? 'x' : (radix == 8 ? 'o' : 'b')); }
    for (int i = n; i < digits; ++i) *p++ = '0';
    while (n) *p++ = tmp[--n];
    *p = '\0';
    return r;
}

bool num_set_text(void* h, const char* s, int base) noexcept
{
    unsigned long long m = 0;
    if (!h || !parse_unsigned(s, base, m)) return false;
    static_cast<FabNum*>(h)->v = m;
    return true;
}

} // namespace

extern "C" char* fab_convert_to_base(long long n, int base)
{
    if (base < 2 || base > 36) return fab::bump_empty();
    const bool neg = n < 0;
    const unsigned long long mag = neg ? (0ULL - static_cast<unsigned long long>(n))
                                       : static_cast<unsigned long long>(n);
    return fmt_base(mag, neg, base);
}

extern "C" bool fab_convert_is_int(const char* s, int base)
{
    long long v = 0;
    return parse_i64(s, base, v) && v >= INT_MIN && v <= INT_MAX;
}

extern "C" bool fab_convert_is_long(const char* s, int base)
{
    long long v = 0;
    return parse_i64(s, base, v);
}

extern "C" int fab_convert_parse_int(const char* s, int base, int fallback)
{
    long long v = 0;
    return (parse_i64(s, base, v) && v >= INT_MIN && v <= INT_MAX) ? static_cast<int>(v) : fallback;
}

extern "C" long long fab_convert_parse_long(const char* s, int base, long long fallback)
{
    long long v = 0;
    return parse_i64(s, base, v) ? v : fallback;
}

extern "C" bool   fab_convert_is_double(const char* s) { double v = 0.0; return parse_dbl(s, v); }
extern "C" double fab_convert_parse_double(const char* s, double fallback)
{
    double v = 0.0;
    return parse_dbl(s, v) ? v : fallback;
}

extern "C" bool fab_convert_is_bool(const char* s) { return bool_of(s) >= 0; }
extern "C" bool fab_convert_parse_bool(const char* s, unsigned char fallback)
{
    const int b = bool_of(s);
    return b >= 0 ? (b == 1) : ((fallback & 1u) != 0);
}

extern "C" char* fab_convert_bytes_to_hex(const char* raw)
{
    const std::string_view s = fab::safe_sv(raw);
    if (s.empty()) return fab::bump_empty();
    if (s.size() > (std::numeric_limits<std::size_t>::max() - 1) / 2) fab_oom();
    static constexpr const char H[] = "0123456789abcdef";
    auto* r = static_cast<char*>(bump_alloc(s.size() * 2 + 1));
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        const auto c = static_cast<unsigned char>(s[i]);
        r[2 * i]     = H[c >> 4];
        r[2 * i + 1] = H[c & 15u];
    }
    r[2 * s.size()] = '\0';
    return r;
}

extern "C" char* fab_convert_hex_to_bytes(const char* raw)
{
    const std::string_view s = fab::safe_sv(raw);
    if (s.empty() || (s.size() % 2) != 0) return fab::bump_empty();

    const std::size_t out_len = s.size() / 2;
    auto* r = static_cast<char*>(bump_alloc(out_len + 1));
    for (std::size_t i = 0; i < out_len; ++i)
    {
        const int a = digit_of(s[2 * i]);
        const int b = digit_of(s[2 * i + 1]);
        if (a < 0 || a > 15 || b < 0 || b > 15 || (a == 0 && b == 0)) return fab::bump_empty();
        r[i] = static_cast<char>(a * 16 + b);
    }
    r[out_len] = '\0';
    return r;
}

extern "C" char* fab_convert_to_base64(const char* raw)
{
    const std::string_view s = fab::safe_sv(raw);
    if (s.empty()) return fab::bump_empty();
    const std::size_t blocks = (s.size() / 3) + ((s.size() % 3) ? 1 : 0);
    if (blocks > (std::numeric_limits<std::size_t>::max() - 1) / 4) fab_oom();

    auto* r = static_cast<char*>(bump_alloc(blocks * 4 + 1));
    char* p = r;
    for (std::size_t i = 0; i < s.size(); i += 3)
    {
        unsigned v = static_cast<unsigned>(static_cast<unsigned char>(s[i])) << 16;
        if (i + 1 < s.size()) v |= static_cast<unsigned>(static_cast<unsigned char>(s[i + 1])) << 8;
        if (i + 2 < s.size()) v |= static_cast<unsigned>(static_cast<unsigned char>(s[i + 2]));
        *p++ = B64[(v >> 18) & 63u];
        *p++ = B64[(v >> 12) & 63u];
        *p++ = (i + 1 < s.size()) ? B64[(v >> 6) & 63u] : '=';
        *p++ = (i + 2 < s.size()) ? B64[v & 63u]        : '=';
    }
    *p = '\0';
    return r;
}

extern "C" char* fab_convert_from_base64(const char* raw)
{
    const std::string_view s = fab::safe_sv(raw);
    if (s.empty() || (s.size() % 4) != 0) return fab::bump_empty();

    std::size_t pad = 0;
    if (s[s.size() - 1] == '=')
    {
        pad = 1;
        if (s[s.size() - 2] == '=') pad = 2;
    }

    auto* r = static_cast<char*>(bump_alloc((s.size() / 4) * 3 + 1));
    std::size_t o = 0;
    for (std::size_t i = 0; i < s.size(); i += 4)
    {
        const bool last = (i + 4 == s.size());
        const int a = b64_val(s[i]);
        const int b = b64_val(s[i + 1]);
        const int c = (last && pad == 2) ? 0 : b64_val(s[i + 2]);
        const int d = (last && pad >= 1) ? 0 : b64_val(s[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return fab::bump_empty();

        const unsigned v = (static_cast<unsigned>(a) << 18) | (static_cast<unsigned>(b) << 12)
                         | (static_cast<unsigned>(c) << 6)  | static_cast<unsigned>(d);
        const char bytes[3] = {
            static_cast<char>((v >> 16) & 0xFFu),
            static_cast<char>((v >> 8) & 0xFFu),
            static_cast<char>(v & 0xFFu)
        };
        const std::size_t cnt = last ? (3 - pad) : 3;
        for (std::size_t k = 0; k < cnt; ++k)
        {
            if (bytes[k] == '\0') return fab::bump_empty();
            r[o++] = bytes[k];
        }
    }
    r[o] = '\0';
    return r;
}

extern "C" char* fab_convert_to_roman(int n)
{
    if (n < 1 || n > 3999) return fab::bump_empty();
    static constexpr int V[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
    static constexpr std::string_view R[] = {"M","CM","D","CD","C","XC","L","XL","X","IX","V","IV","I"};
    char buf[32];
    std::size_t len = 0;
    for (int i = 0; i < 13; ++i)
    {
        while (n >= V[i])
        {
            std::memcpy(buf + len, R[i].data(), R[i].size());
            len += R[i].size();
            n -= V[i];
        }
    }
    return fab::bump_dup(std::string_view(buf, len));
}

extern "C" int fab_convert_from_roman(const char* raw)
{
    const std::string_view s = fab::safe_sv(raw);
    if (s.empty() || s.size() > 15) return 0;

    int total = 0;
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        const int a = roman_val(s[i]);
        if (!a) return 0;
        const int b = (i + 1 < s.size()) ? roman_val(s[i + 1]) : 0;
        total += (a < b) ? -a : a;
    }
    if (total < 1 || total > 3999) return 0;
    return ieq(s, fab_convert_to_roman(total)) ? total : 0;
}

extern "C" char* fab_convert_size_str(long long bytes)
{
    static constexpr const char* U[] = {"B", "KB", "MB", "GB", "TB", "PB", "EB"};
    const bool neg = bytes < 0;
    double v = neg ? -static_cast<double>(bytes) : static_cast<double>(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 6) { v /= 1024.0; ++u; }

    char buf[48];
    int n = 0;
    if (u == 0)
        n = std::snprintf(buf, sizeof(buf), "%s%lld B", neg ? "-" : "", static_cast<long long>(v));
    else
    {
        char num[32];
        const int nn = fab::format_fp_c(num, sizeof(num), "%.2f", v);
        num[nn] = '\0';
        n = std::snprintf(buf, sizeof(buf), "%s%s %s", neg ? "-" : "", num, U[u]);
    }
    if (n < 0) n = 0;
    if (static_cast<std::size_t>(n) >= sizeof(buf)) n = static_cast<int>(sizeof(buf) - 1);
    return fab::bump_dup(std::string_view(buf, static_cast<std::size_t>(n)));
}

extern "C" void  fab_num_free(void* h) { fab::UniquePtr<FabNum> guard(static_cast<FabNum*>(h)); }
extern "C" void* fab_num_copy(void* h) { return h ? num_make(nv(h), nr(h)) : nullptr; }

#define FAB_NUM_CLASS(NAME, RADIX) \
    extern "C" void* fab_##NAME##_zero()                           { return num_make(0, RADIX); } \
    extern "C" void* fab_##NAME##_parse(const char* s)             { return num_parse(s, RADIX, RADIX); } \
    extern "C" void* fab_##NAME##_of(long long n)                  { return num_make(static_cast<unsigned long long>(n), RADIX); } \
    extern "C" void* fab_##NAME##_from_num(void* o)                { return o ? num_make(nv(o), RADIX) : nullptr; } \
    extern "C" void* fab_convert_to_##NAME(const char* s, int from){ return num_parse(s, from, RADIX); }

FAB_NUM_CLASS(hex, 16)
FAB_NUM_CLASS(oct, 8)
FAB_NUM_CLASS(bin, 2)

extern "C" char* fab_num_format(void* h, int width, unsigned char prefix, unsigned char upper)
{
    return num_format(h, width, (prefix & 1u) != 0, (upper & 1u) != 0);
}

extern "C" char* fab_num_to_str(void* h)  { return num_format(h, 0, false, false); }
extern "C" char* fab_num_to_dec(void* h)  { return fmt_base(nv(h), false, 10); }
extern "C" char* fab_num_to_base(void* h, int base)
{
    return (base < 2 || base > 36) ? fab::bump_empty() : fmt_base(nv(h), false, base);
}

extern "C" int       fab_num_to_int(void* h)    { return static_cast<int>(static_cast<unsigned>(nv(h))); }
extern "C" long long fab_num_to_long(void* h)   { return static_cast<long long>(nv(h)); }
extern "C" double    fab_num_to_double(void* h) { return static_cast<double>(nv(h)); }
extern "C" bool      fab_num_to_bool(void* h)   { return nv(h) != 0; }

extern "C" bool fab_num_from_str(void* h, const char* s)             { return h && num_set_text(h, s, nr(h)); }
extern "C" bool fab_num_from_hex(void* h, const char* s)             { return num_set_text(h, s, 16); }
extern "C" bool fab_num_from_oct(void* h, const char* s)             { return num_set_text(h, s, 8); }
extern "C" bool fab_num_from_bin(void* h, const char* s)             { return num_set_text(h, s, 2); }
extern "C" bool fab_num_from_dec(void* h, const char* s)             { return num_set_text(h, s, 10); }
extern "C" bool fab_num_from_base(void* h, const char* s, int base)  { return num_set_text(h, s, base); }
extern "C" void fab_num_from_long(void* h, long long n)              { if (h) static_cast<FabNum*>(h)->v = static_cast<unsigned long long>(n); }
extern "C" void fab_num_from_int(void* h, int n)                     { fab_num_from_long(h, n); }

extern "C" int  fab_num_base(void* h)       { return nr(h); }
extern "C" int  fab_num_length(void* h)
{
    unsigned long long v = nv(h);
    const int sh = shift_of(nr(h));
    int n = 0;
    do { ++n; v >>= sh; } while (v);
    return n;
}
extern "C" int  fab_num_bit_length(void* h)
{
    unsigned long long v = nv(h);
    int n = 0;
    while (v) { ++n; v >>= 1; }
    return n;
}
extern "C" int  fab_num_popcount(void* h)
{
    unsigned long long v = nv(h);
    int n = 0;
    while (v) { v &= v - 1; ++n; }
    return n;
}
extern "C" bool fab_num_is_zero(void* h) { return nv(h) == 0; }
extern "C" bool fab_num_is_even(void* h) { return (nv(h) & 1ULL) == 0; }
extern "C" bool fab_num_is_odd(void* h)  { return (nv(h) & 1ULL) != 0; }
extern "C" bool fab_num_equals(void* a, void* b) { return a && b && nv(a) == nv(b); }
extern "C" int  fab_num_compare(void* a, void* b)
{
    const unsigned long long x = nv(a), y = nv(b);
    return (x > y) - (x < y);
}

extern "C" bool fab_convert_is_hex(const char* s) { unsigned long long m = 0; return parse_unsigned(s, 16, m); }
extern "C" bool fab_convert_is_oct(const char* s) { unsigned long long m = 0; return parse_unsigned(s, 8, m); }
extern "C" bool fab_convert_is_bin(const char* s) { unsigned long long m = 0; return parse_unsigned(s, 2, m); }
