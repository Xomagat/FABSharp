//
// Created by Xomagat on 03.11.2026
//

#define _NO_CRT_STDIO_INLINE
#include <stdio.h>
#include <string.h>

#include "float_fmt.h"

// Fast output for write / writeln. Everything goes through the normal stdout buffer,
// so the order with printf (lists, console, ldouble) is preserved.
// No format parsing: strings are written with fwrite, integers with our own itoa.
#ifdef _WIN32
#include <io.h>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#define FAB_ISATTY(fd) _isatty(fd)
#define FAB_WRITE(p, n) fwrite((p), 1, (n), stdout)
#define FAB_PUTC(c)     putc((c), stdout)

static bool stdout_is_console()
{
    DWORD m;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &m) != 0;
}
#else
#include <unistd.h>
#define FAB_ISATTY(fd) isatty(fd)
#define FAB_WRITE(p, n) fwrite((p), 1, (n), stdout)
#define FAB_PUTC(c)     putc((c), stdout)
static bool stdout_is_console() { return isatty(1) != 0; }
#endif

// Called once at the start of main. Not a terminal (file, pipe, benchmark) -> full 64 KB buffer.
static bool g_inited = false;

static inline void ensure_init()
{
    if (g_inited) return;
    g_inited = true;
    if (!stdout_is_console()) setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
}

extern "C" void fab_out_init() { ensure_init(); }

extern "C" void fab_out_nl() { ensure_init(); FAB_PUTC('\n'); }

// String (null prints nothing)
static inline void out_str(const char* s, bool nl)
{
    ensure_init();
    if (!s) s = "";
    if (nl) { puts(s); return; }
    FAB_WRITE(s, strlen(s));
}

extern "C" void fab_out_str(const char* s)   { ensure_init(); out_str(s, false); }
extern "C" void fab_out_strln(const char* s) { ensure_init(); out_str(s, true); }

// Char
extern "C" void fab_out_char(char c)   { ensure_init(); FAB_PUTC((unsigned char)c); }
extern "C" void fab_out_charln(char c)
{
    ensure_init();
    char b[2] = {c, '\n'};
    FAB_WRITE(b, 2);
}

// Integers (short and int arrive as i32, long as i64)
static void out_i64(long long x, bool nl)
{
    ensure_init();
    char buf[32];
    char* end = buf + sizeof buf;
    if (nl) *--end = '\n';

    unsigned long long u = x < 0 ? 0ULL - (unsigned long long)x : (unsigned long long)x;
    do { *--end = (char)('0' + u % 10); u /= 10; } while (u);
    if (x < 0) *--end = '-';

    FAB_WRITE(end, (size_t)(buf + sizeof buf - end));
}
extern "C" void fab_out_i32(int x)         { ensure_init(); out_i64(x, false); }
extern "C" void fab_out_i32ln(int x)       { ensure_init(); out_i64(x, true); }
extern "C" void fab_out_i64(long long x)   { ensure_init(); out_i64(x, false); }
extern "C" void fab_out_i64ln(long long x) { ensure_init(); out_i64(x, true); }

static void out_u64(unsigned long long u, bool neg, bool nl)
{
    ensure_init();
    char buf[32];
    char* end = buf + sizeof buf;
    if (nl) *--end = '\n';
    do { *--end = (char)('0' + u % 10); u /= 10; } while (u);
    if (neg) *--end = '-';
    FAB_WRITE(end, (size_t)(buf + sizeof buf - end));
}

extern "C" void fab_out_u64(unsigned long long x)   { out_u64(x, false, false); }
extern "C" void fab_out_u64ln(unsigned long long x) { out_u64(x, false, true); }

// Floating point: shortest text that parses back to the same value
// (3.14 instead of 3.1400000000000001).
static void out_fp(const char* buf, int n, bool nl)
{
    ensure_init();
    if (n < 0) return;
    FAB_WRITE(buf, (size_t)n);
    if (nl) FAB_PUTC('\n');
}
extern "C" void fab_out_f64(double v)
{
    char buf[48];
    int n = fab_fmt_f64(buf, sizeof buf, v);
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    out_fp(buf, n, false);
}
extern "C" void fab_out_f64ln(double v)
{
    char buf[48];
    int n = fab_fmt_f64(buf, sizeof buf, v);
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    out_fp(buf, n, true);
}
extern "C" void fab_out_f32(float v)
{
    char buf[48];
    int n = fab_fmt_f32(buf, sizeof buf, v);
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    out_fp(buf, n, false);
}
extern "C" void fab_out_f32ln(float v)
{
    char buf[48];
    int n = fab_fmt_f32(buf, sizeof buf, v);
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    out_fp(buf, n, true);
}
extern "C" void fab_out_ldouble(long double v)
{
    char buf[64];
    int n = fab_fmt_f80(buf, sizeof buf, v);
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    out_fp(buf, n, false);
}
extern "C" void fab_out_ldoubleln(long double v)
{
    char buf[64];
    int n = fab_fmt_f80(buf, sizeof buf, v);
    if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
    out_fp(buf, n, true);
}

extern "C" void fab_input_done(int rc)
{
    if (rc == 1) return;
    int c;
    while ((c = getchar()) != EOF && c != '\n') {}
}