//
// Created by Xomagat on 01.11.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <atomic>
#include <cctype>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "fab_cpp.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace
{
void enable_vt()
{
#ifdef _WIN32
    static std::atomic<bool> done{false};
    if (done.load(std::memory_order_acquire)) return;
    if (!done.exchange(true, std::memory_order_acq_rel))
    {
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD m = 0;
        if (GetConsoleMode(h, &m))
            SetConsoleMode(h, m | 0x0004); // ENABLE_VIRTUAL_TERMINAL_PROCESSING
    }
#endif
}
} // namespace

extern "C" void fab_con_print(const char* s)   { if (s) std::fputs(s, stdout); }
extern "C" void fab_con_println(const char* s) { if (s) std::fputs(s, stdout); std::fputc('\n', stdout); }
extern "C" void fab_con_error(const char* s)   { if (s) std::fputs(s, stderr); }
extern "C" void fab_con_errorln(const char* s) { if (s) std::fputs(s, stderr); std::fputc('\n', stderr); }
extern "C" void fab_con_flush()                { std::fflush(stdout); }

extern "C" char* fab_con_read_line()
{
    std::fflush(stdout);
    fab::StringBuilder sb(128);
    int c;
    while ((c = std::fgetc(stdin)) != EOF && c != '\n')
        sb.push_back(static_cast<char>(c));
    if (!sb.empty() && sb.view().back() == '\r')
        sb.truncate(sb.size() - 1);
    return sb.to_bump();
}

extern "C" char fab_con_read_char()
{
    std::fflush(stdout);
    const int c = std::fgetc(stdin);
    return c == EOF ? '\0' : static_cast<char>(c);
}

extern "C" void fab_con_clear()
{
    enable_vt();
    std::fputs("\x1b[2J\x1b[H", stdout);
}

extern "C" void fab_con_color(int c)
{
    enable_vt();
    if (c < 0 || c > 7) return;
    std::printf("\x1b[%dm", 30 + c);
}

extern "C" void fab_con_reset()
{
    enable_vt();
    std::fputs("\x1b[0m", stdout);
}

extern "C" void fab_con_beep()
{
    std::fputc('\a', stdout);
    std::fflush(stdout);
}

extern "C" void fab_con_title(const char* s)
{
    enable_vt();
    if (!s) return;
    fab::StringBuilder clean(64);
    for (unsigned char ch : std::string_view(s))
    {
        if (ch >= 0x20 && ch != 0x7F)
            clean.push_back(static_cast<char>(ch));
    }
    std::fputs("\x1b]0;", stdout);
    std::fwrite(clean.c_str(), 1, clean.size(), stdout);
    std::fputc('\x07', stdout);
}

extern "C" bool fab_set_encoding(const char* s)
{
    if (!s || !*s) return false;

    char upper_s[64];
    std::size_t i = 0;
    for (; s[i] && i + 1 < sizeof(upper_s); ++i)
        upper_s[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(s[i])));
    upper_s[i] = '\0';

    const std::string_view u(upper_s, i);
    bool ok = false;

#ifdef _WIN32
    if (u == "UTF-8" || u == "UTF8")
    {
        SetConsoleOutputCP(CP_UTF8);
        SetConsoleCP(CP_UTF8);
        ok = (std::setlocale(LC_ALL, ".UTF-8") != nullptr);
    }
    else if (u == "CP1251" || u == "WINDOWS-1251")
    {
        SetConsoleOutputCP(1251);
        SetConsoleCP(1251);
        ok = (std::setlocale(LC_ALL, ".1251") != nullptr);
    }
    else
    {
        ok = (std::setlocale(LC_ALL, upper_s) != nullptr);
    }
#else
    (void)u;
    ok = (std::setlocale(LC_ALL, s) != nullptr);
#endif
    return ok;
}
