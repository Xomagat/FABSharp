//
// Created by Xomagat on 11.11.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <pthread.h>
#endif

typedef void* (*FabFn)(void*);

#if defined(_MSC_VER)
#include <intrin.h>
typedef volatile long fab_atomic;
static inline int a_load(fab_atomic* p)           { return (int)_InterlockedOr(p, 0); }
static inline void a_store(fab_atomic* p, int v)  { _InterlockedExchange(p, v); }
static inline int a_exchange(fab_atomic* p, int v){ return (int)_InterlockedExchange(p, v); }
static inline int a_fetch_sub(fab_atomic* p, int v) { return (int)_InterlockedExchangeAdd(p, -v); }
#else
typedef volatile int fab_atomic;
static inline int a_load(fab_atomic* p)           { return __atomic_load_n(p, __ATOMIC_SEQ_CST); }
static inline void a_store(fab_atomic* p, int v)  { __atomic_store_n(p, v, __ATOMIC_SEQ_CST); }
static inline int a_exchange(fab_atomic* p, int v){ return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
static inline int a_fetch_sub(fab_atomic* p, int v) { return __atomic_fetch_sub(p, v, __ATOMIC_SEQ_CST); }
#endif

struct FabThread
{
    alignas(16) unsigned char result[16];
    const char*  ret_type;
    fab_atomic   refs;
    fab_atomic   done;
    fab_atomic   joined;
#ifdef _WIN32
    HANDLE    h;
#else
    pthread_t t;
#endif
};

static void thread_fail(const char* msg)
{
    fflush(stdout);
    fprintf(stderr, "%s\n", msg);
    exit(1);
}

static void release(FabThread* t)
{
    if (a_fetch_sub(&t->refs, 1) != 1) return;
#ifdef _WIN32
    if (t->h) CloseHandle(t->h);
#endif
    free(t);
}

static bool join_once(FabThread* t)
{
    if (a_exchange(&t->joined, 1) != 0) return false;
#ifdef _WIN32
    WaitForSingleObject(t->h, INFINITE);
#else
    pthread_join(t->t, nullptr);
#endif
    return true;
}

extern "C" void* fab_thread_new(const char* ret_type)
{
    auto* t = (FabThread*)calloc(1, sizeof(FabThread));
    if (!t) return nullptr;
    t->ret_type = ret_type ? ret_type : "void";
    a_store(&t->refs, 2);
    return t;
}

extern "C" void* fab_thread_result(void* h) { return ((FabThread*)h)->result; }

extern "C" void fab_thread_finish(void* h)
{
    auto* t = (FabThread*)h;
    a_store(&t->done, 1);
    release(t);
}

#ifdef _WIN32
struct Boot { FabFn fn; void* env; };
static DWORD WINAPI boot(LPVOID p) { Boot b = *(Boot*)p; free(p); b.fn(b.env); return 0; }

extern "C" void* fab_thread_start(void* h, FabFn fn, void* env)
{
    auto* t = (FabThread*)h;
    if (!t) { free(env); return nullptr; }
    auto* b = (Boot*)malloc(sizeof(Boot));
    if (!b) { free(env); free(t); return nullptr; }
    b->fn = fn; b->env = env;
    t->h = CreateThread(nullptr, 0, boot, b, 0, nullptr);
    if (!t->h) { free(b); free(env); free(t); return nullptr; }
    return t;
}
#else
extern "C" void* fab_thread_start(void* h, FabFn fn, void* env)
{
    auto* t = (FabThread*)h;
    if (!t) { free(env); return nullptr; }
    if (pthread_create(&t->t, nullptr, fn, env) != 0) { free(env); free(t); return nullptr; }
    return t;
}
#endif

extern "C" void* fab_thread_await(void* h, const char* want)
{
    auto* t = (FabThread*)h;
    if (!t) thread_fail("Null reference: await on a null thread");

    join_once(t);

    if (want && strcmp(t->ret_type, want) != 0)
    {
        char msg[200];
        snprintf(msg, sizeof msg, "await: thread returns '%s', but '%s' was expected", t->ret_type, want);
        thread_fail(msg);
    }
    return t->result;
}

extern "C" bool fab_thread_join(void* h)
{
    auto* t = (FabThread*)h;
    if (!t) return false;
    return join_once(t);
}

extern "C" bool fab_thread_is_running(void* h)
{
    auto* t = (FabThread*)h;
    return t && a_load(&t->done) == 0;
}

extern "C" void fab_thread_free(void* h)
{
    auto* t = (FabThread*)h;
    if (!t) return;
#ifndef _WIN32
    if (a_exchange(&t->joined, 1) == 0) pthread_detach(t->t);
#endif
    release(t);
}

#ifdef _WIN32
extern "C" long long fab_thread_self() { return GetCurrentThreadId(); }

extern "C" void* fab_mutex_new() { auto* m = (CRITICAL_SECTION*)malloc(sizeof(CRITICAL_SECTION)); if (!m) return nullptr; InitializeCriticalSection(m); return m; }
extern "C" void  fab_mutex_lock(void* m)   { if (m) EnterCriticalSection((CRITICAL_SECTION*)m); }
extern "C" void  fab_mutex_unlock(void* m) { if (m) LeaveCriticalSection((CRITICAL_SECTION*)m); }
extern "C" bool  fab_mutex_try_lock(void* m) { return m && TryEnterCriticalSection((CRITICAL_SECTION*)m) != 0; }
extern "C" void  fab_mutex_free(void* m) { if (m) { DeleteCriticalSection((CRITICAL_SECTION*)m); free(m); } }
#else
extern "C" long long fab_thread_self() { return (long long)pthread_self(); }

extern "C" void* fab_mutex_new() { auto* m = (pthread_mutex_t*)malloc(sizeof(pthread_mutex_t)); if (!m) return nullptr; pthread_mutex_init(m, nullptr); return m; }
extern "C" void  fab_mutex_lock(void* m)   { if (m) pthread_mutex_lock((pthread_mutex_t*)m); }
extern "C" void  fab_mutex_unlock(void* m) { if (m) pthread_mutex_unlock((pthread_mutex_t*)m); }
extern "C" bool  fab_mutex_try_lock(void* m) { return m && pthread_mutex_trylock((pthread_mutex_t*)m) == 0; }
extern "C" void  fab_mutex_free(void* m) { if (m) { pthread_mutex_destroy((pthread_mutex_t*)m); free(m); } }
#endif