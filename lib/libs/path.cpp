//
// Created by Xomagat on 19.11.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <direct.h>
#include <sys/utime.h>
#else
#include <unistd.h>
#include <utime.h>
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "fab_cpp.h"

extern "C" void*       fab_list_new_string();
extern "C" void        fab_list_addend_string(void* l, const char* v);
extern "C" int         fab_list_length_string(void* l);
extern "C" const char* fab_list_get_string(void* l, int i);
extern "C" void        fab_list_sort_string(void* l);
extern "C" void        fab_list_free_string(void* l);

namespace
{

constexpr int MAX_FS_DEPTH = 256;
constexpr std::size_t NPOS = static_cast<std::size_t>(-1);

struct FabFileInfo
{
    long long size  = -1;
    long long mtime = -1;
    int       mode  = 0;
    bool      exists  = false;
    bool      is_dir  = false;
    bool      is_file = false;
    bool      is_link = false;
};

struct FabTempDir
{
    fab::CString path{};
    bool         keep = false;
    bool         gone = false;
};

struct StringListDeleter
{
    void operator()(void* l) const noexcept
    {
        if (l) fab_list_free_string(l);
    }
};
using StringListPtr = std::unique_ptr<void, StringListDeleter>;

#ifndef _WIN32
struct DirCloser
{
    void operator()(DIR* d) const noexcept { if (d) closedir(d); }
};
using DirPtr = std::unique_ptr<DIR, DirCloser>;
#else
struct FindCloser
{
    void operator()(HANDLE h) const noexcept
    {
        if (h && h != INVALID_HANDLE_VALUE) FindClose(h);
    }
};
using FindPtr = std::unique_ptr<void, FindCloser>;
#endif

constexpr bool is_sep(char c) noexcept
{
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

std::size_t root_len(const char* p) noexcept
{
#ifdef _WIN32
    if (((p[0] >= 'a' && p[0] <= 'z') || (p[0] >= 'A' && p[0] <= 'Z')) && p[1] == ':')
        return is_sep(p[2]) ? 3 : 2;
#endif
    return is_sep(p[0]) ? 1 : 0;
}

void last_component(const char* p, std::size_t& b, std::size_t& e) noexcept
{
    const std::size_t r = root_len(p);
    e = std::strlen(p);
    while (e > r && is_sep(p[e - 1])) --e;
    b = e;
    while (b > r && !is_sep(p[b - 1])) --b;
}

std::size_t ext_pos(const char* p, std::size_t b, std::size_t e) noexcept
{
    const std::size_t l = e - b;
    if (l == 1 && p[b] == '.') return NPOS;
    if (l == 2 && p[b] == '.' && p[b + 1] == '.') return NPOS;
    for (std::size_t i = e; i > b + 1; --i)
        if (p[i - 1] == '.') return i - 1;
    return NPOS;
}

bool path_prefix_eq(std::string_view a, std::string_view b) noexcept
{
    if (b.size() < a.size()) return false;
#ifdef _WIN32
    for (std::size_t i = 0; i < a.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
#else
    return fab::subview(b, 0, a.size()) == a;
#endif
}

bool is_dir_follow(const char* p) noexcept
{
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st{};
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

bool is_dir_nofollow(const char* p) noexcept
{
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0
        && (a & FILE_ATTRIBUTE_REPARSE_POINT) == 0;
#else
    struct stat st{};
    return lstat(p, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

bool mk1(const char* p) noexcept
{
#ifdef _WIN32
    return _mkdir(p) == 0;
#else
    return mkdir(p, 0777) == 0;
#endif
}

bool mk_private(const char* p) noexcept
{
#ifdef _WIN32
    return _mkdir(p) == 0;
#else
    return mkdir(p, 0700) == 0;
#endif
}

bool rm_dir(const char* p) noexcept
{
#ifdef _WIN32
    return RemoveDirectoryA(p) != 0;
#else
    return rmdir(p) == 0;
#endif
}

bool rm_leaf(const char* p) noexcept
{
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    if (a == INVALID_FILE_ATTRIBUTES) return false;
    if (a & FILE_ATTRIBUTE_READONLY) SetFileAttributesA(p, a & ~FILE_ATTRIBUTE_READONLY);
    if (a & FILE_ATTRIBUTE_DIRECTORY) return RemoveDirectoryA(p) != 0;
    return DeleteFileA(p) != 0;
#else
    return unlink(p) == 0;
#endif
}

char* get_cwd_bump()
{
    constexpr std::size_t cap = 4096;
    auto b = fab::make_raw_array<char>(cap);
#ifdef _WIN32
    const char* r = _getcwd(b.get(), static_cast<int>(cap));
#else
    const char* r = getcwd(b.get(), cap);
#endif
    return r ? fab::bump_dup(b.get()) : fab::bump_empty();
}

bool glob_rec(const char* p, const char* s) noexcept
{
    const char* star = nullptr;
    const char* ss   = nullptr;
    while (*s)
    {
        if (*p == '*')                  { star = p++; ss = s; }
        else if (*p == '?' || *p == *s) { ++p; ++s; }
        else if (star)                  { p = star + 1; s = ++ss; }
        else return false;
    }
    while (*p == '*') ++p;
    return *p == '\0';
}

} // namespace

extern "C" char* fab_pth_join(const char* a, const char* b);
extern "C" char* fab_pth_normalize(const char* path);
extern "C" void* fab_fs_list_dir(const char* path);
extern "C" bool  fab_fs_make_dirs(const char* path);
extern "C" bool  fab_fs_copy_file(const char* from, const char* to);
extern "C" char* fab_fs_abs_path(const char* path);

namespace
{

void walk(const char* root, const char* rel, void* out, int depth)
{
    if (depth > MAX_FS_DEPTH) return;
    const char* full = *rel ? fab_pth_join(root, rel) : root;
    StringListPtr names(fab_fs_list_dir(full));
    const int n = fab_list_length_string(names.get());

    for (int i = 0; i < n; ++i)
    {
        const char* nm = fab_list_get_string(names.get(), i);
        char* child = *rel ? fab_pth_join(rel, nm) : fab::bump_dup(nm);
        if (is_dir_nofollow(fab_pth_join(root, child)))
            walk(root, child, out, depth + 1);
        else
            fab_list_addend_string(out, child);
    }
}

bool rm_rec(const char* p, int depth)
{
    if (depth > MAX_FS_DEPTH) return false;
    if (!is_dir_nofollow(p)) return rm_leaf(p);

    StringListPtr names(fab_fs_list_dir(p));
    const int n = fab_list_length_string(names.get());
    bool ok = true;
    for (int i = 0; i < n; ++i)
        ok = rm_rec(fab_pth_join(p, fab_list_get_string(names.get(), i)), depth + 1) && ok;
    return rm_dir(p) && ok;
}

bool copy_tree(const char* from, const char* to, int depth)
{
    if (depth > MAX_FS_DEPTH) return false;
    if (!fab_fs_make_dirs(to)) return false;

    StringListPtr names(fab_fs_list_dir(from));
    const int n = fab_list_length_string(names.get());
    bool ok = true;
    for (int i = 0; i < n; ++i)
    {
        const char* nm = fab_list_get_string(names.get(), i);
        char* s = fab_pth_join(from, nm);
        char* d = fab_pth_join(to, nm);
        if (is_dir_nofollow(s)) ok = copy_tree(s, d, depth + 1) && ok;
        else                    ok = fab_fs_copy_file(s, d) && ok;
    }
    return ok;
}

} // namespace

extern "C" void* fab_fi_stat(const char* path)
{
    const char* p = fab::safe_cstr(path);
    auto f = fab::make_unique<FabFileInfo>();

#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExA(p, GetFileExInfoStandard, &d)) return f.release();
    const DWORD a = d.dwFileAttributes;
    const unsigned long long t = (static_cast<unsigned long long>(d.ftLastWriteTime.dwHighDateTime) << 32)
                               | d.ftLastWriteTime.dwLowDateTime;
    f->exists  = true;
    f->size    = (static_cast<long long>(d.nFileSizeHigh) << 32) | d.nFileSizeLow;
    f->mtime   = static_cast<long long>(t / 10000000ULL) - 11644473600LL;
    f->is_dir  = (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    f->is_file = !f->is_dir;
    f->is_link = (a & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
    f->mode    = (a & FILE_ATTRIBUTE_READONLY) ? 0444 : 0666;
#else
    struct stat st{};
    if (lstat(p, &st) != 0) return f.release();
    f->is_link = S_ISLNK(st.st_mode);
    if (f->is_link && stat(p, &st) != 0) lstat(p, &st);
    f->exists  = true;
    f->size    = static_cast<long long>(st.st_size);
    f->mtime   = static_cast<long long>(st.st_mtime);
    f->mode    = static_cast<int>(st.st_mode & 07777);
    f->is_dir  = S_ISDIR(st.st_mode);
    f->is_file = S_ISREG(st.st_mode);
#endif
    return f.release();
}

extern "C" void      fab_fi_free(void* h)       { fab::UniquePtr<FabFileInfo> guard(static_cast<FabFileInfo*>(h)); }
extern "C" bool      fab_fi_exists(void* h)     { return h && static_cast<FabFileInfo*>(h)->exists; }
extern "C" long long fab_fi_size(void* h)       { return h ? static_cast<FabFileInfo*>(h)->size : -1; }
extern "C" long long fab_fi_mtime(void* h)      { return h ? static_cast<FabFileInfo*>(h)->mtime : -1; }
extern "C" int       fab_fi_mode(void* h)       { return h ? static_cast<FabFileInfo*>(h)->mode : 0; }
extern "C" bool      fab_fi_is_dir(void* h)     { return h && static_cast<FabFileInfo*>(h)->is_dir; }
extern "C" bool      fab_fi_is_file(void* h)    { return h && static_cast<FabFileInfo*>(h)->is_file; }
extern "C" bool      fab_fi_is_symlink(void* h) { return h && static_cast<FabFileInfo*>(h)->is_link; }

extern "C" const char* fab_pth_sep()
{
#ifdef _WIN32
    return "\\";
#else
    return "/";
#endif
}

extern "C" char* fab_pth_join(const char* a, const char* b)
{
    const std::string_view sa = fab::safe_sv(a);
    const std::string_view sb = fab::safe_sv(b);
    if (sb.empty()) return fab::bump_dup(sa);
    if (sa.empty() || root_len(sb.data()) > 0) return fab::bump_dup(sb);

    const bool need = !is_sep(sa.back());
    fab::StringBuilder res(sa.size() + sb.size() + 2);
    res.append(sa);
    if (need) res.push_back('/');
    res.append(sb);
    return res.to_bump();
}

extern "C" char* fab_pth_basename(const char* path)
{
    const char* p = fab::safe_cstr(path);
    std::size_t b = 0, e = 0;
    last_component(p, b, e);
    return fab::bump_dup(std::string_view(p + b, e - b));
}

extern "C" char* fab_pth_dirname(const char* path)
{
    const char* p = fab::safe_cstr(path);
    std::size_t b = 0, e = 0;
    last_component(p, b, e);
    const std::size_t r = root_len(p);
    std::size_t d = b;
    while (d > r && is_sep(p[d - 1])) --d;
    return fab::bump_dup(std::string_view(p, d));
}

extern "C" char* fab_pth_extension(const char* path)
{
    const char* p = fab::safe_cstr(path);
    std::size_t b = 0, e = 0;
    last_component(p, b, e);
    const std::size_t d = ext_pos(p, b, e);
    return d == NPOS ? fab::bump_empty() : fab::bump_dup(std::string_view(p + d, e - d));
}

extern "C" char* fab_pth_stem(const char* path)
{
    const char* p = fab::safe_cstr(path);
    std::size_t b = 0, e = 0;
    last_component(p, b, e);
    const std::size_t d = ext_pos(p, b, e);
    return fab::bump_dup(std::string_view(p + b, (d == NPOS ? e : d) - b));
}

extern "C" char* fab_pth_with_extension(const char* path, const char* ext)
{
    const char* p = fab::safe_cstr(path);
    const char* x = fab::safe_cstr(ext);
    if (*x == '.') ++x;

    std::size_t b = 0, e = 0;
    last_component(p, b, e);
    if (b == e) return fab::bump_dup(p);

    const std::size_t d = ext_pos(p, b, e);
    const std::size_t cut = (d == NPOS) ? e : d;
    const std::string_view xv(x);

    fab::StringBuilder sb(cut + xv.size() + 2);
    sb.append(std::string_view(p, cut));
    if (!xv.empty()) { sb.push_back('.'); sb.append(xv); }
    return sb.to_bump();
}

extern "C" bool fab_pth_is_absolute(const char* path)
{
    const std::size_t r = root_len(fab::safe_cstr(path));
#ifdef _WIN32
    return r == 1 || r == 3;
#else
    return r == 1;
#endif
}

extern "C" char* fab_pth_normalize(const char* path)
{
    const char* p = fab::safe_cstr(path);
    const std::size_t n = std::strlen(p);
    const std::size_t r = root_len(p);
    auto* o = static_cast<char*>(bump_alloc(n + 3));
    std::size_t len = 0;

#ifdef _WIN32
    if (r >= 2) { o[len++] = p[0]; o[len++] = ':'; }
    const bool is_abs = (r == 1 || r == 3);
#else
    const bool is_abs = (r == 1);
#endif
    if (is_abs) o[len++] = '/';

    const std::size_t base = len;
    std::size_t i = r;
    int depth = 0;

    while (i < n)
    {
        while (i < n && is_sep(p[i])) ++i;
        const std::size_t s = i;
        while (i < n && !is_sep(p[i])) ++i;
        const std::size_t cl = i - s;

        if (cl == 0 || (cl == 1 && p[s] == '.')) continue;
        if (cl == 2 && p[s] == '.' && p[s + 1] == '.')
        {
            if (depth > 0)
            {
                std::size_t k = len;
                while (k > base && o[k - 1] != '/') --k;
                len = (k > base) ? k - 1 : base;
                --depth;
                continue;
            }
            if (is_abs) continue;
        }
        else ++depth;

        if (len > base) o[len++] = '/';
        std::memcpy(o + len, p + s, cl);
        len += cl;
    }

    if (len == 0) o[len++] = '.';
    o[len] = '\0';
    return o;
}

extern "C" void* fab_pth_split(const char* path)
{
    void* list = fab_list_new_string();
    const char* p = fab::safe_cstr(path);
    const std::size_t n = std::strlen(p);
    std::size_t i = root_len(p);

    if (i > 0)
    {
        char* root = fab::bump_dup(std::string_view(p, i));
        for (std::size_t k = 0; k < i; ++k) if (is_sep(root[k])) root[k] = '/';
        fab_list_addend_string(list, root);
    }
    while (i < n)
    {
        while (i < n && is_sep(p[i])) ++i;
        const std::size_t s = i;
        while (i < n && !is_sep(p[i])) ++i;
        if (i > s) fab_list_addend_string(list, fab::bump_dup(std::string_view(p + s, i - s)));
    }
    return list;
}

extern "C" char* fab_pth_to_native(const char* path)
{
    const std::string_view sv = fab::safe_sv(path);
    char* r = fab::bump_dup(sv);
#ifdef _WIN32
    for (std::size_t i = 0; i < sv.size(); ++i) if (r[i] == '/') r[i] = '\\';
#endif
    return r;
}

extern "C" bool fab_fs_exists(const char* path)
{
    const char* p = fab::safe_cstr(path);
#ifdef _WIN32
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
#else
    struct stat st{};
    return stat(p, &st) == 0;
#endif
}

extern "C" bool fab_fs_is_file(const char* path)
{
    const char* p = fab::safe_cstr(path);
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
    struct stat st{};
    return stat(p, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

extern "C" long long fab_fs_mtime(const char* path)
{
    const char* p = fab::safe_cstr(path);
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA d{};
    if (!GetFileAttributesExA(p, GetFileExInfoStandard, &d)) return -1;
    const unsigned long long t = (static_cast<unsigned long long>(d.ftLastWriteTime.dwHighDateTime) << 32)
                               | d.ftLastWriteTime.dwLowDateTime;
    return static_cast<long long>(t / 10000000ULL) - 11644473600LL;
#else
    struct stat st{};
    return stat(p, &st) == 0 ? static_cast<long long>(st.st_mtime) : -1;
#endif
}

extern "C" char* fab_fs_abs_path(const char* path)
{
    const char* p = fab::safe_cstr(path);
    if (fab_pth_is_absolute(p)) return fab_pth_normalize(p);
    return fab_pth_normalize(fab_pth_join(get_cwd_bump(), p));
}

extern "C" void* fab_fs_list_dir(const char* path)
{
    void* list = fab_list_new_string();
    const char* p = fab::safe_cstr(path);
    if (!*p) p = ".";

#ifdef _WIN32
    const std::size_t n = std::strlen(p);
    auto pat = fab::make_raw_array<char>(n + 3);
    std::memcpy(pat.get(), p, n);
    std::size_t k = n;
    if (!is_sep(pat.get()[k - 1])) pat.get()[k++] = '\\';
    pat.get()[k++] = '*';
    pat.get()[k] = '\0';

    WIN32_FIND_DATAA fd{};
    HANDLE raw_h = FindFirstFileA(pat.get(), &fd);
    if (raw_h == INVALID_HANDLE_VALUE) return list;
    FindPtr h(raw_h);
    do
    {
        const std::string_view nm(fd.cFileName);
        if (nm == "." || nm == "..") continue;
        fab_list_addend_string(list, fab::bump_dup(nm));
    } while (FindNextFileA(h.get(), &fd));
#else
    DirPtr d(opendir(p));
    if (!d) return list;
    while (dirent* e = readdir(d.get()))
    {
        const std::string_view nm(e->d_name);
        if (nm == "." || nm == "..") continue;
        fab_list_addend_string(list, fab::bump_dup(nm));
    }
#endif
    fab_list_sort_string(list);
    return list;
}

extern "C" void* fab_fs_walk_dir(const char* path)
{
    void* out = fab_list_new_string();
    const char* p = fab::safe_cstr(path);
    if (!*p) p = ".";
    walk(p, "", out, 0);
    fab_list_sort_string(out);
    return out;
}

extern "C" bool fab_fs_make_dirs(const char* path)
{
    const std::string_view sv = fab::safe_sv(path);
    if (sv.empty()) return false;

    fab::CString b = fab::heap_dup(sv);
    std::size_t n = sv.size();
    const std::size_t r = root_len(b.get());
    while (n > r && is_sep(b.get()[n - 1])) b.get()[--n] = '\0';

    for (std::size_t i = r; i <= n; ++i)
    {
        if (b.get()[i] != '\0' && !is_sep(b.get()[i])) continue;
        const char c = b.get()[i];
        b.get()[i] = '\0';
        if (i > 0 && !is_dir_follow(b.get())) mk1(b.get());
        b.get()[i] = c;
    }
    return is_dir_follow(sv.data());
}

extern "C" bool fab_fs_remove_all(const char* path)
{
    const char* p = fab::safe_cstr(path);
    char* norm = fab_pth_normalize(p);
    std::size_t b = 0, e = 0;
    last_component(norm, b, e);

    if (std::string_view(norm) == "." || root_len(norm) == std::strlen(norm)) return false;
    if (e - b == 2 && norm[b] == '.' && norm[b + 1] == '.') return false;
    return rm_rec(p, 0);
}

extern "C" bool fab_fs_same_file(const char* a, const char* b)
{
    a = fab::safe_cstr(a);
    b = fab::safe_cstr(b);
#ifdef _WIN32
    return fab_fs_exists(a) && fab_fs_exists(b)
        && _stricmp(fab_fs_abs_path(a), fab_fs_abs_path(b)) == 0;
#else
    struct stat x{}, y{};
    return stat(a, &x) == 0 && stat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
#endif
}

extern "C" bool fab_fs_copy_file(const char* from, const char* to)
{
    from = fab::safe_cstr(from);
    to   = fab::safe_cstr(to);
    const char* af = fab_fs_abs_path(from);
    const char* at = fab_fs_abs_path(to);
    if (fab_fs_same_file(from, to) || (std::strlen(af) == std::strlen(at) && path_prefix_eq(af, at)))
        return false;

    fab::FilePtr in(std::fopen(from, "rb"));
    if (!in) return false;
    fab::FilePtr out(std::fopen(to, "wb"));
    if (!out) return false;

    constexpr std::size_t CAP = std::size_t{1} << 16;
    auto buf = fab::make_raw_array<char>(CAP);
    bool ok = true;

    while (ok)
    {
        const std::size_t n = std::fread(buf.get(), 1, CAP, in.get());
        if (n > 0 && std::fwrite(buf.get(), 1, n, out.get()) != n) ok = false;
        if (n < CAP) { if (std::ferror(in.get())) ok = false; break; }
    }

    std::FILE* raw_out = out.release();
    if (std::fclose(raw_out) != 0) ok = false;
    return ok;
}

extern "C" char* fab_fs_temp_dir()
{
#ifdef _WIN32
    char b[MAX_PATH + 2];
    const DWORD n = GetTempPathA(static_cast<DWORD>(sizeof(b)), b);
    if (n == 0 || n >= sizeof(b)) return fab::bump_dup(".");
    return fab_pth_normalize(b);
#else
    const char* t = std::getenv("TMPDIR");
    return fab_pth_normalize((t && *t) ? t : "/tmp");
#endif
}

extern "C" char* fab_fs_home_dir()
{
#ifdef _WIN32
    const char* h = std::getenv("USERPROFILE");
#else
    const char* h = std::getenv("HOME");
#endif
    return (h && *h) ? fab_pth_normalize(h) : fab::bump_empty();
}

extern "C" char* fab_pth_relative(const char* from, const char* to)
{
    StringListPtr a(fab_pth_split(fab_fs_abs_path(from)));
    StringListPtr b(fab_pth_split(fab_fs_abs_path(to)));
    const int na = fab_list_length_string(a.get());
    const int nb = fab_list_length_string(b.get());

    int i = 0;
    while (i < na && i < nb)
    {
        const std::string_view sa(fab_list_get_string(a.get(), i));
        const std::string_view sb(fab_list_get_string(b.get(), i));
        if (sa.size() != sb.size() || !path_prefix_eq(sa, sb)) break;
        ++i;
    }

    if (i == 0) return fab_fs_abs_path(to);

    fab::StringBuilder res;
    for (int j = i; j < na; ++j)
    {
        if (!res.empty()) res.push_back('/');
        res.append("..");
    }
    for (int j = i; j < nb; ++j)
    {
        if (!res.empty()) res.push_back('/');
        res.append(fab_list_get_string(b.get(), j));
    }
    if (res.empty()) res.push_back('.');
    return res.to_bump();
}

extern "C" char* fab_pth_expand_user(const char* path)
{
    const char* p = fab::safe_cstr(path);
    if (p[0] != '~' || (p[1] != '\0' && !is_sep(p[1]))) return fab::bump_dup(p);

    char* h = fab_fs_home_dir();
    if (!*h) return fab::bump_dup(p);

    const char* rest = p + 1;
    while (is_sep(*rest)) ++rest;
    return *rest ? fab_pth_join(h, rest) : h;
}

extern "C" bool fab_pth_glob_match(const char* pattern, const char* text)
{
    return glob_rec(fab::safe_cstr(pattern), fab::safe_cstr(text));
}

extern "C" void* fab_fs_find_files(const char* dir, const char* pattern)
{
    StringListPtr all(fab_fs_walk_dir(dir));
    void* out = fab_list_new_string();
    const char* pat = fab::safe_cstr(pattern);
    const bool full = std::strchr(pat, '/') != nullptr;

    const int n = fab_list_length_string(all.get());
    for (int i = 0; i < n; ++i)
    {
        const char* rel = fab_list_get_string(all.get(), i);
        const char* subject = rel;
        if (!full) { const char* sl = std::strrchr(rel, '/'); if (sl) subject = sl + 1; }
        if (glob_rec(pat, subject)) fab_list_addend_string(out, rel);
    }
    return out;
}

extern "C" bool fab_fs_copy_dir(const char* from, const char* to)
{
    from = fab::safe_cstr(from);
    to   = fab::safe_cstr(to);
    if (!is_dir_follow(from)) return false;

    const std::string_view a(fab_fs_abs_path(from));
    const std::string_view b(fab_fs_abs_path(to));
    const bool inside = !a.empty() && path_prefix_eq(a, b)
                     && (b.size() == a.size() || b[a.size()] == '/' || a.back() == '/');
    if (inside) return false;
    return copy_tree(from, to, 0);
}

extern "C" bool fab_fs_move(const char* from, const char* to)
{
    from = fab::safe_cstr(from);
    to   = fab::safe_cstr(to);
    if (!fab_fs_exists(from)) return false;
    if (std::rename(from, to) == 0) return true;

    if (is_dir_nofollow(from))
    {
        if (fab_fs_exists(to) || !fab_fs_copy_dir(from, to)) return false;
        return rm_rec(from, 0);
    }
    if (!fab_fs_copy_file(from, to)) return false;
    return rm_leaf(from);
}

extern "C" bool fab_fs_touch(const char* path)
{
    const char* p = fab::safe_cstr(path);
    if (!*p) return false;
    if (!fab_fs_exists(p))
    {
        fab::FilePtr f(std::fopen(p, "ab"));
        if (!f) return false;
        return std::fclose(f.release()) == 0;
    }
#ifdef _WIN32
    return _utime(p, nullptr) == 0;
#else
    return utime(p, nullptr) == 0;
#endif
}

extern "C" long long fab_fs_dir_size(const char* path)
{
    const char* p = fab::safe_cstr(path);
    if (!*p) p = ".";
    StringListPtr all(fab_fs_walk_dir(p));
    const int n = fab_list_length_string(all.get());
    long long total = 0;
    for (int i = 0; i < n; ++i)
    {
        fab::UniquePtr<FabFileInfo> fi(static_cast<FabFileInfo*>(
            fab_fi_stat(fab_pth_join(p, fab_list_get_string(all.get(), i)))));
        if (fi && fi->exists && fi->size > 0) total += fi->size;
    }
    return total;
}

extern "C" void* fab_tmp_new(const char* prefix)
{
    static std::atomic<unsigned> counter{0};
    const char* pre = fab::safe_cstr(prefix);
    if (std::strchr(pre, '/') || std::strchr(pre, '\\') || std::strstr(pre, "..")) pre = "fab_";

    char* base = fab_pth_normalize(fab_fs_temp_dir());
#ifdef _WIN32
    const unsigned pid = static_cast<unsigned>(GetCurrentProcessId());
#else
    const unsigned pid = static_cast<unsigned>(getpid());
#endif

    for (int attempt = 0; attempt < 100; ++attempt)
    {
        char name[96];
        const unsigned seq = counter.fetch_add(1, std::memory_order_relaxed) + 1;
        std::snprintf(name, sizeof(name), "%.40s%x_%x_%x", pre, pid, static_cast<unsigned>(std::time(nullptr)), seq);
        char* full = fab_pth_normalize(fab_pth_join(base, name));

        if (!mk_private(full)) continue;

        auto t = fab::make_unique<FabTempDir>();
        t->path = fab::heap_dup(full);
        return t.release();
    }
    return nullptr;
}

extern "C" const char* fab_tmp_path(void* h)
{
    auto* t = static_cast<FabTempDir*>(h);
    return (t && t->path) ? fab::bump_dup(t->path.get()) : "";
}

extern "C" char* fab_tmp_join(void* h, const char* name)
{
    auto* t = static_cast<FabTempDir*>(h);
    if (!t || !t->path) return fab::bump_empty();
    const std::string_view base(t->path.get());
    const std::string_view res(fab_pth_normalize(fab_pth_join(t->path.get(), fab::safe_cstr(name))));
    const bool inside = path_prefix_eq(base, res) && (res.size() == base.size() || res[base.size()] == '/');
    return inside ? fab::bump_dup(res) : fab::bump_empty();
}

extern "C" void fab_tmp_keep(void* h)
{
    if (h) static_cast<FabTempDir*>(h)->keep = true;
}

extern "C" bool fab_tmp_remove(void* h)
{
    auto* t = static_cast<FabTempDir*>(h);
    if (!t || !t->path) return false;
    if (t->gone) return true;
    const bool ok = rm_rec(t->path.get(), 0);
    if (ok) t->gone = true;
    return ok;
}

extern "C" void fab_tmp_free(void* h)
{
    auto* t = static_cast<FabTempDir*>(h);
    if (!t) return;
    if (!t->keep && !t->gone && t->path) rm_rec(t->path.get(), 0);
    fab::UniquePtr<FabTempDir> guard(t);
}
