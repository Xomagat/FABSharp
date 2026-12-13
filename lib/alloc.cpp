//
// Created by Xomagat on 04.11.2026
//

#define _NO_CRT_STDIO_INLINE
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "alloc.h"

#include <limits.h>

#if defined(_MSC_VER)
#include <intrin.h>
static inline long long a_add(volatile long long* p, long long v) { return _InterlockedExchangeAdd64(p, v); }
#else
static inline long long a_add(volatile long long* p, long long v) { return __atomic_fetch_add(p, v, __ATOMIC_ACQ_REL); }
#endif

// Memory is taken from the system in 1 MB chunks and handed out by moving a pointer.
// Requests above 64 KB go straight to malloc, so a big string does not waste the rest of a chunk.
// The program is single-threaded, so there are no locks.
#define FAB_BUMP_CHUNK (1u << 20)
#define FAB_BUMP_LARGE (64u << 10)

static int       g_dbg  = -1;
static long long g_live = 0;

static void leak_report()
{
    if (g_live) fprintf(stderr, "[fab] leaked objects: %lld\n", g_live);
}

static int dbg_mode()
{
    if (g_dbg >= 0) return g_dbg;
    const char* e = getenv("FAB_LEAKS");
    g_dbg = e ? (*e == '2' ? 2 : 1) : 0;
    if (g_dbg) atexit(leak_report);
    return g_dbg;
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
    if (dbg_mode()) a_add(&g_live, -1);
    if (g_dbg == 2) { memset(o, 0xDD, ((ObjHdr*)p)->size); return; }
    free(p);
}

struct FabObj { void** vtable; long long rc; };

extern "C" void fab_retain(void* o)
{
    if (!o) return;
    long long old = a_add(&((FabObj*)o)->rc, 1);
    if (old <= 0 && g_dbg) { fprintf(stderr, "[fab] retain of a dead object\n"); abort(); }
}

extern "C" void fab_release(void* o)
{
    if (!o) return;
    auto* p = (FabObj*)o;
    long long old = a_add(&p->rc, -1);
    if (old > 1) return;
    if (old <= 0)
    {
        if (g_dbg) { fprintf(stderr, "[fab] release of a dead object\n"); abort(); }
        return;
    }
    p->rc = (long long)1 << 40;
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
// variable (deleting stack memory would corrupt the heap).
static void** g_ptr_tab = nullptr;
static size_t g_ptr_len = 0, g_ptr_cap = 0;

static void ptr_track(void* p)
{
    if (g_ptr_len == g_ptr_cap)
    {
        size_t cap = g_ptr_cap ? g_ptr_cap * 2 : 64;
        void** t = (void**)realloc(g_ptr_tab, cap * sizeof(void*));
        if (!t) fab_oom();
        g_ptr_tab = t;
        g_ptr_cap = cap;
    }
    g_ptr_tab[g_ptr_len++] = p;
}

static int ptr_untrack(void* p)
{
    for (size_t i = 0; i < g_ptr_len; ++i)
        if (g_ptr_tab[i] == p)
        {
            g_ptr_tab[i] = g_ptr_tab[--g_ptr_len];
            return 1;
        }
    return 0;
}

extern "C" void* fab_ptr_new(long long n)
{
    if (n <= 0) n = 1;
    void* p = calloc(1, (size_t)n);
    if (!p) fab_oom();
    ptr_track(p);
    return p;
}

extern "C" int fab_ptr_delete(void* p)
{
    if (!p) return 1;
    if (!ptr_untrack(p)) return 0;
    free(p);
    return 1;
}
