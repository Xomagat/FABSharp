//
// Created by Xomagat on 19.10.2026.
//

#define _NO_CRT_STDIO_INLINE
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "fab_cpp.h"

extern "C" void* fab_list_new_string();
extern "C" void  fab_list_addend_string(void* l, const char* v);

namespace
{

struct FabFile
{
    std::FILE*   f = nullptr;
    fab::CString path{};
    fab::CString mode{};
    const char*  std_path = "";
    const char*  std_mode = "";
    bool         is_std = false;

    ~FabFile()
    {
        if (!is_std && f)
        {
            std::fclose(f);
            f = nullptr;
        }
    }

    const char* get_path() const noexcept { return is_std ? std_path : (path ? path.get() : ""); }
    const char* get_mode() const noexcept { return is_std ? std_mode : (mode ? mode.get() : ""); }
};

char g_err[200] = "";

void format_errno(char* buf, std::size_t cap, int err) noexcept
{
#ifdef _WIN32
    if (strerror_s(buf, cap, err) != 0) std::snprintf(buf, cap, "error %d", err);
#elif defined(__GLIBC__) && defined(_GNU_SOURCE)
    const char* msg = strerror_r(err, buf, cap);
    if (msg != buf) std::snprintf(buf, cap, "%s", msg ? msg : "unknown error");
#else
    if (strerror_r(err, buf, cap) != 0) std::snprintf(buf, cap, "error %d", err);
#endif
}

void set_errno(const char* what) noexcept
{
    const int err = errno;
    char ebuf[128] = "";
    format_errno(ebuf, sizeof(ebuf), err);
    std::snprintf(g_err, sizeof(g_err), "%s: %s", fab::safe_cstr(what), ebuf);
}

void set_msg(const char* msg) noexcept
{
    std::snprintf(g_err, sizeof(g_err), "%s", fab::safe_cstr(msg));
}

inline std::FILE* get_fp(void* h) noexcept { return h ? static_cast<FabFile*>(h)->f : nullptr; }

inline std::FILE* need(void* h) noexcept
{
    std::FILE* f = get_fp(h);
    if (!f) set_msg("file is not open");
    return f;
}

bool read_line_from(std::FILE* f, char*& out)
{
    fab::StringBuilder sb(128);
    int c;
    while ((c = std::fgetc(f)) != EOF && c != '\n')
        sb.push_back(static_cast<char>(c));

    if (c == EOF && sb.empty()) return false;
    if (!sb.empty() && sb.view().back() == '\r')
        sb.truncate(sb.size() - 1);
    out = sb.to_bump();
    return true;
}

char* read_rest(std::FILE* f)
{
    fab::StringBuilder sb(256);
    char chunk[2048];
    for (;;)
    {
        const std::size_t n = std::fread(chunk, 1, sizeof(chunk), f);
        if (n > 0) sb.append(std::string_view(chunk, n));
        if (n < sizeof(chunk))
        {
            if (std::ferror(f)) set_errno("read");
            break;
        }
    }
    return sb.to_bump();
}

void* lines_from(std::FILE* f)
{
    void* list = fab_list_new_string();
    char* line = nullptr;
    while (read_line_from(f, line))
        fab_list_addend_string(list, line);
    return list;
}

#ifdef _WIN32
inline int       fab_fseek64(std::FILE* f, long long off, int w) { return _fseeki64(f, off, w); }
inline long long fab_ftell64(std::FILE* f)                       { return _ftelli64(f); }
#else
inline int       fab_fseek64(std::FILE* f, long long off, int w) { return fseeko(f, static_cast<off_t>(off), w); }
inline long long fab_ftell64(std::FILE* f)                       { return static_cast<long long>(ftello(f)); }
#endif

std::atomic<FabFile*> g_std[3] = {nullptr, nullptr, nullptr};

void* std_file(int i)
{
    FabFile* cur = g_std[i].load(std::memory_order_acquire);
    if (!cur)
    {
        static std::atomic<bool> lock{false};
        while (lock.exchange(true, std::memory_order_acquire)) {}
        cur = g_std[i].load(std::memory_order_relaxed);
        if (!cur)
        {
            auto f = fab::make_unique<FabFile>();
            f->f        = (i == 0) ? stdin : ((i == 1) ? stdout : stderr);
            f->std_path = (i == 0) ? "<stdin>" : ((i == 1) ? "<stdout>" : "<stderr>");
            f->std_mode = (i == 0) ? "r" : "w";
            f->is_std   = true;
            cur = f.release();
            g_std[i].store(cur, std::memory_order_release);
        }
        lock.store(false, std::memory_order_release);
    }
    return cur;
}

bool write_mode(const char* path, const char* text, const char* mode)
{
    if (!path || !*path) { set_msg("empty path"); return false; }
    fab::FilePtr f(std::fopen(path, mode));
    if (!f) { set_errno(path); return false; }
    const std::string_view sv = fab::safe_sv(text);
    bool ok = sv.empty() || std::fwrite(sv.data(), 1, sv.size(), f.get()) == sv.size();
    std::FILE* raw = f.release();
    if (std::fclose(raw) != 0) ok = false;
    return ok;
}

} // namespace

extern "C" void* fab_file_open(const char* p, const char* m)
{
    if (!p || !m) { set_msg("file_open: null argument"); return nullptr; }
    fab::FilePtr f(std::fopen(p, m));
    if (!f) { set_errno(p); return nullptr; }

    auto h = fab::make_unique<FabFile>();
    h->f      = f.release();
    h->path   = fab::heap_dup(p);
    h->mode   = fab::heap_dup(m);
    h->is_std = false;
    return h.release();
}

extern "C" void* fab_file_stdin()  { return std_file(0); }
extern "C" void* fab_file_stdout() { return std_file(1); }
extern "C" void* fab_file_stderr() { return std_file(2); }

extern "C" void fab_file_free(void* h)
{
    if (!h) return;
    auto* x = static_cast<FabFile*>(h);
    if (x->is_std) return;
    fab::UniquePtr<FabFile> guard(x);
}

extern "C" bool fab_file_close(void* h)
{
    if (!h) { set_msg("file is not open"); return false; }
    auto* x = static_cast<FabFile*>(h);
    if (!x->f) { set_msg("file is already closed"); return false; }
    if (x->is_std) return std::fflush(x->f) == 0;
    const bool ok = std::fclose(x->f) == 0;
    x->f = nullptr;
    return ok;
}

extern "C" bool fab_file_is_open(void* h) { return get_fp(h) != nullptr; }

extern "C" bool fab_file_eof(void* h)
{
    std::FILE* f = get_fp(h);
    if (!f) return true;
    const int c = std::fgetc(f);
    if (c == EOF) return true;
    std::ungetc(c, f);
    return false;
}

extern "C" bool fab_file_flush(void* h)
{
    std::FILE* f = need(h);
    return f && std::fflush(f) == 0;
}

extern "C" const char* fab_file_path(void* h)
{
    return h ? fab::bump_dup(static_cast<FabFile*>(h)->get_path()) : "";
}

extern "C" const char* fab_file_mode(void* h)
{
    return h ? fab::bump_dup(static_cast<FabFile*>(h)->get_mode()) : "";
}

extern "C" char* fab_file_get_line(void* h)
{
    std::FILE* f = need(h);
    if (!f) return fab::bump_empty();
    char* s = nullptr;
    return read_line_from(f, s) ? s : fab::bump_empty();
}

extern "C" char fab_file_get_char(void* h)
{
    std::FILE* f = need(h);
    if (!f) return '\0';
    const int c = std::fgetc(f);
    return c == EOF ? '\0' : static_cast<char>(c);
}

extern "C" char* fab_file_read(void* h, int n)
{
    std::FILE* f = need(h);
    if (!f || n <= 0) return fab::bump_empty();
    const auto want = static_cast<std::size_t>(n);
    auto buf = fab::make_raw_array<char>(want + 1);
    const std::size_t got = std::fread(buf.get(), 1, want, f);
    return fab::bump_dup(std::string_view(buf.get(), got));
}

extern "C" char* fab_file_read_all(void* h)
{
    std::FILE* f = need(h);
    return f ? read_rest(f) : fab::bump_empty();
}

extern "C" void* fab_file_lines(void* h)
{
    std::FILE* f = need(h);
    return f ? lines_from(f) : fab_list_new_string();
}

extern "C" bool fab_file_put(void* h, const char* s)
{
    std::FILE* f = need(h);
    return f && s && std::fputs(s, f) >= 0;
}

extern "C" bool fab_file_putln(void* h, const char* s)
{
    std::FILE* f = need(h);
    return f && s && std::fputs(s, f) >= 0 && std::fputc('\n', f) >= 0;
}

extern "C" bool fab_file_put_char(void* h, char c)
{
    std::FILE* f = need(h);
    return f && std::fputc(static_cast<unsigned char>(c), f) != EOF;
}

extern "C" long long fab_file_size(void* h)
{
    std::FILE* f = need(h);
    if (!f) return -1;
    const long long cur = fab_ftell64(f);
    if (cur < 0 || fab_fseek64(f, 0, SEEK_END) != 0) { set_errno("size"); return -1; }
    const long long n = fab_ftell64(f);
    fab_fseek64(f, cur, SEEK_SET);
    return n;
}

extern "C" long long fab_file_tell(void* h)
{
    std::FILE* f = need(h);
    return f ? fab_ftell64(f) : -1;
}

extern "C" bool fab_file_seek(void* h, long long pos)
{
    std::FILE* f = need(h);
    if (!f) return false;
    if (fab_fseek64(f, pos, SEEK_SET) == 0) return true;
    set_errno("seek");
    return false;
}

extern "C" bool fab_file_seek_i(void* h, int pos) { return fab_file_seek(h, pos); }

extern "C" void fab_file_rewind(void* h)
{
    std::FILE* f = need(h);
    if (f) std::rewind(f);
}

extern "C" bool fab_path_exists(const char* path)
{
    if (!path || !*path) return false;
    fab::FilePtr f(std::fopen(path, "rb"));
    return f != nullptr;
}

extern "C" long long fab_path_size(const char* path)
{
    if (!path || !*path) { set_msg("empty path"); return -1; }
    fab::FilePtr f(std::fopen(path, "rb"));
    if (!f) { set_errno(path); return -1; }
    if (fab_fseek64(f.get(), 0, SEEK_END) != 0) { set_errno(path); return -1; }
    return fab_ftell64(f.get());
}

extern "C" char* fab_path_read(const char* path)
{
    if (!path || !*path) { set_msg("empty path"); return fab::bump_empty(); }
    fab::FilePtr f(std::fopen(path, "rb"));
    if (!f) { set_errno(path); return fab::bump_empty(); }
    return read_rest(f.get());
}

extern "C" bool fab_path_write(const char* p, const char* t)  { return write_mode(p, t, "wb"); }
extern "C" bool fab_path_append(const char* p, const char* t) { return write_mode(p, t, "ab"); }

extern "C" void* fab_path_lines(const char* path)
{
    if (!path || !*path) { set_msg("empty path"); return fab_list_new_string(); }
    fab::FilePtr f(std::fopen(path, "rb"));
    if (!f) { set_errno(path); return fab_list_new_string(); }
    return lines_from(f.get());
}

extern "C" bool fab_path_delete(const char* path)
{
    if (!path || !*path) { set_msg("empty path"); return false; }
    if (std::remove(path) == 0) return true;
    set_errno(path);
    return false;
}

extern "C" bool fab_path_rename(const char* from, const char* to)
{
    if (!from || !to || !*from || !*to) { set_msg("empty path"); return false; }
    if (std::rename(from, to) == 0) return true;
    set_errno(from);
    return false;
}

extern "C" const char* fab_io_error() { return fab::bump_dup(g_err); }
