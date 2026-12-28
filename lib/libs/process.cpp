// Cross-platform process management library for Fab
// Created on 27.12.2026
//
// Implements the `process` type declared in process.manifest:
//   - C#-style construction and lifecycle (new process(...), start, kill, wait, ...)
//   - static queries (get_current, get_all, get_by_name, get_by_id, ...)
//   - stdin/stdout/stderr interception (pipes, line/available reads, file redirection)
//   - priority management and resource/diagnostic monitoring
//
// Windows: kernel32 + toolhelp + dynamically resolved GetProcessMemoryInfo (psapi).
// POSIX:   fork/exec + /proc + getpriority/setpriority + poll.

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#define _NO_CRT_STDIO_INLINE
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <errno.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#ifndef GetEnvironmentStringsA
extern "C" LPCH WINAPI GetEnvironmentStringsA(void);
#endif
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#if !defined(MSG_NOSIGPIPE) && defined(MSG_NOSIGNAL)
#define MSG_NOSIGPIPE MSG_NOSIGNAL
#endif
#ifdef __APPLE__
#include <mach/mach_time.h>
#endif
extern char** environ;
#endif

extern "C" void* fab_list_new_ptr();
extern "C" void  fab_list_addend_ptr(void* l, void* v);
extern "C" int   fab_list_length_ptr(void* l);
extern "C" void* fab_list_get_ptr(void* l, int i);

// ---------------------------------------------------------------------------
// Constants (must match process.manifest)
// ---------------------------------------------------------------------------
static const int P_IDLE      = 64;
static const int P_BELOW     = 16384;
static const int P_NORMAL    = 32;
static const int P_ABOVE     = 32768;
static const int P_HIGH      = 128;
static const int P_REALTIME  = 256;

static const int ST_NEW      = 0;
static const int ST_RUNNING  = 1;
static const int ST_EXITED   = 2;
static const int ST_UNKNOWN  = 3;

static const int FLAG_STDOUT = 1;
static const int FLAG_STDERR = 2;
static const int FLAG_EXIT   = 4;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static char* dup_n(const char* s, size_t n)
{
    char* r = (char*)malloc(n + 1);
    if (!r) return nullptr;
    if (s && n) memcpy(r, s, n);
    r[n] = '\0';
    return r;
}
static char* dup_s(const char* s) { return dup_n(s ? s : "", s ? strlen(s) : 0); }

static void set_str(char** dst, const char* src)
{
    char* n = dup_s(src);
    free(*dst);
    *dst = n;
}

static bool ieq(const char* a, const char* b)
{
    if (!a || !b) return false;
    while (*a && *b)
    {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a; ++b;
    }
    return *a == '\0' && *b == '\0';
}

static const char* base_name(const char* path)
{
    if (!path) return "";
    const char* s = path;
    for (const char* p = path; *p; ++p)
        if (*p == '/' || *p == '\\') s = p + 1;
    return s;
}

static bool has_sep(const char* s)
{
    if (!s) return false;
    for (; *s; ++s) if (*s == '/' || *s == '\\') return true;
    return false;
}

static long long now_ms()
{
#ifdef _WIN32
    return (long long)GetTickCount64();
#else
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
#endif
}

static long long wall_ms()
{
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    // 100ns intervals since 1601-01-01 -> Unix ms
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
#else
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
#endif
}

static int priority_class_to_nice(int cls)
{
    if (cls == P_IDLE)     return 19;
    if (cls == P_BELOW)    return 10;
    if (cls == P_ABOVE)    return -5;
    if (cls == P_HIGH)     return -10;
    if (cls == P_REALTIME) return -20;
    return 0;
}

static int nice_to_priority_class(int n)
{
    if (n <= -15) return P_REALTIME;
    if (n <= -8)  return P_HIGH;
    if (n <= -2)  return P_ABOVE;
    if (n <= 2)   return P_NORMAL;
    if (n <= 10)  return P_BELOW;
    return P_IDLE;
}

static bool is_priority_class(int v)
{
    return v == P_IDLE || v == P_BELOW || v == P_NORMAL
        || v == P_ABOVE || v == P_HIGH || v == P_REALTIME;
}

static const char* priority_class_name(int cls)
{
    if (cls == P_IDLE)     return "Idle";
    if (cls == P_BELOW)    return "BelowNormal";
    if (cls == P_NORMAL)   return "Normal";
    if (cls == P_ABOVE)    return "AboveNormal";
    if (cls == P_HIGH)     return "High";
    if (cls == P_REALTIME) return "Realtime";
    return "Unknown";
}

static const char* state_name(int st)
{
    if (st == ST_NEW)     return "New";
    if (st == ST_RUNNING) return "Running";
    if (st == ST_EXITED)  return "Exited";
    return "Unknown";
}

// Growable byte buffer (no exceptions; returns false on OOM)
struct Buf
{
    char* data;
    size_t len;
    size_t cap;
};
static void buf_init(Buf* b) { b->data = nullptr; b->len = 0; b->cap = 0; }
static void buf_free(Buf* b) { free(b->data); buf_init(b); }
static bool buf_reserve(Buf* b, size_t need)
{
    if (need <= b->cap) return true;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < need) cap *= 2;
    char* n = (char*)realloc(b->data, cap);
    if (!n) return false;
    b->data = n;
    b->cap = cap;
    return true;
}
static bool buf_append(Buf* b, const char* s, size_t n)
{
    if (!n) return true;
    if (!buf_reserve(b, b->len + n + 1)) return false;
    memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
    return true;
}
static bool buf_append_str(Buf* b, const char* s) { return buf_append(b, s, strlen(s)); }
static char* buf_detach(Buf* b)
{
    char* r = b->data;
    if (!r) r = dup_s("");
    buf_init(b);
    return r;
}

// Global last error
static char g_error[512] = "";
static int  g_code = 0;

static void set_error(int code, const char* msg)
{
    g_code = code;
    snprintf(g_error, sizeof g_error, "%s", msg ? msg : "");
}
#ifdef _WIN32
static void set_win_error(const char* what)
{
    DWORD e = GetLastError();
    char msg[256];
    snprintf(msg, sizeof msg, "%s failed (Windows error %lu)", what ? what : "operation", (unsigned long)e);
    set_error((int)e, msg);
}
#else
static void set_posix_error(const char* what)
{
    int e = errno;
    char msg[256];
    snprintf(msg, sizeof msg, "%s failed: %s", what ? what : "operation", strerror(e));
    set_error(e, msg);
}
#endif

struct EnvOverride
{
    char* name;
    char* value; // nullptr => remove
};
struct EnvList
{
    EnvOverride* items;
    int len;
    int cap;
};

struct FabProcess
{
    // StartInfo
    char* file_name;
    char* arguments;
    char* working_directory;
    char* command_line;
    char* name;
    char* path;
    char* stdin_file;
    char* stdout_file;
    char* stderr_file;
    bool redirect_stdin;
    bool redirect_stdout;
    bool redirect_stderr;
    bool merge_stderr;
    bool create_no_window;
    bool use_shell;
    int  priority;   // priority class constant
    int  nice;       // POSIX nice value (-20..19)
    EnvList env;

    // Runtime state
    long long pid;
    int  state;
    int  exit_code;
    bool started;
    bool owned;      // we launched and must reap this child
    bool reaped;
    bool drained;
    long long start_time_ms;
    long long last_sample_ms;
    long long last_cpu_ms;
    double    last_usage;
    Buf  captured_err;

    // I/O handles
#ifdef _WIN32
    HANDLE h_process;
    HANDLE h_stdin;   // write end (parent -> child)
    HANDLE h_stdout;  // read end (child -> parent)
    HANDLE h_stderr;  // read end (child -> parent)
#else
    int fd_stdin;     // socketpair write end (parent -> child), -1 = none
    int fd_stdout;    // pipe read end, -1 = none
    int fd_stderr;    // pipe read end, -1 = none
    int wait_status;
#endif
    char* last_error;
    int   last_code;
};

static void env_clear(EnvList* e)
{
    for (int i = 0; i < e->len; ++i) { free(e->items[i].name); free(e->items[i].value); }
    free(e->items);
    e->items = nullptr; e->len = 0; e->cap = 0;
}

static void proc_fail(FabProcess* p, int code, const char* msg)
{
    set_error(code, msg);
    if (p)
    {
        set_str(&p->last_error, msg);
        p->last_code = code;
    }
}

#ifdef _WIN32
static void proc_fail_win(FabProcess* p, const char* what)
{
    DWORD e = GetLastError();
    char msg[256];
    snprintf(msg, sizeof msg, "%s failed (Windows error %lu)", what ? what : "operation", (unsigned long)e);
    proc_fail(p, (int)e, msg);
}
#else
static void proc_fail_posix(FabProcess* p, const char* what)
{
    int e = errno;
    char msg[256];
    snprintf(msg, sizeof msg, "%s failed: %s", what ? what : "operation", strerror(e));
    proc_fail(p, e, msg);
}
#endif

static FabProcess* proc_new_raw()
{
    FabProcess* p = (FabProcess*)calloc(1, sizeof(FabProcess));
    if (!p) return nullptr;
    p->file_name = dup_s("");
    p->arguments = dup_s("");
    p->working_directory = dup_s("");
    p->command_line = dup_s("");
    p->name = dup_s("");
    p->path = dup_s("");
    p->pid = -1;
    p->state = ST_NEW;
    p->exit_code = -1;
    p->priority = P_NORMAL;
    p->nice = 0;
#ifdef _WIN32
    p->h_process = nullptr;
    p->h_stdin = nullptr;
    p->h_stdout = nullptr;
    p->h_stderr = nullptr;
#else
    p->fd_stdin = -1;
    p->fd_stdout = -1;
    p->fd_stderr = -1;
    p->wait_status = 0;
#endif
    buf_init(&p->captured_err);
    return p;
}

static void close_io(FabProcess* p)
{
#ifdef _WIN32
    if (p->h_stdin && p->h_stdin != INVALID_HANDLE_VALUE) CloseHandle(p->h_stdin);
    if (p->h_stdout && p->h_stdout != INVALID_HANDLE_VALUE) CloseHandle(p->h_stdout);
    if (p->h_stderr && p->h_stderr != INVALID_HANDLE_VALUE) CloseHandle(p->h_stderr);
    p->h_stdin = p->h_stdout = p->h_stderr = nullptr;
#else
    if (p->fd_stdin >= 0) close(p->fd_stdin);
    if (p->fd_stdout >= 0) close(p->fd_stdout);
    if (p->fd_stderr >= 0) close(p->fd_stderr);
    p->fd_stdin = p->fd_stdout = p->fd_stderr = -1;
#endif
}

static void proc_close_os(FabProcess* p)
{
#ifdef _WIN32
    if (p->h_process && p->h_process != INVALID_HANDLE_VALUE) CloseHandle(p->h_process);
    p->h_process = nullptr;
#else
    (void)p;
#endif
}

// ---------------------------------------------------------------------------
// OS layer: process inspection and control
// ---------------------------------------------------------------------------
static bool os_exist_pid(long long pid)
{
    if (pid <= 0) return false;
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
    if (!h) return false;
    DWORD code = 0;
    bool alive = (GetExitCodeProcess(h, &code) != 0) && (code == STILL_ACTIVE);
    if (alive && WaitForSingleObject(h, 0) == WAIT_OBJECT_0) alive = false;
    CloseHandle(h);
    return alive;
#else
    if (kill((pid_t)pid, 0) == 0) return true;
    return errno == EPERM;
#endif
}

static bool os_open_handle(FabProcess* p, unsigned long access)
{
#ifdef _WIN32
    if (p->h_process) return true;
    if (p->pid <= 0) return false;
    HANDLE h = OpenProcess((DWORD)access, FALSE, (DWORD)p->pid);
    if (!h)
        h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, (DWORD)p->pid);
    if (!h) return false;
    p->h_process = h;
    return true;
#else
    (void)p; (void)access;
    return p->pid > 0;
#endif
}

static void os_refresh_state(FabProcess* p)
{
    if (p->pid <= 0) return;
#ifdef _WIN32
    if (!os_open_handle(p, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ |
                            PROCESS_TERMINATE | PROCESS_SET_INFORMATION | SYNCHRONIZE))
    {
        // Limited access may still let us query the exit code
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)p->pid);
        if (!h) { p->state = ST_UNKNOWN; return; }
        DWORD code = 0;
        bool ok = GetExitCodeProcess(h, &code) != 0;
        CloseHandle(h);
        if (ok && code != STILL_ACTIVE) { p->state = ST_EXITED; p->exit_code = (int)code; }
        else p->state = ST_RUNNING;
        return;
    }
    DWORD code = 0;
    if (GetExitCodeProcess(p->h_process, &code) && code != STILL_ACTIVE)
    {
        p->state = ST_EXITED;
        p->exit_code = (int)code;
    }
    else if (WaitForSingleObject(p->h_process, 0) == WAIT_OBJECT_0)
    {
        p->state = ST_EXITED;
        p->exit_code = (int)code;
    }
    else
    {
        p->state = ST_RUNNING;
    }
#else
    if (p->owned && !p->reaped)
    {
        int st = 0;
        pid_t r = waitpid((pid_t)p->pid, &st, WNOHANG);
        if (r == (pid_t)p->pid)
        {
            p->reaped = true;
            p->wait_status = st;
            p->state = ST_EXITED;
            if (WIFEXITED(st)) p->exit_code = WEXITSTATUS(st);
            else if (WIFSIGNALED(st)) p->exit_code = 128 + WTERMSIG(st);
            else p->exit_code = -1;
            return;
        }
        if (r < 0 && errno == ECHILD) { p->reaped = true; }
    }
    if (os_exist_pid(p->pid)) p->state = ST_RUNNING;
    else
    {
        p->state = ST_EXITED;
        if (p->exit_code < 0) p->exit_code = -1;
    }
#endif
}

static bool os_wait(FabProcess* p, int timeout_ms)
{
    if (p->pid <= 0) return false;
    os_refresh_state(p);
    if (p->state == ST_EXITED) return true;
#ifdef _WIN32
    if (!os_open_handle(p, SYNCHRONIZE | PROCESS_QUERY_INFORMATION)) return false;
    DWORD ms = timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms;
    DWORD r = WaitForSingleObject(p->h_process, ms);
    if (r == WAIT_OBJECT_0)
    {
        DWORD code = 0;
        GetExitCodeProcess(p->h_process, &code);
        p->state = ST_EXITED;
        p->exit_code = (int)code;
        return true;
    }
    return false;
#else
    if (!p->owned) return false; // cannot wait on a process we did not start
    long long deadline = timeout_ms < 0 ? -1 : now_ms() + timeout_ms;
    for (;;)
    {
        int st = 0;
        pid_t r = waitpid((pid_t)p->pid, &st, timeout_ms < 0 ? 0 : WNOHANG);
        if (r == (pid_t)p->pid)
        {
            p->reaped = true;
            p->wait_status = st;
            p->state = ST_EXITED;
            if (WIFEXITED(st)) p->exit_code = WEXITSTATUS(st);
            else if (WIFSIGNALED(st)) p->exit_code = 128 + WTERMSIG(st);
            else p->exit_code = -1;
            return true;
        }
        if (r < 0)
        {
            if (errno == ECHILD) { p->reaped = true; p->state = ST_EXITED; return true; }
            if (errno == EINTR) continue;
            proc_fail_posix(p, "waitpid");
            return false;
        }
        if (timeout_ms == 0) return false;
        if (deadline >= 0)
        {
            long long left = deadline - now_ms();
            if (left <= 0) return false;
            timespec ts{ 0, (long)(left < 10 ? left : 10) * 1000000L };
            nanosleep(&ts, nullptr);
        }
        else
        {
            timespec ts{ 0, 1000000L };
            nanosleep(&ts, nullptr);
        }
    }
#endif
}

static bool os_kill(FabProcess* p, int code, bool graceful)
{
    if (p->pid <= 0) { proc_fail(p, 1, "process has not been started"); return false; }
    os_refresh_state(p);
    if (p->state == ST_EXITED) { proc_fail(p, 1, "process has already exited"); return false; }
#ifdef _WIN32
    if (!os_open_handle(p, PROCESS_TERMINATE | PROCESS_SET_INFORMATION | SYNCHRONIZE))
    { proc_fail_win(p, "OpenProcess"); return false; }
    if (graceful)
    {
        // Works for console children created in their own process group
        if (GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, (DWORD)p->pid))
        {
            if (WaitForSingleObject(p->h_process, 200) == WAIT_OBJECT_0)
            {
                DWORD ec = 0;
                GetExitCodeProcess(p->h_process, &ec);
                p->state = ST_EXITED; p->exit_code = (int)ec;
                return true;
            }
        }
    }
    if (!TerminateProcess(p->h_process, (UINT)code))
    { proc_fail_win(p, "TerminateProcess"); return false; }
    p->state = ST_EXITED;
    p->exit_code = code;
    return true;
#else
    (void)code;
    int sig = graceful ? SIGTERM : SIGKILL;
    if (kill((pid_t)p->pid, sig) != 0)
    {
        if (errno == ESRCH) { p->state = ST_EXITED; return true; }
        proc_fail_posix(p, "kill");
        return false;
    }
    if (!graceful) { p->state = ST_EXITED; p->exit_code = 128 + SIGKILL; }
    return true;
#endif
}

static bool os_signal(FabProcess* p, int sig)
{
    if (p->pid <= 0) { proc_fail(p, 1, "process has not been started"); return false; }
#ifdef _WIN32
    if (sig == 0) return os_exist_pid(p->pid);
    if (sig == 9)  return os_kill(p, 1, false);  // SIGKILL
    if (sig == 15) return os_kill(p, 1, true);   // SIGTERM
    if (sig == 2)
    {
        if (GenerateConsoleCtrlEvent(CTRL_C_EVENT, (DWORD)p->pid)) return true;
        return os_kill(p, 1, true);
    }
    proc_fail(p, 22, "signal number is not supported on Windows (use 0, 2, 9 or 15)");
    return false;
#else
    if (kill((pid_t)p->pid, sig) != 0)
    {
        if (errno == ESRCH) { proc_fail(p, errno, "process does not exist"); return false; }
        proc_fail_posix(p, "kill");
        return false;
    }
    return true;
#endif
}

static int os_get_priority(FabProcess* p)
{
    if (p->pid <= 0) return p->priority;
#ifdef _WIN32
    if (os_open_handle(p, PROCESS_QUERY_LIMITED_INFORMATION))
    {
        DWORD c = GetPriorityClass(p->h_process);
        if (c) return (int)c;
    }
    return p->priority;
#else
    int n = getpriority(PRIO_PROCESS, (id_t)p->pid);
    if (errno) return p->priority;
    return nice_to_priority_class(n);
#endif
}

static int os_get_nice(FabProcess* p)
{
    if (p->pid <= 0) return p->nice;
#ifdef _WIN32
    return priority_class_to_nice(os_get_priority(p));
#else
    errno = 0;
    int n = getpriority(PRIO_PROCESS, (id_t)p->pid);
    return errno ? p->nice : n;
#endif
}

static bool os_set_priority(FabProcess* p, int cls)
{
    if (p->pid <= 0)
    {
        p->priority = cls;
        p->nice = priority_class_to_nice(cls);
        return true;
    }
#ifdef _WIN32
    if (!os_open_handle(p, PROCESS_SET_INFORMATION)) { proc_fail_win(p, "OpenProcess"); return false; }
    if (!SetPriorityClass(p->h_process, (DWORD)cls)) { proc_fail_win(p, "SetPriorityClass"); return false; }
    p->priority = cls;
    p->nice = priority_class_to_nice(cls);
    return true;
#else
    int n = priority_class_to_nice(cls);
    errno = 0;
    if (setpriority(PRIO_PROCESS, (id_t)p->pid, n) != 0 && errno != EPERM)
    { proc_fail_posix(p, "setpriority"); return false; }
    p->nice = n;
    p->priority = cls;
    return true;
#endif
}

static bool os_set_nice(FabProcess* p, int n)
{
    p->nice = n;
    p->priority = nice_to_priority_class(n);
    if (p->pid <= 0) return true;
#ifdef _WIN32
    return os_set_priority(p, p->priority);
#else
    errno = 0;
    if (setpriority(PRIO_PROCESS, (id_t)p->pid, n) != 0 && errno != EPERM)
    { proc_fail_posix(p, "setpriority"); return false; }
    return true;
#endif
}

#ifdef _WIN32
static long long filetime_to_unix_ms(FILETIME ft)
{
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)((u.QuadPart - 116444736000000000ULL) / 10000ULL);
}

static long long ms_from_filetime(FILETIME ft)
{
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (long long)(u.QuadPart / 10000ULL);
}

typedef BOOL (WINAPI* GetProcMemInfoFn)(HANDLE, PPROCESS_MEMORY_COUNTERS_EX, DWORD);
static GetProcMemInfoFn get_mem_info_fn()
{
    static GetProcMemInfoFn fn = nullptr;
    static bool done = false;
    if (!done)
    {
        done = true;
        HMODULE k = GetModuleHandleA("kernel32.dll");
        if (k) fn = (GetProcMemInfoFn)GetProcAddress(k, "K32GetProcessMemoryInfo");
        if (!fn)
        {
            HMODULE ps = LoadLibraryA("psapi.dll");
            if (ps) fn = (GetProcMemInfoFn)GetProcAddress(ps, "GetProcessMemoryInfo");
        }
    }
    return fn;
}
#endif

struct ProcStats
{
    long long start_ms;
    long long user_ms;
    long long kernel_ms;
    long long working_set;
    long long private_bytes;
    long long virtual_bytes;
    long long page_faults;
    long long io_read;
    long long io_write;
    int threads;
    int handles;
};

static void stats_init(ProcStats* s)
{
    memset(s, 0, sizeof *s);
    s->start_ms = -1;
}

static void os_get_stats(FabProcess* p, ProcStats* s)
{
    stats_init(s);
    if (p->pid <= 0) return;
#ifdef _WIN32
    if (!os_open_handle(p, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ)) return;
    FILETIME cr, ex, kr, ur;
    if (GetProcessTimes(p->h_process, &cr, &ex, &kr, &ur))
    {
        s->start_ms = filetime_to_unix_ms(cr);
        s->kernel_ms = ms_from_filetime(kr);
        s->user_ms = ms_from_filetime(ur);
    }
    GetProcMemInfoFn fn = get_mem_info_fn();
    if (fn)
    {
        PROCESS_MEMORY_COUNTERS_EX m;
        memset(&m, 0, sizeof m);
        m.cb = sizeof m;
        if (fn(p->h_process, &m, sizeof m))
        {
            s->working_set = (long long)m.WorkingSetSize;
            s->private_bytes = (long long)m.PrivateUsage;
            s->page_faults = (long long)m.PageFaultCount;
            s->virtual_bytes = s->private_bytes;
        }
    }
    // Committed virtual address space
    uintptr_t addr = 0;
    MEMORY_BASIC_INFORMATION mbi;
    while (VirtualQueryEx(p->h_process, (LPCVOID)addr, &mbi, sizeof mbi) == sizeof mbi)
    {
        if (mbi.State == MEM_COMMIT) s->virtual_bytes += (long long)mbi.RegionSize;
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (next <= addr) break;
        addr = next;
    }
    IO_COUNTERS io;
    if (GetProcessIoCounters(p->h_process, &io))
    {
        s->io_read = (long long)io.ReadTransferCount;
        s->io_write = (long long)io.WriteTransferCount;
    }
    DWORD hc = 0;
    if (GetProcessHandleCount(p->h_process, &hc)) s->handles = (int)hc;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap != INVALID_HANDLE_VALUE)
    {
        THREADENTRY32 te;
        te.dwSize = sizeof te;
        if (Thread32First(snap, &te))
        {
            do { if (te.th32OwnerProcessID == (DWORD)p->pid) ++s->threads; }
            while (Thread32Next(snap, &te));
        }
        CloseHandle(snap);
    }
#else
    char path[64];
    snprintf(path, sizeof path, "/proc/%lld", p->pid);
    DIR* d = opendir(path);
    if (!d) return;
    closedir(d);

    long ticks_per_sec = sysconf(_SC_CLK_TCK);
    if (ticks_per_sec <= 0) ticks_per_sec = 100;
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0) page_size = 4096;

    // /proc/<pid>/stat
    snprintf(path, sizeof path, "/proc/%lld/stat", p->pid);
    FILE* f = fopen(path, "r");
    if (f)
    {
        char line[4096];
        if (fgets(line, sizeof line, f))
        {
            char* rp = strrchr(line, ')');
            if (rp && rp[1] == ' ')
            {
                char* cur = rp + 2;
                unsigned long long utime = 0, stime = 0, starttime = 0, vsize = 0;
                long rss = 0, minflt = 0, majflt = 0;
                long nthreads = 0;
                for (int field = 3; field <= 24 && *cur; ++field)
                {
                    char* end = nullptr;
                    unsigned long long v = strtoull(cur, &end, 10);
                    if (end == cur) break;
                    switch (field)
                    {
                    case 10: minflt = (long)v; break;
                    case 12: majflt = (long)v; break;
                    case 14: utime = v; break;
                    case 15: stime = v; break;
                    case 20: nthreads = (long)v; break;
                    case 22: starttime = v; break;
                    case 23: vsize = v; break;
                    case 24: rss = (long)v; break;
                    default: break;
                    }
                    cur = end;
                    while (*cur == ' ') ++cur;
                }
                s->user_ms = (long long)(utime * 1000ULL / (unsigned long long)ticks_per_sec);
                s->kernel_ms = (long long)(stime * 1000ULL / (unsigned long long)ticks_per_sec);
                s->threads = (int)nthreads;
                s->virtual_bytes = (long long)vsize;
                s->working_set = rss * page_size;
                s->page_faults = (long long)(minflt + majflt);
                // Boot time from /proc/stat, then convert starttime (ticks since boot) to Unix ms
                FILE* fs = fopen("/proc/stat", "r");
                if (fs)
                {
                    char sl[512];
                    if (fgets(sl, sizeof sl, fs) && strncmp(sl, "btime ", 6) == 0)
                    {
                        long long btime = atoll(sl + 6);
                        s->start_ms = btime * 1000LL
                                    + (long long)(starttime * 1000ULL / (unsigned long long)ticks_per_sec);
                    }
                    fclose(fs);
                }
            }
        }
        fclose(f);
    }

    // /proc/<pid>/status for VmRSS / VmData / Threads (fallbacks)
    snprintf(path, sizeof path, "/proc/%lld/status", p->pid);
    f = fopen(path, "r");
    if (f)
    {
        char line[512];
        while (fgets(line, sizeof line, f))
        {
            if (strncmp(line, "VmRSS:", 6) == 0 && s->working_set <= 0)
                s->working_set = (long long)atoll(line + 6) * 1024LL;
            else if (strncmp(line, "VmData:", 7) == 0 && s->private_bytes <= 0)
                s->private_bytes = (long long)atoll(line + 7) * 1024LL;
            else if (strncmp(line, "Threads:", 8) == 0 && s->threads <= 0)
                s->threads = (int)atoll(line + 8);
        }
        fclose(f);
    }
    if (s->private_bytes <= 0) s->private_bytes = s->working_set;

    // /proc/<pid>/io
    snprintf(path, sizeof path, "/proc/%lld/io", p->pid);
    f = fopen(path, "r");
    if (f)
    {
        char line[512];
        while (fgets(line, sizeof line, f))
        {
            if (strncmp(line, "rchar:", 6) == 0) s->io_read = atoll(line + 6);
            else if (strncmp(line, "wchar:", 6) == 0) s->io_write = atoll(line + 6);
        }
        fclose(f);
    }

    // /proc/<pid>/fd
    snprintf(path, sizeof path, "/proc/%lld/fd", p->pid);
    d = opendir(path);
    if (d)
    {
        int n = 0;
        while (readdir(d)) ++n;
        closedir(d);
        s->handles = n > 2 ? n - 2 : 0;
    }
#endif
}

static char* os_get_path(FabProcess* p)
{
    if (p->pid <= 0) return dup_s(p->path ? p->path : "");
#ifdef _WIN32
    if (os_open_handle(p, PROCESS_QUERY_LIMITED_INFORMATION))
    {
        char* buf = (char*)malloc(4096);
        if (buf)
        {
            DWORD n = 4095;
            bool ok = QueryFullProcessImageNameA(p->h_process, 0, buf, &n) != 0;
            char* r = ok ? dup_n(buf, n) : nullptr;
            free(buf);
            if (r) return r;
        }
    }
#else
    char path[64];
    char* target = (char*)malloc(4096);
    if (target)
    {
        snprintf(path, sizeof path, "/proc/%lld/exe", p->pid);
        ssize_t n = readlink(path, target, 4095);
        if (n > 0) { target[n] = '\0'; char* r = dup_s(target); free(target); return r; }
        free(target);
    }
#endif
    return dup_s(p->path ? p->path : "");
}

static char* os_get_command_line(FabProcess* p)
{
    if (p->started && p->command_line && *p->command_line) return dup_s(p->command_line);
    if (p->pid <= 0) return dup_s(p->command_line ? p->command_line : "");
#ifndef _WIN32
    char path[64];
    snprintf(path, sizeof path, "/proc/%lld/cmdline", p->pid);
    FILE* f = fopen(path, "rb");
    if (f)
    {
        Buf b; buf_init(&b);
        int ch;
        bool need_space = false;
        while ((ch = fgetc(f)) != EOF)
        {
            if (ch == 0) { need_space = true; }
            else
            {
                if (need_space) buf_append_str(&b, " ");
                char c = (char)ch;
                buf_append(&b, &c, 1);
                need_space = false;
            }
        }
        fclose(f);
        return buf_detach(&b);
    }
#endif
    return dup_s(p->command_line ? p->command_line : "");
}

// ---------------------------------------------------------------------------
// Environment block construction
// ---------------------------------------------------------------------------
static const EnvOverride* env_find(const EnvList* e, const char* name, bool win_case)
{
    for (int i = 0; i < e->len; ++i)
        if (win_case ? ieq(e->items[i].name, name) : strcmp(e->items[i].name, name) == 0)
            return &e->items[i];
    return nullptr;
}

#ifdef _WIN32
static char* build_env_block(const EnvList* e)
{
    Buf b; buf_init(&b);
    const char* cur = GetEnvironmentStringsA();
    if (cur)
    {
        for (const char* p = cur; *p; )
        {
            const char* eq = strchr(p, '=');
            size_t nlen = eq ? (size_t)(eq - p) : strlen(p);
            char* nm = dup_n(p, nlen);
            const EnvOverride* ov = env_find(e, nm, true);
            free(nm);
            if (!ov || ov->value)
            {
                size_t sl = strlen(p) + 1;
                buf_append(&b, p, sl);
            }
            p += strlen(p) + 1;
        }
        FreeEnvironmentStringsA((LPSTR)cur);
    }
    for (int i = 0; i < e->len; ++i)
    {
        if (!e->items[i].value) continue;
        size_t nl = strlen(e->items[i].name), vl = strlen(e->items[i].value);
        buf_reserve(&b, b.len + nl + 1 + vl + 2);
        buf_append(&b, e->items[i].name, nl);
        buf_append(&b, "=", 1);
        buf_append(&b, e->items[i].value, vl);
        buf_append(&b, "\0", 1);
    }
    buf_append(&b, "\0", 1); // double null terminator
    return buf_detach(&b);
}
#else
static char** build_env_array(const EnvList* e)
{
    int count = 0;
    for (char** p = environ; p && *p; ++p) ++count;
    char** arr = (char**)calloc((size_t)count + e->len + 1, sizeof(char*));
    if (!arr) return nullptr;
    int idx = 0;
    for (char** p = environ; p && *p; ++p)
    {
        const char* eq = strchr(*p, '=');
        size_t nlen = eq ? (size_t)(eq - *p) : strlen(*p);
        char* nm = dup_n(*p, nlen);
        const EnvOverride* ov = env_find(e, nm, false);
        free(nm);
        if (!ov || ov->value) arr[idx++] = *p;
    }
    for (int i = 0; i < e->len; ++i)
    {
        if (!e->items[i].value) continue;
        size_t nl = strlen(e->items[i].name), vl = strlen(e->items[i].value);
        char* s = (char*)malloc(nl + 1 + vl + 1);
        if (!s) continue;
        memcpy(s, e->items[i].name, nl);
        s[nl] = '=';
        memcpy(s + nl + 1, e->items[i].value, vl);
        s[nl + 1 + vl] = '\0';
        arr[idx++] = s;
    }
    return arr;
}
static void free_env_array(char** arr)
{
    if (!arr) return;
    for (int i = 0; arr[i]; ++i)
    {
        bool from_environ = false;
        for (char** p = environ; p && *p; ++p) if (*p == arr[i]) { from_environ = true; break; }
        if (!from_environ) free(arr[i]);
    }
    free(arr);
}
#endif

// ---------------------------------------------------------------------------
// Command line / argv helpers
// ---------------------------------------------------------------------------
static char* build_command_line(FabProcess* p)
{
    Buf b; buf_init(&b);
    const char* file = p->file_name ? p->file_name : "";
    const char* args = p->arguments ? p->arguments : "";
    if (p->use_shell)
    {
        if (*file) buf_append_str(&b, file);
        if (*file && *args) buf_append_str(&b, " ");
        if (*args) buf_append_str(&b, args);
        return buf_detach(&b);
    }
    if (*file)
    {
        bool need_quotes = strchr(file, ' ') != nullptr && file[0] != '"';
        if (need_quotes) buf_append(&b, "\"", 1);
        buf_append_str(&b, file);
        if (need_quotes) buf_append(&b, "\"", 1);
    }
    if (*args)
    {
        if (b.len) buf_append(&b, " ", 1);
        buf_append_str(&b, args);
    }
    return buf_detach(&b);
}

#ifndef _WIN32
static char* find_in_path(const char* file)
{
    if (!file || !*file || has_sep(file)) return dup_s(file ? file : "");
    const char* path = getenv("PATH");
    if (!path) return dup_s(file);
    char* copy = dup_s(path);
    char* save = nullptr;
    for (char* dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(nullptr, ":", &save))
    {
        size_t n = strlen(dir) + strlen(file) + 2;
        char* cand = (char*)malloc(n);
        if (!cand) break;
        snprintf(cand, n, "%s/%s", dir, file);
        if (access(cand, X_OK) == 0) { free(copy); return cand; }
        free(cand);
    }
    free(copy);
    return dup_s(file);
}

// Quote-aware argument splitter for POSIX execv
static char** split_args(const char* file, const char* args, int* out_n)
{
    Buf combined; buf_init(&combined);
    if (file && *file)
    {
        bool q = strchr(file, ' ') != nullptr && file[0] != '"';
        if (q) buf_append(&combined, "\"", 1);
        buf_append_str(&combined, file);
        if (q) buf_append(&combined, "\"", 1);
    }
    if (args && *args)
    {
        if (combined.len) buf_append(&combined, " ", 1);
        buf_append_str(&combined, args);
    }
    buf_append(&combined, "\0", 1);

    int cap = 16, n = 0;
    char** out = (char**)calloc((size_t)cap, sizeof(char*));
    if (!out) { buf_free(&combined); return nullptr; }
    const char* s = combined.data ? combined.data : "";
    Buf tok; buf_init(&tok);
    bool in_word = false;
    char quote = 0;
    for (; *s; ++s)
    {
        char c = *s;
        if (quote)
        {
            if (c == quote) quote = 0;
            else if (c == '\\' && quote == '"' && s[1]) { buf_append(&tok, ++s, 1); }
            else buf_append(&tok, &c, 1);
            in_word = true;
        }
        else if (c == '"' || c == '\'')
        {
            quote = c;
            in_word = true;
        }
        else if (c == '\\' && s[1])
        {
            buf_append(&tok, ++s, 1);
            in_word = true;
        }
        else if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        {
            if (in_word)
            {
                if (n + 2 >= cap) { cap *= 2; char** no = (char**)realloc(out, (size_t)cap * sizeof(char*)); if (!no) break; out = no; memset(out + n, 0, (size_t)(cap - n) * sizeof(char*)); }
                out[n++] = buf_detach(&tok);
                in_word = false;
            }
        }
        else
        {
            buf_append(&tok, &c, 1);
            in_word = true;
        }
    }
    if (in_word)
    {
        if (n + 2 >= cap) { cap *= 2; char** no = (char**)realloc(out, (size_t)cap * sizeof(char*)); if (no) { out = no; memset(out + n, 0, (size_t)(cap - n) * sizeof(char*)); } }
        if (out) out[n++] = buf_detach(&tok);
    }
    buf_free(&tok);
    buf_free(&combined);
    *out_n = n;
    return out;
}
static void free_argv(char** argv)
{
    if (!argv) return;
    for (int i = 0; argv[i]; ++i) free(argv[i]);
    free(argv);
}
#endif

// ---------------------------------------------------------------------------
// Pipe layer
// ---------------------------------------------------------------------------
static void set_cloexec(int fd)
{
#ifndef _WIN32
    int fl = fcntl(fd, F_GETFD);
    if (fl >= 0) fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
#else
    (void)fd;
#endif
}

static bool pipe_available(FabProcess* p, int which, unsigned long* avail)
{
#ifdef _WIN32
    HANDLE h = which == 0 ? p->h_stdout : p->h_stderr;
    if (!h || h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    if (!PeekNamedPipe(h, nullptr, 0, nullptr, &n, nullptr)) return false;
    if (avail) *avail = n;
    return true;
#else
    int fd = which == 0 ? p->fd_stdout : p->fd_stderr;
    if (fd < 0) return false;
    pollfd pfd{ fd, POLLIN, 0 };
    int r = poll(&pfd, 1, 0);
    if (r <= 0) { if (avail) *avail = 0; return false; }
    int n = 0;
    if (ioctl(fd, FIONREAD, &n) != 0) n = 4096;
    if (avail) *avail = (unsigned long)(n > 0 ? n : 4096);
    return true;
#endif
}

static bool pipe_read_some(FabProcess* p, int which, char* buf, size_t cap, size_t* got)
{
    *got = 0;
#ifdef _WIN32
    HANDLE h = which == 0 ? p->h_stdout : p->h_stderr;
    if (!h || h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    if (!ReadFile(h, buf, (DWORD)cap, &n, nullptr)) return false;
    *got = n;
    return true;
#else
    int fd = which == 0 ? p->fd_stdout : p->fd_stderr;
    if (fd < 0) return false;
    ssize_t n = read(fd, buf, cap);
    if (n < 0) return false;
    *got = (size_t)n;
    return true;
#endif
}

static bool pipe_is_open(FabProcess* p, int which)
{
#ifdef _WIN32
    HANDLE h = which == 0 ? p->h_stdout : p->h_stderr;
    return h && h != INVALID_HANDLE_VALUE;
#else
    int fd = which == 0 ? p->fd_stdout : p->fd_stderr;
    return fd >= 0;
#endif
}

static void pipe_close_read(FabProcess* p, int which)
{
#ifdef _WIN32
    HANDLE* h = which == 0 ? &p->h_stdout : &p->h_stderr;
    if (*h && *h != INVALID_HANDLE_VALUE) CloseHandle(*h);
    *h = nullptr;
#else
    int* fd = which == 0 ? &p->fd_stdout : &p->fd_stderr;
    if (*fd >= 0) close(*fd);
    *fd = -1;
#endif
}

static char* pipe_read_available(FabProcess* p, int which, int max_bytes)
{
    if (!pipe_is_open(p, which)) return dup_s("");
    Buf b; buf_init(&b);
    char tmp[2048];
    for (;;)
    {
        if (max_bytes > 0 && (int)b.len >= max_bytes) break;
        size_t want = sizeof tmp;
        if (max_bytes > 0)
        {
            int left = max_bytes - (int)b.len;
            if (left < (int)want) want = (size_t)left;
        }
        size_t got = 0;
        if (!pipe_read_some(p, which, tmp, want, &got))
        {
            // EAGAIN / no data: stop; EOF (got == 0 with success) also stops
            break;
        }
        if (got == 0)
        {
            pipe_close_read(p, which);
            break;
        }
        buf_append(&b, tmp, got);
        if (got < want) break; // non-blocking pipe: drained
    }
    return buf_detach(&b);
}

static char* pipe_read_line(FabProcess* p, int which)
{
    if (!pipe_is_open(p, which)) return dup_s("");
    Buf b; buf_init(&b);
    char c;
    for (;;)
    {
        // Wait for data if none currently available
        while (!pipe_available(p, which, nullptr))
        {
            if (!pipe_is_open(p, which)) return buf_detach(&b);
#ifdef _WIN32
            HANDLE h = which == 0 ? p->h_stdout : p->h_stderr;
            DWORD w = WaitForSingleObject(h, 20);
            if (w == WAIT_TIMEOUT) continue;
            if (w != WAIT_OBJECT_0) return buf_detach(&b);
#else
            int fd = which == 0 ? p->fd_stdout : p->fd_stderr;
            pollfd pfd{ fd, POLLIN, 0 };
            int r = poll(&pfd, 1, 20);
            if (r == 0) continue;
            if (r < 0) { if (errno == EINTR) continue; return buf_detach(&b); }
#endif
        }
        size_t got = 0;
        bool ok = pipe_read_some(p, which, &c, 1, &got);
        if (!ok) return buf_detach(&b);
        if (got == 0) { pipe_close_read(p, which); return buf_detach(&b); }
        if (c == '\n') break;
        buf_append(&b, &c, 1);
    }
    if (b.len > 0 && b.data[b.len - 1] == '\r') b.data[--b.len] = '\0';
    return buf_detach(&b);
}

static int pipe_write_stdin(FabProcess* p, const char* data, size_t len)
{
    if (len == 0) return 0;
#ifdef _WIN32
    if (!p->h_stdin || p->h_stdin == INVALID_HANDLE_VALUE)
    { proc_fail(p, 1, "stdin is not redirected for writing"); return -1; }
    DWORD written = 0;
    if (!WriteFile(p->h_stdin, data, (DWORD)len, &written, nullptr))
    { proc_fail_win(p, "WriteFile(stdin)"); return -1; }
    return (int)written;
#else
    if (p->fd_stdin < 0)
    { proc_fail(p, 1, "stdin is not redirected for writing"); return -1; }
    ssize_t n = send(p->fd_stdin, data, len, MSG_NOSIGPIPE);
    if (n < 0) { proc_fail_posix(p, "send(stdin)"); return -1; }
    return (int)n;
#endif
}

static void pipe_close_stdin(FabProcess* p)
{
#ifdef _WIN32
    if (p->h_stdin && p->h_stdin != INVALID_HANDLE_VALUE) CloseHandle(p->h_stdin);
    p->h_stdin = nullptr;
#else
    if (p->fd_stdin >= 0) { close(p->fd_stdin); p->fd_stdin = -1; }
#endif
}

// Drain both stdout and stderr; stdout is returned, stderr is cached in p->captured_err
// for read_all_error() / combined_output().
static char* drain_pipes_out(FabProcess* p)
{
    if (p->drained) return dup_s("");
    p->drained = true;
    Buf out; buf_init(&out);
    char tmp[2048];
#ifdef _WIN32
    for (;;)
    {
        HANDLE handles[3];
        int n = 0, idx_out = -1, idx_err = -1, idx_proc = -1;
        if (pipe_is_open(p, 0)) { idx_out = n; handles[n++] = p->h_stdout; }
        if (pipe_is_open(p, 1)) { idx_err = n; handles[n++] = p->h_stderr; }
        if (p->h_process && p->state == ST_RUNNING) { idx_proc = n; handles[n++] = p->h_process; }
        if (n == 0) break;
        DWORD w = WaitForMultipleObjects((DWORD)n, handles, FALSE, INFINITE);
        if (w < WAIT_OBJECT_0 || w >= WAIT_OBJECT_0 + (DWORD)n) break;
        DWORD idx = w - WAIT_OBJECT_0;
        if ((int)idx == idx_proc)
        {
            for (int which = 0; which < 2; ++which)
            {
                while (pipe_is_open(p, which))
                {
                    unsigned long avail = 0;
                    if (!pipe_available(p, which, &avail) || avail == 0) break;
                    size_t want = avail < sizeof tmp ? (size_t)avail : sizeof tmp;
                    size_t got = 0;
                    if (!pipe_read_some(p, which, tmp, want, &got) || got == 0)
                    { pipe_close_read(p, which); break; }
                    buf_append(which == 0 ? &out : &p->captured_err, tmp, got);
                }
                pipe_close_read(p, which);
            }
            os_refresh_state(p);
        }
        else
        {
            int which = ((int)idx == idx_out) ? 0 : 1;
            size_t got = 0;
            if (pipe_read_some(p, which, tmp, sizeof tmp, &got) && got > 0)
                buf_append(which == 0 ? &out : &p->captured_err, tmp, got);
            else
                pipe_close_read(p, which);
        }
    }
#else
    for (;;)
    {
        pollfd pfds[2];
        int n = 0, idx[2] = { -1, -1 };
        for (int which = 0; which < 2; ++which)
        {
            int fd = which == 0 ? p->fd_stdout : p->fd_stderr;
            if (fd >= 0) { idx[n] = which; pfds[n].fd = fd; pfds[n].events = POLLIN; pfds[n].revents = 0; ++n; }
        }
        if (n == 0) break;
        int r = poll(pfds, (nfds_t)n, 20);
        if (r > 0)
        {
            for (int i = 0; i < n; ++i)
            {
                if (!pfds[i].revents) continue;
                size_t got = 0;
                bool ok = pipe_read_some(p, idx[i], tmp, sizeof tmp, &got);
                if (ok && got > 0) buf_append(idx[i] == 0 ? &out : &p->captured_err, tmp, got);
                else pipe_close_read(p, idx[i]);
            }
        }
        if (p->owned && !p->reaped)
        {
            int st = 0;
            pid_t wr = waitpid((pid_t)p->pid, &st, WNOHANG);
            if (wr == (pid_t)p->pid)
            {
                p->reaped = true; p->wait_status = st; p->state = ST_EXITED;
                if (WIFEXITED(st)) p->exit_code = WEXITSTATUS(st);
                else if (WIFSIGNALED(st)) p->exit_code = 128 + WTERMSIG(st);
            }
        }
        if (!pipe_is_open(p, 0) && !pipe_is_open(p, 1))
        {
            if (!p->owned || p->reaped || !os_exist_pid(p->pid)) break;
        }
    }
#endif
    return buf_detach(&out);
}

// ---------------------------------------------------------------------------
// Start implementation
// ---------------------------------------------------------------------------
static void set_process_identity(FabProcess* p)
{
    const char* bn = base_name(p->file_name ? p->file_name : "");
    size_t n = strlen(bn);
#ifdef _WIN32
    if (n > 4 && ieq(bn + n - 4, ".exe")) n -= 4;
#endif
    char* nm = dup_n(bn, n);
    set_str(&p->name, nm);
    free(nm);
    set_str(&p->path, p->file_name ? p->file_name : "");
}

#ifdef _WIN32
static bool proc_start_win(FabProcess* p)
{
    if (!p->file_name || !*p->file_name)
    { proc_fail(p, 2, "file_name is empty"); return false; }

    char* cmd = build_command_line(p);
    set_str(&p->command_line, cmd);
    free(cmd);

    STARTUPINFOA si;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    DWORD flags = 0;
    if (p->create_no_window) { si.dwFlags |= STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE; flags |= CREATE_NO_WINDOW; }
    // Console children get their own group so terminate()/signal() can send CTRL_BREAK_EVENT
    if (!p->create_no_window) flags |= CREATE_NEW_PROCESS_GROUP;

    HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr, err_r = nullptr, err_w = nullptr;
    HANDLE file_in = nullptr, file_out = nullptr, file_err = nullptr;
    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof sa);
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;

    bool any_redir = false;
    if (p->stdin_file && *p->stdin_file)
    {
        file_in = CreateFileA(p->stdin_file, GENERIC_READ, FILE_SHARE_READ, &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_in == INVALID_HANDLE_VALUE) { proc_fail_win(p, "CreateFile(stdin)"); return false; }
        si.hStdInput = file_in; any_redir = true;
    }
    else if (p->redirect_stdin)
    {
        if (!CreatePipe(&in_r, &in_w, &sa, 0)) { proc_fail_win(p, "CreatePipe(stdin)"); return false; }
        SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        si.hStdInput = in_r; any_redir = true;
    }

    if (p->stdout_file && *p->stdout_file)
    {
        file_out = CreateFileA(p->stdout_file, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_out == INVALID_HANDLE_VALUE) { proc_fail_win(p, "CreateFile(stdout)"); return false; }
        si.hStdOutput = file_out; any_redir = true;
    }
    else if (p->redirect_stdout || p->merge_stderr)
    {
        if (!CreatePipe(&out_r, &out_w, &sa, 0)) { proc_fail_win(p, "CreatePipe(stdout)"); return false; }
        SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        si.hStdOutput = out_w; any_redir = true;
    }

    if (p->stderr_file && *p->stderr_file)
    {
        file_err = CreateFileA(p->stderr_file, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_err == INVALID_HANDLE_VALUE) { proc_fail_win(p, "CreateFile(stderr)"); return false; }
        si.hStdError = file_err; any_redir = true;
    }
    else if (p->merge_stderr && (!p->stdout_file || !*p->stdout_file))
    {
        si.hStdError = out_w; any_redir = true;
    }
    else if (p->redirect_stderr)
    {
        if (!CreatePipe(&err_r, &err_w, &sa, 0)) { proc_fail_win(p, "CreatePipe(stderr)"); return false; }
        SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);
        si.hStdError = err_w; any_redir = true;
    }
    if (any_redir) si.dwFlags |= STARTF_USESTDHANDLES;

    char* env_block = (p->env.len > 0) ? build_env_block(&p->env) : nullptr;
    // Let CreateProcess resolve the executable from PATH (lpApplicationName does not search PATH).
    const char* app = nullptr;
    char* cmdline = (char*)malloc(strlen(p->command_line) + 1);
    if (!cmdline) { proc_fail(p, 1, "out of memory"); return false; }
    strcpy(cmdline, p->command_line);
    if (p->use_shell)
    {
        // Surround user command with cmd.exe /C
        size_t n = strlen(cmdline) + 16;
        char* sh = (char*)malloc(n);
        if (sh) { snprintf(sh, n, "cmd.exe /C %s", cmdline); free(cmdline); cmdline = sh; }
    }

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof pi);
    BOOL ok = CreateProcessA(app, cmdline, nullptr, nullptr, TRUE, flags,
                             env_block, (p->working_directory && *p->working_directory) ? p->working_directory : nullptr,
                             &si, &pi);
    DWORD err = ok ? 0 : GetLastError();
    free(cmdline);
    free(env_block);

    // Parent closes child-side handles
    if (in_r) CloseHandle(in_r);
    if (out_w) CloseHandle(out_w);
    if (err_w) CloseHandle(err_w);
    if (file_in) CloseHandle(file_in);
    if (file_out) CloseHandle(file_out);
    if (file_err) CloseHandle(file_err);

    if (!ok)
    {
        if (in_w) CloseHandle(in_w);
        if (out_r) CloseHandle(out_r);
        if (err_r) CloseHandle(err_r);
        g_code = (int)err;
        char msg[256];
        snprintf(msg, sizeof msg, "CreateProcess failed (Windows error %lu)", (unsigned long)err);
        proc_fail(p, (int)err, msg);
        return false;
    }
    CloseHandle(pi.hThread);
    p->h_process = pi.hProcess;
    p->pid = (long long)pi.dwProcessId;
    p->h_stdin = in_w;
    p->h_stdout = out_r;
    p->h_stderr = err_r;
    p->started = true;
    p->owned = true;
    p->state = ST_RUNNING;
    p->exit_code = -1;
    p->start_time_ms = wall_ms();
    p->last_sample_ms = now_ms();
    p->last_cpu_ms = 0;
    if (p->priority != P_NORMAL) os_set_priority(p, p->priority);
    char* real = os_get_path(p);
    if (real && *real) set_str(&p->path, real);
    free(real);
    return true;
}
#else
static bool proc_start_posix(FabProcess* p)
{
    if (!p->file_name || !*p->file_name)
    { proc_fail(p, 2, "file_name is empty"); return false; }

    char* cmd = build_command_line(p);
    set_str(&p->command_line, cmd);
    free(cmd);

    char** argv = nullptr;
    int argc = 0;
    char* exec_path = nullptr;
    if (p->use_shell)
    {
        argv = (char**)calloc(4, sizeof(char*));
        if (!argv) { proc_fail(p, 1, "out of memory"); return false; }
        argv[0] = dup_s("sh");
        argv[1] = dup_s("-c");
        argv[2] = dup_s(p->command_line);
        argv[3] = nullptr;
        exec_path = find_in_path("sh");
    }
    else
    {
        argv = split_args(p->file_name, p->arguments, &argc);
        if (!argv || argc == 0) { free_argv(argv); proc_fail(p, 2, "invalid command line"); return false; }
        exec_path = find_in_path(argv[0]);
    }
    char** envp = (p->env.len > 0) ? build_env_array(&p->env) : environ;

    int in_p[2] = { -1, -1 }, out_p[2] = { -1, -1 }, err_p[2] = { -1, -1 };
    int f_in = -1, f_out = -1, f_err = -1;
    bool any_redir = false;

    if (p->stdin_file && *p->stdin_file)
    {
        f_in = open(p->stdin_file, O_RDONLY);
        if (f_in < 0) { proc_fail_posix(p, "open(stdin file)"); goto fail; }
        any_redir = true;
    }
    else if (p->redirect_stdin)
    {
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, in_p) != 0) { proc_fail_posix(p, "socketpair(stdin)"); goto fail; }
        set_cloexec(in_p[0]); set_cloexec(in_p[1]);
        any_redir = true;
    }
    if (p->stdout_file && *p->stdout_file)
    {
        f_out = open(p->stdout_file, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (f_out < 0) { proc_fail_posix(p, "open(stdout file)"); goto fail; }
        any_redir = true;
    }
    else if (p->redirect_stdout || p->merge_stderr)
    {
        if (pipe(out_p) != 0) { proc_fail_posix(p, "pipe(stdout)"); goto fail; }
        set_cloexec(out_p[0]); set_cloexec(out_p[1]);
        any_redir = true;
    }
    if (p->stderr_file && *p->stderr_file)
    {
        f_err = open(p->stderr_file, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (f_err < 0) { proc_fail_posix(p, "open(stderr file)"); goto fail; }
        any_redir = true;
    }
    else if (p->merge_stderr && f_out < 0)
    {
        // child stderr -> stdout pipe
        any_redir = true;
    }
    else if (p->redirect_stderr)
    {
        if (pipe(err_p) != 0) { proc_fail_posix(p, "pipe(stderr)"); goto fail; }
        set_cloexec(err_p[0]); set_cloexec(err_p[1]);
        any_redir = true;
    }
    (void)any_redir;

    pid_t pid;
    pid = fork();
    if (pid < 0) { proc_fail_posix(p, "fork"); goto fail; }
    if (pid == 0)
    {
        // Child: only async-signal-safe calls here
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, nullptr);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGHUP, SIG_DFL);

        if (f_in >= 0) dup2(f_in, 0);
        else if (in_p[1] >= 0) dup2(in_p[1], 0);
        if (f_out >= 0) dup2(f_out, 1);
        else if (out_p[1] >= 0) dup2(out_p[1], 1);
        if (f_err >= 0) dup2(f_err, 2);
        else if (out_p[1] >= 0 && p->merge_stderr && f_out < 0) dup2(out_p[1], 2);
        else if (err_p[1] >= 0) dup2(err_p[1], 2);

        if (f_in >= 0) close(f_in);
        if (f_out >= 0) close(f_out);
        if (f_err >= 0) close(f_err);
        if (in_p[0] >= 0) close(in_p[0]);
        if (in_p[1] >= 0) close(in_p[1]);
        if (out_p[0] >= 0) close(out_p[0]);
        if (out_p[1] >= 0) close(out_p[1]);
        if (err_p[0] >= 0) close(err_p[0]);
        if (err_p[1] >= 0) close(err_p[1]);

        if (p->working_directory && *p->working_directory && chdir(p->working_directory) != 0) _exit(126);
        if (p->nice != 0) setpriority(PRIO_PROCESS, 0, p->nice);

        if (exec_path && *exec_path) execve(exec_path, argv, envp);
        else execvp(argv[0], argv);
        _exit(127);
    }

    // Parent
    if (f_in >= 0) close(f_in);
    if (f_out >= 0) close(f_out);
    if (f_err >= 0) close(f_err);
    if (in_p[1] >= 0) close(in_p[1]);
    if (out_p[1] >= 0) close(out_p[1]);
    if (err_p[1] >= 0) close(err_p[1]);
    if (envp != environ) free_env_array(envp);
    free_argv(argv);
    free(exec_path);

    p->fd_stdin = in_p[0];
    p->fd_stdout = out_p[0];
    p->fd_stderr = err_p[0];
    // Non-blocking read ends for read_stdout() / read_stderr()
    if (p->fd_stdout >= 0)
    {
        int fl = fcntl(p->fd_stdout, F_GETFL);
        if (fl >= 0) fcntl(p->fd_stdout, F_SETFL, fl | O_NONBLOCK);
    }
    if (p->fd_stderr >= 0)
    {
        int fl = fcntl(p->fd_stderr, F_GETFL);
        if (fl >= 0) fcntl(p->fd_stderr, F_SETFL, fl | O_NONBLOCK);
    }
    p->pid = (long long)pid;
    p->started = true;
    p->owned = true;
    p->state = ST_RUNNING;
    p->exit_code = -1;
    p->start_time_ms = wall_ms();
    p->last_sample_ms = now_ms();
    p->last_cpu_ms = 0;
    return true;

fail:
    if (f_in >= 0) close(f_in);
    if (f_out >= 0) close(f_out);
    if (f_err >= 0) close(f_err);
    for (int i = 0; i < 2; ++i)
    {
        if (in_p[i] >= 0) close(in_p[i]);
        if (out_p[i] >= 0) close(out_p[i]);
        if (err_p[i] >= 0) close(err_p[i]);
    }
    if (envp != environ) free_env_array(envp);
    free_argv(argv);
    free(exec_path);
    return false;
}
#endif

static bool proc_start(FabProcess* p)
{
    if (!p) return false;
    if (p->started && p->state == ST_RUNNING)
    { proc_fail(p, 1, "process is already running"); return false; }
    // Reusing a finished process object: reset runtime state
    close_io(p);
    proc_close_os(p);
    buf_free(&p->captured_err);
    p->pid = -1;
    p->state = ST_NEW;
    p->exit_code = -1;
    p->started = false;
    p->owned = false;
    p->reaped = false;
    p->drained = false;
    p->start_time_ms = -1;
    p->last_cpu_ms = 0;
    p->last_sample_ms = now_ms();
    free(p->last_error); p->last_error = nullptr;
    p->last_code = 0;
    g_code = 0; g_error[0] = '\0';
    set_process_identity(p);
#ifdef _WIN32
    return proc_start_win(p);
#else
    return proc_start_posix(p);
#endif
}

// ---------------------------------------------------------------------------
// Enumeration / lookup
// ---------------------------------------------------------------------------
static FabProcess* proc_attach(long long pid)
{
    if (pid <= 0) { set_error(22, "invalid process id"); return nullptr; }
    if (!os_exist_pid(pid)) { set_error(3, "process not found"); return nullptr; }
    FabProcess* p = proc_new_raw();
    if (!p) return nullptr;
    p->pid = pid;
    p->started = false;
    p->owned = false;
    p->state = ST_UNKNOWN;
    os_refresh_state(p);
    char* path = os_get_path(p);
    if (path && *path) set_str(&p->path, path);
    free(path);
    const char* bn = base_name(p->path ? p->path : "");
    size_t n = strlen(bn);
#ifdef _WIN32
    if (n > 4 && ieq(bn + n - 4, ".exe")) n -= 4;
#endif
    set_str(&p->name, dup_n(bn, n));
    if (p->name && !*p->name) set_str(&p->name, p->file_name);
    p->priority = os_get_priority(p);
    p->nice = priority_class_to_nice(p->priority);
    ProcStats st; os_get_stats(p, &st);
    if (st.start_ms > 0) p->start_time_ms = st.start_ms;
    return p;
}

struct PidList { long long* items; int len; int cap; };
static void pid_add(PidList* l, long long pid)
{
    if (pid <= 0) return;
    for (int i = 0; i < l->len; ++i) if (l->items[i] == pid) return;
    if (l->len >= l->cap)
    {
        int nc = l->cap ? l->cap * 2 : 64;
        long long* n = (long long*)realloc(l->items, (size_t)nc * sizeof(long long));
        if (!n) return;
        l->items = n; l->cap = nc;
    }
    l->items[l->len++] = pid;
}

static PidList os_list_pids()
{
    PidList list{ nullptr, 0, 0 };
#ifdef _WIN32
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) { set_win_error("CreateToolhelp32Snapshot"); return list; }
    PROCESSENTRY32 pe;
    pe.dwSize = sizeof pe;
    if (Process32First(snap, &pe))
    {
        do { pid_add(&list, (long long)pe.th32ProcessID); }
        while (Process32Next(snap, &pe));
    }
    CloseHandle(snap);
#else
    DIR* d = opendir("/proc");
    if (!d) { set_posix_error("opendir(/proc)"); return list; }
    while (dirent* e = readdir(d))
    {
        const char* n = e->d_name;
        if (!*n || !isdigit((unsigned char)*n)) continue;
        bool numeric = true;
        for (const char* q = n; *q; ++q) if (!isdigit((unsigned char)*q)) { numeric = false; break; }
        if (numeric) pid_add(&list, atoll(n));
    }
    closedir(d);
#endif
    return list;
}

// ---------------------------------------------------------------------------
// Exported symbols
// ---------------------------------------------------------------------------
extern "C" void* fab_proc_new(const char* file_name, const char* arguments, const char* working_directory)
{
    FabProcess* p = proc_new_raw();
    if (!p) { set_error(1, "out of memory"); return nullptr; }
    set_str(&p->file_name, file_name);
    set_str(&p->arguments, arguments);
    set_str(&p->working_directory, working_directory);
    set_process_identity(p);
    return p;
}

extern "C" void fab_process_free(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return;
    close_io(p);
    proc_close_os(p);
    env_clear(&p->env);
    buf_free(&p->captured_err);
    free(p->file_name);
    free(p->arguments);
    free(p->working_directory);
    free(p->command_line);
    free(p->name);
    free(p->path);
    free(p->stdin_file);
    free(p->stdout_file);
    free(p->stderr_file);
    free(p->last_error);
    free(p);
}

extern "C" void* fab_proc_static_start(const char* file, const char* arguments)
{
    FabProcess* p = (FabProcess*)fab_proc_new(file, arguments, "");
    if (!p) return nullptr;
    if (!proc_start(p))
    {
        // Keep object? C# throws; here return the process in New state with error set
        return p;
    }
    return p;
}

extern "C" void* fab_proc_get_current()
{
#ifdef _WIN32
    return proc_attach((long long)GetCurrentProcessId());
#else
    return proc_attach((long long)getpid());
#endif
}

extern "C" void* fab_proc_get_by_id(long long pid) { return proc_attach(pid); }

extern "C" void* fab_proc_get_all()
{
    void* l = fab_list_new_ptr();
    PidList pids = os_list_pids();
    for (int i = 0; i < pids.len; ++i)
    {
        FabProcess* p = proc_attach(pids.items[i]);
        if (p) fab_list_addend_ptr(l, p);
    }
    free(pids.items);
    return l;
}

extern "C" void* fab_proc_get_by_name(const char* name)
{
    void* l = fab_list_new_ptr();
    if (!name || !*name) return l;
    PidList pids = os_list_pids();
    for (int i = 0; i < pids.len; ++i)
    {
        FabProcess* p = proc_attach(pids.items[i]);
        if (!p) continue;
        bool match = ieq(p->name ? p->name : "", name);
        if (!match)
        {
            // Also allow matching the executable basename with extension
            const char* bn = base_name(p->path ? p->path : "");
            match = ieq(bn, name);
#ifdef _WIN32
            size_t n = strlen(bn);
            if (!match && n > 4 && ieq(bn + n - 4, ".exe"))
            {
                char* stripped = dup_n(bn, n - 4);
                match = ieq(stripped, name);
                free(stripped);
            }
#endif
        }
        if (match) fab_list_addend_ptr(l, p);
        else fab_process_free(p);
    }
    free(pids.items);
    return l;
}

extern "C" void fab_proc_free_list(void* list)
{
    if (!list) return;
    int n = fab_list_length_ptr(list);
    for (int i = 0; i < n; ++i) fab_process_free(fab_list_get_ptr(list, i));
}

extern "C" long long fab_proc_get_current_id()
{
#ifdef _WIN32
    return (long long)GetCurrentProcessId();
#else
    return (long long)getpid();
#endif
}

extern "C" bool fab_proc_is_running_pid(long long pid) { return os_exist_pid(pid); }

extern "C" char* fab_proc_priority_name(int cls)
{
    if (!is_priority_class(cls))
    {
        if (cls >= -20 && cls <= 19) cls = nice_to_priority_class(cls);
        else return dup_s("Unknown");
    }
    return dup_s(priority_class_name(cls));
}

extern "C" char* fab_proc_error() { return dup_s(g_error); }
extern "C" int fab_proc_error_code() { return g_code; }
extern "C" void fab_proc_clear_error() { g_code = 0; g_error[0] = '\0'; }
extern "C" void fab_proc_clear_instance_error(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return;
    free(p->last_error); p->last_error = nullptr;
    p->last_code = 0;
}
extern "C" char* fab_proc_get_last_error(void* h)
{
    FabProcess* p = (FabProcess*)h;
    return dup_s(p && p->last_error ? p->last_error : "");
}

// StartInfo properties
extern "C" char* fab_proc_get_file_name(void* h) { FabProcess* p = (FabProcess*)h; return dup_s(p ? p->file_name : ""); }
extern "C" void fab_proc_set_file_name(void* h, const char* v) { FabProcess* p = (FabProcess*)h; if (p) { set_str(&p->file_name, v); set_process_identity(p); } }
extern "C" char* fab_proc_get_arguments(void* h) { FabProcess* p = (FabProcess*)h; return dup_s(p ? p->arguments : ""); }
extern "C" void fab_proc_set_arguments(void* h, const char* v) { FabProcess* p = (FabProcess*)h; if (p) set_str(&p->arguments, v); }
extern "C" char* fab_proc_get_working_directory(void* h) { FabProcess* p = (FabProcess*)h; return dup_s(p ? p->working_directory : ""); }
extern "C" void fab_proc_set_working_directory(void* h, const char* v) { FabProcess* p = (FabProcess*)h; if (p) set_str(&p->working_directory, v); }
extern "C" bool fab_proc_get_redirect_stdin(void* h) { FabProcess* p = (FabProcess*)h; return p && p->redirect_stdin; }
extern "C" void fab_proc_set_redirect_stdin(void* h, bool v) { FabProcess* p = (FabProcess*)h; if (p) p->redirect_stdin = v; }
extern "C" bool fab_proc_get_redirect_stdout(void* h) { FabProcess* p = (FabProcess*)h; return p && p->redirect_stdout; }
extern "C" void fab_proc_set_redirect_stdout(void* h, bool v) { FabProcess* p = (FabProcess*)h; if (p) p->redirect_stdout = v; }
extern "C" bool fab_proc_get_redirect_stderr(void* h) { FabProcess* p = (FabProcess*)h; return p && p->redirect_stderr; }
extern "C" void fab_proc_set_redirect_stderr(void* h, bool v) { FabProcess* p = (FabProcess*)h; if (p) p->redirect_stderr = v; }
extern "C" bool fab_proc_get_merge_stderr(void* h) { FabProcess* p = (FabProcess*)h; return p && p->merge_stderr; }
extern "C" void fab_proc_set_merge_stderr(void* h, bool v) { FabProcess* p = (FabProcess*)h; if (p) p->merge_stderr = v; }
extern "C" bool fab_proc_get_create_no_window(void* h) { FabProcess* p = (FabProcess*)h; return p && p->create_no_window; }
extern "C" void fab_proc_set_create_no_window(void* h, bool v) { FabProcess* p = (FabProcess*)h; if (p) p->create_no_window = v; }
extern "C" bool fab_proc_get_use_shell(void* h) { FabProcess* p = (FabProcess*)h; return p && p->use_shell; }
extern "C" void fab_proc_set_use_shell(void* h, bool v) { FabProcess* p = (FabProcess*)h; if (p) p->use_shell = v; }

// Identity & state
extern "C" char* fab_proc_get_command_line(void* h) { FabProcess* p = (FabProcess*)h; return p ? os_get_command_line(p) : dup_s(""); }
extern "C" char* fab_proc_get_name(void* h) { FabProcess* p = (FabProcess*)h; return dup_s(p ? p->name : ""); }
extern "C" char* fab_proc_get_path(void* h) { FabProcess* p = (FabProcess*)h; return p ? os_get_path(p) : dup_s(""); }
extern "C" long long fab_proc_get_id(void* h) { FabProcess* p = (FabProcess*)h; return p ? p->pid : -1; }
extern "C" int fab_proc_get_state(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return ST_UNKNOWN;
    if (p->pid > 0) os_refresh_state(p);
    return p->state;
}
extern "C" bool fab_proc_is_running(void* h) { return fab_proc_get_state(h) == ST_RUNNING; }
extern "C" bool fab_proc_has_exited(void* h) { return fab_proc_get_state(h) == ST_EXITED; }
extern "C" int fab_proc_get_exit_code(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return -1;
    if (p->pid > 0) os_refresh_state(p);
    return p->exit_code;
}

// Priority
extern "C" int fab_proc_get_priority(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return P_NORMAL;
    return os_get_priority(p);
}
extern "C" int fab_proc_get_nice(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return 0;
    return os_get_nice(p);
}
extern "C" void fab_proc_set_priority(void* h, int v)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return;
    int cls = is_priority_class(v) ? v
            : (v >= -20 && v <= 19) ? nice_to_priority_class(v)
            : P_NORMAL;
    os_set_priority(p, cls);
}
extern "C" void fab_proc_set_nice(void* h, int n)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return;
    if (n < -20) n = -20;
    if (n > 19) n = 19;
    os_set_nice(p, n);
}

// Resource properties
extern "C" long long fab_proc_get_start_time(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return -1;
    ProcStats st; os_get_stats(p, &st);
    if (st.start_ms > 0) return st.start_ms;
    return p->start_time_ms;
}
extern "C" long long fab_proc_get_working_set(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.working_set; }
extern "C" long long fab_proc_get_private_memory(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.private_bytes; }
extern "C" long long fab_proc_get_virtual_memory(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.virtual_bytes; }
extern "C" long long fab_proc_get_user_time(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.user_ms; }
extern "C" long long fab_proc_get_kernel_time(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.kernel_ms; }
extern "C" long long fab_proc_get_cpu_time(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.user_ms + s.kernel_ms; }
extern "C" int fab_proc_get_thread_count(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.threads; }
extern "C" int fab_proc_get_handle_count(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.handles; }
extern "C" long long fab_proc_get_page_faults(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.page_faults; }
extern "C" long long fab_proc_get_io_read_bytes(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.io_read; }
extern "C" long long fab_proc_get_io_write_bytes(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return 0; ProcStats s; os_get_stats(p, &s); return s.io_write; }

extern "C" double fab_proc_get_cpu_usage(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return 0.0;
    ProcStats s; os_get_stats(p, &s);
    long long cpu = s.user_ms + s.kernel_ms;
    long long t = now_ms();
    long long dt = t - p->last_sample_ms;
    long long dc = cpu - p->last_cpu_ms;
    p->last_sample_ms = t;
    p->last_cpu_ms = cpu;
    if (dt <= 0) return p->last_usage;
    double usage = (double)dc * 100.0 / (double)dt;
    if (dc < 0 || cpu == 0) usage = 0.0;
    p->last_usage = usage;
    return usage;
}

// Lifecycle
extern "C" bool fab_proc_start(void* h) { return proc_start((FabProcess*)h); }
extern "C" bool fab_proc_kill_code(void* h, int exit_code) { return os_kill((FabProcess*)h, exit_code, false); }
extern "C" bool fab_proc_terminate(void* h) { return os_kill((FabProcess*)h, 1, true); }
extern "C" bool fab_proc_signal(void* h, int sig) { return os_signal((FabProcess*)h, sig); }
extern "C" bool fab_proc_wait_timeout(void* h, int timeout_ms) { return os_wait((FabProcess*)h, timeout_ms); }
extern "C" int fab_proc_wait_for_exit_timeout(void* h, int timeout_ms)
{
    if (!os_wait((FabProcess*)h, timeout_ms)) return -1;
    FabProcess* p = (FabProcess*)h;
    return p && p->state == ST_EXITED ? p->exit_code : -1;
}
extern "C" bool fab_proc_refresh(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return false;
    if (p->pid <= 0) { p->state = ST_NEW; return true; }
    os_refresh_state(p);
    p->priority = os_get_priority(p);
    p->nice = priority_class_to_nice(p->priority);
    return true;
}
extern "C" void fab_proc_detach(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return;
    p->owned = false;
}

// Per-process environment
static bool env_set_item(EnvList* e, const char* name, const char* value)
{
    if (!name || !*name || strchr(name, '='))
    { set_error(22, "invalid environment variable name"); return false; }
    for (int i = 0; i < e->len; ++i)
    {
        if (strcmp(e->items[i].name, name) == 0)
        {
            free(e->items[i].value);
            e->items[i].value = dup_s(value);
            return true;
        }
    }
    if (e->len >= e->cap)
    {
        int nc = e->cap ? e->cap * 2 : 8;
        EnvOverride* n = (EnvOverride*)realloc(e->items, (size_t)nc * sizeof(EnvOverride));
        if (!n) { set_error(1, "out of memory"); return false; }
        e->items = n; e->cap = nc;
    }
    e->items[e->len].name = dup_s(name);
    e->items[e->len].value = dup_s(value);
    ++e->len;
    return true;
}
extern "C" bool fab_proc_set_env(void* h, const char* name, const char* value)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return false;
    bool ok = env_set_item(&p->env, name, value);
    if (!ok) proc_fail(p, g_code, g_error);
    return ok;
}
extern "C" bool fab_proc_unset_env(void* h, const char* name)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return false;
    bool ok = env_set_item(&p->env, name, nullptr);
    if (!ok) proc_fail(p, g_code, g_error);
    return ok;
}
extern "C" void fab_proc_clear_env(void* h) { FabProcess* p = (FabProcess*)h; if (p) env_clear(&p->env); }

// I/O
extern "C" char* fab_proc_read_stdout_n(void* h, int max_bytes)
{
    FabProcess* p = (FabProcess*)h;
    return pipe_read_available(p, 0, max_bytes);
}
extern "C" char* fab_proc_read_stdout_line(void* h) { return pipe_read_line((FabProcess*)h, 0); }
extern "C" char* fab_proc_read_stderr_n(void* h, int max_bytes)
{
    FabProcess* p = (FabProcess*)h;
    return pipe_read_available(p, 1, max_bytes);
}
extern "C" char* fab_proc_read_stderr_line(void* h) { return pipe_read_line((FabProcess*)h, 1); }
extern "C" int fab_proc_write_stdin(void* h, const char* s) { return pipe_write_stdin((FabProcess*)h, s ? s : "", s ? strlen(s) : 0); }
extern "C" bool fab_proc_write_stdin_line(void* h, const char* s)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return false;
    const char* t = s ? s : "";
    size_t n = strlen(t);
    Buf b; buf_init(&b);
    buf_append(&b, t, n);
    buf_append(&b, "\n", 1);
    int w = pipe_write_stdin(p, b.data ? b.data : "", b.len);
    buf_free(&b);
    return w >= 0;
}
extern "C" bool fab_proc_close_stdin(void* h) { FabProcess* p = (FabProcess*)h; if (!p) return false; pipe_close_stdin(p); return true; }
extern "C" bool fab_proc_stdout_eof(void* h) { FabProcess* p = (FabProcess*)h; return !pipe_is_open(p, 0) || !pipe_available(p, 0, nullptr); }
extern "C" bool fab_proc_stderr_eof(void* h) { FabProcess* p = (FabProcess*)h; return !pipe_is_open(p, 1) || !pipe_available(p, 1, nullptr); }
extern "C" char* fab_proc_read_all_output(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return dup_s("");
    return drain_pipes_out(p);
}
extern "C" char* fab_proc_read_all_error(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return dup_s("");
    char* out = drain_pipes_out(p);
    free(out);
    char* r = buf_detach(&p->captured_err);
    return r;
}
extern "C" char* fab_proc_combined_output(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return dup_s("");
    char* out = drain_pipes_out(p);
    Buf b; buf_init(&b);
    buf_append_str(&b, out);
    buf_append(&b, p->captured_err.data, p->captured_err.len);
    free(out);
    buf_free(&p->captured_err);
    return buf_detach(&b);
}

extern "C" int fab_proc_poll_timeout(void* h, int timeout_ms)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return 0;
    int res = 0;
    os_refresh_state(p);
    if (p->state == ST_EXITED) res |= FLAG_EXIT;
    unsigned long a = 0;
    if (pipe_available(p, 0, &a) && a > 0) res |= FLAG_STDOUT;
    if (pipe_available(p, 1, &a) && a > 0) res |= FLAG_STDERR;
    if (res || timeout_ms == 0) return res;
#ifdef _WIN32
    HANDLE handles[3];
    int n = 0;
    int which[3] = { -1, -1, -1 };
    if (pipe_is_open(p, 0)) { which[n] = 0; handles[n++] = p->h_stdout; }
    if (pipe_is_open(p, 1)) { which[n] = 1; handles[n++] = p->h_stderr; }
    if (p->h_process && p->state == ST_RUNNING) { which[n] = 2; handles[n++] = p->h_process; }
    if (n == 0) return res;
    DWORD w = WaitForMultipleObjects((DWORD)n, handles, FALSE, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms);
    if (w >= WAIT_OBJECT_0 && w < WAIT_OBJECT_0 + (DWORD)n)
    {
        int k = (int)(w - WAIT_OBJECT_0);
        if (which[k] == 0) res |= FLAG_STDOUT;
        else if (which[k] == 1) res |= FLAG_STDERR;
        else { os_refresh_state(p); res |= FLAG_EXIT; }
    }
#else
    pollfd pfds[2];
    int n = 0, idx[2];
    for (int i = 0; i < 2; ++i)
    {
        int fd = i == 0 ? p->fd_stdout : p->fd_stderr;
        if (fd >= 0) { idx[n] = i; pfds[n].fd = fd; pfds[n].events = POLLIN; pfds[n].revents = 0; ++n; }
    }
    int r = poll(pfds, (nfds_t)n, timeout_ms < 0 ? -1 : timeout_ms);
    if (r > 0)
    {
        for (int i = 0; i < n; ++i)
            if (pfds[i].revents & (POLLIN | POLLHUP | POLLERR)) res |= (idx[i] == 0 ? FLAG_STDOUT : FLAG_STDERR);
    }
    os_refresh_state(p);
    if (p->state == ST_EXITED) res |= FLAG_EXIT;
#endif
    return res;
}

extern "C" bool fab_proc_set_stdin_file(void* h, const char* path) { FabProcess* p = (FabProcess*)h; if (!p) return false; set_str(&p->stdin_file, path); return true; }
extern "C" bool fab_proc_set_stdout_file(void* h, const char* path) { FabProcess* p = (FabProcess*)h; if (!p) return false; set_str(&p->stdout_file, path); return true; }
extern "C" bool fab_proc_set_stderr_file(void* h, const char* path) { FabProcess* p = (FabProcess*)h; if (!p) return false; set_str(&p->stderr_file, path); return true; }

// Diagnostics
extern "C" char* fab_proc_to_str(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return dup_s("process(null)");
    char buf[256];
    snprintf(buf, sizeof buf, "process(id=%lld, name=%s, state=%s)",
             p->pid, p->name ? p->name : "", state_name(p->state));
    return dup_s(buf);
}

extern "C" char* fab_proc_diagnostics(void* h)
{
    FabProcess* p = (FabProcess*)h;
    if (!p) return dup_s("");
    os_refresh_state(p);
    ProcStats s; os_get_stats(p, &s);
    char* cmd = os_get_command_line(p);
    char* path = os_get_path(p);
    Buf b; buf_init(&b);
    char line[512];

    snprintf(line, sizeof line, "Process %lld (%s)\n", p->pid, p->name ? p->name : "");
    buf_append_str(&b, line);
    snprintf(line, sizeof line, "  state: %s   exit_code: %d   owned: %s\n",
             state_name(p->state), p->exit_code, p->owned ? "yes" : "no");
    buf_append_str(&b, line);
    snprintf(line, sizeof line, "  path: %s\n", path ? path : "");
    buf_append_str(&b, line);
    snprintf(line, sizeof line, "  command_line: %s\n", cmd ? cmd : "");
    buf_append_str(&b, line);
    snprintf(line, sizeof line, "  priority: %s (%d)   nice: %d\n",
             priority_class_name(os_get_priority(p)), os_get_priority(p), os_get_nice(p));
    buf_append_str(&b, line);
    if (s.start_ms > 0)
    {
        snprintf(line, sizeof line, "  start_time: %lld ms (unix)\n", s.start_ms);
        buf_append_str(&b, line);
    }
    snprintf(line, sizeof line, "  cpu_time: %lld ms (user %lld, kernel %lld)\n",
             s.user_ms + s.kernel_ms, s.user_ms, s.kernel_ms);
    buf_append_str(&b, line);
    snprintf(line, sizeof line, "  memory: working_set=%lld B, private=%lld B, virtual=%lld B\n",
             s.working_set, s.private_bytes, s.virtual_bytes);
    buf_append_str(&b, line);
    snprintf(line, sizeof line, "  threads: %d   handles/fds: %d   page_faults: %lld\n",
             s.threads, s.handles, s.page_faults);
    buf_append_str(&b, line);
    snprintf(line, sizeof line, "  io: read=%lld B, write=%lld B\n", s.io_read, s.io_write);
    buf_append_str(&b, line);
    if (p->last_error && *p->last_error)
    {
        snprintf(line, sizeof line, "  last_error: %s\n", p->last_error);
        buf_append_str(&b, line);
    }
    free(cmd);
    free(path);
    return buf_detach(&b);
}
