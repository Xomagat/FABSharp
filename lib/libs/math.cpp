//
// Created by Xomagat on 26.09.2026.
//

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include "fab_cpp.h"

#ifdef _MSC_VER
extern "C" int _fltused = 0;
#endif

#define FAB_MATH_D(NAME) extern "C" double fab_##NAME##d(const double x) { return std::NAME(x); }
#define FAB_MATH_F(NAME) extern "C" float  fab_##NAME##f(const float x)  { return std::NAME(x); }
#define FAB_MATH(NAME) FAB_MATH_D(NAME) FAB_MATH_F(NAME)

extern "C" int fab_absi(const int x)
{
    return x < 0 ? static_cast<int>(0u - static_cast<unsigned>(x)) : x;
}

extern "C" long long fab_absl(const long long x)
{
    return x < 0 ? static_cast<long long>(0ULL - static_cast<unsigned long long>(x)) : x;
}

extern "C" double fab_absd(const double x) { return std::fabs(x); }

FAB_MATH(fabs)
FAB_MATH(ceil)
FAB_MATH(floor)

extern "C" double fab_fmodd(const double a, const double b) { return std::fmod(a, b); }
extern "C" float  fab_fmodf(const float a, const float b)   { return std::fmod(a, b); }

extern "C" int fab_modi(const int a, const int b)
{
    if (b == 0 || b == -1) return 0;
    const int r = a % b;
    return (r != 0 && ((r < 0) != (b < 0))) ? (r + b) : r;
}

extern "C" int fab_powi(int x, int y)
{
    if (y < 0)
    {
        if (x == 1)  return 1;
        if (x == -1) return (y & 1) ? -1 : 1;
        return 0;
    }
    unsigned r = 1, b = static_cast<unsigned>(x);
    while (y) { if (y & 1) r *= b; b *= b; y >>= 1; }
    return static_cast<int>(r);
}

extern "C" long long fab_powl(long long x, long long y)
{
    if (y < 0)
    {
        if (x == 1)  return 1;
        if (x == -1) return (y & 1) ? -1 : 1;
        return 0;
    }
    unsigned long long r = 1, b = static_cast<unsigned long long>(x);
    while (y) { if (y & 1) r *= b; b *= b; y >>= 1; }
    return static_cast<long long>(r);
}

extern "C" double fab_powd(const double x, const double y) { return std::pow(x, y); }
extern "C" float  fab_powf(const float x, const float y)   { return std::pow(x, y); }
extern "C" double fab_sqrti(const int x) { return std::sqrt(static_cast<double>(x)); }

FAB_MATH(sqrt)

extern "C" double fab_cbrtd(const double x)
{
    if (x == 0.0 || (x - x) != 0.0) return x;
    const double a = std::fabs(x);
    double y = std::exp(std::log(a) / 3.0);
    for (int i = 0; i < 3; ++i)
        y = (2.0 * y + a / (y * y)) / 3.0;
    return x < 0.0 ? -y : y;
}

extern "C" float fab_cbrtf(const float x)
{
    return static_cast<float>(fab_cbrtd(static_cast<double>(x)));
}

extern "C" double fab_hypotd(const double a, const double b)
{
    if (fab::is_inf(a) || fab::is_inf(b)) return HUGE_VAL;
    if (fab::is_nan(a) || fab::is_nan(b)) return NAN;
    double x = std::fabs(a);
    double y = std::fabs(b);
    if (x < y) std::swap(x, y);
    if (x == 0.0) return 0.0;
    const double r = y / x;
    return x * std::sqrt(1.0 + r * r);
}

extern "C" float fab_hypotf(const float a, const float b)
{
    return static_cast<float>(fab_hypotd(static_cast<double>(a), static_cast<double>(b)));
}

FAB_MATH(sin)   FAB_MATH(cos)   FAB_MATH(tan)
FAB_MATH(asin)  FAB_MATH(acos)  FAB_MATH(atan)
FAB_MATH(sinh)  FAB_MATH(cosh)  FAB_MATH(tanh)

extern "C" double fab_atan2d(const double y, const double x) { return std::atan2(y, x); }
extern "C" float  fab_atan2f(const float y, const float x)   { return std::atan2(y, x); }

FAB_MATH(exp)
FAB_MATH(log)
FAB_MATH(log2)
FAB_MATH(log10)

extern "C" double fab_roundd(const double x)
{
    if (!fab::is_finite(x)) return x;
    const double a = std::fabs(x);
    double r = std::floor(a);
    if (a - r >= 0.5) r += 1.0;
    return x < 0.0 ? -r : r;
}

extern "C" float  fab_roundf(const float x) { return static_cast<float>(fab_roundd(static_cast<double>(x))); }
extern "C" double fab_truncd(const double x)
{
    if ((x - x) != 0.0) return x;
    return x < 0.0 ? std::ceil(x) : std::floor(x);
}

extern "C" float fab_truncf(const float x)
{
    return static_cast<float>(fab_truncd(static_cast<double>(x)));
}
extern "C" double fab_logbased(const double x, const double base) { return std::log(x) / std::log(base); }

#define FAB_MINMAX(S, T) \
    extern "C" T   fab_min##S(const T a, const T b)                { return a < b ? a : b; } \
    extern "C" T   fab_max##S(const T a, const T b)                { return a > b ? a : b; } \
    extern "C" T   fab_clamp##S(const T x, const T lo, const T hi) { return x < lo ? lo : (x > hi ? hi : x); } \
    extern "C" int fab_sign##S(const T x)                          { return (x > 0) - (x < 0); }

FAB_MINMAX(i, int)
FAB_MINMAX(l, long long)
FAB_MINMAX(f, float)
FAB_MINMAX(d, double)

namespace
{
    constexpr unsigned long long uabs(long long x) noexcept
    {
        return x < 0 ? (0ULL - static_cast<unsigned long long>(x)) : static_cast<unsigned long long>(x);
    }

    constexpr unsigned long long ugcd(unsigned long long a, unsigned long long b) noexcept
    {
        while (b) { const unsigned long long t = a % b; a = b; b = t; }
        return a;
    }

    inline bool m_isnan_d(double x) noexcept { return x != x; }
    inline bool m_isnan_f(float x)  noexcept { return x != x; }
    inline bool m_isfin_d(double x) noexcept { return (x - x) == 0.0; }
    inline bool m_isfin_f(float x)  noexcept { return (x - x) == 0.0f; }
    inline bool m_isinf_d(double x) noexcept { return !m_isnan_d(x) && !m_isfin_d(x); }
    inline bool m_isinf_f(float x)  noexcept { return !m_isnan_f(x) && !m_isfin_f(x); }
} // namespace

extern "C" long long fab_gcdl(long long a, long long b) { return static_cast<long long>(ugcd(uabs(a), uabs(b))); }
extern "C" int       fab_gcdi(int a, int b)             { return static_cast<int>(ugcd(uabs(a), uabs(b))); }

extern "C" long long fab_lcml(const long long a, const long long b)
{
    if (a == 0 || b == 0) return 0;
    const unsigned long long ua = uabs(a), ub = uabs(b);
    const unsigned long long q = ua / ugcd(ua, ub);
    if (q > static_cast<unsigned long long>(LLONG_MAX) / ub) return -1;
    return static_cast<long long>(q * ub);
}

extern "C" int fab_lcmi(const int a, const int b)
{
    const long long r = fab_lcml(a, b);
    return (r < 0 || r > INT_MAX) ? -1 : static_cast<int>(r);
}

extern "C" long long fab_factoriall(const int n)
{
    if (n < 0 || n > 20) return -1;
    long long r = 1;
    for (int i = 2; i <= n; ++i) r *= i;
    return r;
}

extern "C" bool fab_is_primel(const long long n)
{
    if (n < 2) return false;
    if (n < 4) return true;
    if (n % 2 == 0 || n % 3 == 0) return false;
    for (long long i = 5; i <= n / i; i += 6)
        if (n % i == 0 || n % (i + 2) == 0) return false;
    return true;
}

extern "C" bool fab_is_primei(const int n) { return fab_is_primel(n); }

extern "C" bool   fab_is_nand(const double x)    { return fab::is_nan(x); }
extern "C" bool   fab_is_nanf(const float x)     { return fab::is_nan(x); }
extern "C" bool   fab_is_infd(const double x)    { return fab::is_inf(x); }
extern "C" bool   fab_is_inff(const float x)     { return fab::is_inf(x); }
extern "C" bool   fab_is_finited(const double x) { return fab::is_finite(x); }
extern "C" bool   fab_is_finitef(const float x)  { return fab::is_finite(x); }
extern "C" double fab_infd() { return HUGE_VAL; }
extern "C" double fab_nand() { return NAN; }

constexpr double FAB_PI = 3.14159265358979323846;

extern "C" double fab_to_radd(const double deg) { return deg * (FAB_PI / 180.0); }
extern "C" double fab_to_degd(const double rad) { return rad * (180.0 / FAB_PI); }
extern "C" float  fab_to_radf(const float deg)  { return deg * static_cast<float>(FAB_PI / 180.0); }
extern "C" float  fab_to_degf(const float rad)  { return rad * static_cast<float>(180.0 / FAB_PI); }

extern "C" double fab_lerpd(const double a, const double b, const double t) { return a + (b - a) * t; }
extern "C" float  fab_lerpf(const float a, const float b, const float t)    { return a + (b - a) * t; }
