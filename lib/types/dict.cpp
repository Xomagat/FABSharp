//
// Created by Xomagat on 09.10.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>

#include "../alloc.h"
#include "../float_fmt.h"

// Lists (list.cpp): keys() and values() build lists
#define FAB_LIST_IMPORT(NAME, T) \
    extern "C" void* fab_list_new_##NAME(); \
    extern "C" void  fab_list_addend_##NAME(void* l, T v);

FAB_LIST_IMPORT(int,    int)
FAB_LIST_IMPORT(long,   long long)
FAB_LIST_IMPORT(short,  short)
FAB_LIST_IMPORT(char,   char)
FAB_LIST_IMPORT(float,  float)
FAB_LIST_IMPORT(double, double)
FAB_LIST_IMPORT(string, const char*)
FAB_LIST_IMPORT(bool,   unsigned char)
FAB_LIST_IMPORT(ptr,    void*)
FAB_LIST_IMPORT(obj,    void*)

extern "C" void fab_retain(void*);
extern "C" void fab_release(void*);

// Dict keeps insertion order:
// keys[] and vals[] are plain arrays, index[] is an open-addressing hash table with entry numbers.
// remove() does not shift the arrays: it marks the entry as dead (alive[e] = 0) and drops it from
// index[]. Dead entries are squeezed out later (dict_compact), when the order is needed by number
// (key_at / value_at) or when the arrays are full. So remove is O(1).
// Invariants: index[] only points to live entries; the last entry (len - 1) is always alive.
template <class K, class V> struct FabDict {
    K*  keys;
    V*  vals;
    int* index;
    unsigned char* alive;
    int len, cap, icap, dead;      // len counts dead entries too; live count = len - dead
};

template<class T> void dict_free_key(T) {}
inline void dict_free_key(const char* s) { free((void*)s); }

template<class K, class V> void dict_free(FabDict<K,V>* d)
{
    if (!d) return;
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i]) dict_free_key(d->keys[i]);
    free(d->keys); free(d->vals); free(d->index); free(d->alive); free(d);
}

// Hash
inline unsigned hash_key(long long x) {
    unsigned long long z = (unsigned long long)x + 0x9e3779b97f4a7c15ULL;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return (unsigned)(z ^ (z >> 31));
}
inline unsigned hash_key(int x)  { return hash_key((long long)x); }
inline unsigned hash_key(char x) { return hash_key((long long)x); }
inline unsigned hash_key(const char* s) {
    unsigned h = 2166136261u;
    for (; *s; ++s) h = (h ^ (unsigned char)*s) * 16777619u;
    return h;
}

inline bool eq_key(long long a, long long b)       { return a == b; }
inline bool eq_key(const char* a, const char* b)   { return strcmp(a, b) == 0; }

// Values: equality, normalization, "empty" value
template<class T> bool dict_eq_val(T a, T b) { return a == b; }
inline bool dict_eq_val(const char* a, const char* b)
{
    if (!a || !b) return a == b;
    return strcmp(a, b) == 0;
}

// bool is stored as unsigned char (like in list), the caller may leave garbage in the upper bits
template<class T> T dict_norm(T v) { return v; }
inline unsigned char dict_norm(unsigned char v) { return v & 1; }

// Value returned when the key is missing or the index is out of range
template<class T> T dict_zero() { return T(); }
template<> inline const char* dict_zero<const char*>() { return ""; }

// Strings keys are copied, the dict owns them
inline const char* dict_nk(const char* s) { return s ? s : ""; }
template<class T> T dict_nk(T x) { return x; }

inline const char* dict_own(const char* s)
{
    size_t n = strlen(s) + 1;
    char* p = (char*)fab_xmalloc(n);
    memcpy(p, s, n);
    return p;
}
template<class T> T dict_own(T x) { return x; }

// Core
template<class K, class V> FabDict<K,V>* dict_new()
{
    auto* d = (FabDict<K,V>*)fab_xmalloc(sizeof(FabDict<K,V>));
    d->keys = nullptr; d->vals = nullptr; d->index = nullptr; d->alive = nullptr;
    d->len = d->cap = d->icap = d->dead = 0;
    return d;
}

template<class K, class V> void dict_index_put(FabDict<K,V>* d, int e)
{
    unsigned mask = d->icap - 1;
    unsigned i = hash_key(d->keys[e]) & mask;
    while (d->index[i] >= 0) i = (i + 1) & mask;
    d->index[i] = e;
}

// Rebuilds index[] from the live entries
template<class K, class V> void dict_reindex(FabDict<K,V>* d)
{
    if (!d->icap) return;

    memset(d->index, 0xFF, d->icap * sizeof(int));
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i]) dict_index_put(d, i);
}

// Removes the slot of entry e from index[] (backward-shift deletion for linear probing).
// Must be called while keys[] still holds the entries.
template<class K, class V> void dict_index_erase(FabDict<K,V>* d, int e)
{
    unsigned mask = d->icap - 1;
    unsigned i = hash_key(d->keys[e]) & mask;
    while (d->index[i] != e) i = (i + 1) & mask;

    unsigned j = i;
    for (;;)
    {
        j = (j + 1) & mask;
        int f = d->index[j];
        if (f < 0) break;

        unsigned home = hash_key(d->keys[f]) & mask;
        bool stays = (i <= j) ? (i < home && home <= j)
                              : (i < home || home <= j);
        if (stays) continue;

        d->index[i] = f;
        i = j;
    }
    d->index[i] = -1;
}

// Squeezes dead entries out of keys[] / vals[] (order is kept)
template<class K, class V> void dict_compact(FabDict<K,V>* d)
{
    if (!d->dead) return;

    int w = 0;
    for (int r = 0; r < d->len; ++r)
    {
        if (!d->alive[r]) continue;
        if (w != r) { d->keys[w] = d->keys[r]; d->vals[w] = d->vals[r]; }
        d->alive[w] = 1;
        ++w;
    }
    d->len  = w;
    d->dead = 0;
    dict_reindex(d);
}

template<class K, class V> void dict_grow(FabDict<K,V>* d)
{
    if (d->cap > INT_MAX / 4) fab_oom();
    d->cap  = d->cap ? d->cap * 2 : 4;
    d->icap = d->cap * 2;

    d->keys  = (K*)fab_xrealloc(d->keys, (size_t)d->cap * sizeof(K));
    d->vals  = (V*)fab_xrealloc(d->vals, (size_t)d->cap * sizeof(V));
    d->alive = (unsigned char*)fab_xrealloc(d->alive, (size_t)d->cap);

    free(d->index);
    d->index = (int*)fab_xmalloc((size_t)d->icap * sizeof(int));

    dict_reindex(d);
}

template<class K, class V> int dict_find(FabDict<K,V>* d, K key)
{
    key = dict_nk(key);
    if (!d->icap) return -1;
    unsigned mask = d->icap - 1;
    for (unsigned i = hash_key(key) & mask; ; i = (i + 1) & mask)
    {
        int e = d->index[i];
        if (e < 0) return -1;
        if (eq_key(d->keys[e], key)) return e;
    }
}

template<class K, class V> void dict_set(FabDict<K,V>* d, K key, V val)
{
    key = dict_nk(key);
    int e = dict_find(d, key);
    if (e >= 0) { d->vals[e] = val; return; }

    if (d->len == d->cap)
    {
        // many dead entries: reuse their room instead of growing
        if (d->dead && d->dead * 4 >= d->cap) dict_compact(d);
        else                                  dict_grow(d);
    }
    e = d->len++;
    d->keys[e] = dict_own(key);
    d->vals[e] = val;
    d->alive[e] = 1;
    dict_index_put(d, e);
}

// Access
template<class K, class V> V dict_get(FabDict<K,V>* d, K key)
{
    int e = dict_find(d, key);
    return e >= 0 ? d->vals[e] : dict_zero<V>();
}

template<class K, class V> V dict_get_or(FabDict<K,V>* d, K key, V def)
{
    int e = dict_find(d, key);
    return e >= 0 ? d->vals[e] : def;
}

inline const char* dict_copy_key(const char* s)
{
    size_t n = strlen(s) + 1;
    char* p = (char*)bump_alloc(n);
    memcpy(p, s, n);
    return p;
}
template<class T> T dict_copy_key(T x) { return x; }

template<class K, class V> K dict_key_at(FabDict<K,V>* d, int i)
{
    dict_compact(d);                      // number i means "i-th live entry"
    if (i < 0 || i >= d->len) return dict_zero<K>();
    return dict_copy_key(d->keys[i]);
}

template<class K, class V> V dict_value_at(FabDict<K,V>* d, int i)
{
    dict_compact(d);
    if (i < 0 || i >= d->len) return dict_zero<V>();
    return d->vals[i];
}

template<class K, class V> bool dict_has_value(FabDict<K,V>* d, V val)
{
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i] && dict_eq_val(d->vals[i], val)) return true;
    return false;
}

// Remove (strings are not freed, like everywhere in the lib)
template<class K, class V> void dict_remove_at(FabDict<K,V>* d, int e)
{
    dict_index_erase(d, e);
    dict_free_key(d->keys[e]);
    d->alive[e] = 0;

    if (e == d->len - 1) d->len--;
    else                 d->dead++;

    // keep the invariant: the last entry is alive
    while (d->len > 0 && !d->alive[d->len - 1]) { d->len--; d->dead--; }
}

template<class K, class V> bool dict_remove(FabDict<K,V>* d, K key)
{
    int e = dict_find(d, key);
    if (e < 0) return false;

    dict_remove_at(d, e);
    return true;
}

template<class K, class V> V dict_pop(FabDict<K,V>* d, K key)
{
    int e = dict_find(d, key);
    if (e < 0) return dict_zero<V>();

    V v = d->vals[e];
    dict_remove_at(d, e);
    return v;
}

template<class K, class V> void dict_clear(FabDict<K,V>* d)
{
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i]) dict_free_key(d->keys[i]);
    d->len = 0;
    d->dead = 0;
    if (d->icap) memset(d->index, 0xFF, d->icap * sizeof(int));
}

// Copy, merge
template<class K, class V> FabDict<K,V>* dict_copy(FabDict<K,V>* d)
{
    auto* r = dict_new<K,V>();
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i]) dict_set(r, d->keys[i], d->vals[i]);
    return r;
}

template<class K, class V> void dict_merge(FabDict<K,V>* d, FabDict<K,V>* o)
{
    if (!d || !o || d == o) return;
    for (int i = 0; i < o->len; ++i)
        if (o->alive[i]) dict_set(d, o->keys[i], o->vals[i]);
}

// Print
inline void print_elem(int v)           { printf("%d", v); }
inline void print_elem(short v)         { printf("%d", v); }
inline void print_elem(char v)          { printf("%c", v); }
inline void print_elem(unsigned char v) { printf("%s", v ? "true" : "false"); }
inline void print_elem(long long v)     { printf("%lld", v); }
inline void print_fp(char* b, int n)    { if (n > 0) fwrite(b, 1, (size_t)n, stdout); }
inline void print_elem(float v)         { char b[48]; int n = fab_fmt_f32(b, sizeof b, v); if (n >= (int)sizeof b) n = (int)sizeof b - 1; print_fp(b, n); }
inline void print_elem(double v)        { char b[48]; int n = fab_fmt_f64(b, sizeof b, v); if (n >= (int)sizeof b) n = (int)sizeof b - 1; print_fp(b, n); }
inline void print_elem(const char* v)   { printf("%s", v ? v : ""); }
inline void print_elem(void* v)         { printf("%p", v); }

template<class K, class V> void dict_print(FabDict<K,V>* d)
{
    printf("{");
    bool first = true;
    for (int i = 0; i < d->len; ++i)
    {
        if (!d->alive[i]) continue;
        if (!first) printf(", ");
        first = false;
        print_elem(d->keys[i]);
        printf(": ");
        print_elem(d->vals[i]);
    }
    printf("}");
}

#define FAB_DICT(KN, K, VN, V) \
  extern "C" void* fab_dict_new_##KN##_##VN()                       { return dict_new<K,V>(); } \
  extern "C" void  fab_dict_set_##KN##_##VN(void* d, K k, V v)      { dict_set<K,V>((FabDict<K,V>*)d, k, dict_norm(v)); } \
  extern "C" int   fab_dict_length_##KN##_##VN(void* d)             { auto* x = (FabDict<K,V>*)d; return x->len - x->dead; } \
  extern "C" bool  fab_dict_contains_##KN##_##VN(void* d, K k)      { return dict_find<K,V>((FabDict<K,V>*)d, k) >= 0; } \
  extern "C" void  fab_dict_print_##KN##_##VN(void* d)              { dict_print<K,V>((FabDict<K,V>*)d); } \
  extern "C" V     fab_dict_get_##KN##_##VN(void* d, K k)           { return dict_get<K,V>((FabDict<K,V>*)d, k); } \
  extern "C" V     fab_dict_get_or_##KN##_##VN(void* d, K k, V def) { return dict_get_or<K,V>((FabDict<K,V>*)d, k, dict_norm(def)); } \
  extern "C" bool  fab_dict_empty_##KN##_##VN(void* d)              { auto* x = (FabDict<K,V>*)d; return x->len == x->dead; } \
  extern "C" int   fab_dict_capacity_##KN##_##VN(void* d)           { return ((FabDict<K,V>*)d)->cap; } \
  extern "C" bool  fab_dict_contains_value_##KN##_##VN(void* d, V v){ return dict_has_value<K,V>((FabDict<K,V>*)d, dict_norm(v)); } \
  extern "C" bool  fab_dict_remove_##KN##_##VN(void* d, K k)        { return dict_remove<K,V>((FabDict<K,V>*)d, k); } \
  extern "C" V     fab_dict_pop_##KN##_##VN(void* d, K k)           { return dict_pop<K,V>((FabDict<K,V>*)d, k); } \
  extern "C" void  fab_dict_clear_##KN##_##VN(void* d)              { dict_clear<K,V>((FabDict<K,V>*)d); } \
  extern "C" K     fab_dict_key_at_##KN##_##VN(void* d, int i)      { return dict_key_at<K,V>((FabDict<K,V>*)d, i); } \
  extern "C" V     fab_dict_value_at_##KN##_##VN(void* d, int i)    { return dict_value_at<K,V>((FabDict<K,V>*)d, i); } \
  extern "C" void  fab_dict_merge_##KN##_##VN(void* d, void* o)     { dict_merge<K,V>((FabDict<K,V>*)d, (FabDict<K,V>*)o); } \
  extern "C" void* fab_dict_copy_##KN##_##VN(void* d)               { return dict_copy<K,V>((FabDict<K,V>*)d); } \
  extern "C" void* fab_dict_keys_##KN##_##VN(void* d) \
  { \
      auto* x = (FabDict<K,V>*)d; \
      void* l = fab_list_new_##KN(); \
      for (int i = 0; i < x->len; ++i) if (x->alive[i]) fab_list_addend_##KN(l, dict_copy_key(x->keys[i])); \
      return l; \
  } \
  extern "C" void* fab_dict_values_##KN##_##VN(void* d) \
  { \
      auto* x = (FabDict<K,V>*)d; \
      void* l = fab_list_new_##VN(); \
      for (int i = 0; i < x->len; ++i) if (x->alive[i]) fab_list_addend_##VN(l, x->vals[i]); \
      return l; \
  } \
  extern "C" void fab_dict_free_##KN##_##VN(void* d) { dict_free<K,V>((FabDict<K,V>*)d); }

#define FAB_DICT_VALUES(KN, K) \
    FAB_DICT(KN, K, int,    int) \
    FAB_DICT(KN, K, long,   long long) \
    FAB_DICT(KN, K, short,  short) \
    FAB_DICT(KN, K, char,   char) \
    FAB_DICT(KN, K, float,  float) \
    FAB_DICT(KN, K, double, double) \
    FAB_DICT(KN, K, string, const char*) \
    FAB_DICT(KN, K, bool,   unsigned char) \
    FAB_DICT(KN, K, ptr,    void*)

FAB_DICT_VALUES(int,    int)
FAB_DICT_VALUES(long,   long long)
FAB_DICT_VALUES(short,  short)
FAB_DICT_VALUES(char,   char)
FAB_DICT_VALUES(string, const char*)

// RC object values: the dict owns one reference per stored value.
// get / get_or / value_at return borrowed pointers (the caller retains when
// storing into an owning slot); pop transfers the stored reference to the caller.
#define FAB_DICT_OBJ(KN, K) \
  extern "C" void* fab_dict_new_##KN##_obj() { return dict_new<K, void*>(); } \
  extern "C" void  fab_dict_set_##KN##_obj(void* d, K k, void* v) \
  { \
      auto* x = (FabDict<K, void*>*)d; \
      K key = dict_nk(k); \
      fab_retain(v); \
      int e = dict_find<K, void*>(x, key); \
      if (e >= 0) { void* old = x->vals[e]; x->vals[e] = v; fab_release(old); return; } \
      dict_set<K, void*>(x, key, v); \
  } \
  extern "C" int   fab_dict_length_##KN##_obj(void* d)          { auto* x = (FabDict<K, void*>*)d; return x->len - x->dead; } \
  extern "C" bool  fab_dict_contains_##KN##_obj(void* d, K k)   { return dict_find<K, void*>((FabDict<K, void*>*)d, k) >= 0; } \
  extern "C" void  fab_dict_print_##KN##_obj(void* d)           { dict_print<K, void*>((FabDict<K, void*>*)d); } \
  extern "C" void* fab_dict_get_##KN##_obj(void* d, K k)        { return dict_get<K, void*>((FabDict<K, void*>*)d, k); } \
  extern "C" void* fab_dict_get_or_##KN##_obj(void* d, K k, void* def) { return dict_get_or<K, void*>((FabDict<K, void*>*)d, k, def); } \
  extern "C" bool  fab_dict_empty_##KN##_obj(void* d)           { auto* x = (FabDict<K, void*>*)d; return x->len == x->dead; } \
  extern "C" int   fab_dict_capacity_##KN##_obj(void* d)        { return ((FabDict<K, void*>*)d)->cap; } \
  extern "C" bool  fab_dict_contains_value_##KN##_obj(void* d, void* v) { return dict_has_value<K, void*>((FabDict<K, void*>*)d, v); } \
  extern "C" bool  fab_dict_remove_##KN##_obj(void* d, K k) \
  { \
      auto* x = (FabDict<K, void*>*)d; \
      int e = dict_find<K, void*>(x, k); \
      if (e < 0) return false; \
      void* old = x->vals[e]; \
      dict_remove_at<K, void*>(x, e); \
      fab_release(old); \
      return true; \
  } \
  extern "C" void* fab_dict_pop_##KN##_obj(void* d, K k)        { return dict_pop<K, void*>((FabDict<K, void*>*)d, k); } \
  extern "C" void  fab_dict_clear_##KN##_obj(void* d) \
  { \
      auto* x = (FabDict<K, void*>*)d; \
      for (int i = 0; i < x->len; ++i) if (x->alive[i]) fab_release(x->vals[i]); \
      dict_clear<K, void*>(x); \
  } \
  extern "C" K     fab_dict_key_at_##KN##_obj(void* d, int i)   { return dict_key_at<K, void*>((FabDict<K, void*>*)d, i); } \
  extern "C" void* fab_dict_value_at_##KN##_obj(void* d, int i) { return dict_value_at<K, void*>((FabDict<K, void*>*)d, i); } \
  extern "C" void  fab_dict_merge_##KN##_obj(void* d, void* o) \
  { \
      auto* dst = (FabDict<K, void*>*)d; auto* src = (FabDict<K, void*>*)o; \
      if (!dst || !src || dst == src) return; \
      for (int i = 0; i < src->len; ++i) \
          if (src->alive[i]) fab_dict_set_##KN##_obj(d, src->keys[i], src->vals[i]); \
  } \
  extern "C" void* fab_dict_copy_##KN##_obj(void* d) \
  { \
      auto* x = (FabDict<K, void*>*)d; \
      void* r = fab_dict_new_##KN##_obj(); \
      for (int i = 0; i < x->len; ++i) \
          if (x->alive[i]) fab_dict_set_##KN##_obj(r, x->keys[i], x->vals[i]); \
      return r; \
  } \
  extern "C" void* fab_dict_keys_##KN##_obj(void* d) \
  { \
      auto* x = (FabDict<K, void*>*)d; \
      void* l = fab_list_new_##KN(); \
      for (int i = 0; i < x->len; ++i) if (x->alive[i]) fab_list_addend_##KN(l, dict_copy_key(x->keys[i])); \
      return l; \
  } \
  extern "C" void* fab_dict_values_##KN##_obj(void* d) \
  { \
      auto* x = (FabDict<K, void*>*)d; \
      void* l = fab_list_new_obj(); \
      for (int i = 0; i < x->len; ++i) if (x->alive[i]) fab_list_addend_obj(l, x->vals[i]); \
      return l; \
  } \
  extern "C" void fab_dict_free_##KN##_obj(void* d) \
  { \
      auto* x = (FabDict<K, void*>*)d; \
      if (!x) return; \
      for (int i = 0; i < x->len; ++i) if (x->alive[i]) fab_release(x->vals[i]); \
      dict_free<K, void*>(x); \
  }

FAB_DICT_OBJ(int,    int)
FAB_DICT_OBJ(long,   long long)
FAB_DICT_OBJ(short,  short)
FAB_DICT_OBJ(char,   char)
FAB_DICT_OBJ(string, const char*)

extern "C" void fab_slist_addend(void* l, const void* v, int esz);
extern "C" void fab_slist_reserve(void* l, int n, int esz);

template<class K> void sbox_free_all(FabDict<K, void*>* d)
{
    if (!d) return;
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i]) free(d->vals[i]);
}

template<class K> void sdict_set(FabDict<K, void*>* d, K key, const void* v, int vsz)
{
    int e = dict_find(d, key);
    if (e >= 0) { memcpy(d->vals[e], v, (size_t)vsz); return; }
    void* box = fab_xmalloc((size_t)vsz);
    memcpy(box, v, (size_t)vsz);
    dict_set(d, key, box);
}

template<class K> void sdict_get(FabDict<K, void*>* d, K key, void* out, int vsz)
{
    int e = dict_find(d, key);
    if (e >= 0) memcpy(out, d->vals[e], (size_t)vsz);
    else        memset(out, 0, (size_t)vsz);
}

template<class K> void sdict_get_or(FabDict<K, void*>* d, K key, const void* def, void* out, int vsz)
{
    int e = dict_find(d, key);
    memcpy(out, e >= 0 ? d->vals[e] : def, (size_t)vsz);
}

template<class K> void* sdict_ref(FabDict<K, void*>* d, K key)
{
    int e = dict_find(d, key);
    return e >= 0 ? d->vals[e] : nullptr;
}

template<class K> void sdict_value_at(FabDict<K, void*>* d, int i, void* out, int vsz)
{
    dict_compact(d);
    if (i >= 0 && i < d->len) memcpy(out, d->vals[i], (size_t)vsz);
    else                      memset(out, 0, (size_t)vsz);
}

template<class K> bool sdict_remove(FabDict<K, void*>* d, K key)
{
    int e = dict_find(d, key);
    if (e < 0) return false;
    free(d->vals[e]);
    dict_remove_at(d, e);
    return true;
}

template<class K> void sdict_pop(FabDict<K, void*>* d, K key, void* out, int vsz)
{
    int e = dict_find(d, key);
    if (e < 0) { memset(out, 0, (size_t)vsz); return; }
    memcpy(out, d->vals[e], (size_t)vsz);
    free(d->vals[e]);
    dict_remove_at(d, e);
}

template<class K> void sdict_clear(FabDict<K, void*>* d) { sbox_free_all(d); dict_clear(d); }
template<class K> void sdict_free(FabDict<K, void*>* d)  { sbox_free_all(d); dict_free(d); }

template<class K> void sdict_merge(FabDict<K, void*>* d, FabDict<K, void*>* o, int vsz)
{
    if (d == o) return;
    for (int i = 0; i < o->len; ++i)
        if (o->alive[i]) sdict_set(d, o->keys[i], o->vals[i], vsz);
}

template<class K> void* sdict_copy(FabDict<K, void*>* d, int vsz)
{
    auto* r = dict_new<K, void*>();
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i]) sdict_set(r, d->keys[i], d->vals[i], vsz);
    return r;
}

template<class K> void* sdict_values(FabDict<K, void*>* d, int vsz)
{
    void* l = fab_list_new_ptr();
    fab_slist_reserve(l, d->len - d->dead, vsz);
    for (int i = 0; i < d->len; ++i)
        if (d->alive[i]) fab_slist_addend(l, d->vals[i], vsz);
    return l;
}

#define FAB_SDICT(KN, K) \
  extern "C" void  fab_sdict_set_##KN(void* d, K k, const void* v, int n)  { sdict_set<K>((FabDict<K, void*>*)d, k, v, n); } \
  extern "C" void  fab_sdict_get_##KN(void* d, K k, void* out, int n)      { sdict_get<K>((FabDict<K, void*>*)d, k, out, n); } \
  extern "C" void  fab_sdict_get_or_##KN(void* d, K k, const void* def, void* out, int n) \
                                                                           { sdict_get_or<K>((FabDict<K, void*>*)d, k, def, out, n); } \
  extern "C" void* fab_sdict_ref_##KN(void* d, K k)                        { return sdict_ref<K>((FabDict<K, void*>*)d, k); } \
  extern "C" void  fab_sdict_value_at_##KN(void* d, int i, void* out, int n) { sdict_value_at<K>((FabDict<K, void*>*)d, i, out, n); } \
  extern "C" bool  fab_sdict_remove_##KN(void* d, K k)                     { return sdict_remove<K>((FabDict<K, void*>*)d, k); } \
  extern "C" void  fab_sdict_pop_##KN(void* d, K k, void* out, int n)      { sdict_pop<K>((FabDict<K, void*>*)d, k, out, n); } \
  extern "C" void  fab_sdict_clear_##KN(void* d)                           { sdict_clear<K>((FabDict<K, void*>*)d); } \
  extern "C" void  fab_sdict_merge_##KN(void* d, void* o, int n)           { sdict_merge<K>((FabDict<K, void*>*)d, (FabDict<K, void*>*)o, n); } \
  extern "C" void* fab_sdict_copy_##KN(void* d, int n)                     { return sdict_copy<K>((FabDict<K, void*>*)d, n); } \
  extern "C" void* fab_sdict_values_##KN(void* d, int n)                   { return sdict_values<K>((FabDict<K, void*>*)d, n); } \
  extern "C" void  fab_sdict_free_##KN(void* d)                            { sdict_free<K>((FabDict<K, void*>*)d); }

FAB_SDICT(int,    int)
FAB_SDICT(long,   long long)
FAB_SDICT(short,  short)
FAB_SDICT(char,   char)
FAB_SDICT(string, const char*)