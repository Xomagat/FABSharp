//
// Created by Xomagat on 15.11.2026.
//

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>

#include "fab_cpp.h"

namespace
{

template <class U> constexpr int popcnt(U x) noexcept { return std::popcount(x); }
template <class U> constexpr int clz_(U x) noexcept   { return std::countl_zero(x); }
template <class U> constexpr int ctz_(U x) noexcept   { return std::countr_zero(x); }

template <class U>
constexpr U shl_(U x, int n) noexcept
{
    constexpr int W = static_cast<int>(sizeof(U) * 8);
    return (n < 0 || n >= W) ? U{0} : static_cast<U>(x << n);
}

template <class U>
constexpr U ushr_(U x, int n) noexcept
{
    constexpr int W = static_cast<int>(sizeof(U) * 8);
    return (n < 0 || n >= W) ? U{0} : static_cast<U>(x >> n);
}

template <class S, class U>
constexpr S sar_(S x, int n) noexcept
{
    constexpr int W = static_cast<int>(sizeof(U) * 8);
    if (n < 0 || n >= W) n = W - 1;
    const U u = static_cast<U>(x);
    return static_cast<S>(x < 0 ? static_cast<U>(~(static_cast<U>(~u) >> n))
                                : static_cast<U>(u >> n));
}

template <class U>
constexpr U rotl_(U x, long long n) noexcept
{
    constexpr long long W = static_cast<long long>(sizeof(U) * 8);
    long long k = n % W;
    if (k < 0) k += W;
    return std::rotl(x, static_cast<int>(k));
}

template <class U>
constexpr U bswap_(U x) noexcept
{
    U r = 0;
    for (std::size_t i = 0; i < sizeof(U); ++i)
    {
        r = static_cast<U>((r << 8) | (x & 0xFFu));
        x >>= 8;
    }
    return r;
}

template <class U>
constexpr U rev_(U x) noexcept
{
    U r = 0;
    for (std::size_t i = 0; i < sizeof(U) * 8; ++i)
    {
        r = static_cast<U>((r << 1) | (x & 1u));
        x >>= 1;
    }
    return r;
}

template <class U>
constexpr U mask_(int n) noexcept
{
    constexpr int W = static_cast<int>(sizeof(U) * 8);
    if (n <= 0) return 0;
    if (n >= W) return static_cast<U>(~U{0});
    return static_cast<U>((U{1} << n) - 1);
}

template <class U>
char* to_base(U x, int shift, int width)
{
    static constexpr const char D[] = "0123456789abcdef";
    const U mask = static_cast<U>((1u << shift) - 1u);
    char tmp[64];
    int n = 0;
    do { tmp[n++] = D[static_cast<int>(x & mask)]; x >>= shift; } while (x);

    width = std::clamp(width, 0, 1024);
    const int len = std::max(n, width);
    auto* r = static_cast<char*>(bump_alloc(static_cast<std::size_t>(len) + 1));
    const int pad = len - n;
    for (int i = 0; i < pad; ++i) r[i] = '0';
    for (int i = 0; i < n; ++i)   r[pad + i] = tmp[n - 1 - i];
    r[len] = '\0';
    return r;
}

} // namespace

#define FAB_BITS(SFX, T, UT) \
    extern "C" T     fab_band##SFX(T a, T b)       { return static_cast<T>(static_cast<UT>(a) & static_cast<UT>(b)); } \
    extern "C" T     fab_bor##SFX(T a, T b)        { return static_cast<T>(static_cast<UT>(a) | static_cast<UT>(b)); } \
    extern "C" T     fab_bxor##SFX(T a, T b)       { return static_cast<T>(static_cast<UT>(a) ^ static_cast<UT>(b)); } \
    extern "C" T     fab_bnot##SFX(T a)            { return static_cast<T>(~static_cast<UT>(a)); } \
    extern "C" T     fab_shl##SFX(T a, int n)      { return static_cast<T>(shl_<UT>(static_cast<UT>(a), n)); } \
    extern "C" T     fab_shr##SFX(T a, int n)      { return sar_<T, UT>(a, n); } \
    extern "C" T     fab_ushr##SFX(T a, int n)     { return static_cast<T>(ushr_<UT>(static_cast<UT>(a), n)); } \
    extern "C" T     fab_rotl##SFX(T a, int n)     { return static_cast<T>(rotl_<UT>(static_cast<UT>(a), static_cast<long long>(n))); } \
    extern "C" T     fab_rotr##SFX(T a, int n)     { return static_cast<T>(rotl_<UT>(static_cast<UT>(a), -static_cast<long long>(n))); } \
    extern "C" int   fab_popcount##SFX(T a)        { return popcnt<UT>(static_cast<UT>(a)); } \
    extern "C" int   fab_clz##SFX(T a)             { return clz_<UT>(static_cast<UT>(a)); } \
    extern "C" int   fab_ctz##SFX(T a)             { return ctz_<UT>(static_cast<UT>(a)); } \
    extern "C" int   fab_bit_length##SFX(T a)      { return static_cast<int>(sizeof(UT) * 8) - clz_<UT>(static_cast<UT>(a)); } \
    extern "C" bool  fab_parity##SFX(T a)          { return (popcnt<UT>(static_cast<UT>(a)) & 1) != 0; } \
    extern "C" bool  fab_bit_get##SFX(T a, int i) \
        { return i >= 0 && i < static_cast<int>(sizeof(UT) * 8) && (((static_cast<UT>(a) >> i) & 1u) != 0); } \
    extern "C" T     fab_bit_set##SFX(T a, int i) \
        { return (i < 0 || i >= static_cast<int>(sizeof(UT) * 8)) ? a : static_cast<T>(static_cast<UT>(a) | (UT{1} << i)); } \
    extern "C" T     fab_bit_clear##SFX(T a, int i) \
        { return (i < 0 || i >= static_cast<int>(sizeof(UT) * 8)) ? a : static_cast<T>(static_cast<UT>(a) & ~(UT{1} << i)); } \
    extern "C" T     fab_bit_toggle##SFX(T a, int i) \
        { return (i < 0 || i >= static_cast<int>(sizeof(UT) * 8)) ? a : static_cast<T>(static_cast<UT>(a) ^ (UT{1} << i)); } \
    extern "C" T     fab_bit_mask##SFX(int n)      { return static_cast<T>(mask_<UT>(n)); } \
    extern "C" T     fab_bit_extract##SFX(T a, int pos, int len) \
        { return static_cast<T>(ushr_<UT>(static_cast<UT>(a), pos) & mask_<UT>(len)); } \
    extern "C" T     fab_bswap##SFX(T a)           { return static_cast<T>(bswap_<UT>(static_cast<UT>(a))); } \
    extern "C" T     fab_bit_reverse##SFX(T a)     { return static_cast<T>(rev_<UT>(static_cast<UT>(a))); } \
    extern "C" char* fab_bin_str##SFX(T a, int w)  { return to_base<UT>(static_cast<UT>(a), 1, w); } \
    extern "C" char* fab_hex_str##SFX(T a, int w)  { return to_base<UT>(static_cast<UT>(a), 4, w); }

FAB_BITS(i, int,       std::uint32_t)
FAB_BITS(l, long long, std::uint64_t)
