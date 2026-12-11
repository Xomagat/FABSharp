//
// Created by Xomagat on 11.12.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

#include "../alloc.h"

// Set keeps insertion order (like dict):
// data[] stores live entries in insertion order, index[] is an open-addressing hash table.
// remove() marks entry dead and erases it from index[] (O(1)); compaction happens on print/copy/iteration.

template<class T> struct FabSet {
    T* data;
    int* index;
    unsigned char* alive;
    int len, cap, icap, dead; // live count = len - dead
};

template<class T> void set_free_key(T) {}
inline void set_free_key(const char* s) { free((void*)s); }

static inline unsigned set_hash(long long x) {
    unsigned long long z = (unsigned long long)x + 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return (unsigned)(z ^ (z >> 31));
}
static inline unsigned set_hash(int x)  { return set_hash((long long)x); }
static inline unsigned set_hash(short x){ return set_hash((long long)x); }
static inline unsigned set_hash(char x) { return set_hash((long long)x); }
static inline unsigned set_hash(const char* s) {
    if (!s) s = "";
    unsigned h = 2166136261u;
    for (; *s; ++s) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

static inline bool set_eq(long long a, long long b)     { return a == b; }
static inline bool set_eq(const char* a, const char* b) { return strcmp(a ? a : "", b ? b : "") == 0; }

template<class T> static inline T set_norm(T v) { return v; }

static inline const char* set_nk(const char* s) { return s ? s : ""; }
template<class T> static inline T set_nk(T x) { return x; }

static inline const char* set_own(const char* s)
{
    s = s ? s : "";
    size_t n = strlen(s) + 1;
    char* p = (char*)fab_xmalloc(n);
    memcpy(p, s, n);
    return p;
}
template<class T> static inline T set_own(T x) { return x; }

template<class T> FabSet<T>* set_new()
{
    auto* s = (FabSet<T>*)fab_xmalloc(sizeof(FabSet<T>));
    s->data = nullptr; s->index = nullptr; s->alive = nullptr;
    s->len = s->cap = s->icap = s->dead = 0;
    return s;
}

template<class T> void set_index_put(FabSet<T>* s, int e)
{
    unsigned mask = s->icap - 1;
    unsigned i = set_hash(s->data[e]) & mask;
    while (s->index[i] >= 0) i = (i + 1) & mask;
    s->index[i] = e;
}

template<class T> void set_reindex(FabSet<T>* s)
{
    if (!s->icap) return;
    memset(s->index, 0xFF, s->icap * sizeof(int));
    for (int i = 0; i < s->len; ++i)
        if (s->alive[i]) set_index_put(s, i);
}

template<class T> void set_index_erase(FabSet<T>* s, int e)
{
    unsigned mask = s->icap - 1;
    unsigned i = set_hash(s->data[e]) & mask;
    while (s->index[i] != e) i = (i + 1) & mask;

    unsigned j = i;
    for (;;)
    {
        j = (j + 1) & mask;
        int f = s->index[j];
        if (f < 0) break;

        unsigned home = set_hash(s->data[f]) & mask;
        bool stays = (i <= j) ? (i < home && home <= j)
                              : (i < home || home <= j);
        if (stays) continue;

        s->index[i] = f;
        i = j;
    }
    s->index[i] = -1;
}

template<class T> void set_compact(FabSet<T>* s)
{
    if (!s->dead) return;
    int w = 0;
    for (int r = 0; r < s->len; ++r)
    {
        if (!s->alive[r]) continue;
        if (w != r) s->data[w] = s->data[r];
        s->alive[w] = 1;
        ++w;
    }
    s->len = w;
    s->dead = 0;
    set_reindex(s);
}

template<class T> void set_grow(FabSet<T>* s)
{
    if (s->cap > INT_MAX / 4) fab_oom();
    s->cap  = s->cap ? s->cap * 2 : 4;
    s->icap = s->cap * 2;

    s->data  = (T*)fab_xrealloc(s->data,  (size_t)s->cap * sizeof(T));
    s->alive = (unsigned char*)fab_xrealloc(s->alive, (size_t)s->cap);

    free(s->index);
    s->index = (int*)fab_xmalloc((size_t)s->icap * sizeof(int));

    set_reindex(s);
}

template<class T> int set_find(FabSet<T>* s, T val)
{
    val = set_nk(val);
    if (!s->icap) return -1;
    unsigned mask = s->icap - 1;
    for (unsigned i = set_hash(val) & mask; ; i = (i + 1) & mask)
    {
        int e = s->index[i];
        if (e < 0) return -1;
        if (set_eq(s->data[e], val)) return e;
    }
}

template<class T> bool set_add(FabSet<T>* s, T val)
{
    val = set_nk(val);
    if (set_find(s, val) >= 0) return false;

    if (s->len == s->cap)
    {
        if (s->dead && s->dead * 4 >= s->cap) set_compact(s);
        else                                  set_grow(s);
    }

    int e = s->len++;
    s->data[e]  = set_own(val);
    s->alive[e] = 1;
    set_index_put(s, e);
    return true;
}

template<class T> bool set_contains(FabSet<T>* s, T val)
{
    return set_find(s, val) >= 0;
}

template<class T> void set_remove_at(FabSet<T>* s, int e)
{
    set_index_erase(s, e);
    set_free_key(s->data[e]);
    s->alive[e] = 0;

    if (e == s->len - 1) s->len--;
    else                 s->dead++;

    while (s->len > 0 && !s->alive[s->len - 1]) { s->len--; s->dead--; }
}

template<class T> bool set_remove(FabSet<T>* s, T val)
{
    int e = set_find(s, val);
    if (e < 0) return false;
    set_remove_at(s, e);
    return true;
}

template<class T> void set_clear(FabSet<T>* s)
{
    for (int i = 0; i < s->len; ++i)
        if (s->alive[i]) set_free_key(s->data[i]);
    s->len = 0;
    s->dead = 0;
    if (s->icap) memset(s->index, 0xFF, s->icap * sizeof(int));
}

template<class T> void set_reserve(FabSet<T>* s, int n)
{
    if (n <= s->cap) return;
    int want = s->cap ? s->cap : 4;
    while (want < n)
    {
        if (want > INT_MAX / 2) { want = n; break; }
        want *= 2;
    }
    s->cap  = want;
    s->icap = want * 2;
    s->data  = (T*)fab_xrealloc(s->data,  (size_t)s->cap * sizeof(T));
    s->alive = (unsigned char*)fab_xrealloc(s->alive, (size_t)s->cap);
    free(s->index);
    s->index = (int*)fab_xmalloc((size_t)s->icap * sizeof(int));
    set_reindex(s);
}

template<class T> void set_extend(FabSet<T>* s, FabSet<T>* o)
{
    if (!s || !o || s == o) return;
    for (int i = 0; i < o->len; ++i)
        if (o->alive[i]) set_add(s, o->data[i]);
}

template<class T> FabSet<T>* set_copy(FabSet<T>* s)
{
    auto* r = set_new<T>();
    for (int i = 0; i < s->len; ++i)
        if (s->alive[i]) set_add(r, s->data[i]);
    return r;
}

extern "C" void* fab_list_new_ptr();
extern "C" void  fab_list_addend_ptr(void* l, void* v);
extern "C" void  fab_slist_addend(void* l, const void* v, int esz);
extern "C" void  fab_slist_reserve(void* l, int n, int esz);

template<class T> void* set_values_ptr(FabSet<T>* s)
{
    void* l = fab_list_new_ptr();
    fab_slist_reserve(l, s->len - s->dead, (int)sizeof(T));
    for (int i = 0; i < s->len; ++i)
        if (s->alive[i]) fab_slist_addend(l, &s->data[i], (int)sizeof(T));
    return l;
}

static inline void* set_values_string(FabSet<const char*>* s)
{
    void* l = fab_list_new_ptr();
    for (int i = 0; i < s->len; ++i)
        if (s->alive[i]) fab_list_addend_ptr(l, (void*)s->data[i]);
    return l;
}

template<class T> void set_free(FabSet<T>* s)
{
    if (!s) return;
    for (int i = 0; i < s->len; ++i)
        if (s->alive[i]) set_free_key(s->data[i]);
    free(s->data); free(s->index); free(s->alive); free(s);
}

// Print
static inline void set_print_elem(int v)           { printf("%d", v); }
static inline void set_print_elem(short v)         { printf("%d", v); }
static inline void set_print_elem(char v)          { printf("%c", v); }
static inline void set_print_elem(long long v)     { printf("%lld", v); }
static inline void set_print_elem(const char* v)   { printf("%s", v ? v : ""); }

template<class T> void set_print(FabSet<T>* s)
{
    printf("{");
    bool first = true;
    for (int i = 0; i < s->len; ++i)
    {
        if (!s->alive[i]) continue;
        if (!first) printf(", ");
        first = false;
        set_print_elem(s->data[i]);
    }
    printf("}");
}

#define FAB_SET(NAME, T) \
    extern "C" void* fab_set_new_##NAME()                  { return set_new<T>(); } \
    extern "C" bool  fab_set_add_##NAME(void* s, T v)      { return set_add<T>((FabSet<T>*)s, set_norm(v)); } \
    extern "C" bool  fab_set_contains_##NAME(void* s, T v) { return set_contains<T>((FabSet<T>*)s, set_norm(v)); } \
    extern "C" bool  fab_set_remove_##NAME(void* s, T v)   { return set_remove<T>((FabSet<T>*)s, set_norm(v)); } \
    extern "C" void  fab_set_clear_##NAME(void* s)         { set_clear<T>((FabSet<T>*)s); } \
    extern "C" int   fab_set_length_##NAME(void* s)        { auto* x = (FabSet<T>*)s; return x->len - x->dead; } \
    extern "C" bool  fab_set_empty_##NAME(void* s)         { auto* x = (FabSet<T>*)s; return x->len == x->dead; } \
    extern "C" int   fab_set_capacity_##NAME(void* s)      { return ((FabSet<T>*)s)->cap; } \
    extern "C" void  fab_set_reserve_##NAME(void* s, int n){ set_reserve<T>((FabSet<T>*)s, n); } \
    extern "C" void  fab_set_extend_##NAME(void* s, void* o){ set_extend<T>((FabSet<T>*)s, (FabSet<T>*)o); } \
    extern "C" void* fab_set_copy_##NAME(void* s)          { return set_copy<T>((FabSet<T>*)s); } \
    extern "C" void* fab_set_values_##NAME(void* s)        { return set_values_ptr<T>((FabSet<T>*)s); } \
    extern "C" void  fab_set_print_##NAME(void* s)         { set_print<T>((FabSet<T>*)s); } \
    extern "C" void  fab_set_free_##NAME(void* s)          { set_free<T>((FabSet<T>*)s); }

FAB_SET(int,    int)
FAB_SET(long,   long long)
FAB_SET(short,  short)
FAB_SET(char,   char)

extern "C" void* fab_set_new_string()                    { return set_new<const char*>(); }
extern "C" bool  fab_set_add_string(void* s, const char* v)      { return set_add<const char*>((FabSet<const char*>*)s, v); }
extern "C" bool  fab_set_contains_string(void* s, const char* v) { return set_contains<const char*>((FabSet<const char*>*)s, v); }
extern "C" bool  fab_set_remove_string(void* s, const char* v)   { return set_remove<const char*>((FabSet<const char*>*)s, v); }
extern "C" void  fab_set_clear_string(void* s)          { set_clear<const char*>((FabSet<const char*>*)s); }
extern "C" int   fab_set_length_string(void* s)         { auto* x = (FabSet<const char*>*)s; return x->len - x->dead; }
extern "C" bool  fab_set_empty_string(void* s)          { auto* x = (FabSet<const char*>*)s; return x->len == x->dead; }
extern "C" int   fab_set_capacity_string(void* s)       { return ((FabSet<const char*>*)s)->cap; }
extern "C" void  fab_set_reserve_string(void* s, int n) { set_reserve<const char*>((FabSet<const char*>*)s, n); }
extern "C" void  fab_set_extend_string(void* s, void* o){ set_extend<const char*>((FabSet<const char*>*)s, (FabSet<const char*>*)o); }
extern "C" void* fab_set_copy_string(void* s)           { return set_copy<const char*>((FabSet<const char*>*)s); }
extern "C" void* fab_set_values_string(void* s)         { return set_values_string((FabSet<const char*>*)s); }
extern "C" void  fab_set_print_string(void* s)          { set_print<const char*>((FabSet<const char*>*)s); }
extern "C" void  fab_set_free_string(void* s)           { set_free<const char*>((FabSet<const char*>*)s); }



