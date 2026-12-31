//
// Created by Xomagat on 04.11.2026
//

#define _NO_CRT_STDIO_INLINE
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "alloc.h"

#include <limits.h>
#include <stdint.h>

#if defined(_WIN32)
#include <windows.h>
static SRWLOCK g_ptr_lock = SRWLOCK_INIT;
static inline void ptr_lock()   { AcquireSRWLockExclusive(&g_ptr_lock); }
static inline void ptr_unlock() { ReleaseSRWLockExclusive(&g_ptr_lock); }
#else
#include <pthread.h>
static pthread_mutex_t g_ptr_lock = PTHREAD_MUTEX_INITIALIZER;
static inline void ptr_lock()   { pthread_mutex_lock(&g_ptr_lock); }
static inline void ptr_unlock() { pthread_mutex_unlock(&g_ptr_lock); }
#endif

// NB: no <atomic> / STL headers here: MSVC STL headers emit /DEFAULTLIB:msvcprt
// via #pragma comment even with /Zl, which breaks linking with MinGW's msvcrt.
#if defined(_MSC_VER)
#include <intrin.h>
static inline long long a_add(volatile long long* p, long long v) { return _InterlockedExchangeAdd64(p, v); }
static inline void a_store(volatile long long* p, long long v) { _InterlockedExchange64(p, v); }
static inline long a_load32(volatile long* p) { return _InterlockedCompareExchange(p, 0, 0); }
static inline void a_store32(volatile long* p, long v) { _InterlockedExchange(p, v); }
static inline bool a_cas32(volatile long* p, long* expected, long desired)
{
    long old = _InterlockedCompareExchange(p, desired, *expected);
    if (old == *expected) return true;
    *expected = old;
    return false;
}
static inline void cpu_relax() { _mm_pause(); }
#else
static inline long long a_add(volatile long long* p, long long v) { return __atomic_fetch_add(p, v, __ATOMIC_ACQ_REL); }
static inline void a_store(volatile long long* p, long long v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static inline long a_load32(volatile long* p) { return __atomic_load_n(p, __ATOMIC_ACQUIRE); }
static inline void a_store32(volatile long* p, long v) { __atomic_store_n(p, v, __ATOMIC_RELEASE); }
static inline bool a_cas32(volatile long* p, long* expected, long desired)
{
    return __atomic_compare_exchange_n(p, expected, desired, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}
static inline void cpu_relax() { __builtin_ia32_pause(); }
#endif

// Memory is taken from the system in 1 MB chunks and handed out by moving a pointer.
// Requests above 64 KB go straight to malloc, so a big string does not waste the rest of a chunk.
#define FAB_BUMP_CHUNK (1u << 20)
#define FAB_BUMP_LARGE (64u << 10)

// g_dbg: -1 = not initialized, -2 = initializing right now, 0/1/2 = FAB_LEAKS mode.
static volatile long g_dbg = -1;
static long long g_live = 0;

static void leak_report()
{
    long long live = a_add(&g_live, 0);
    if (live) fprintf(stderr, "[fab] leaked objects: %lld\n", live);
}

static int dbg_mode()
{
    for (;;)
    {
        long m = a_load32(&g_dbg);
        if (m >= 0) return (int)m;
        if (m == -1)
        {
            long expected = -1;
            if (a_cas32(&g_dbg, &expected, -2))
            {
                const char* e = getenv("FAB_LEAKS");
                int mode = e ? (*e == '2' ? 2 : 1) : 0;
                if (mode) atexit(leak_report);
                a_store32(&g_dbg, (long)mode);
                return mode;
            }
        }
        cpu_relax();
    }
}

struct ObjHdr { size_t size, pad; };

extern "C" void* fab_obj_alloc(unsigned long long n)
{
    char* p = (char*)calloc(1, sizeof(ObjHdr) + (size_t)n);
    if (!p) fab_oom();
    ((ObjHdr*)p)->size = (size_t)n;
    if (dbg_mode()) a_add(&g_live, 1);
    return p + sizeof(ObjHdr);
}

extern "C" void fab_obj_free(void* o)
{
    if (!o) return;
    char* p = (char*)o - sizeof(ObjHdr);
    int m = dbg_mode();
    if (m) a_add(&g_live, -1);
    if (m == 2) { memset(o, 0xDD, ((ObjHdr*)p)->size); return; }
    free(p);
}

struct FabObj { void** vtable; long long rc; };

extern "C" void fab_retain(void* o)
{
    if (!o) return;
    long long old = a_add(&((FabObj*)o)->rc, 1);
    if (old <= 0 && dbg_mode()) { fprintf(stderr, "[fab] retain of a dead object\n"); abort(); }
}

extern "C" void fab_release(void* o)
{
    if (!o) return;
    auto* p = (FabObj*)o;
    long long old = a_add(&p->rc, -1);
    if (old > 1) return;
    if (old <= 0)
    {
        if (dbg_mode()) { fprintf(stderr, "[fab] release of a dead object\n"); abort(); }
        return;
    }
    a_store(&p->rc, (long long)1 << 40);
    ((void (*)(void*))p->vtable[0])(o);
    fab_obj_free(o);
}

// Constant-initialized: no startup code needed
extern "C" [[noreturn]] void fab_oom()
{
    fputs("fatal: out of memory\n", stderr);
    exit(1);
}

extern "C" void* fab_alloc_slow(size_t n)
{
    if (n > FAB_BUMP_LARGE)
    {
        void* p = malloc(n);
        if (!p) fab_oom();
        return p;
    }

    char* chunk = (char*)malloc(FAB_BUMP_CHUNK);
    if (!chunk) fab_oom();

    fab_bump_cur  = chunk + n;
    fab_bump_left = FAB_BUMP_CHUNK - n;
    return chunk;
}

extern "C" void* fab_alloc(size_t n) { return bump_alloc(n); }

// Concatenates two strings. null is treated as an empty string.
// If one part is empty, the other is returned without creating a copy.
// IMPORTANT: Do not mark this with 'noalias', as the result may be the same as one of the arguments.
extern "C" char* fab_concat2(const char* a, const char* b)
{
    if (!a) a = "";
    if (!b) b = "";
    size_t la = strlen(a), lb = strlen(b);
    if (lb == 0) return (char*)a;
    if (la == 0) return (char*)b;

    char* r = (char*)bump_alloc(la + lb + 1);
    memcpy(r, a, la);
    memcpy(r + la, b, lb + 1);
    return r;
}

extern "C" char* fab_concat_n(const char** parts, int n)
{
    size_t total = 1;
    for (int i = 0; i < n; ++i)
        if (parts[i]) total += strlen(parts[i]);

    char* r = (char*)bump_alloc(total);
    char* p = r;
    for (int i = 0; i < n; ++i)
    {
        if (!parts[i]) continue;
        size_t len = strlen(parts[i]);
        memcpy(p, parts[i], len);
        p += len;
    }
    *p = '\0';
    return r;
}
// ---- raw pointers: 'new int(value)' allocates heap memory, 'delete p' frees it ----
// The table lets 'delete' tell a heap pointer from the address of a local
// variable (deleting stack memory would corrupt the heap). It is also used to
// diagnose double/invalid deletes. Guarded by a lock because FAB# supports threads.
struct PtrEntry { uintptr_t key; void* ptr; unsigned char used; };

static PtrEntry* g_ptr_tab = nullptr;
static size_t g_ptr_cap = 0, g_ptr_len = 0;

static inline uintptr_t ptr_hash(uintptr_t x)
{
    // Mix pointer bits (pointers are usually aligned).
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ULL;
    x ^= x >> 33;
    return x;
}

static void ptr_rehash(size_t new_cap)
{
    PtrEntry* nt = (PtrEntry*)calloc(new_cap, sizeof(PtrEntry));
    if (!nt) fab_oom();
    for (size_t i = 0; i < g_ptr_cap; ++i)
    {
        if (!g_ptr_tab[i].used) continue;
        size_t mask = new_cap - 1;
        size_t pos = (size_t)ptr_hash(g_ptr_tab[i].key) & mask;
        while (nt[pos].used) pos = (pos + 1) & mask;
        nt[pos] = g_ptr_tab[i];
    }
    free(g_ptr_tab);
    g_ptr_tab = nt;
    g_ptr_cap = new_cap;
}

static void ptr_grow_if_needed()
{
    if (g_ptr_cap == 0) { ptr_rehash(128); return; }
    // keep load factor < 0.7
    if ((g_ptr_len + 1) * 10 <= g_ptr_cap * 7) return;
    ptr_rehash(g_ptr_cap * 2);
}

static void ptr_track(void* p)
{
    ptr_grow_if_needed();
    uintptr_t key = (uintptr_t)p;
    size_t mask = g_ptr_cap - 1;
    size_t pos = (size_t)ptr_hash(key) & mask;
    while (g_ptr_tab[pos].used)
    {
        if (g_ptr_tab[pos].key == key) { g_ptr_tab[pos].ptr = p; return; }
        pos = (pos + 1) & mask;
    }
    g_ptr_tab[pos].used = 1;
    g_ptr_tab[pos].key = key;
    g_ptr_tab[pos].ptr = p;
    g_ptr_len++;
}

static int ptr_untrack(void* p)
{
    if (g_ptr_cap == 0) return 0;
    uintptr_t key = (uintptr_t)p;
    size_t mask = g_ptr_cap - 1;
    size_t pos = (size_t)ptr_hash(key) & mask;
    while (g_ptr_tab[pos].used)
    {
        if (g_ptr_tab[pos].key == key)
        {
            // delete with backward-shift
            size_t cur = pos;
            size_t next = (cur + 1) & mask;
            while (g_ptr_tab[next].used)
            {
                size_t home = (size_t)ptr_hash(g_ptr_tab[next].key) & mask;
                bool move = (cur <= next) ? (home <= cur || home > next)
                                          : (home <= cur && home > next);
                if (move) { g_ptr_tab[cur] = g_ptr_tab[next]; cur = next; }
                next = (next + 1) & mask;
            }
            g_ptr_tab[cur].used = 0;
            g_ptr_tab[cur].ptr = nullptr;
            g_ptr_tab[cur].key = 0;
            g_ptr_len--;
            return 1;
        }
        pos = (pos + 1) & mask;
    }
    return 0;
}

extern "C" void* fab_ptr_new(long long n)
{
    if (n <= 0) n = 1;
    void* p = calloc(1, (size_t)n);
    if (!p) fab_oom();
    ptr_lock();
    ptr_track(p);
    ptr_unlock();
    return p;
}

extern "C" int fab_ptr_delete(void* p)
{
    if (!p) return 1;
    ptr_lock();
    int ok = ptr_untrack(p);
    ptr_unlock();
    if (!ok) return 0;
    free(p);
    return 1;
}
