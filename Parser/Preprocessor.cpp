//
// Preprocessor for FAB#: #define/#undef, conditional compilation and macro expansion.
//

#include "Preprocessor.h"

#include "Token.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <functional>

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

    // Comments in a directive line are not part of the directive. Replacing them
    // with a space keeps tokens separated ("a/**/b" -> "a b").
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
                continue;
            }
            if (!in_str && !in_ch && c == '/' && i + 1 < s.size())
            {
                if (s[i + 1] == '/') break;
                if (s[i + 1] == '*') { in_block = true; ++i; r += ' '; continue; }
            }
            if (c == '"' && !in_ch) in_str = !in_str;
            else if (c == '\'' && !in_str) in_ch = !in_ch;
            r += c;
        }
        return r;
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
            bool eat(char c)
            {
                ws();
                if (i < s.size() && s[i] == c) { ++i; return true; }
                return false;
            }
            long long expr()
            {
                long long v = and_expr();
                while (true)
                {
                    size_t save = i;
                    if (!eat('|')) break;
                    if (i >= s.size() || s[i] != '|') { i = save; break; }
                    ++i;
                    const long long r = and_expr();
                    v = (v || r) ? 1 : 0;
                }
                return v;
            }
            long long and_expr()
            {
                long long v = unary();
                while (true)
                {
                    size_t save = i;
                    if (!eat('&')) break;
                    if (i >= s.size() || s[i] != '&') { i = save; break; }
                    ++i;
                    const long long r = unary();
                    v = (v && r) ? 1 : 0;
                }
                return v;
            }
            long long unary()
            {
                ws();
                if (i < s.size() && s[i] == '!') { ++i; return unary() ? 0 : 1; }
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
                    return defined(word) ? 1 : 0;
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

            std::string p;
            if (!read_ident(rest, i, p))
                fail(line, m.def.col, "Bad parameter in #define " + name);
            for (const auto& q : m.params)
                if (q == p) fail(line, m.def.col, "Duplicate macro parameter '" + p + "'");
            m.params.push_back(p);

            while (i < rest.size() && isspace((unsigned char)rest[i])) ++i;
            if (i < rest.size() && rest[i] == ',') { ++i; continue; }
            if (i < rest.size() && rest[i] == ')') { ++i; break; }
            fail(line, m.def.col, "Expected ',' or ')' in #define " + name);
        }
    }

    m.body = trim(rest.substr(i));
    macros[name] = std::move(m);
}

void Preprocessor::handle_directive(const std::string& dir, int line, int col, bool active)
{
    const std::string d = strip_comments(dir);

    size_t i = 1; // '#'
    while (i < d.size() && (d[i] == ' ' || d[i] == '\t')) ++i;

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
            cond = eval_if(rest, file, line, rest_col, defined) != 0;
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
        const bool cond = eval_if(rest, file, line, rest_col, defined) != 0;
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
    if (file_id >= 0) file = file_id;

    PPSource stage;
    size_t pos = 0;
    int line = 1;
    int last_line = 1;
    bool in_block = false;

    while (pos < src.size())
    {
        const size_t nl = src.find('\n', pos);
        const bool has_nl = nl != std::string::npos;
        const size_t end = has_nl ? nl + 1 : src.size();
        const std::string raw = src.substr(pos, end - pos);
        std::string text = has_nl ? raw.substr(0, raw.size() - 1) : raw;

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
            handle_directive(text.substr((size_t)hash), line, hash + 1, active);
            if (has_nl) push(stage, '\n', {file, line, 1, 1}, nullptr);
        }
        else if (active)
        {
            for (size_t k = 0; k < raw.size(); ++k)
                push(stage, raw[k], {file, line, (int)k + 1, 1}, nullptr);
        }
        else if (has_nl)
        {
            push(stage, '\n', {file, line, 1, 1}, nullptr);
        }

        last_line = line;
        if (!has_nl) break;
        pos = end;
        ++line;
    }

    if (!conds.empty())
        fail(last_line, 1, "Unterminated conditional directive (missing #endif)");

    return expand(stage, {}, 0, nullptr);
}

PPSource Preprocessor::substitute(const Macro& m, const std::vector<PPSource>& args,
                                  const SrcLoc& call) const
{
    PPSource out;
    auto idx_of = [&](const std::string& n) -> int {
        for (size_t k = 0; k < m.params.size(); ++k)
            if (m.params[k] == n) return (int)k;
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
                    push_text(out, quote_string(args[idx].text), call, nullptr);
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

            std::vector<PPSource> args;
            PPSource cur;
            int par = 1;
            size_t p = k + 1;
            while (p < n && par > 0)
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
                if (ch == '(') ++par;
                else if (ch == ')')
                {
                    --par;
                    if (par == 0) break;
                }
                if (ch == ',' && par == 1)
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
            if (par != 0) bad(j, "Unclosed invocation of macro '" + name + "'");

            trim_source(cur);
            args.push_back(std::move(cur));
            if (m.params.empty() && args.size() == 1 && trim(args[0].text).empty()) args.clear();
            if (args.size() != m.params.size())
                bad(j, "Macro '" + name + "' expects " + std::to_string(m.params.size()) +
                           " argument(s), got " + std::to_string(args.size()));

            for (auto& a : args) a = expand(a, disabled, depth + 1, nullptr);
            const PPSource body = substitute(m, args, call);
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
