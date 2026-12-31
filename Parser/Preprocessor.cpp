//
// Preprocessor for FAB#: #define/#undef, conditional compilation and macro expansion.
//

#include "Preprocessor.h"

#include "Token.h"
#include "PathUtils.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>

namespace
{
    bool ident_start(char c) { return c == '_' || isalpha((unsigned char)c) != 0; }
    bool ident_char(char c) { return c == '_' || isalnum((unsigned char)c) != 0; }

    std::string trim(const std::string& s)
    {
        size_t b = 0, e = s.size();
        while (b < e && isspace((unsigned char)s[b])) ++b;
        while (e > b && isspace((unsigned char)s[e - 1])) --e;
        return s.substr(b, e - b);
    }

    bool read_ident(const std::string& s, size_t& i, std::string& out)
    {
        if (i >= s.size() || !ident_start(s[i])) return false;
        size_t b = i++;
        while (i < s.size() && ident_char(s[i])) ++i;
        out = s.substr(b, i - b);
        return true;
    }

    // Comments in a directive are not part of the directive. Replacing them
    // with a space keeps tokens separated ("a/**/b" -> "a b"). Newlines are
    // preserved so multi-line directives with '//' comments stay intact.
    std::string strip_comments(const std::string& s)
    {
        std::string r;
        bool in_str = false, in_ch = false, in_block = false;
        for (size_t i = 0; i < s.size(); ++i)
        {
            const char c = s[i];
            if (in_block)
            {
                if (c == '*' && i + 1 < s.size() && s[i + 1] == '/')
                {
                    in_block = false;
                    ++i;
                    r += ' ';
                }
                else if (c == '\n')
                {
                    r += '\n';
                }
                continue;
            }
            if (!in_str && !in_ch && c == '/' && i + 1 < s.size())
            {
                if (s[i + 1] == '/')
                {
                    i += 2;
                    while (i < s.size() && s[i] != '\n') ++i;
                    if (i < s.size()) r += '\n';
                    continue;
                }
                if (s[i + 1] == '*') { in_block = true; ++i; r += ' '; continue; }
            }
            if (c == '\n') { in_str = false; in_ch = false; }
            else if (c == '\\' && (in_str || in_ch) && i + 1 < s.size())
            {
                r += c;
                r += s[++i];
                continue;
            }
            else if (c == '"' && !in_ch) in_str = !in_str;
            else if (c == '\'' && !in_str) in_ch = !in_ch;
            r += c;
        }
        return r;
    }

    // Checks trailing backslash continuation (whitespace or a trailing // comment
    // after '\' is allowed). Returns true when the logical line continues.
    bool split_continuation(const std::string& s, std::string& kept)
    {
        bool in_q = false, in_s = false;
        size_t cut = s.size();
        for (size_t k = 0; k < s.size(); ++k)
        {
            const char c = s[k];
            if (in_q)
            {
                if (c == '\\') { ++k; continue; }
                if (c == '"') in_q = false;
                continue;
            }
            if (in_s)
            {
                if (c == '\\') { ++k; continue; }
                if (c == '\'') in_s = false;
                continue;
            }
            if (c == '"') { in_q = true; continue; }
            if (c == '\'') { in_s = true; continue; }
            if (c == '/' && k + 1 < s.size() && s[k + 1] == '/') { cut = k; break; }
        }
        size_t e = cut;
        while (e > 0 && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
        if (e > 0 && s[e - 1] == '\\')
        {
            kept = s.substr(0, e - 1);
            return true;
        }
        kept = s;
        return false;
    }

    // Finds `use "path";` imports on a single active code line (skipping comments
    // and other literals). Returns canonical paths resolved like Parser does.
    std::vector<std::string> line_file_uses(const std::string& line,
                                            const std::filesystem::path& base_dir,
                                            const std::filesystem::path& exe_dir)
    {
        namespace fs = std::filesystem;
        std::vector<std::string> out;
        bool in_str = false, in_ch = false;

        for (size_t i = 0; i < line.size();)
        {
            const char c = line[i];
            if (in_str || in_ch)
            {
                if (c == '\\') { i += (i + 1 < line.size() ? 2 : 1); continue; }
                if (c == (in_str ? '"' : '\'')) { in_str = false; in_ch = false; }
                ++i;
                continue;
            }
            if (c == '"') { in_str = true; ++i; continue; }
            if (c == '\'') { in_ch = true; ++i; continue; }
            if (c == '/' && i + 1 < line.size())
            {
                if (line[i + 1] == '/') break;
                if (line[i + 1] == '*')
                {
                    size_t close = line.find("*/", i + 2);
                    if (close == std::string::npos) break;
                    i = close + 2;
                    continue;
                }
            }

            if (i + 3 <= line.size() && line.compare(i, 3, "use") == 0)
            {
                const bool left_ok = i == 0 || (!ident_char(line[i - 1])
                                                && line[i - 1] != '.' && line[i - 1] != ':');
                size_t j = i + 3;
                while (j < line.size() && (line[j] == ' ' || line[j] == '\t' || line[j] == '\r')) ++j;
                if (left_ok && j < line.size() && line[j] == '"')
                {
                    std::string rel;
                    ++j;
                    bool closed_str = false;
                    while (j < line.size())
                    {
                        const char sc = line[j];
                        if (sc == '"') { closed_str = true; ++j; break; }
                        if (sc == '\\' && j + 1 < line.size())
                        {
                            const char e = line[j + 1];
                            char decoded = 0;
                            switch (e)
                            {
                            case '"':  decoded = '"'; break;
                            case '\'': decoded = '\''; break;
                            case 'n':  decoded = '\n'; break;
                            case 'r':  decoded = '\r'; break;
                            case 't':  decoded = '\t'; break;
                            case '0':  decoded = '\0'; break;
                            case 'a':  decoded = '\a'; break;
                            case '\\': decoded = '\\'; break;
                            default: break;
                            }
                            if (decoded) { rel.push_back(decoded); j += 2; continue; }
                            rel.push_back('\\');
                            ++j;
                            continue;
                        }
                        rel.push_back(sc);
                        ++j;
                    }

                    if (closed_str)
                    {
                        fs::path found;
                        std::error_code ec;
                        for (const auto& dir : {base_dir, exe_dir})
                        {
                            fs::path cand = dir / utf8_to_path(rel);
                            ec.clear();
                            if (fs::exists(cand, ec) && !ec) { found = cand; break; }
                        }
                        if (!found.empty())
                        {
                            fs::path canon = fs::canonical(found, ec);
                            if (!ec) out.push_back(path_to_utf8(canon));
                        }
                    }
                    i = j;
                    continue;
                }
            }
            ++i;
        }
        return out;
    }

    std::string quote_string(const std::string& s)
    {
        std::string r = "\"";
        for (char c : s)
        {
            if (c == '\\' || c == '"') r += '\\';
            if      (c == '\n') r += "\\n";
            else if (c == '\r') r += "\\r";
            else if (c == '\t') r += "\\t";
            else r += c;
        }
        r += '"';
        return r;
    }

    SrcLoc at(const PPSource& s, size_t i, int file)
    {
        if (i < s.origin.size()) return s.origin[i];
        return {file, 1, 1, 1};
    }

    void push(PPSource& out, char c, const SrcLoc& loc, const SrcLoc* force)
    {
        out.text.push_back(c);
        out.origin.push_back(force ? *force : loc);
    }

    void push_text(PPSource& out, const std::string& text, const SrcLoc& loc, const SrcLoc* force)
    {
        for (char c : text) push(out, c, loc, force);
    }

    void append(PPSource& out, const PPSource& part, const SrcLoc* force)
    {
        for (size_t i = 0; i < part.text.size(); ++i)
            push(out, part.text[i], at(part, i, -1), force);
    }

    void copy_literal(const PPSource& in, size_t& i, PPSource& out, const SrcLoc* force, int file)
    {
        const size_t n = in.text.size();
        if (in.text[i] == '$' && i + 1 < n && in.text[i + 1] == '"')
        {
            push(out, '$', at(in, i, file), force);
            ++i;
        }

        const char q = in.text[i];
        push(out, q, at(in, i, file), force);
        ++i;

        while (i < n)
        {
            const char c = in.text[i];
            push(out, c, at(in, i, file), force);
            ++i;
            if (c == '\\' && i < n)
            {
                push(out, in.text[i], at(in, i, file), force);
                ++i;
                continue;
            }
            if (c == q) break;
        }
    }

    void copy_comment(const PPSource& in, size_t& i, PPSource& out, const SrcLoc* force, int file)
    {
        const size_t n = in.text.size();
        if (in.text[i + 1] == '/')
        {
            while (i < n && in.text[i] != '\n')
            {
                push(out, in.text[i], at(in, i, file), force);
                ++i;
            }
            return;
        }

        push(out, '/', at(in, i, file), force);
        push(out, '*', at(in, i + 1, file), force);
        i += 2;
        while (i < n)
        {
            if (in.text[i] == '*' && i + 1 < n && in.text[i + 1] == '/')
            {
                push(out, '*', at(in, i, file), force);
                push(out, '/', at(in, i + 1, file), force);
                i += 2;
                return;
            }
            push(out, in.text[i], at(in, i, file), force);
            ++i;
        }
    }

    void trim_source(PPSource& s)
    {
        size_t b = 0, e = s.text.size();
        while (b < e && isspace((unsigned char)s.text[b])) ++b;
        while (e > b && isspace((unsigned char)s.text[e - 1])) --e;
        if (b == 0 && e == s.text.size()) return;

        std::vector<SrcLoc> no;
        no.reserve(e - b);
        for (size_t k = b; k < e; ++k)
            no.push_back(k < s.origin.size() ? s.origin[k] : SrcLoc{});

        s.text = s.text.substr(b, e - b);
        s.origin = std::move(no);
    }

    // Returns the position of '#' if it is the first non-blank character of the
    // line outside a comment. Updates the block-comment state for the next line.
    int directive_hash(const std::string& line, bool& in_block)
    {
        bool seen = false;
        int hash = -1;
        for (size_t i = 0; i < line.size(); ++i)
        {
            const char c = line[i];
            if (in_block)
            {
                if (c == '*' && i + 1 < line.size() && line[i + 1] == '/')
                {
                    in_block = false;
                    ++i;
                }
                continue;
            }
            if (c == '/' && i + 1 < line.size())
            {
                if (line[i + 1] == '/') break;
                if (line[i + 1] == '*')
                {
                    in_block = true;
                    ++i;
                    continue;
                }
            }
            if (!seen)
            {
                if (c == ' ' || c == '\t' || c == '\r') continue;
                seen = true;
                if (c == '#') hash = (int)i;
            }
        }
        return hash;
    }

    // C-like integer expression evaluator for #if/#elif. Macros are already
    // expanded (except `defined` operands), so remaining identifiers are 0.
    long long eval_if(const std::string& s, int file, int line, int col,
                      const std::function<bool(const std::string&)>& defined)
    {
        struct E
        {
            const std::string& s;
            size_t i = 0;
            int file, line, col;
            const std::function<bool(const std::string&)>& defined;

            [[noreturn]] void bad(const std::string& msg) const
            {
                throw FabError(msg, {file, line, col + (int)i, 1});
            }
            void ws() { while (i < s.size() && isspace((unsigned char)s[i])) ++i; }
            bool at2(char a, char b)
            {
                ws();
                return i + 1 < s.size() && s[i] == a && s[i + 1] == b;
            }
            bool eat2(char a, char b)
            {
                if (!at2(a, b)) return false;
                i += 2;
                return true;
            }
            bool eat(char c, char not_next = 0)
            {
                ws();
                if (i < s.size() && s[i] == c &&
                    !(not_next && i + 1 < s.size() && s[i + 1] == not_next))
                {
                    ++i;
                    return true;
                }
                return false;
            }

            long long expr() { return lor(); }
            long long lor()
            {
                long long v = land();
                while (eat2('|', '|'))
                {
                    const long long r = land();
                    v = (v || r) ? 1 : 0;
                }
                return v;
            }
            long long land()
            {
                long long v = bor();
                while (eat2('&', '&'))
                {
                    const long long r = bor();
                    v = (v && r) ? 1 : 0;
                }
                return v;
            }
            long long bor()
            {
                long long v = bxor();
                while (eat('|', '|')) v |= bxor();
                return v;
            }
            long long bxor()
            {
                long long v = band();
                while (eat('^')) v ^= band();
                return v;
            }
            long long band()
            {
                long long v = eq();
                while (eat('&', '&')) v &= eq();
                return v;
            }
            long long eq()
            {
                long long v = rel();
                while (true)
                {
                    if (eat2('=', '='))      v = (v == rel()) ? 1 : 0;
                    else if (eat2('!', '=')) v = (v != rel()) ? 1 : 0;
                    else break;
                }
                return v;
            }
            long long rel()
            {
                long long v = shift();
                while (true)
                {
                    if (eat2('<', '='))      v = (v <= shift()) ? 1 : 0;
                    else if (eat2('>', '=')) v = (v >= shift()) ? 1 : 0;
                    else if (eat('<', '<'))  v = (v <  shift()) ? 1 : 0;
                    else if (eat('>', '>'))  v = (v >  shift()) ? 1 : 0;
                    else break;
                }
                return v;
            }
            long long shift()
            {
                long long v = add();
                while (true)
                {
                    if (eat2('<', '<'))
                    {
                        const long long n = add();
                        if (n < 0 || n >= 63) bad("Bad shift count in #if expression");
                        v <<= n;
                    }
                    else if (eat2('>', '>'))
                    {
                        const long long n = add();
                        if (n < 0 || n >= 63) bad("Bad shift count in #if expression");
                        v >>= n;
                    }
                    else break;
                }
                return v;
            }
            long long add()
            {
                long long v = mul();
                while (true)
                {
                    if (eat('+')) v += mul();
                    else if (eat('-')) v -= mul();
                    else break;
                }
                return v;
            }
            long long mul()
            {
                long long v = unary();
                while (true)
                {
                    if (eat('*')) v *= unary();
                    else if (eat('/') || eat('%'))
                    {
                        const bool div = s[i - 1] == '/';
                        const long long r = unary();
                        if (r == 0) bad("Division by zero in #if expression");
                        v = div ? (v / r) : (v % r);
                    }
                    else break;
                }
                return v;
            }
            long long unary()
            {
                ws();
                if (eat('!')) return unary() ? 0 : 1;
                if (eat('~')) return ~unary();
                if (eat('+')) return unary();
                if (eat('-')) return -unary();
                return primary();
            }
            long long primary()
            {
                ws();
                if (i >= s.size()) bad("Unexpected end of #if expression");
                if (s[i] == '(')
                {
                    ++i;
                    const long long v = expr();
                    if (!eat(')')) bad("Expected ')' in #if expression");
                    return v;
                }
                std::string word;
                if (read_ident(s, i, word))
                {
                    if (word == "defined")
                    {
                        ws();
                        bool paren = false;
                        if (i < s.size() && s[i] == '(') { paren = true; ++i; }
                        std::string name;
                        if (!read_ident(s, i, name)) bad("Expected macro name after 'defined'");
                        if (paren && !eat(')')) bad("Expected ')' after 'defined(NAME)'");
                        return defined(name) ? 1 : 0;
                    }
                    if (word == "true") return 1;
                    return 0;
                }
                if (isdigit((unsigned char)s[i]))
                {
                    char* end = nullptr;
                    const long long v = strtoll(s.c_str() + i, &end, 0);
                    i = (size_t)(end - s.c_str());
                    return v;
                }
                bad("Bad token in #if expression");
            }
        } e{s, 0, file, line, col, defined};

        const long long v = e.expr();
        e.ws();
        if (e.i < e.s.size()) e.bad("Trailing tokens in #if expression");
        return v;
    }
} // namespace

Preprocessor::Preprocessor(int f, const std::vector<std::string>& defines,
                           const std::vector<std::string>& undefines) : file(f)
{
    // Platform macros. Names are case-sensitive in FAB#, so both the usual C
    // spellings and their lowercase forms are provided.
#ifdef _WIN32
    add_define("_win32");
#ifdef _WIN64
    add_define("_win64");
#endif
#else
    add_define("_linux");
#endif

    for (const auto& d : defines) add_define(d);
    for (const auto& u : undefines)
    {
        const std::string name = trim(u);
        if (!name.empty()) macros.erase(name);
    }
}

bool Preprocessor::is_defined(const std::string& name) const
{
    return macros.contains(name);
}

void Preprocessor::add_define(const std::string& text, int line)
{
    size_t i = 0;
    while (i < text.size() && isspace((unsigned char)text[i])) ++i;

    std::string name;
    const SrcLoc loc{file, line, (int)i + 1, 1};
    if (!read_ident(text, i, name))
        throw FabError("Bad macro definition: " + text, loc);

    Macro m;
    m.def = loc;
    if (i < text.size() && text[i] == '=')
    {
        ++i;
        m.body = trim(text.substr(i));
    }
    else
    {
        m.body = "1";
    }
    macros[name] = std::move(m);
}

void Preprocessor::fail(int line, int col, const std::string& msg) const
{
    throw FabError(msg, {file, line, col, 1});
}

void Preprocessor::parse_define(const std::string& rest, int line, int col)
{
    size_t i = 0;
    std::string name;
    if (!read_ident(rest, i, name))
        fail(line, col + (int)i, "#define needs a macro name");

    Macro m;
    m.def = {file, line, col + (int)i, 1};

    if (i < rest.size() && rest[i] == '(')
    {
        m.function_like = true;
        ++i;
        while (true)
        {
            while (i < rest.size() && isspace((unsigned char)rest[i])) ++i;
            if (i < rest.size() && rest[i] == ')') { ++i; break; }

            if (i + 3 <= rest.size() && rest.compare(i, 3, "...") == 0)
            {
                m.variadic = true;
                m.va_name = "__VA_ARGS__";
                i += 3;
            }
            else
            {
                std::string p;
                if (!read_ident(rest, i, p))
                    fail(line, m.def.col, "Bad parameter in #define " + name);
                if (p == "__VA_ARGS__")
                    fail(line, m.def.col, "Macro parameter name '__VA_ARGS__' is reserved in #define " + name);
                for (const auto& q : m.params)
                    if (q == p) fail(line, m.def.col, "Duplicate macro parameter '" + p + "'");

                while (i < rest.size() && isspace((unsigned char)rest[i])) ++i;
                if (i + 3 <= rest.size() && rest.compare(i, 3, "...") == 0)
                {
                    m.variadic = true;
                    m.va_name = p;
                    i += 3;
                }
                else
                {
                    m.params.push_back(p);
                }
            }

            while (i < rest.size() && isspace((unsigned char)rest[i])) ++i;
            if (i < rest.size() && rest[i] == ',')
            {
                if (m.variadic)
                    fail(line, m.def.col, "'...' must be the last parameter in #define " + name);
                ++i;
                continue;
            }
            if (i < rest.size() && rest[i] == ')') { ++i; break; }
            fail(line, m.def.col, "Expected ',' or ')' in #define " + name);
        }
    }

    m.body = trim(rest.substr(i));
    macros[name] = std::move(m);
}

std::string Preprocessor::expand_condition(const std::string& expr, int line, int col) const
{
    PPSource out;
    size_t seg = 0;
    size_t i = 0;
    auto flush = [&](size_t end) {
        if (end <= seg) return;
        PPSource part;
        part.text = expr.substr(seg, end - seg);
        part.origin.assign(part.text.size(), SrcLoc{file, line, col + (int)seg, 1});
        append(out, expand(part, {}, 0, nullptr), nullptr);
    };

    while (i < expr.size())
    {
        if (ident_start(expr[i]))
        {
            size_t j = i;
            std::string word;
            read_ident(expr, j, word);
            if (word == "defined")
            {
                flush(i);
                size_t k = j;
                while (k < expr.size() && isspace((unsigned char)expr[k])) ++k;
                bool paren = false;
                if (k < expr.size() && expr[k] == '(') { paren = true; ++k; }
                while (k < expr.size() && isspace((unsigned char)expr[k])) ++k;
                std::string name;
                if (read_ident(expr, k, name) && paren)
                {
                    while (k < expr.size() && isspace((unsigned char)expr[k])) ++k;
                    if (k < expr.size() && expr[k] == ')') ++k;
                }
                push_text(out, expr.substr(i, k - i), SrcLoc{file, line, col + (int)i, 1}, nullptr);
                i = k;
                seg = i;
                continue;
            }
            i = j;
            continue;
        }
        ++i;
    }
    flush(expr.size());
    return out.text;
}

void Preprocessor::handle_directive(const std::string& dir, int line, int col, bool active,
                                    std::vector<IfFrame>& conds)
{
    const std::string d = strip_comments(dir);

    size_t i = 1; // '#'
    while (i < d.size() && (d[i] == ' ' || d[i] == '\t' || d[i] == '\r' || d[i] == '\n')) ++i;

    std::string cmd;
    if (!read_ident(d, i, cmd))
        fail(line, col + (int)i, "Expected directive name after '#'");
    const std::string rest = trim(d.substr(i));
    const int rest_col = col + (int)i;

    if (cmd == "define" || cmd == "undef")
    {
        if (!active) return;
        if (cmd == "define")
        {
            parse_define(rest, line, rest_col);
        }
        else
        {
            size_t p = 0;
            std::string name;
            if (!read_ident(rest, p, name))
                fail(line, rest_col, "#undef needs a macro name");
            macros.erase(name);
        }
        return;
    }

    if (cmd == "ifdef" || cmd == "ifndef" || cmd == "if")
    {
        bool cond = false;
        if (cmd == "if")
        {
            auto defined = [this](const std::string& n) { return is_defined(n); };
            cond = eval_if(expand_condition(rest, line, rest_col), file, line, rest_col, defined) != 0;
        }
        else
        {
            size_t p = 0;
            std::string name;
            if (!read_ident(rest, p, name))
                fail(line, rest_col, "#" + cmd + " needs a macro name");
            if (!trim(rest.substr(p)).empty())
                fail(line, rest_col, "Unexpected text after #" + cmd);
            cond = is_defined(name);
            if (cmd == "ifndef") cond = !cond;
        }

        IfFrame f;
        f.parent_active = active;
        f.active = active && cond;
        f.taken = f.active;
        conds.push_back(f);
        return;
    }

    if (cmd == "elif")
    {
        if (conds.empty()) fail(line, col, "#elif without #if");
        auto defined = [this](const std::string& n) { return is_defined(n); };
        const bool cond = eval_if(expand_condition(rest, line, rest_col), file, line, rest_col, defined) != 0;
        IfFrame& f = conds.back();
        f.active = f.parent_active && !f.taken && cond;
        f.taken = f.taken || f.active;
        return;
    }

    if (cmd == "else")
    {
        if (conds.empty()) fail(line, col, "#else without #if");
        IfFrame& f = conds.back();
        f.active = f.parent_active && !f.taken;
        f.taken = true;
        return;
    }

    if (cmd == "endif")
    {
        if (conds.empty()) fail(line, col, "#endif without #if");
        conds.pop_back();
        return;
    }

    if (cmd == "error")
    {
        if (active) fail(line, col, rest.empty() ? "#error" : "#error " + rest);
        return;
    }

    fail(line, col, "Unknown preprocessor directive: #" + cmd);
}

PPSource Preprocessor::process(const std::string& src, int file_id)
{
    return run_file(src, file_id, {}, false);
}

PPSource Preprocessor::process_root(const std::string& src, int file_id,
                                    const std::filesystem::path& root_path,
                                    const std::filesystem::path& exec_dir)
{
    namespace fs = std::filesystem;
    exe_dir = exec_dir;

    std::error_code ec;
    fs::path canon = fs::canonical(root_path, ec);
    const std::string self = path_to_utf8(ec ? root_path.lexically_normal() : canon);

    visited_modules.insert(self);
    PPSource out = run_file(src, file_id, root_path.parent_path(), true);
    module_cache[self] = {out, file_id};
    return out;
}

PPSource Preprocessor::process_module(const std::filesystem::path& path, int& out_fid)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path canon_path = fs::canonical(path, ec);
    const std::string canonical = path_to_utf8(ec ? path.lexically_normal() : canon_path);

    auto it = module_cache.find(canonical);
    if (it != module_cache.end())
    {
        out_fid = it->second.fid;
        return it->second.src;
    }

    // Reached via a `use` that was produced by a macro (not visible statically).
    std::ifstream stream(canon_path);
    std::stringstream buffer;
    buffer << stream.rdbuf();
    const std::string text = buffer.str();
    const int fid = add_source(canonical, text);

    visited_modules.insert(canonical);
    PPSource out = run_file(text, fid, canon_path.parent_path(), true);
    module_cache[canonical] = {out, fid};
    out_fid = fid;
    return out;
}

PPSource Preprocessor::run_file(const std::string& src, int file_id,
                                const std::filesystem::path& base_dir, bool follow_uses)
{
    if (file_id < 0) file_id = file;
    file = file_id;

    struct PhysLine { std::string text; bool has_nl; };
    std::vector<PhysLine> plines;
    size_t p = 0;
    while (p < src.size())
    {
        const size_t nl = src.find('\n', p);
        if (nl == std::string::npos) { plines.push_back({src.substr(p), false}); break; }
        plines.push_back({src.substr(p, nl - p), true});
        p = nl + 1;
    }

    std::vector<IfFrame> conds;
    PPSource result;
    PPSource stage;
    std::vector<std::string> imports_to_load;

    bool in_block = false;
    int last_line = 1;

    auto flush_stage = [&]()
    {
        if (stage.text.empty()) return;
        file = file_id;
        PPSource ex = expand(stage, {}, 0, nullptr);
        append(result, ex, nullptr);
        stage = {};
    };

    for (size_t li = 0; li < plines.size(); ++li)
    {
        const int line = (int)li + 1;
        const std::string text = plines[li].text;
        const bool has_nl = plines[li].has_nl;

        // A UTF-8 BOM at the very start must not hide a directive on line 1.
        size_t bom = 0;
        if (line == 1 && text.size() >= 3 &&
            (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
            bom = 3;

        int hash = directive_hash(text.substr(bom), in_block);
        if (hash >= 0) hash += (int)bom;
        const bool active = conds.empty() || conds.back().active;

        if (hash >= 0)
        {
            file = file_id;
            std::string part;
            std::string logical_part;
            bool more = split_continuation(text.substr((size_t)hash), logical_part);
            std::string logical = logical_part;
            size_t consumed = 1;

            while (more && li + 1 < plines.size())
            {
                ++li;
                ++consumed;
                const std::string& ntext = plines[li].text;
                directive_hash(ntext, in_block); // keep block-comment state in sync
                logical += '\n';
                more = split_continuation(ntext, logical_part);
                logical += logical_part;
            }

            // Expand code seen so far with the macro state before this directive,
            // so subsequent #define/#undef/#if apply strictly in source order.
            flush_stage();
            handle_directive(logical, line, hash + 1, active, conds);

            // Keep original physical line numbers of subsequent code.
            for (size_t k = 0; k < consumed; ++k)
                push(stage, '\n', {file_id, line + (int)k, 1, 1}, nullptr);

            last_line = (int)(line + consumed - 1);
            continue;
        }

        if (active)
        {
            for (size_t k = 0; k < text.size(); ++k)
                push(stage, text[k], {file_id, line, (int)k + 1, 1}, nullptr);
            if (has_nl) push(stage, '\n', {file_id, line, (int)text.size() + 1, 1}, nullptr);

            if (follow_uses)
            {
                const auto uses = line_file_uses(text, base_dir, exe_dir);
                for (const auto& canon : uses)
                {
                    if (visited_modules.contains(canon)) continue;
                    visited_modules.insert(canon);
                    imports_to_load.push_back(canon);
                }
            }
        }
        else if (has_nl)
        {
            push(stage, '\n', {file_id, line, 1, 1}, nullptr);
        }

        last_line = line;

        if (!imports_to_load.empty())
        {
            flush_stage();
            for (const auto& canon : imports_to_load)
            {
                namespace fs = std::filesystem;
                const fs::path mpath = utf8_to_path(canon);
                std::ifstream stream(mpath);
                std::stringstream buffer;
                buffer << stream.rdbuf();
                const std::string mtext = buffer.str();
                const int mfid = add_source(canon, mtext);

                PPSource mout = run_file(mtext, mfid, mpath.parent_path(), true);
                module_cache[canon] = {mout, mfid};
            }
            imports_to_load.clear();
            file = file_id;
        }
    }

    flush_stage();
    file = file_id;

    if (!conds.empty())
        fail(last_line, 1, "Unterminated conditional directive (missing #endif)");

    return result;
}

PPSource Preprocessor::substitute(const Macro& m, const std::vector<PPSource>& args,
                                  const std::vector<PPSource>& raw_args, const SrcLoc& call) const
{
    PPSource out;
    auto idx_of = [&](const std::string& n) -> int {
        for (size_t k = 0; k < m.params.size(); ++k)
            if (m.params[k] == n) return (int)k;
        if (m.variadic && n == m.va_name) return (int)m.params.size();
        return -1;
    };

    size_t i = 0;
    while (i < m.body.size())
    {
        if (m.body[i] == '#' && i + 1 < m.body.size())
        {
            if (m.body[i + 1] == '#') // token paste
            {
                while (!out.text.empty() && isspace((unsigned char)out.text.back()))
                {
                    out.text.pop_back();
                    out.origin.pop_back();
                }
                i += 2;
                while (i < m.body.size() && isspace((unsigned char)m.body[i])) ++i;
                continue;
            }

            size_t t = i + 1;
            std::string pname;
            if (read_ident(m.body, t, pname))
            {
                const int idx = idx_of(pname);
                if (idx >= 0) // stringify: raw (unexpanded) argument
                {
                    push_text(out, quote_string(raw_args[idx].text), call, nullptr);
                    i = t;
                    continue;
                }
            }
        }

        if (ident_start(m.body[i]))
        {
            size_t t = i;
            std::string name;
            read_ident(m.body, t, name);
            const int idx = idx_of(name);
            if (idx >= 0)
            {
                append(out, args[idx], nullptr);
                i = t;
                continue;
            }
            push_text(out, name, call, nullptr);
            i = t;
            continue;
        }

        push(out, m.body[i], call, nullptr);
        ++i;
    }
    return out;
}

PPSource Preprocessor::expand(const PPSource& in, const std::unordered_set<std::string>& disabled,
                              int depth, const SrcLoc* force) const
{
    if (depth > 64)
        throw FabError("Macro expansion is too deep (recursive macros?)",
                       force ? *force : at(in, 0, file));

    PPSource out;
    out.text.reserve(in.text.size());
    out.origin.reserve(in.text.size());

    const size_t n = in.text.size();
    auto here = [&](size_t idx) { return at(in, idx, file); };
    auto bad = [&](size_t idx, const std::string& msg) { throw FabError(msg, here(idx)); };

    size_t i = 0;
    while (i < n)
    {
        const char c = in.text[i];

        if (c == '/' && i + 1 < n && (in.text[i + 1] == '/' || in.text[i + 1] == '*'))
        {
            copy_comment(in, i, out, force, file);
            continue;
        }
        if (c == '"' || c == '\'' || (c == '$' && i + 1 < n && in.text[i + 1] == '"'))
        {
            copy_literal(in, i, out, force, file);
            continue;
        }

        if (ident_start(c))
        {
            size_t j = i;
            std::string name;
            read_ident(in.text, j, name);
            const SrcLoc call = here(i);

            if (name == "__LINE__")
            {
                push_text(out, std::to_string(call.line), call, force);
                i = j;
                continue;
            }
            if (name == "__FILE__")
            {
                const std::string path = (file >= 0 && file < (int)g_sources.size())
                                             ? g_sources[file].path : "";
                push_text(out, quote_string(path), call, force);
                i = j;
                continue;
            }

            auto it = macros.find(name);
            if (it == macros.end() || disabled.contains(name))
            {
                push_text(out, in.text.substr(i, j - i), call, force);
                i = j;
                continue;
            }

            const Macro& m = it->second;
            std::unordered_set<std::string> dis2 = disabled;
            dis2.insert(name);

            if (!m.function_like)
            {
                PPSource body;
                body.text = m.body;
                body.origin.assign(m.body.size(), call);
                append(out, expand(body, dis2, depth + 1, &call), force);
                i = j;
                continue;
            }

            size_t k = j;
            while (k < n && isspace((unsigned char)in.text[k])) ++k;
            if (k >= n || in.text[k] != '(')
            {
                push_text(out, name, call, force);
                i = j;
                continue;
            }

            // Split arguments on top-level commas only. Brackets ([...] lists,
            // {...} dicts/sets) and parentheses nest, as do generic type
            // argument lists like dict<string, int> (the only generic types).
            auto template_lt = [&](size_t idx) -> bool {
                size_t b = idx;
                while (b > 0 && ident_char(in.text[b - 1])) --b;
                const std::string word = in.text.substr(b, idx - b);
                if (word != "list" && word != "dict" && word != "set") return false;
                // 'set' is also a valid variable name, so only treat '<' as a
                // template opener when a matching '>' closes it in this call.
                int depth = 0;
                for (size_t q = idx + 1; q < n; ++q)
                {
                    const char c = in.text[q];
                    if (c == '"' || c == '\'' || (c == '$' && q + 1 < n && in.text[q + 1] == '"'))
                    {
                        if (c == '$') ++q;
                        const char quote = in.text[q++];
                        while (q < n)
                        {
                            if (in.text[q] == '\\') { q += 2; continue; }
                            if (in.text[q] == quote) break;
                            ++q;
                        }
                        continue; // loop's ++q steps past the closing quote
                    }
                    if (c == '(' || c == '[' || c == '{' || c == '<') ++depth;
                    else if (c == ')' || c == ']' || c == '}' || c == ';')
                    {
                        if (depth == 0) return false;
                        --depth;
                    }
                    else if (c == '>')
                    {
                        if (depth == 0) return true;
                        --depth;
                    }
                }
                return false;
            };

            std::vector<PPSource> args;
            PPSource cur;
            std::vector<char> open{'('}; // the invocation's own '('
            size_t p = k + 1;
            bool closed = false;
            while (p < n)
            {
                const char ch = in.text[p];
                if (ch == '/' && p + 1 < n && (in.text[p + 1] == '/' || in.text[p + 1] == '*'))
                {
                    copy_comment(in, p, cur, nullptr, file);
                    continue;
                }
                if (ch == '"' || ch == '\'' || (ch == '$' && p + 1 < n && in.text[p + 1] == '"'))
                {
                    copy_literal(in, p, cur, nullptr, file);
                    continue;
                }
                if (ch == '(' || ch == '[' || ch == '{') open.push_back(ch);
                else if (ch == '<' && template_lt(p)) open.push_back('<');
                else if (ch == '>' && !open.empty() && open.back() == '<') open.pop_back();
                else if (ch == ')' || ch == ']' || ch == '}')
                {
                    const char want = ch == ')' ? '(' : (ch == ']' ? '[' : '{');
                    if (open.empty() || open.back() != want)
                        bad(j, "Mismatched '" + std::string(1, ch) +
                                   "' in invocation of macro '" + name + "'");
                    open.pop_back();
                    if (open.empty()) { closed = true; break; }
                }
                if (ch == ',' && open.size() == 1)
                {
                    trim_source(cur);
                    args.push_back(std::move(cur));
                    cur = {};
                    ++p;
                    continue;
                }
                push(cur, ch, here(p), nullptr);
                ++p;
            }
            if (!closed) bad(j, "Unclosed invocation of macro '" + name + "'");

            trim_source(cur);
            args.push_back(std::move(cur));
            if (m.params.empty() && args.size() == 1 && trim(args[0].text).empty()) args.clear();
            if (m.variadic)
            {
                if (args.size() < m.params.size())
                    bad(j, "Macro '" + name + "' expects at least " +
                               std::to_string(m.params.size()) + " argument(s), got " +
                               std::to_string(args.size()));
            }
            else if (args.size() != m.params.size())
                bad(j, "Macro '" + name + "' expects " + std::to_string(m.params.size()) +
                           " argument(s), got " + std::to_string(args.size()));

            auto join_va = [&](const std::vector<PPSource>& v) -> PPSource {
                PPSource va;
                for (size_t q = m.params.size(); q < v.size(); ++q)
                {
                    if (q > m.params.size()) push_text(va, ", ", here(j), nullptr);
                    append(va, v[q], nullptr);
                }
                return va;
            };

            std::vector<PPSource> raw_args = args;
            if (m.variadic)
            {
                raw_args.push_back(join_va(raw_args));
                args.push_back(join_va(args));
            }
            for (auto& a : args) a = expand(a, disabled, depth + 1, nullptr);
            const PPSource body = substitute(m, args, raw_args, call);
            append(out, expand(body, dis2, depth + 1, &call), force);
            i = p + 1;
            continue;
        }

        push(out, c, here(i), force);
        ++i;
    }
    return out;
}

void Preprocessor::remap(std::vector<Token>& tokens, const PPSource& src) const
{
    if (src.origin.size() != src.text.size()) return;

    for (auto& t : tokens)
    {
        if (!t.loc.valid()) continue;

        size_t off = 0;
        for (int l = 1; l < t.loc.line; ++l)
        {
            const size_t nl = src.text.find('\n', off);
            if (nl == std::string::npos) { off = src.text.size(); break; }
            off = nl + 1;
        }
        off += (size_t)std::max(0, t.loc.col - 1);
        if (off >= src.origin.size()) continue;

        SrcLoc o = src.origin[off];
        o.len = std::max(1, t.loc.len);
        t.loc = o;
    }
}
