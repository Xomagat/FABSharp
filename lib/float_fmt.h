//
// Shortest round-trip formatting for floating-point values.
//
// The old output used %.17g / %.9g / %.21Lg, which shows the binary noise:
// 3.14 -> "3.1400000000000001". Instead we print the smallest number of
// significant digits that still parses back to exactly the same value.
//

#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <float.h>

// Write v into out (snprintf semantics, returns the required length).
// cap == 0 and out == nullptr is allowed and can be used to measure the size.
static inline int fab_fmt_f32(char* out, int cap, float v)
{
    if (v != v) return snprintf(out, (size_t)cap, "nan");
    if (v - v != 0) return snprintf(out, (size_t)cap, v < 0 ? "-inf" : "inf");
    if (cap <= 0) return snprintf(nullptr, 0, "%.9g", (double)v);

    for (int prec = 6; prec <= 9; ++prec)
    {
        int n = snprintf(out, (size_t)cap, "%.*g", prec, (double)v);
        if (n < 0 || n >= cap) break;
        if ((float)strtod(out, nullptr) == v) return n;
    }
    return snprintf(out, (size_t)cap, "%.9g", (double)v);
}

static inline int fab_fmt_f64(char* out, int cap, double v)
{
    if (v != v) return snprintf(out, (size_t)cap, "nan");
    if (v - v != 0) return snprintf(out, (size_t)cap, v < 0 ? "-inf" : "inf");
    if (cap <= 0) return snprintf(nullptr, 0, "%.17g", v);

    for (int prec = 15; prec <= 17; ++prec)
    {
        int n = snprintf(out, (size_t)cap, "%.*g", prec, v);
        if (n < 0 || n >= cap) break;
        if (strtod(out, nullptr) == v) return n;
    }
    return snprintf(out, (size_t)cap, "%.17g", v);
}

static inline int fab_fmt_f80(char* out, int cap, long double v)
{
#if defined(LDBL_MANT_DIG) && LDBL_MANT_DIG > 53
    if (v != v) return snprintf(out, (size_t)cap, "nan");
    if (v - v != 0) return snprintf(out, (size_t)cap, v < 0 ? "-inf" : "inf");
    if (cap <= 0) return snprintf(nullptr, 0, "%.21Lg", v);

    for (int prec = 18; prec <= 21; ++prec)
    {
        int n = snprintf(out, (size_t)cap, "%.*Lg", prec, v);
        if (n < 0 || n >= cap) break;
        if (strtold(out, nullptr) == v) return n;
    }
    return snprintf(out, (size_t)cap, "%.21Lg", v);
#else
    // On Windows long double is 64-bit, so the double path is correct.
    return fab_fmt_f64(out, cap, (double)v);
#endif
}
