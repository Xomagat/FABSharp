//
// Created by Xomagat on 21.10.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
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
#include <direct.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#endif

extern "C" void* fab_list_new_string();
extern "C" void  fab_list_addend_string(void* l, const char* v);

namespace
{

int    g_argc = 0;
char** g_argv = nullptr;

#ifdef _WIN32
std::atomic<bool> g_args_ready{false};
void capture_args()
{
    if (g_args_ready.load(std::memory_order_acquire)) return;
    g_argc = __argc;
    g_argv = __argv;
    g_args_ready.store(true, std::memory_order_release);
}
#else
__attribute__((constructor))
void capture_args(int argc, char** argv, char**) { g_argc = argc; g_argv = argv; }
#endif

struct PipeCloser
{
    void operator()(std::FILE* p) const noexcept
    {
        if (!p) return;
#ifdef _WIN32
        _pclose(p);
#else
        pclose(p);
#endif
    }
};
using PipePtr = std::unique_ptr<std::FILE, PipeCloser>;

void sleep_ms_i64(long long ms)
{
    if (ms <= 0) return;
    std::fflush(stdout);
#ifdef _WIN32
    while (ms > 0)
    {
        const DWORD step = ms > 0x7FFFFFFFLL ? 0x7FFFFFFFu : static_cast<DWORD>(ms);
        Sleep(step);
        ms -= step;
    }
#else
    timespec req{ static_cast<time_t>(ms / 1000), static_cast<long>((ms % 1000) * 1000000L) };
    timespec rem{};
    while (nanosleep(&req, &rem) == -1 && errno == EINTR)
        req = rem;
#endif
}

} // namespace

extern "C" int fab_arg_count()
{
#ifdef _WIN32
    capture_args();
#endif
    return g_argc;
}

extern "C" const char* fab_arg(int i)
{
#ifdef _WIN32
    capture_args();
#endif
    return (i >= 0 && i < g_argc && g_argv && g_argv[i]) ? g_argv[i] : "";
}

extern "C" void* fab_args()
{
    void* l = fab_list_new_string();
    const int n = fab_arg_count();
    for (int i = 0; i < n; ++i)
        fab_list_addend_string(l, fab::bump_dup(fab_arg(i)));
    return l;
}

extern "C" int fab_system(const char* cmd)
{
    if (!cmd) return -1;
    std::fflush(stdout);
    const int r = std::system(cmd);
#ifndef _WIN32
    if (r != -1 && WIFEXITED(r)) return WEXITSTATUS(r);
#endif
    return r;
}

extern "C" char* fab_system_output(const char* cmd)
{
    if (!cmd) return fab::bump_empty();
    std::fflush(stdout);
#ifdef _WIN32
    PipePtr pipe(_popen(cmd, "r"));
#else
    PipePtr pipe(popen(cmd, "r"));
#endif
    if (!pipe) return fab::bump_empty();

    fab::StringBuilder sb(256);
    char chunk[2048];
    for (;;)
    {
        const std::size_t n = std::fread(chunk, 1, sizeof(chunk), pipe.get());
        if (n > 0) sb.append(std::string_view(chunk, n));
        if (n < sizeof(chunk)) break;
    }
    return sb.to_bump();
}

extern "C" void fab_exit(int code) { std::exit(code); }
extern "C" void fab_abort()        { std::abort(); }

extern "C" const char* fab_getenv(const char* name)
{
    const char* v = (name && *name) ? std::getenv(name) : nullptr;
    return v ? fab::bump_dup(v) : "";
}

extern "C" bool fab_has_env(const char* name)
{
    return name && *name && std::getenv(name) != nullptr;
}

extern "C" bool fab_setenv(const char* name, const char* value)
{
    if (!name || !value || !*name) return false;
#ifdef _WIN32
    return _putenv_s(name, value) == 0;
#else
    return setenv(name, value, 1) == 0;
#endif
}

extern "C" void fab_sleep_ms(int ms) { sleep_ms_i64(static_cast<long long>(ms)); }
extern "C" void fab_sleep(int sec)
{
    if (sec <= 0) return;
    sleep_ms_i64(static_cast<long long>(sec) * 1000LL);
}

extern "C" long long fab_ticks_ms()
{
#ifdef _WIN32
    static std::atomic<long long> freq_val{0};
    long long f = freq_val.load(std::memory_order_acquire);
    if (!f)
    {
        LARGE_INTEGER fq{};
        QueryPerformanceFrequency(&fq);
        f = fq.QuadPart ? fq.QuadPart : 1;
        freq_val.store(f, std::memory_order_release);
    }
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return (c.QuadPart / f) * 1000LL + ((c.QuadPart % f) * 1000LL) / f;
#else
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000LL + static_cast<long long>(ts.tv_nsec) / 1000000LL;
#endif
}

extern "C" const char* fab_platform()
{
#ifdef _WIN32
    return "windows";
#else
    return "linux";
#endif
}

extern "C" int fab_cpu_count()
{
#ifdef _WIN32
    SYSTEM_INFO si{};
    GetSystemInfo(&si);
    return si.dwNumberOfProcessors ? static_cast<int>(si.dwNumberOfProcessors) : 1;
#else
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? static_cast<int>(n) : 1;
#endif
}

extern "C" int fab_pid()
{
#ifdef _WIN32
    return static_cast<int>(GetCurrentProcessId());
#else
    return static_cast<int>(getpid());
#endif
}

extern "C" char* fab_hostname()
{
    char buf[256] = "";
#ifdef _WIN32
    DWORD n = static_cast<DWORD>(sizeof(buf));
    if (!GetComputerNameA(buf, &n)) buf[0] = '\0';
#else
    if (gethostname(buf, sizeof(buf) - 1) != 0) buf[0] = '\0';
    buf[sizeof(buf) - 1] = '\0';
#endif
    return fab::bump_dup(buf);
}

extern "C" char* fab_username()
{
    const char* u = std::getenv("USER");
    if (!u) u = std::getenv("USERNAME");
    return fab::bump_dup(fab::safe_sv(u));
}

extern "C" char* fab_cwd()
{
    auto buf = fab::make_raw_array<char>(4096);
#ifdef _WIN32
    if (!_getcwd(buf.get(), 4096)) buf.get()[0] = '\0';
#else
    if (!getcwd(buf.get(), 4096)) buf.get()[0] = '\0';
#endif
    buf.get()[4095] = '\0';
    return fab::bump_dup(buf.get());
}

extern "C" bool fab_chdir(const char* p)
{
    if (!p) return false;
#ifdef _WIN32
    return _chdir(p) == 0;
#else
    return chdir(p) == 0;
#endif
}

extern "C" bool fab_mkdir(const char* p)
{
    if (!p) return false;
#ifdef _WIN32
    return _mkdir(p) == 0;
#else
    return mkdir(p, 0777) == 0;
#endif
}

extern "C" bool fab_rmdir(const char* p)
{
    if (!p) return false;
#ifdef _WIN32
    return _rmdir(p) == 0;
#else
    return rmdir(p) == 0;
#endif
}

extern "C" bool fab_is_dir(const char* p)
{
    if (!p) return false;
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st{};
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}
