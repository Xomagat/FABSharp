//
// Created by Xomagat on 11.11.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "fab_cpp.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pthread.h>
#endif

using FabFn = void* (*)(void*);

namespace
{

struct FabThread
{
    alignas(16) unsigned char result[16]{};
    const char*       ret_type = "void";
    std::atomic<int>  refs{2};
    std::atomic<int>  done{0};
    std::atomic<int>  joined{0};
    bool              started = false;
#ifdef _WIN32
    HANDLE             h = nullptr;
    CRITICAL_SECTION   wait_cs{};
    CONDITION_VARIABLE wait_cv{};
#else
    pthread_t          t{};
    pthread_mutex_t    wait_mu{};
    pthread_cond_t     wait_cv{};
#endif

    explicit FabThread(const char* rt) : ret_type(rt ? rt : "void")
    {
#ifdef _WIN32
        InitializeCriticalSection(&wait_cs);
        InitializeConditionVariable(&wait_cv);
#else
        pthread_mutex_init(&wait_mu, nullptr);
        pthread_cond_init(&wait_cv, nullptr);
#endif
    }

    ~FabThread()
    {
#ifdef _WIN32
        if (h) CloseHandle(h);
        DeleteCriticalSection(&wait_cs);
#else
        pthread_cond_destroy(&wait_cv);
        pthread_mutex_destroy(&wait_mu);
#endif
    }

    void signal_done() noexcept
    {
#ifdef _WIN32
        EnterCriticalSection(&wait_cs);
        done.store(1, std::memory_order_release);
        WakeAllConditionVariable(&wait_cv);
        LeaveCriticalSection(&wait_cs);
#else
        pthread_mutex_lock(&wait_mu);
        done.store(1, std::memory_order_release);
        pthread_cond_broadcast(&wait_cv);
        pthread_mutex_unlock(&wait_mu);
#endif
    }

    void wait_until_done() noexcept
    {
        if (done.load(std::memory_order_acquire) != 0) return;
#ifdef _WIN32
        EnterCriticalSection(&wait_cs);
        while (done.load(std::memory_order_acquire) == 0)
            SleepConditionVariableCS(&wait_cv, &wait_cs, INFINITE);
        LeaveCriticalSection(&wait_cs);
#else
        pthread_mutex_lock(&wait_mu);
        while (done.load(std::memory_order_acquire) == 0)
            pthread_cond_wait(&wait_cv, &wait_mu);
        pthread_mutex_unlock(&wait_mu);
#endif
    }
};

struct FabMutex
{
#ifdef _WIN32
    CRITICAL_SECTION cs{};
    FabMutex()  { InitializeCriticalSection(&cs); }
    ~FabMutex() { DeleteCriticalSection(&cs); }
    void lock()     { EnterCriticalSection(&cs); }
    void unlock()   { LeaveCriticalSection(&cs); }
    bool try_lock() { return TryEnterCriticalSection(&cs) != 0; }
#else
    pthread_mutex_t mu{};
    FabMutex()
    {
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&mu, &attr);
        pthread_mutexattr_destroy(&attr);
    }
    ~FabMutex()     { pthread_mutex_destroy(&mu); }
    void lock()     { pthread_mutex_lock(&mu); }
    void unlock()   { pthread_mutex_unlock(&mu); }
    bool try_lock() { return pthread_mutex_trylock(&mu) == 0; }
#endif
};

[[noreturn]] void thread_fail(const char* msg)
{
    std::fflush(stdout);
    std::fprintf(stderr, "%s\n", fab::safe_cstr(msg));
    std::exit(1);
}

void release(FabThread* t) noexcept
{
    if (!t) return;
    if (t->refs.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
    fab::UniquePtr<FabThread> guard(t);
}

bool join_and_wait(FabThread* t) noexcept
{
    if (!t || !t->started) return false;
    if (t->joined.exchange(1, std::memory_order_acq_rel) == 0)
    {
#ifdef _WIN32
        WaitForSingleObject(t->h, INFINITE);
#else
        pthread_join(t->t, nullptr);
#endif
        return true;
    }
    t->wait_until_done();
    return false;
}

#ifdef _WIN32
struct Boot { FabFn fn; void* env; };
DWORD WINAPI boot(LPVOID p)
{
    fab::UniquePtr<Boot> b(static_cast<Boot*>(p));
    b->fn(b->env);
    return 0;
}
#endif

} // namespace

extern "C" void* fab_thread_new(const char* ret_type)
{
    return fab::make_unique<FabThread>(ret_type).release();
}

extern "C" void* fab_thread_result(void* h)
{
    return h ? static_cast<FabThread*>(h)->result : nullptr;
}

extern "C" void fab_thread_finish(void* h)
{
    auto* t = static_cast<FabThread*>(h);
    if (!t) return;
    t->signal_done();
    release(t);
}

extern "C" void* fab_thread_start(void* h, FabFn fn, void* env)
{
    auto* t = static_cast<FabThread*>(h);
    if (!t || !fn)
    {
        std::free(env);
        if (t) { fab::UniquePtr<FabThread> guard(t); }
        return nullptr;
    }
    t->started = true;
#ifdef _WIN32
    auto b = fab::make_unique<Boot>(Boot{fn, env});
    t->h = CreateThread(nullptr, 0, boot, b.get(), 0, nullptr);
    if (!t->h)
    {
        t->started = false;
        std::free(env);
        fab::UniquePtr<FabThread> guard(t);
        return nullptr;
    }
    b.release();
    return t;
#else
    if (pthread_create(&t->t, nullptr, fn, env) != 0)
    {
        t->started = false;
        std::free(env);
        fab::UniquePtr<FabThread> guard(t);
        return nullptr;
    }
    return t;
#endif
}

extern "C" void* fab_thread_await(void* h, const char* want)
{
    auto* t = static_cast<FabThread*>(h);
    if (!t) thread_fail("Null reference: await on a null thread");

    join_and_wait(t);

    if (want && std::strcmp(t->ret_type, want) != 0)
    {
        char msg[200];
        std::snprintf(msg, sizeof(msg), "await: thread returns '%s', but '%s' was expected",
                      t->ret_type, want);
        thread_fail(msg);
    }
    return t->result;
}

extern "C" bool fab_thread_join(void* h) { return join_and_wait(static_cast<FabThread*>(h)); }

extern "C" bool fab_thread_is_running(void* h)
{
    auto* t = static_cast<FabThread*>(h);
    return t && t->started && t->done.load(std::memory_order_acquire) == 0;
}

extern "C" void fab_thread_free(void* h)
{
    auto* t = static_cast<FabThread*>(h);
    if (!t) return;
#ifndef _WIN32
    if (t->started && t->joined.exchange(1, std::memory_order_acq_rel) == 0)
        pthread_detach(t->t);
#endif
    release(t);
}

extern "C" long long fab_thread_self()
{
#ifdef _WIN32
    return static_cast<long long>(GetCurrentThreadId());
#else
    return static_cast<long long>(pthread_self());
#endif
}

extern "C" void* fab_mutex_new()             { return fab::make_unique<FabMutex>().release(); }
extern "C" void  fab_mutex_lock(void* m)     { if (m) static_cast<FabMutex*>(m)->lock(); }
extern "C" void  fab_mutex_unlock(void* m)   { if (m) static_cast<FabMutex*>(m)->unlock(); }
extern "C" bool  fab_mutex_try_lock(void* m) { return m && static_cast<FabMutex*>(m)->try_lock(); }
extern "C" void  fab_mutex_free(void* m)     { fab::UniquePtr<FabMutex> guard(static_cast<FabMutex*>(m)); }
