//
// Created by Xomagat on 27.10.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string_view>

#include "fab_cpp.h"

namespace
{

struct FabDate { int y, m, d; };
struct FabTime { int secs; };

constexpr int MAX_YEAR = 999999;

constexpr bool is_leap(int y) noexcept
{
    return (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
}

constexpr int days_in_month(int y, int m) noexcept
{
    if (m < 1 || m > 12) return 0;
    constexpr int t[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return (m == 2 && is_leap(y)) ? 29 : t[m - 1];
}

constexpr bool valid_date(int y, int m, int d) noexcept
{
    return y >= 1 && y <= MAX_YEAR && m >= 1 && m <= 12 && d >= 1 && d <= days_in_month(y, m);
}

constexpr long long days_from_civil(long long y, int m, int d) noexcept
{
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe  = static_cast<unsigned>(y - era * 400);
    const unsigned doy  = static_cast<unsigned>((153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1);
    const unsigned doe  = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<long long>(doe) - 719468;
}

constexpr long long MIN_VALID_DAYS = days_from_civil(1, 1, 1);
constexpr long long MAX_VALID_DAYS = days_from_civil(MAX_YEAR, 12, 31);

bool civil_from_days(long long z, int& y, int& m, int& d) noexcept
{
    if (z < MIN_VALID_DAYS || z > MAX_VALID_DAYS) return false;
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe  = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe  = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy  = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp   = (5 * doy + 2) / 153;
    d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    y = static_cast<int>(static_cast<long long>(yoe) + era * 400 + (m <= 2));
    return valid_date(y, m, d);
}

inline long long to_days(const FabDate* x) noexcept { return days_from_civil(x->y, x->m, x->d); }
constexpr int weekday_of(long long days) noexcept { return static_cast<int>(((days % 7) + 7 + 3) % 7) + 1; }
constexpr int wrap_day(long long s) noexcept { long long r = s % 86400; if (r < 0) r += 86400; return static_cast<int>(r); }
constexpr int sign_of(long long x) noexcept { return (x > 0) - (x < 0); }

constexpr const char* MONTHS[] = {
    "january", "february", "march", "april", "may", "june",
    "july", "august", "september", "october", "november", "december"
};
constexpr const char* DAYS[] = {
    "monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"
};

struct Now { int y, mo, d, h, mi, s, wd, yd; };

Now now_local() noexcept
{
    const std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    const int sec = std::clamp(tmv.tm_sec, 0, 59);
    return { tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
             tmv.tm_hour, tmv.tm_min, sec,
             tmv.tm_wday == 0 ? 7 : tmv.tm_wday, tmv.tm_yday + 1 };
}

void sb_append_int_pad(fab::StringBuilder& sb, int val, int width)
{
    char tmp[32];
    const int n = std::snprintf(tmp, sizeof(tmp), "%0*d", width, val);
    if (n > 0)
        sb.append(std::string_view(tmp, std::min(static_cast<std::size_t>(n), sizeof(tmp) - 1)));
}

bool parse_uint_part(std::string_view& sv, int& out) noexcept
{
    if (sv.empty() || sv.front() < '0' || sv.front() > '9') return false;
    long long v = 0;
    while (!sv.empty() && sv.front() >= '0' && sv.front() <= '9')
    {
        v = v * 10 + (sv.front() - '0');
        if (v > INT_MAX) return false;
        sv.remove_prefix(1);
    }
    out = static_cast<int>(v);
    return true;
}

} // namespace

#define FAB_NOW(NAME, FIELD) extern "C" int fab_##NAME##_now() { return now_local().FIELD; }
FAB_NOW(year, y)   FAB_NOW(month, mo)  FAB_NOW(day, d)
FAB_NOW(hour, h)   FAB_NOW(min, mi)    FAB_NOW(sec, s)
FAB_NOW(weekday, wd) FAB_NOW(yday, yd)

extern "C" long long fab_unix_now() { return static_cast<long long>(std::time(nullptr)); }

extern "C" bool fab_date_valid(int y, int m, int d) { return valid_date(y, m, d); }

extern "C" void* fab_date_new(int y, int m, int d)
{
    if (!valid_date(y, m, d)) return nullptr;
    return fab::make_unique<FabDate>(FabDate{y, m, d}).release();
}

extern "C" void* fab_date_now()
{
    const Now n = now_local();
    return fab_date_new(n.y, n.mo, n.d);
}

extern "C" void* fab_date_from_days(long long days)
{
    int y = 0, m = 0, d = 0;
    if (!civil_from_days(days, y, m, d)) return nullptr;
    return fab_date_new(y, m, d);
}

extern "C" void* fab_date_parse(const char* s)
{
    if (!s) return nullptr;
    std::string_view sv(s);
    int y = 0, m = 0, d = 0;
    if (!parse_uint_part(sv, y) || sv.empty() || sv.front() != '-') return nullptr;
    sv.remove_prefix(1);
    if (!parse_uint_part(sv, m) || sv.empty() || sv.front() != '-') return nullptr;
    sv.remove_prefix(1);
    if (!parse_uint_part(sv, d) || !sv.empty()) return nullptr;
    return fab_date_new(y, m, d);
}

extern "C" void  fab_date_free(void* h) { fab::UniquePtr<FabDate> guard(static_cast<FabDate*>(h)); }
extern "C" void* fab_date_copy(void* h)
{
    auto* x = static_cast<FabDate*>(h);
    return x ? fab_date_new(x->y, x->m, x->d) : nullptr;
}

extern "C" int fab_date_year(void* h)  { return h ? static_cast<FabDate*>(h)->y : 0; }
extern "C" int fab_date_month(void* h) { return h ? static_cast<FabDate*>(h)->m : 0; }
extern "C" int fab_date_day(void* h)   { return h ? static_cast<FabDate*>(h)->d : 0; }
extern "C" int fab_date_weekday(void* h) { return h ? weekday_of(to_days(static_cast<FabDate*>(h))) : 0; }
extern "C" int fab_date_day_of_year(void* h)
{
    auto* x = static_cast<FabDate*>(h);
    return x ? static_cast<int>(to_days(x) - days_from_civil(x->y, 1, 1)) + 1 : 0;
}
extern "C" bool fab_date_is_leap(void* h) { return h && is_leap(static_cast<FabDate*>(h)->y); }
extern "C" int  fab_date_days_in_month(void* h)
{
    auto* x = static_cast<FabDate*>(h);
    return x ? days_in_month(x->y, x->m) : 0;
}
extern "C" long long fab_date_to_days(void* h) { return h ? to_days(static_cast<FabDate*>(h)) : 0; }
extern "C" const char* fab_date_month_name(void* h)
{
    auto* x = static_cast<FabDate*>(h);
    return (x && x->m >= 1 && x->m <= 12) ? MONTHS[x->m - 1] : "";
}
extern "C" const char* fab_date_weekday_name(void* h)
{
    auto* x = static_cast<FabDate*>(h);
    return x ? DAYS[weekday_of(to_days(x)) - 1] : "";
}

extern "C" void fab_date_add_days(void* h, int n)
{
    auto* x = static_cast<FabDate*>(h);
    if (!x) return;
    int ny = 0, nm = 0, nd = 0;
    if (!civil_from_days(to_days(x) + static_cast<long long>(n), ny, nm, nd)) return;
    x->y = ny; x->m = nm; x->d = nd;
}

extern "C" void fab_date_add_months(void* h, int n)
{
    auto* x = static_cast<FabDate*>(h);
    if (!x) return;
    const long long total = static_cast<long long>(x->y) * 12 + (x->m - 1) + static_cast<long long>(n);
    if (total < 12 || total > static_cast<long long>(MAX_YEAR) * 12 + 11) return;
    const int ny = static_cast<int>(total / 12);
    const int nm = static_cast<int>(total % 12) + 1;
    x->y = ny;
    x->m = nm;
    const int dim = days_in_month(ny, nm);
    if (x->d > dim) x->d = dim;
}

extern "C" void fab_date_add_years(void* h, int n)
{
    auto* x = static_cast<FabDate*>(h);
    if (!x) return;
    const long long ny = static_cast<long long>(x->y) + static_cast<long long>(n);
    if (ny < 1 || ny > MAX_YEAR) return;
    x->y = static_cast<int>(ny);
    const int dim = days_in_month(x->y, x->m);
    if (x->d > dim) x->d = dim;
}

extern "C" long long fab_date_diff_days(void* a, void* b)
{
    return (a && b) ? (to_days(static_cast<FabDate*>(a)) - to_days(static_cast<FabDate*>(b))) : 0;
}
extern "C" int  fab_date_compare(void* a, void* b)   { return sign_of(fab_date_diff_days(a, b)); }
extern "C" bool fab_date_equals(void* a, void* b)    { return a && b && fab_date_diff_days(a, b) == 0; }
extern "C" bool fab_date_is_before(void* a, void* b) { return a && b && fab_date_diff_days(a, b) < 0; }
extern "C" bool fab_date_is_after(void* a, void* b)  { return a && b && fab_date_diff_days(a, b) > 0; }

extern "C" char* fab_date_to_str(void* h)
{
    auto* x = static_cast<FabDate*>(h);
    if (!x) return fab::bump_empty();
    char buf[32];
    const int n = std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d", x->y, x->m, x->d);
    if (n <= 0) return fab::bump_empty();
    return fab::bump_dup(std::string_view(buf, std::min(static_cast<std::size_t>(n), sizeof(buf) - 1)));
}

extern "C" char* fab_date_format(void* h, const char* f)
{
    auto* x = static_cast<FabDate*>(h);
    if (!x || !f) return fab::bump_empty();
    fab::StringBuilder sb(std::strlen(f) + 32);
    for (; *f; ++f)
    {
        if (*f != '%' || !f[1]) { sb.push_back(*f); continue; }
        ++f;
        switch (*f)
        {
            case 'Y': sb_append_int_pad(sb, x->y, 4); break;
            case 'y': sb_append_int_pad(sb, x->y % 100, 2); break;
            case 'm': sb_append_int_pad(sb, x->m, 2); break;
            case 'd': sb_append_int_pad(sb, x->d, 2); break;
            case 'j': sb_append_int_pad(sb, fab_date_day_of_year(h), 3); break;
            case 'B': sb.append(fab_date_month_name(h)); break;
            case 'A': sb.append(fab_date_weekday_name(h)); break;
            case '%': sb.push_back('%'); break;
            default:  sb.push_back('%'); sb.push_back(*f); break;
        }
    }
    return sb.to_bump();
}

extern "C" void* fab_time_from_seconds(int s)
{
    return fab::make_unique<FabTime>(FabTime{wrap_day(s)}).release();
}

extern "C" void* fab_time_new(int h, int m, int s)
{
    if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59) return nullptr;
    return fab_time_from_seconds(h * 3600 + m * 60 + s);
}

extern "C" void* fab_time_now()
{
    const Now n = now_local();
    return fab_time_new(n.h, n.mi, n.s);
}

extern "C" void* fab_time_parse(const char* str)
{
    if (!str) return nullptr;
    std::string_view sv(str);
    int h = 0, m = 0, s = 0;
    if (!parse_uint_part(sv, h) || sv.empty() || sv.front() != ':') return nullptr;
    sv.remove_prefix(1);
    if (!parse_uint_part(sv, m)) return nullptr;
    if (!sv.empty())
    {
        if (sv.front() != ':') return nullptr;
        sv.remove_prefix(1);
        if (!parse_uint_part(sv, s) || !sv.empty()) return nullptr;
    }
    return fab_time_new(h, m, s);
}

extern "C" void  fab_time_free(void* h) { fab::UniquePtr<FabTime> guard(static_cast<FabTime*>(h)); }
extern "C" void* fab_time_copy(void* h) { return h ? fab_time_from_seconds(static_cast<FabTime*>(h)->secs) : nullptr; }

extern "C" int fab_time_hour(void* h)       { return h ? static_cast<FabTime*>(h)->secs / 3600 : 0; }
extern "C" int fab_time_minute(void* h)     { return h ? (static_cast<FabTime*>(h)->secs / 60) % 60 : 0; }
extern "C" int fab_time_second(void* h)     { return h ? static_cast<FabTime*>(h)->secs % 60 : 0; }
extern "C" int fab_time_to_seconds(void* h) { return h ? static_cast<FabTime*>(h)->secs : 0; }

extern "C" void fab_time_add_seconds(void* h, int n)
{
    if (h) static_cast<FabTime*>(h)->secs = wrap_day(static_cast<long long>(static_cast<FabTime*>(h)->secs) + n);
}
extern "C" void fab_time_add_minutes(void* h, int n)
{
    if (h) static_cast<FabTime*>(h)->secs = wrap_day(static_cast<long long>(static_cast<FabTime*>(h)->secs) + static_cast<long long>(n) * 60);
}
extern "C" void fab_time_add_hours(void* h, int n)
{
    if (h) static_cast<FabTime*>(h)->secs = wrap_day(static_cast<long long>(static_cast<FabTime*>(h)->secs) + static_cast<long long>(n) * 3600);
}

extern "C" int  fab_time_diff_seconds(void* a, void* b)
{
    return (a && b) ? (static_cast<FabTime*>(a)->secs - static_cast<FabTime*>(b)->secs) : 0;
}
extern "C" int  fab_time_compare(void* a, void* b)   { return sign_of(fab_time_diff_seconds(a, b)); }
extern "C" bool fab_time_equals(void* a, void* b)    { return a && b && static_cast<FabTime*>(a)->secs == static_cast<FabTime*>(b)->secs; }
extern "C" bool fab_time_is_before(void* a, void* b) { return a && b && static_cast<FabTime*>(a)->secs < static_cast<FabTime*>(b)->secs; }
extern "C" bool fab_time_is_after(void* a, void* b)  { return a && b && static_cast<FabTime*>(a)->secs > static_cast<FabTime*>(b)->secs; }

extern "C" char* fab_time_to_str(void* h)
{
    if (!h) return fab::bump_empty();
    char buf[16];
    const int n = std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d",
                                fab_time_hour(h), fab_time_minute(h), fab_time_second(h));
    if (n <= 0) return fab::bump_empty();
    return fab::bump_dup(std::string_view(buf, std::min(static_cast<std::size_t>(n), sizeof(buf) - 1)));
}

extern "C" char* fab_time_format(void* h, const char* f)
{
    if (!h || !f) return fab::bump_empty();
    fab::StringBuilder sb(std::strlen(f) + 16);
    for (; *f; ++f)
    {
        if (*f != '%' || !f[1]) { sb.push_back(*f); continue; }
        ++f;
        switch (*f)
        {
            case 'H': sb_append_int_pad(sb, fab_time_hour(h), 2); break;
            case 'M': sb_append_int_pad(sb, fab_time_minute(h), 2); break;
            case 'S': sb_append_int_pad(sb, fab_time_second(h), 2); break;
            case '%': sb.push_back('%'); break;
            default:  sb.push_back('%'); sb.push_back(*f); break;
        }
    }
    return sb.to_bump();
}
