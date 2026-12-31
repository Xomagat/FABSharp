//
// Created by Xomagat on 07.08.2026.
//

#include "Parser.h"
#include "Lexer.h"
#include "PathUtils.h"

#include <cctype>

// funcs
static void span_to_prev(SrcLoc& l, const std::vector<Token>& t, int pos)
{
    if (pos <= 0) return;
    auto& e = t[pos - 1].loc;
    if (e.line == l.line && e.col + e.len > l.col) l.len = e.col + e.len - l.col;
}

static bool is_member_name(token_type t)
{
    return t == token_type::WORDS || t == token_type::TYPES
        || t == token_type::WRITE || t == token_type::WRITELN || t == token_type::INPUT_IN;
}

Parser::Parser(std::vector<Token> tokens, std::filesystem::path base_dir, std::filesystem::path exe_dir,
               std::vector<std::string> manifests, Preprocessor* pp)
{
    eof = Token(token_type::eof, "");

    this->tokens = tokens;

    this->manifests = std::move(manifests);
    this->pp = pp;

    if (!tokens.empty()) { eof.loc = tokens.back().loc; eof.loc.col += eof.loc.len; eof.loc.len = 1; }

    size = tokens.size();

    this->base_dir = base_dir;
    this->exe_dir  = exe_dir;

    pos = 0;
}

std::vector<std::unique_ptr<Statement>> Parser::parse()
{
    for (int i = 0; i + 1 < size; ++i)
    {
        int k = (tokens[i].get_type() == token_type::ABSTRACT) ? i + 1 : i;
        if (k >= size) break;
        auto t = tokens[k].get_type();
        if ((t == token_type::CLASS || t == token_type::STRUCT)
            && k + 1 < size && tokens[k + 1].get_type() == token_type::WORDS
            && (k + 2 >= size || tokens[k + 2].get_type() != token_type::LT))
        {
            class_names.insert(tokens[k + 1].get_text());
            if (t == token_type::STRUCT) struct_names.insert(tokens[k + 1].get_text());
        }
        else if (t == token_type::INTERFACE
            && k + 1 < size && tokens[k + 1].get_type() == token_type::WORDS
            && (k + 2 >= size || tokens[k + 2].get_type() != token_type::LT))
        {
            interface_names.insert(tokens[k + 1].get_text());
        }
    }

    std::vector<std::unique_ptr<Statement>> result;

    if (!loaded_libs.contains("@types"))
    {
        for (auto& e : std::filesystem::directory_iterator(exe_dir / "lib" / "types"))
            if (e.path().extension() == ".manifest")
                load_stdlib_manifest(e.path());
        loaded_libs.insert("@types");
    }

    int depth = 0;
    std::vector<std::string> names;
    std::vector<std::pair<int, size_t>> opened;

    for (int i = 0; i + 1 < size; ++i)
    {
        auto t = tokens[i].get_type();
        int k = (t == token_type::ABSTRACT) ? i + 1 : i;
        auto kt = (k < size) ? tokens[k].get_type() : token_type::eof;

        if (t == token_type::NAMESPACE && tokens[i + 1].get_type() == token_type::WORDS
            && (i == 0 || tokens[i - 1].get_type() != token_type::USE))
        {
            size_t cnt = 0; int j = i + 1;
            while (j < size && tokens[j].get_type() == token_type::WORDS)
            {
                names.push_back(tokens[j].get_text()); ++cnt;

                std::string path;
                for (auto& n : names) path += (path.empty() ? "" : "::") + n;
                namespace_names.insert(path);

                if (j + 1 < size && tokens[j + 1].get_type() == token_type::SCOPE) j += 2;
                else { ++j; break; }
            }
            opened.push_back({depth + 1, cnt});
            i = j - 1;
        }
        else if ((kt == token_type::CLASS || kt == token_type::STRUCT || kt == token_type::ENUM)
                 && k + 1 < size && tokens[k + 1].get_type() == token_type::WORDS)
        {
            std::string q;
            for (auto& n : names) q += n + "::";
            if (kt == token_type::ENUM) { enum_names.insert(q + tokens[k + 1].get_text()); continue; }
            if (kt == token_type::INTERFACE)
            {
                if (k + 2 >= size || tokens[k + 2].get_type() != token_type::LT)
                    interface_names.insert(q + tokens[k + 1].get_text());
                continue;
            }
            if (k + 2 >= size || tokens[k + 2].get_type() != token_type::LT)
            {
                class_names.insert(q + tokens[k + 1].get_text());
                if (kt == token_type::STRUCT) struct_names.insert(q + tokens[k + 1].get_text());
            }
        }
        else if (t == token_type::LBRACKET) ++depth;
        else if (t == token_type::RBRACKET)
        {
            if (!opened.empty() && opened.back().first == depth)
            {
                names.resize(names.size() - opened.back().second);
                opened.pop_back();
            }
            --depth;
        }
        else if ((kt == token_type::CLASS || kt == token_type::STRUCT)
                 && k + 1 < size && tokens[k + 1].get_type() == token_type::WORDS)
        {
            std::string q;
            for (auto& n : names) q += n + "::";
            class_names.insert(q + tokens[k + 1].get_text());
            if (kt == token_type::STRUCT) struct_names.insert(q + tokens[k + 1].get_text());
        }
    }

    while (!match(token_type::eof)) parse_top(result);

    if (!template_instantiations.empty())
    {
        std::vector<std::unique_ptr<Statement>> all;
        for (auto& s : template_instantiations) all.push_back(std::move(s));
        for (auto& s : result) all.push_back(std::move(s));
        return all;
    }
    return result;
}

std::unique_ptr<Statement> Parser::statement()
{
    SrcLoc l = here();
    auto s = statement_impl();
    if (s) { span_to_prev(l, tokens, pos); if (!s->loc.valid()) s->loc = l; }
    return s;
}

std::unique_ptr<Statement> Parser::statement_impl()
{
    switch (get(0).get_type())
    {
        case token_type::USE: {
            consume(token_type::USE);

            if (match(token_type::NAMESPACE))
            {
                std::string n = chain_text(0, chain_len(0)); pos += chain_len(0);
                std::string full = resolve(namespace_names, n);
                if (full.empty()) throw std::runtime_error("Unknown namespace '" + n + "'!");
                usings.push_back(full);
                if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
                return std::make_unique<UsingNamespaceStatement>(full);
            }

            if (get(0).get_type() == token_type::WORDS)
            {
                std::string name = consume(token_type::WORDS).get_text();

                if (!loaded_libs.contains(name))
                {
                    std::filesystem::path manifest;

                    for (const auto& m : manifests)
                    {
                        std::filesystem::path p = utf8_to_path(m);
                        const std::string ms = path_to_utf8(p.stem());
                        const std::string mf = path_to_utf8(p.filename());
                        const std::string mp = path_to_utf8(p);
                        if (ms == name || mf == name || mp == name || m == name)
                        {
                            manifest = p;
                            break;
                        }
                    }

                    if (manifest.empty())
                    {
                        auto p = exe_dir / "lib" / (name + ".manifest");
                        manifest = p;
                    }

                    load_stdlib_manifest(manifest);
                    loaded_libs.insert(name);
                }

                if (!match(token_type::SEMI))
                    throw std::runtime_error("You miss the ;");

                return nullptr;
            }
            else if (get(0).get_type() == token_type::TEXT)
            {
                std::filesystem::path rel = utf8_to_path(consume(token_type::TEXT).get_text());

                std::filesystem::path found;
                for (auto& dir : {base_dir, exe_dir})
                {
                    auto p = dir / rel;
                    std::error_code ec;
                    if (std::filesystem::exists(p, ec) && !ec) { found = p; break; }
                }
                if (found.empty())
                    throw std::runtime_error("Module '" + path_to_utf8(rel) + "' not found (looked in '"
                                             + path_to_utf8(base_dir) + "' and '" + path_to_utf8(exe_dir) + "')!");

                std::error_code ec;
                auto canon = std::filesystem::canonical(found, ec);
                std::filesystem::path full_path = ec ? found.lexically_normal() : canon;
                std::string path = path_to_utf8(full_path);

                if (!loaded_fab_modules.contains(path))
                {
                    auto module_statements = load_fab_module(full_path);
                    pending_imports.push_back(std::make_unique<FileScopeStatement>(path));
                    for (auto& s : module_statements)
                        pending_imports.push_back(std::move(s));
                    pending_imports.push_back(std::make_unique<FileScopeStatement>(file_id));
                }

                if (!match(token_type::SEMI))
                    throw std::runtime_error("You miss the ;");

                return nullptr;
            }
        }
        case token_type::WRITE: {
            consume(token_type::WRITE);
            std::unique_ptr<Expression> expr = expression();
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<WriteStatement>(std::move(expr));
        }
        case token_type::WRITELN: {
            consume(token_type::WRITELN);
            std::unique_ptr<Expression> expr;
            if (get(0).get_type() != token_type::SEMI)
                expr = expression();
            else
                expr = std::make_unique<ValueExpression>("");
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<WritelnStatement>(std::move(expr));
        }
        case token_type::INPUT_IN: {
            consume(token_type::INPUT_IN);
            std::string name;
            if (get(0).get_type() == token_type::TYPES || get(0).get_type() == token_type::UN)
            {
                std::string type = parse_type();
                name = consume(token_type::WORDS).get_text();
                if (!match(token_type::SEMI))
                    throw std::runtime_error("You miss the ;");
                return std::make_unique<InputInStatement>(type, name);
            }
            name = consume(token_type::WORDS).get_text();
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<InputInStatement>(name);
        }
        case token_type::IF: {
            consume(token_type::IF);
            return if_else();
        }
        case token_type::WHILE: {
            consume(token_type::WHILE);
            return while_statement();
        }
        case token_type::DO: {
            consume(token_type::DO);
            return do_while_statement();
        }
        case token_type::FOR: {
            consume(token_type::FOR);
            return for_statement();
        }
        case token_type::BREAK: {
            consume(token_type::BREAK);
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<BreakStatement>();
        }
        case token_type::CONTINUE: {
            consume(token_type::CONTINUE);
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<ContinueStatement>();
        }
        case token_type::RETURN: {
            consume(token_type::RETURN);
            std::unique_ptr<Expression> expr = nullptr;
            if (get(0).get_type() != token_type::SEMI)
                expr = expression();
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<ReturnStatement>(std::move(expr));
        }
        case token_type::DEFINE: {
            size_t stmt_begin = (size_t)pos;
            consume(token_type::DEFINE);
            return define_function(true, stmt_begin);
        }
        case token_type::NATIVE: {
            return native_define();
        }
        case token_type::ABSTRACT: {
            size_t stmt_begin = (size_t)pos;
            consume(token_type::ABSTRACT);
            if (get(0).get_type() == token_type::CLASS)
            {
                consume(token_type::CLASS);
                return class_definition(false, stmt_begin, true);
            }
            throw FabError("'abstract' must be followed by 'class'", here());
        }
        case token_type::CLASS: {
            size_t stmt_begin = (size_t)pos;
            consume(token_type::CLASS);
            return class_definition(false, stmt_begin);
        }
        case token_type::STRUCT: {
            size_t stmt_begin = (size_t)pos;
            consume(token_type::STRUCT);
            return class_definition(true, stmt_begin);
        }
        case token_type::INTERFACE: {
            size_t stmt_begin = (size_t)pos;
            consume(token_type::INTERFACE);
            return interface_definition(stmt_begin);
        }
        case token_type::DELETE_KW: {
            consume(token_type::DELETE_KW);
            std::vector<std::string> dects;
            while (get(0).get_type() != token_type::SEMI)
            {
                std::string name = consume(token_type::WORDS).get_text();
                match(token_type::COMMA);
                dects.push_back(name);
            }
            if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
            return std::make_unique<DeleteStatement>(dects);
        }
        case token_type::THROW: {
            consume(token_type::THROW);
            std::unique_ptr<Expression> expr = expression();
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<ThrowStatement>(std::move(expr));
        }
        case token_type::TRY: {
            consume(token_type::TRY);
            return try_statement();
        }
        case token_type::AWAIT: {
            consume(token_type::AWAIT);
            auto e = unary();
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<AwaitStatement>(std::move(e));
        }
        case token_type::ENUM: {
            consume(token_type::ENUM);
            return enum_definition();
        }
        case token_type::SWITCH: {
            consume(token_type::SWITCH);
            return switch_statement();
        }

        case token_type::INC:
        case token_type::DEC: {
            auto e = expression();
            if (!match(token_type::SEMI))
                throw std::runtime_error("You miss the ;");
            return std::make_unique<FunctionStatement>(std::move(e));
        }

        case token_type::MULT:
        case token_type::AMP:
        case token_type::LPARENT: {
            auto e = expression();
            if (match(token_type::EQ))
            {
                auto v = expression();
                if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
                if (dynamic_cast<FieldExpression*>(e.get()))
                    return std::make_unique<FieldAssignStatement>(std::move(e), std::move(v));
                if (dynamic_cast<IndexExpression*>(e.get()))
                    return std::make_unique<IndexAssignStatement>(std::move(e), std::move(v));
                return std::make_unique<LValueAssignStatement>(std::move(e), std::move(v));
            }
            if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
            return std::make_unique<FunctionStatement>(std::move(e));
        }
        case token_type::WORDS: {
            int len = chain_len(0);
            if (get(len).get_type() == token_type::INC || get(len).get_type() == token_type::DEC)
            {
                auto e = expression();
                if (!match(token_type::SEMI))
                    throw std::runtime_error("You miss the ;");
                return std::make_unique<FunctionStatement>(std::move(e));
            }
            if (at_decl()) return assigment_statement();

            if ((class_names.contains(get(0).get_text()) || is_lib_type(get(0).get_text()))
                    && get(1).get_type() == token_type::WORDS)
                return assigment_statement();

            if (class_names.contains(get(0).get_text()) && get(1).get_type() == token_type::WORDS)
                return assigment_statement();

            if (get(0).get_type() == token_type::WORDS && get(0).get_text() == "super"
                        && get(1).get_type() == token_type::LPARENT)
            {
                consume(token_type::WORDS); consume(token_type::LPARENT);
                auto s = std::make_unique<SuperCallStatement>();
                while (!match(token_type::RPARENT)) { s->add_arg(expression()); match(token_type::COMMA); }
                if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
                return s;
            }
            // asm("code", "constraints", args...);  (void statement, backward-compatible)
            if (get(0).get_text() == "asm" && get(1).get_type() == token_type::LPARENT)
            {
                consume(token_type::WORDS); consume(token_type::LPARENT);
                std::string code = consume(token_type::TEXT).get_text();
                std::string cons;
                if (match(token_type::COMMA)) cons = consume(token_type::TEXT).get_text();

                auto s = std::make_unique<AsmStatement>(code, cons);
                while (match(token_type::COMMA)) s->add_arg(expression());

                consume(token_type::RPARENT);
                if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
                return s;
            }

            // asm<type>(...) as a statement (result discarded)
            if (get(0).get_text() == "asm" && get(1).get_type() == token_type::LT)
            {
                auto e = expression();
                if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
                return std::make_unique<FunctionStatement>(std::move(e));
            }

            auto t1 = get(len).get_type();
            if (t1 == token_type::LPARENT || t1 == token_type::DOT
                || t1 == token_type::LSQUARE || t1 == token_type::ARROW)
            {
                auto e = expression();
                if (match(token_type::EQ))
                {
                    auto v = expression();
                    if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
                    if (dynamic_cast<FieldExpression*>(e.get()))
                        return std::make_unique<FieldAssignStatement>(std::move(e), std::move(v));
                    if (dynamic_cast<IndexExpression*>(e.get()))
                        return std::make_unique<IndexAssignStatement>(std::move(e), std::move(v));
                    return std::make_unique<LValueAssignStatement>(std::move(e), std::move(v));
                }
                if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
                return std::make_unique<FunctionStatement>(std::move(e));
            }
        }
        case token_type::UN:
        case token_type::TYPES:
        case token_type::CONST: {
            return assigment_statement();
        }
        default: {
            throw std::runtime_error("Unexpected token: " + tokens_string[get(0).get_type()]);
        }
    }
}

std::string Parser::parse_type()
{
    // Supports pointer/reference suffixes in type positions, e.g. int*, T&, const char*.
    // `&` is tokenized as AMP; consuming it here is safe because parse_type() is only
    // used where a type is expected.
    auto consume_type_suffixes = [&](std::string& out)
    {
        while (true)
        {
            if (match(token_type::MULT)) { out += "*"; continue; }
            if (match(token_type::AMP))  { out += "&"; continue; }
            break;
        }
    };

    if (get(0).get_type() == token_type::WORDS && active_tparams.contains(get(0).get_text()))
    {
        std::string t = consume(token_type::WORDS).get_text();
        consume_type_suffixes(t);
        return t;
    }

    if (get(0).get_type() == token_type::WORDS)
    {
        int len = chain_len(0);
        std::string text = chain_text(0, len);
        SrcLoc call_loc = here();

        // Template class / struct type: Box<int>, Pair<T, U>, ...
        if (get(len).get_type() == token_type::LT)
        {
            std::string tpl = resolve_class_template(text);
            if (!tpl.empty())
            {
                pos += len;
                consume(token_type::LT);
                std::vector<std::string> targs;
                while (true)
                {
                    targs.push_back(parse_type());
                    if (!match(token_type::COMMA)) break;
                }
                consume(token_type::GT);

                // Inside a template declaration, dependent arguments are
                // substituted when the enclosing template is instantiated.
                bool dependent = false;
                for (const auto& a : targs)
                    for (const auto& p : active_tparams)
                        if (a.find(p) != std::string::npos) dependent = true;
                std::string named = dependent ? tpl : instantiate_template(tpl, targs, call_loc);
                consume_type_suffixes(named);
                return named;
            }

            std::string itpl = resolve_iface_template(text);
            if (!itpl.empty())
            {
                pos += len;
                consume(token_type::LT);
                std::vector<std::string> targs;
                while (true)
                {
                    targs.push_back(parse_type());
                    if (!match(token_type::COMMA)) break;
                }
                consume(token_type::GT);

                bool dependent = false;
                for (const auto& a : targs)
                    for (const auto& p : active_tparams)
                        if (a.find(p) != std::string::npos) dependent = true;
                if (dependent)
                    throw FabError("Dependent interface type '" + text + "' is not supported", call_loc);
                std::string named = instantiate_template(itpl, targs, call_loc);
                consume_type_suffixes(named);
                return named;
            }
        }

        std::string named;
        if (std::string cls = resolve_class(text); !cls.empty()) named = cls;
        else if (std::string in = resolve_interface(text); !in.empty()) named = in;
        else if (std::string en = resolve_enum(text); !en.empty()) named = en;
        else if (std::string lt = resolve_lib_type(text); !lt.empty()) named = lt;
        else if (is_lib_type(text)) named = text;

        if (!named.empty())
        {
            pos += len;
            consume_type_suffixes(named);
            return named;
        }
    }

    std::string t;

    if (get(0).get_type() == token_type::UN)
        t += consume(token_type::UN).get_text();

    t += consume(token_type::TYPES).get_text();
    if (t == "long" && get(0).get_type() == token_type::TYPES && get(0).get_text() == "double")
    {
        consume(token_type::TYPES);
        t = "ldouble";
    }
    if (t == "list")
    {
        consume(token_type::LT);
        t += "<" + parse_type() + ">";
        consume(token_type::GT);
    }
    else if (t == "set")
    {
        consume(token_type::LT);
        t += "<" + parse_type() + ">";
        consume(token_type::GT);
    }
    else if (t == "dict")
    {
        consume(token_type::LT);
        std::string k = parse_type();
        consume(token_type::COMMA);
        std::string v = parse_type();
        consume(token_type::GT);

        t = "dict<" + k + "," + v + ">";
    }
    consume_type_suffixes(t);
    return t;
}

std::unique_ptr<Statement> Parser::declarators(const std::string& type, bool is_const,
                                               bool class_decl, bool no_semi)
{
    std::vector<std::unique_ptr<AssigementStatement>> decls;

    do
    {
        std::string name = consume(token_type::WORDS).get_text();
        std::unique_ptr<Expression> expr;

        if (is_const)
        {
            consume(token_type::EQ);
            expr = expression();
        }
        else if (match(token_type::EQ))
            expr = expression();
        else if (!class_decl)
            expr = std::make_unique<ValueExpression>(NullTag{});

        decls.push_back(std::make_unique<AssigementStatement>(type, name, std::move(expr), is_const));
    }
    while (match(token_type::COMMA));

    if (!match(token_type::SEMI) && !no_semi)
        throw std::runtime_error("You miss the ;");

    if (decls.size() == 1)
        return std::move(decls[0]);
    return std::make_unique<DeclListStatement>(std::move(decls));
}

std::unique_ptr<Statement> Parser::assigment_statement(bool no_semi)
{
    // type name = 33; or type name;
    Token current = get(0);

    bool decl = at_decl();

    if (current.get_type() == token_type::TYPES || current.get_type() == token_type::UN || decl)
    {
        std::string type = parse_type();
        return declarators(type, false, decl && !is_lib_type(type) && !is_enum(type), no_semi);
    }
    else if (current.get_type() == token_type::WORDS)
    {
        int len = chain_len(0);
        std::string name = chain_text(0, len);
        token_type nxt = get(len).get_type();

        if (nxt == token_type::EQ)
        {
            pos += len + 1;
            std::unique_ptr<Expression> expr = expression();
            if (!match(token_type::SEMI) && !no_semi)
                throw std::runtime_error("You miss the ;");
            return std::make_unique<AssigementStatement>("", name, std::move(expr));
        }

        static const std::unordered_map<token_type, char> compoundOps = {
            {token_type::PLUSEQ, '+'}, {token_type::MINUSEQ, '-'},
            {token_type::MULTEQ, '*'}, {token_type::DIVEQ, '/'},
            {token_type::MODEQ, '%'},
        };

        auto it = compoundOps.find(nxt);
        if (it != compoundOps.end())
        {
            pos += len + 1;
            std::unique_ptr<Expression> right = expression();
            auto binExpr = std::make_unique<BinExpression>(it->second,
                std::make_unique<VariableExpression>(name), std::move(right));
            if (!match(token_type::SEMI) && !no_semi)
                throw std::runtime_error("You miss the ;");
            return std::make_unique<AssigementStatement>("", name, std::move(binExpr));
        }
    }
    else if (current.get_type() == token_type::CONST &&
             (get(1).get_type() == token_type::TYPES || get(1).get_type() == token_type::UN
              || get(1).get_type() == token_type::WORDS))
    {
        consume(token_type::CONST);
        std::string type = parse_type();
        // `const T* p` / `const T& r` means a const pointee/referent, not a const slot.
        if (is_pointer(type) || is_reference(type)) type = "const " + type;
        std::string name = consume(token_type::WORDS).get_text();
        consume(token_type::EQ);
        std::unique_ptr<Expression> expr = expression();

        if (!match(token_type::SEMI) && !no_semi)
            throw std::runtime_error("You miss the ;");

        return std::make_unique<AssigementStatement>(type, name, std::move(expr), true);
    }

    throw std::runtime_error("Variable does have name or type!");
}

std::unique_ptr<Statement> Parser::if_else()
{
    std::unique_ptr<Expression> condition = expression();
    std::unique_ptr<Statement> if_statement = statement_or_block();
    std::unique_ptr<Statement> else_statement = nullptr;

    if (match(token_type::ELSE))
        else_statement = statement_or_block();

    return std::make_unique<IfStatement>(std::move(condition), std::move(if_statement), std::move(else_statement));
}

std::unique_ptr<Statement> Parser::while_statement()
{
    consume(token_type::LPARENT);
    std::unique_ptr<Expression> expr = expression();
    consume(token_type::RPARENT);
    std::unique_ptr<Statement> while_statement = statement_or_block();

    return std::make_unique<WhileStatement>(std::move(expr), std::move(while_statement));
}

std::unique_ptr<Statement> Parser::do_while_statement()
{
    std::unique_ptr<Statement> while_statement = statement_or_block();
    consume(token_type::WHILE);
    consume(token_type::LPARENT);
    std::unique_ptr<Expression> expr = expression();
    consume(token_type::RPARENT);
    consume(token_type::SEMI);

    return std::make_unique<DoWhileStatement>(std::move(expr), std::move(while_statement));
}

std::unique_ptr<Statement> Parser::for_statement()
{
    consume(token_type::LPARENT);
    // foreach: for (int n in a) / for (auto n in a) / for (n in a)
    {
        int save = pos;
        std::string t;

        if (match(token_type::CONST))
            t = "const " + parse_type();
        else if (get(0).get_type() == token_type::TYPES || get(0).get_type() == token_type::UN
                 || (get(0).get_type() == token_type::WORDS && active_tparams.contains(get(0).get_text()))
                 || at_decl())
            t = parse_type();
        else if (get(0).get_type() == token_type::WORDS)
            t = "auto";                       // for (n in a)

        if (!t.empty()
            && get(0).get_type() == token_type::WORDS
            && get(1).get_type() == token_type::WORDS
            && get(1).get_text() == "in")
        {
            std::string var = consume(token_type::WORDS).get_text();
            consume(token_type::WORDS);       // СЃР»РѕРІРѕ 'in'
            auto coll = expression();
            consume(token_type::RPARENT);
            auto body = statement_or_block();
            return std::make_unique<ForEachStatement>(t, var, std::move(coll), std::move(body));
        }
        pos = save;                           // РЅРµ foreach, РѕР±С‹С‡РЅС‹Р№ for
    }

    std::unique_ptr<Statement> init;
    if (!match(token_type::SEMI))
        init = assigment_statement();

    std::unique_ptr<Expression> cond;
    if (get(0).get_type() != token_type::SEMI)
        cond = expression();
    consume(token_type::SEMI);

    std::unique_ptr<Statement> increment;
    if (get(0).get_type() != token_type::RPARENT)
    {
        auto t0  = get(0).get_type();
        int  len = chain_len(0);
        auto t1  = get(len ? len : 1).get_type();

        if (t0 == token_type::INC || t0 == token_type::DEC ||
            (t0 == token_type::WORDS && (t1 == token_type::INC || t1 == token_type::DEC)))
        {
            increment = std::make_unique<FunctionStatement>(expression());
        }
        else if (t0 == token_type::WORDS &&
                 (t1 == token_type::LSQUARE || t1 == token_type::DOT || t1 == token_type::LPARENT))
        {
            auto e = expression();
            if (match(token_type::EQ))
            {
                auto v = expression();
                if (dynamic_cast<FieldExpression*>(e.get()))
                    increment = std::make_unique<FieldAssignStatement>(std::move(e), std::move(v));
                else
                    increment = std::make_unique<IndexAssignStatement>(std::move(e), std::move(v));
            }
            else
                increment = std::make_unique<FunctionStatement>(std::move(e));
        }
        else
            increment = assigment_statement(true);
    }
    consume(token_type::RPARENT);

    std::unique_ptr<Statement> body = statement_or_block();

    return std::make_unique<ForStatement>(std::move(init), std::move(cond),
                                          std::move(increment), std::move(body));
}

std::unique_ptr<Statement> Parser::class_definition(bool is_struct, size_t stmt_begin, bool is_abstract)
{
    if (is_abstract && is_struct)
        throw FabError("Structs cannot be abstract!", here());

    std::string name = consume(token_type::WORDS).get_text();
    std::vector<std::string> tparams;
    if (match(token_type::LT))
    {
        do
        {
            tparams.push_back(consume(token_type::WORDS).get_text());
        } while (match(token_type::COMMA));
        consume(token_type::GT);
    }

    // Scope the active template parameters to this declaration's parse only.
    struct TParamGuard {
        std::unordered_set<std::string>& set;
        std::vector<std::string> added;
        ~TParamGuard() { for (const auto& p : added) set.erase(p); }
    } guard{active_tparams, {}};
    for (const auto& p : tparams)
    {
        if (active_tparams.contains(p))
            throw FabError("Duplicate template parameter '" + p + "'", here());
        active_tparams.insert(p);
        guard.added.push_back(p);
    }

    std::string full = qualify(name);
    std::string parent;
    std::vector<std::string> ifaces;

    if (interface_names.contains(full))
        throw FabError("'" + full + "' is already declared as an interface", here());

    // Register before parsing the body so self-referential types (Box<T>*,
    // define clone() -> Box<T>, static define make(T) -> Box<T>) resolve.
    if (!tparams.empty())
    {
        template_defs[full] = TemplateDef{tparams, {}, cur_ns(), here(), true, is_struct};
        template_names.insert(full);
    }

    if (match(token_type::COLON))
    {
        if (is_struct) throw std::runtime_error("Structs cannot inherit!");

        bool first_item = true;
        while (true)
        {
            int len = chain_len(0);
            if (!len) throw FabError("Base class or interface name expected after ':'!", here());

            std::string text = chain_text(0, len);
            SrcLoc p_loc = here();
            std::string cls, iface;
            pos += len;

            if (get(0).get_type() == token_type::LT)
            {
                std::string itpl = resolve_iface_template(text);
                std::string ctpl = resolve_class_template(text);
                if (itpl.empty() && ctpl.empty())
                    throw FabError("Unknown generic base type '" + text + "'", p_loc);

                std::string tpl = !itpl.empty() ? itpl : ctpl;
                consume(token_type::LT);
                std::vector<std::string> targs;
                while (true)
                {
                    targs.push_back(parse_type());
                    if (!match(token_type::COMMA)) break;
                }
                consume(token_type::GT);
                bool dependent = false;
                for (const auto& a : targs)
                    for (const auto& p : active_tparams)
                        if (a.find(p) != std::string::npos) dependent = true;

                if (!itpl.empty())
                {
                    if (dependent)
                        throw FabError("Dependent generic interface base '" + text
                                       + "' is not supported in a class base list", p_loc);
                    iface = instantiate_template(itpl, targs, p_loc);
                }
                else
                {
                    cls = dependent ? ctpl : instantiate_template(ctpl, targs, p_loc);
                }
            }
            else
            {
                iface = resolve_interface(text);
                if (iface.empty()) cls = resolve_class(text);
            }

            if (!iface.empty())
            {
                for (const auto& ex : ifaces)
                    if (ex == iface)
                        throw FabError("Duplicate interface '" + text + "' in base list of '" + name + "'", p_loc);
                ifaces.push_back(iface);
            }
            else if (!cls.empty())
            {
                if (!first_item || !parent.empty())
                    throw FabError("Only one base class is allowed and it must come first after ':' (got '"
                                   + text + "')", p_loc);
                parent = cls;
            }
            else
            {
                throw FabError("Unknown base class or interface '" + text + "'!", p_loc);
            }

            first_item = false;
            if (!match(token_type::COMMA)) break;
        }
    }

    if (!parent.empty())
    {
        if (class_distance(parent, full) >= 0)
            throw std::runtime_error("Inheritance cycle: '" + full + "' and '" + parent + "'");
        class_parent[full] = parent;
    }
    if (!ifaces.empty())
        class_interfaces[full] = ifaces;

    consume(token_type::LBRACKET);
    auto cls = std::make_unique<ClassDefineStatement>(full, parent, is_struct, is_abstract);
    cls->set_interfaces(ifaces);
    bool is_public = is_struct;
    bool is_prot   = false;
    bool has_dtor  = false;

    while (!match(token_type::RBRACKET))
    {
        if (match(token_type::PRIVATE))   { consume(token_type::COLON); is_public = false; is_prot = false; continue; }
        if (match(token_type::PROTECTED))
        {
            if (is_struct) throw std::runtime_error("Structs cannot have protected members!");
            consume(token_type::COLON); is_public = false; is_prot = true; continue;
        }
        if (match(token_type::PUBLIC))    { consume(token_type::COLON); is_public = true;  is_prot = false; continue; }

        bool abs = match(token_type::ABSTRACT);
        bool ovr = match(token_type::OVERRIDE);
        bool st = match(token_type::STATIC);
        if (match(token_type::DEFINE))
        {
            if (is_struct) throw std::runtime_error("Struct methods are not supported yet!");
            if (abs && !is_abstract)
                throw std::runtime_error("Abstract method in non-abstract class '" + name
                                         + "': declare 'abstract class " + name + "'!");
            if (abs && st)
                throw std::runtime_error("Abstract method cannot be static!");

            auto fn = define_function(false, 0, abs || is_abstract);
            bool pure = !fn->get_body();
            if (abs && !pure)
                throw std::runtime_error("Abstract method '" + fn->get_name() + "' cannot have a body!");
            if (pure && !is_abstract)
                throw std::runtime_error("Method '" + fn->get_name() + "' has no body: use 'abstract define' in an abstract class!");
            if (pure && st)
                throw std::runtime_error("Static method '" + fn->get_name() + "' cannot be abstract!");

            MethodDecl d{fn->get_type(), fn->get_name(), fn->get_arg_types(),
                         fn->get_arg_names(), fn->get_body(), is_public};
            d.is_static    = st;
            d.defaults     = fn->get_defaults();
            d.has_try      = fn->get_has_try();
            d.is_protected = is_prot;
            d.is_abstract  = pure;
            d.is_override  = ovr;
            cls->add_method(std::move(d));
            continue;
        }
        if (abs) throw std::runtime_error("'abstract' must be followed by 'define'!");
        if (ovr) throw std::runtime_error("'override' must be followed by 'define'!");
        if (st) throw std::runtime_error("'static' must be followed by 'define'!");

        if (match(token_type::TILDE))
        {
            if (is_struct) throw std::runtime_error("Structs have no destructor!");
            if (has_dtor)
                g_diags.push_back(FabError("Class '" + name + "' already has a destructor", here()));
            has_dtor = true;

            if (consume(token_type::WORDS).get_text() != name)
                throw std::runtime_error("Destructor name must match class name!");
            consume(token_type::LPARENT);
            consume(token_type::RPARENT);
            saw_try = false;
            auto db = block();
            cls->set_dtor(std::move(db), saw_try);
            continue;
        }

        if (get(0).get_type() == token_type::WORDS && get(0).get_text() == name
            && get(1).get_type() == token_type::LPARENT)
        {
            if (is_struct) throw std::runtime_error("Structs have no constructors: use Name(a, b)");

            consume(token_type::WORDS);
            consume(token_type::LPARENT);
            std::vector<std::string> at, an;
            std::vector<std::shared_ptr<Expression>> ad;
            while (!match(token_type::RPARENT))
            {
                at.push_back(parse_type());
                an.push_back(consume(token_type::WORDS).get_text());
                if (match(token_type::EQ)) ad.push_back(expression());
                else                       ad.push_back(nullptr);
                match(token_type::COMMA);
            }

            std::vector<std::shared_ptr<Expression>> base_args;
            if (match(token_type::COLON))
            {
                int blen = chain_len(0);
                if (!blen) throw std::runtime_error("Base class name expected!");

                std::string btext = chain_text(0, blen);
                std::string bcls = resolve_class(btext);
                pos += blen;
                if (get(0).get_type() == token_type::LT)
                {
                    std::string tpl = resolve_class_template(btext);
                    if (!tpl.empty())
                    {
                        SrcLoc p_loc = here();
                        consume(token_type::LT);
                        std::vector<std::string> targs;
                        while (true)
                        {
                            targs.push_back(parse_type());
                            if (!match(token_type::COMMA)) break;
                        }
                        consume(token_type::GT);
                        bool dependent = false;
                        for (const auto& a : targs)
                            for (const auto& p : active_tparams)
                                if (a.find(p) != std::string::npos) dependent = true;
                        bcls = dependent ? tpl : instantiate_template(tpl, targs, p_loc);
                    }
                }
                if (parent.empty() || bcls != parent)
                    throw std::runtime_error("'" + btext + "' is not the parent of '" + name + "'!");

                consume(token_type::LPARENT);
                while (!match(token_type::RPARENT))
                {
                    base_args.push_back(expression());
                    match(token_type::COMMA);
                }
            }

            saw_try = false;
            std::shared_ptr<Statement> body = block();
            MethodDecl d{"void", "new", at, an, body, true};
            d.defaults  = std::move(ad);
            d.base_args = std::move(base_args);
            d.has_try   = saw_try;
            cls->add_ctor(std::move(d));
            continue;
        }

        std::string type = parse_type();
        std::string fname = consume(token_type::WORDS).get_text();
        std::shared_ptr<Expression> init;
        if (match(token_type::EQ))
            init = expression();
        consume(token_type::SEMI);
        cls->add_field({fname, type, is_public, "", init, is_prot});
    }

    if (!tparams.empty())
    {
        template_defs[full].tokens.assign(tokens.begin() + stmt_begin, tokens.begin() + pos);
        template_defs[full].loc = here();
        return nullptr; // instantiated on demand
    }
    return cls;
}

std::unique_ptr<Statement> Parser::interface_definition(size_t stmt_begin)
{
    std::string name = consume(token_type::WORDS).get_text();
    std::vector<std::string> tparams;
    if (match(token_type::LT))
    {
        do
        {
            tparams.push_back(consume(token_type::WORDS).get_text());
        } while (match(token_type::COMMA));
        consume(token_type::GT);
    }

    struct TParamGuard {
        std::unordered_set<std::string>& set;
        std::vector<std::string> added;
        ~TParamGuard() { for (const auto& p : added) set.erase(p); }
    } guard{active_tparams, {}};
    for (const auto& p : tparams)
    {
        if (active_tparams.contains(p))
            throw FabError("Duplicate template parameter '" + p + "'", here());
        active_tparams.insert(p);
        guard.added.push_back(p);
    }

    std::string full = qualify(name);
    if (class_names.contains(full))
        throw FabError("'" + full + "' is already declared as a class or struct", here());

    if (!tparams.empty())
        template_defs[full] = TemplateDef{tparams, {}, cur_ns(), here(), false, false, true};
    else
        interface_names.insert(full);

    std::vector<std::string> bases;
    if (match(token_type::COLON))
    {
        while (true)
        {
            int len = chain_len(0);
            if (!len) throw FabError("Interface name expected after ':' in interface '" + name + "'", here());
            std::string text = chain_text(0, len);
            SrcLoc b_loc = here();
            pos += len;

            std::string b;
            if (get(0).get_type() == token_type::LT)
            {
                std::string itpl = resolve_iface_template(text);
                consume(token_type::LT);
                std::vector<std::string> targs;
                while (true)
                {
                    targs.push_back(parse_type());
                    if (!match(token_type::COMMA)) break;
                }
                consume(token_type::GT);
                if (itpl.empty())
                    throw FabError("Interface '" + full + "' can only inherit interfaces, got '" + text + "'", b_loc);
                bool dependent = false;
                for (const auto& a : targs)
                    for (const auto& p : active_tparams)
                        if (a.find(p) != std::string::npos) dependent = true;
                if (dependent)
                    throw FabError("Dependent interface base '" + text + "' is not supported", b_loc);
                b = instantiate_template(itpl, targs, b_loc);
            }
            else
            {
                b = resolve_interface(text);
                if (b.empty())
                {
                    if (!resolve_class(text).empty() || !resolve_class_template(text).empty())
                        throw FabError("Interface '" + full + "' can only inherit interfaces, got class '"
                                       + text + "'", b_loc);
                    throw FabError("Unknown base interface '" + text + "'", b_loc);
                }
            }
            bases.push_back(b);
            if (!match(token_type::COMMA)) break;
        }
    }

    if (tparams.empty())
    {
        interface_bases[full] = bases;
        for (const auto& b : bases)
            if (interface_is_a(b, full))
                throw FabError("Cyclic interface inheritance involving '" + full + "'", here());
    }

    consume(token_type::LBRACKET);
    auto cls = std::make_unique<ClassDefineStatement>(full, "", false, true);
    cls->set_interface(true);
    cls->set_interfaces(bases);

    while (!match(token_type::RBRACKET))
    {
        if (get(0).get_type() == token_type::eof) fail("Missing '}' in interface '" + name + "'");
        if (get(0).get_type() != token_type::DEFINE)
            throw FabError("Interface '" + name + "' can only contain method signatures ('define ...;')", here());

        consume(token_type::DEFINE);
        if (get(1).get_type() == token_type::LT)
            throw FabError("Interface methods cannot be generic ('" + name + "')", here());

        auto fn = define_function(false, 0, true);
        std::string mname = fn->get_name();
        if (fn->get_body())
            throw FabError("Interface method '" + mname + "' cannot have a body", here());
        for (auto& d : fn->get_defaults())
            if (d) throw FabError("Interface method '" + mname + "' cannot have default argument values", here());

        MethodDecl d{fn->get_type(), mname, fn->get_arg_types(), fn->get_arg_names(), nullptr, true};
        d.is_abstract = true;
        cls->add_method(std::move(d));
        if (tparams.empty())
            interface_method_sigs[full].push_back({mname, fn->get_type(), fn->get_arg_types()});
    }

    if (!tparams.empty())
    {
        template_defs[full].tokens.assign(tokens.begin() + stmt_begin, tokens.begin() + pos);
        template_defs[full].loc = here();
        return nullptr; // instantiated on demand
    }
    return cls;
}

std::unique_ptr<Statement> Parser::try_statement()
{
    saw_try = true;
    auto body = block();

    std::vector<CatchClause> catches;
    while (match(token_type::CATCH))
    {
        if (!catches.empty() && catches.back().type.empty())
            throw std::runtime_error("catch-all 'catch (e)' must be the last catch!");

        CatchClause c;
        consume(token_type::LPARENT);
        if (get(1).get_type() == token_type::RPARENT)      // catch (e)
            c.name = consume(token_type::WORDS).get_text();
        else                                               // catch (T e)
        {
            c.type = parse_type();
            c.name = consume(token_type::WORDS).get_text();
        }
        consume(token_type::RPARENT);
        c.body = block();
        catches.push_back(std::move(c));
    }

    std::shared_ptr<Statement> fin;
    if (match(token_type::FINALLY)) fin = block();

    if (catches.empty() && !fin)
        throw std::runtime_error("'try' needs at least one 'catch' or a 'finally'!");

    return std::make_unique<TryStatement>(std::move(body), std::move(catches), std::move(fin));
}

std::unique_ptr<Statement> Parser::switch_statement()
{
    std::unique_ptr<Expression> expr = expression();
    std::unordered_map<std::unique_ptr<Expression>, std::unique_ptr<Statement>> cases;
    std::unique_ptr<Statement> defaultc = nullptr;

    consume(token_type::LBRACKET);

    while (!match(token_type::RBRACKET))
    {
        if (get(0).get_type() == token_type::CASE)
        {
            consume(token_type::CASE);
            std::unique_ptr<Expression> cexpr = expression();
            consume(token_type::COLON);
            std::unique_ptr<Statement> body = statement_or_block();

            cases[std::move(cexpr)] = std::move(body);
        }
        else if (get(0).get_type() == token_type::DEFAULT)
        {
            if (defaultc != nullptr) {
                throw std::runtime_error("Duplicate 'default' case in 'switch'");
            }
            consume(token_type::DEFAULT);
            consume(token_type::COLON);
            defaultc = statement_or_block();
        }
        else
        {
            throw std::runtime_error("The 'switch' only allows access to the 'case' and 'default'");
        }
    }

    return std::make_unique<SwitchStatement>(std::move(expr), std::move(cases), std::move(defaultc));
}


std::unique_ptr<Statement> Parser::enum_definition()
{
    std::string name = consume(token_type::WORDS).get_text();
    std::string full = qualify(name);
    consume(token_type::LBRACKET);

    EnumInfo info;
    long long next = 0;

    while (!match(token_type::RBRACKET))
    {
        std::string m = consume(token_type::WORDS).get_text();
        if (info.index_of(m) >= 0)
            throw std::runtime_error("Duplicate enum member '" + m + "'!");

        if (match(token_type::EQ))
        {
            bool neg = match(token_type::MINUS);
            long long v = std::stoll(consume(token_type::NUMBER).get_text());
            next = neg ? -v : v;
        }
        if (next < INT32_MIN || next > INT32_MAX)
            throw std::runtime_error("Enum value of '" + m + "' does not fit into int!");

        info.names.push_back(m);
        info.values.push_back(next);
        ++next;

        if (!match(token_type::COMMA) && get(0).get_type() != token_type::RBRACKET)
            throw std::runtime_error("Expected ',' or '}' in enum '" + name + "'!");
    }

    if (info.names.empty())
        throw std::runtime_error("Enum '" + name + "' must have at least one member!");

    enum_table[full] = std::move(info);
    return std::make_unique<EnumDefineStatement>();
}

std::unique_ptr<Statement> Parser::statement_or_block()
{
    if (get(0).get_type() == token_type::LBRACKET)
        return block();
    return statement();
}

std::unique_ptr<Statement> Parser::block()
{
    std::vector<std::unique_ptr<Statement>> statements;
    consume(token_type::LBRACKET);

    while (!match(token_type::RBRACKET))
    {
        if (get(0).get_type() == token_type::eof) fail("Missing '}'");
        int start = pos;
        try { statements.push_back(statement()); }
        catch (const FabError& e)       { g_diags.push_back(e); synchronize(); }
        catch (const std::runtime_error& e) { g_diags.push_back(FabError(e.what(), here())); synchronize(); }
        if (pos == start) pos++;
    }

    return std::make_unique<BlockStatement>(std::move(statements));
}

std::unique_ptr<FunctionDefineStatement> Parser::define_function(bool qualified, size_t stmt_begin,
                                                                 bool allow_abstract)
{
    std::string type = "void";
    std::string name = consume(token_type::WORDS).get_text();

    std::vector<std::string> tparams;
    if (qualified && match(token_type::LT))
    {
        do
        {
            tparams.push_back(consume(token_type::WORDS).get_text());
        } while (match(token_type::COMMA));
        consume(token_type::GT);
    }

    // Scope the active template parameters to this declaration's parse only.
    struct TParamGuard {
        std::unordered_set<std::string>& set;
        std::vector<std::string> added;
        ~TParamGuard() { for (const auto& p : added) set.erase(p); }
    } guard{active_tparams, {}};
    for (const auto& p : tparams)
    {
        if (active_tparams.contains(p))
            throw FabError("Duplicate template parameter '" + p + "'", here());
        active_tparams.insert(p);
        guard.added.push_back(p);
    }

    if (qualified) name = qualify(name);
    consume(token_type::LPARENT);

    std::vector<std::string> arg_type;
    std::vector<std::string> arg_name;

    std::vector<std::shared_ptr<Expression>> arg_def;
    std::vector<std::string> arg_def_text;
    bool seen_def = false;

    while (!match(token_type::RPARENT))
    {
        arg_type.push_back(parse_type());
        arg_name.push_back(consume(token_type::WORDS).get_text());

        if (match(token_type::EQ))
        {
            size_t from = pos;
            arg_def.push_back(expression());
            std::string raw;
            for (size_t i = from; i < (size_t)pos; ++i) raw += tokens[i].get_text();
            arg_def_text.push_back(raw);
        }
        else
        {
            arg_def.push_back(nullptr);
            arg_def_text.push_back("");
        }
        match(token_type::COMMA);
    }

    if (match(token_type::ARROW))
        type = parse_type();

    saw_try = false;
    std::unique_ptr<Statement> body;
    if (allow_abstract && get(0).get_type() == token_type::SEMI)
        consume(token_type::SEMI);   // pure abstract method declaration
    else
        body = statement_or_block();

    auto fn = std::make_unique<FunctionDefineStatement>(type, name, arg_type, arg_name, std::move(body));
    fn->set_defaults(std::move(arg_def));
    fn->set_default_text(std::move(arg_def_text));
    fn->set_has_try(saw_try);

    if (!tparams.empty())
    {
        template_defs[name] = TemplateDef{tparams,
            std::vector<Token>(tokens.begin() + stmt_begin, tokens.begin() + pos),
            cur_ns(), here()};
        template_names.insert(name);
        return nullptr; // instantiated on demand
    }
    return fn;
}

std::unique_ptr<Statement> Parser::native_define()
{
    consume(token_type::NATIVE);
    if (!match(token_type::DEFINE))
        throw FabError("Expected 'define' after 'native'", here());

    std::string type = "void";
    int nlen = chain_len(0);
    if (!nlen)
        throw FabError("Expected function name after 'native define'", here());
    std::string name = chain_text(0, nlen);
    pos += nlen;
    if (name.find("::") == std::string::npos)
        name = qualify(name);

    consume(token_type::LPARENT);

    std::vector<std::string> arg_type, arg_name, arg_def_text;
    while (!match(token_type::RPARENT))
    {
        arg_type.push_back(parse_type());
        arg_name.push_back(consume(token_type::WORDS).get_text());

        if (match(token_type::EQ))
        {
            size_t from = pos;
            expression();
            std::string raw;
            for (size_t i = from; i < (size_t)pos; ++i) raw += tokens[i].get_text();
            arg_def_text.push_back(raw);
        }
        else
        {
            arg_def_text.push_back("");
        }
        match(token_type::COMMA);
    }

    if (match(token_type::ARROW))
        type = parse_type();

    std::string symbol;
    if (match(token_type::EQ))
    {
        if (get(0).get_type() != token_type::TEXT)
            throw FabError("Expected a string literal with the native symbol name after '='", here());
        symbol = consume(token_type::TEXT).get_text();
        if (symbol.empty())
            throw FabError("Empty native symbol name", here());
    }
    else
    {
        int& n = native_sym_count[name];
        symbol = n > 0 ? name + "." + std::to_string(n) : name;
        ++n;
    }

    if (!match(token_type::SEMI))
        throw FabError("You miss the ;", here());

    StdlibFunctionInfo info{symbol, type, arg_type, arg_def_text, arg_name};
    auto key = mangle_name(name, arg_type);
    if (auto it = stdlib_symbols.find(key); it != stdlib_symbols.end() && it->second.symbol != symbol)
        throw FabError("Function '" + name + "' with these arguments is already declared", here());
    stdlib_symbols[key] = info;

    size_t first_def = 0;
    for (size_t i = 0; i < arg_def_text.size(); ++i)
        if (arg_def_text[i].empty()) first_def = i + 1;

    for (size_t n = first_def; n < arg_type.size(); ++n)
    {
        std::vector<std::string> sub(arg_type.begin(), arg_type.begin() + n);
        stdlib_symbols.emplace(mangle_name(name, sub), info);
    }

    return nullptr;
}

std::unique_ptr<Expression> Parser::function()
{
    auto basic_string = consume(token_type::WORDS).get_text();
    std::string name = basic_string;
    consume(token_type::LPARENT);

    std::unique_ptr<FunctionalExpression> function = std::make_unique<FunctionalExpression>(name);

    while (!match(token_type::RPARENT))
    {
        function->add_arg(expression());
        match(token_type::COMMA);
    }

    return function;
}

std::unique_ptr<Expression> Parser::expression()
{
    return ternary();
}

std::unique_ptr<Expression> Parser::ternary()
{
    std::unique_ptr<Expression> expr = logic_or();

    if (match(token_type::QMARK))
    {
        auto true_expr = ternary();
        consume(token_type::COLON);
        auto false_expr = ternary();
        return std::make_unique<TernaryExpression>(std::move(expr), std::move(true_expr), std::move(false_expr));
    }

    return expr;
}

std::unique_ptr<Expression> Parser::logic_or()
{
    std::unique_ptr<Expression> expr = logic_and();

    while (true)
    {
        if (match(token_type::OR))
        {
            expr = std::make_unique<ConditionalExpression>("||", std::move(expr), logic_and());
            continue;
        }
        break;
    }

    return expr;
}

std::unique_ptr<Expression> Parser::logic_and()
{
    std::unique_ptr<Expression> expr = equality();

    while (true)
    {
        if (match(token_type::AND))
        {
            expr = std::make_unique<ConditionalExpression>("&&", std::move(expr), equality());
            continue;
        }
        break;
    }

    return expr;
}

std::unique_ptr<Expression> Parser::equality()
{
    std::unique_ptr<Expression> expr = conditional();

    while (true)
    {
        if (match(token_type::CEQ))
        {
            expr = std::make_unique<ConditionalExpression>("==", std::move(expr), conditional());
            continue;
        }
        if (match(token_type::NEQ))
        {
            expr = std::make_unique<ConditionalExpression>("!=", std::move(expr), conditional());
            continue;
        }
        break;
    }

    return expr;
}

std::unique_ptr<Expression> Parser::conditional()
{
    std::unique_ptr<Expression> expr = additive();



    while (true)
    {
        if (match(token_type::GTEQ))
        {
            expr = std::make_unique<ConditionalExpression>(">=", std::move(expr), additive());
            continue;
        }
        if (match(token_type::LTEQ))
        {
            expr = std::make_unique<ConditionalExpression>("<=", std::move(expr), additive());
            continue;
        }
        if (match(token_type::GT))
        {
            expr = std::make_unique<ConditionalExpression>(">", std::move(expr), additive());
            continue;
        }
        if (match(token_type::LT))
        {
            expr = std::make_unique<ConditionalExpression>("<", std::move(expr), additive());
            continue;
        }
        if (match(token_type::IS))
        {
            std::string type = parse_type();
            expr = std::make_unique<IsExpression>(std::move(expr), std::move(type));
            continue;
        }
        break;
    }


    return expr;
}

std::unique_ptr<Expression> Parser::additive()
{

    std::unique_ptr<Expression> expr = multiply();

    while (true)
    {
        if (match(token_type::PLUS))
        {
            expr = std::make_unique<BinExpression>('+', std::move(expr), multiply());
            continue;
        }
        if (match(token_type::MINUS))
        {
            expr = std::make_unique<BinExpression>('-', std::move(expr), multiply());
            continue;
        }
        break;
    }


    return expr;
}

std::unique_ptr<Expression> Parser::multiply()
{
    std::unique_ptr<Expression> expr = unary();

    while (true)
    {
        if (match(token_type::MULT))
        {
            expr = std::make_unique<BinExpression>('*', std::move(expr), unary());
            continue;
        }
        if (match(token_type::DIV))
        {
            expr = std::make_unique<BinExpression>('/', std::move(expr), unary());
            continue;
        }
        if (match(token_type::MOD))
        {
            expr = std::make_unique<BinExpression>('%', std::move(expr), unary());
            continue;
        }
        break;
    }


    return expr;
}

std::unique_ptr<Expression> Parser::unary()
{
    if (match(token_type::INC))
        return std::make_unique<IncDecExpression>(unary(), true, true);
    if (match(token_type::DEC))
        return std::make_unique<IncDecExpression>(unary(), false, true);

    if (match(token_type::NOT))
        return std::make_unique<UnaryExpression>('!', std::move(unary()));
    if (match(token_type::MINUS))
        return std::make_unique<UnaryExpression>('-', std::move(unary()));
    if (match(token_type::PLUS))
        return std::make_unique<UnaryExpression>('+', std::move(unary()));
    if (match(token_type::MULT))
        return std::make_unique<UnaryExpression>('*', std::move(unary()));
    if (match(token_type::AMP))
        return std::make_unique<UnaryExpression>('&', std::move(unary()));
    if (match(token_type::AWAIT))
        return std::make_unique<AwaitExpression>(unary());

    return postfix();
}

std::unique_ptr<Expression> Parser::postfix()
{
    auto expr = primary();

    while (true)
    {
        if (match(token_type::DOT))
        {
            std::string name = consume_name();
            if (match(token_type::LPARENT))
            {
                auto call = std::make_unique<MethodCallExpression>(name, std::move(expr));
                parse_call_args([&](std::string n, std::unique_ptr<Expression> e)
                                { call->add_arg(std::move(n), std::move(e)); });
                expr = std::move(call);
            }
            else
                expr = std::make_unique<FieldExpression>(std::move(expr), name);
        }
        else if (match(token_type::ARROW))
        {
            std::string name = consume_name();
            auto deref = std::make_unique<UnaryExpression>('*', std::move(expr));
            if (match(token_type::LPARENT))
            {
                auto call = std::make_unique<MethodCallExpression>(name, std::move(deref));
                parse_call_args([&](std::string n, std::unique_ptr<Expression> e)
                                { call->add_arg(std::move(n), std::move(e)); });
                expr = std::move(call);
            }
            else
                expr = std::make_unique<FieldExpression>(std::move(deref), name);
        }
        else if (match(token_type::LSQUARE))
        {
            auto idx = expression();
            consume(token_type::RSQUARE);
            expr = std::make_unique<IndexExpression>(std::move(expr), std::move(idx));
        }
        else if (match(token_type::INC)) {
            expr = std::make_unique<IncDecExpression>(std::move(expr), true, false);
        }
        else if (match(token_type::DEC)) {
            expr = std::make_unique<IncDecExpression>(std::move(expr), false, false);
        }
        else break;
    }
    return expr;
}

std::unique_ptr<Expression> Parser::primary()
{
    SrcLoc l = here();
    auto e = primary_impl();
    span_to_prev(l, tokens, pos);
    e->loc = l;
    return e;
}

std::unique_ptr<Expression> Parser::primary_impl()
{
    Token current = get(0);

    if (current.get_type() == token_type::WORDS)
    {
        int len = chain_len(0);
        std::string text = chain_text(0, len);
        std::string cls = resolve_class(text);
        std::string en = resolve_enum(text);
        if (!en.empty()
            && get(len).get_type() == token_type::DOT
            && is_member_name(get(len + 1).get_type())
            && get(len + 2).get_type() != token_type::LPARENT)
        {
            std::string member = get(len + 1).get_text();
            pos += len + 2;
            return std::make_unique<EnumValueExpression>(en, member);
        }

        if ((!cls.empty() || static_classes.contains(text))
            && get(len).get_type() == token_type::DOT
            && is_member_name(get(len + 1).get_type())
            && get(len + 2).get_type() == token_type::LPARENT)
        {
            pos += len + 1;
            std::string name = get(0).get_text(); pos++;
            consume(token_type::LPARENT);
            auto c = std::make_unique<StaticCallExpression>(cls.empty() ? text : cls, name);
            parse_call_args([&](std::string n, std::unique_ptr<Expression> e)
                            { c->add_arg(std::move(n), std::move(e)); });
            return c;
        }

        // asm as expression:
        //   asm<type>("code", "constraints", args...) -> returns a value
        // Untyped asm("...") has no value and is only valid as a statement.
        if (len == 1 && text == "asm" && (get(len).get_type() == token_type::LT || get(len).get_type() == token_type::LPARENT))
        {
            consume(token_type::WORDS);

            std::string ret_type;
            bool typed = false;
            if (match(token_type::LT))
            {
                ret_type = parse_type();
                consume(token_type::GT);
                typed = true;
            }

            consume(token_type::LPARENT);
            std::string code = consume(token_type::TEXT).get_text();
            std::string cons;
            if (match(token_type::COMMA))
                cons = consume(token_type::TEXT).get_text();

            if (typed)
            {
                auto e = std::make_unique<AsmExpression>(ret_type, code, cons);
                while (match(token_type::COMMA)) e->add_arg(expression());
                consume(token_type::RPARENT);
                return e;
            }

            // Untyped asm has no value, so it is only valid as a statement.
            while (match(token_type::COMMA)) (void)expression();
            consume(token_type::RPARENT);
            throw std::runtime_error("asm(...) returns no value. Use 'asm<type>(...)' to get a result, or use asm(...) as a statement.");
        }

        // Static call on an instantiated class template: Box<int>.make(...)
        if (get(len).get_type() == token_type::LT)
        {
            std::string tpl = resolve_class_template(text);
            if (!tpl.empty())
            {
                int save = pos;
                SrcLoc call_loc = here();
                pos += len;
                consume(token_type::LT);
                std::vector<std::string> targs;
                while (true)
                {
                    targs.push_back(parse_type());
                    if (!match(token_type::COMMA)) break;
                }
                consume(token_type::GT);
                if (get(0).get_type() == token_type::DOT
                    && is_member_name(get(1).get_type())
                    && get(2).get_type() == token_type::LPARENT)
                {
                    bool dependent = false;
                    for (const auto& a : targs)
                        for (const auto& p : active_tparams)
                            if (a.find(p) != std::string::npos) dependent = true;
                    std::string cls = dependent ? tpl : instantiate_template(tpl, targs, call_loc);
                    pos++;
                    std::string name = get(0).get_text(); pos++;
                    consume(token_type::LPARENT);
                    auto c = std::make_unique<StaticCallExpression>(cls, name);
                    parse_call_args([&](std::string n, std::unique_ptr<Expression> e)
                                    { c->add_arg(std::move(n), std::move(e)); });
                    return c;
                }
                pos = save;
            }
        }

        // Template function call f<T1, T2>(...) or template struct ctor Pair<T, U>(...)
        if (get(len).get_type() == token_type::LT)
        {
            std::string tpl = resolve_template(text);
            if (!tpl.empty() && (template_defs.at(tpl).is_struct
                                 || !template_defs.at(tpl).is_class))
            {
                SrcLoc call_loc = here();
                pos += len;
                consume(token_type::LT);
                std::vector<std::string> targs;
                while (true)
                {
                    targs.push_back(parse_type());
                    if (!match(token_type::COMMA)) break;
                }
                consume(token_type::GT);

                // While parsing another template's body, calls whose type arguments
                // mention that template's parameters are instantiated later, once
                // concrete types are known.
                bool dependent = false;
                for (const auto& a : targs)
                    for (const auto& p : active_tparams)
                        if (a.find(p) != std::string::npos) dependent = true;

                std::string inst = dependent ? tpl : instantiate_template(tpl, targs, call_loc);

                consume(token_type::LPARENT);
                auto f = std::make_unique<FunctionalExpression>(inst);
                while (!match(token_type::RPARENT))
                {
                    if (get(0).get_type() == token_type::WORDS && get(1).get_type() == token_type::EQ)
                    {
                        std::string an = get(0).get_text();
                        pos += 2;
                        f->add_arg(an, expression());
                    }
                    else
                    {
                        if (f->has_named())
                            throw std::runtime_error("Positional argument after named argument!");
                        f->add_arg(expression());
                    }
                    match(token_type::COMMA);
                }
                return f;
            }
        }

        if (get(len).get_type() == token_type::LPARENT)
        {
            {
                std::string lt = resolve_lib_type(text);
                if (lt.empty() && is_lib_type(text)) lt = text;
                if (!lt.empty() && !lib_types.at(lt).ctor.empty())
                {
                    pos += len;
                    return lib_ctor_call(lt);
                }
            }

            if (len == 1 && text == "size_of")
            {
                consume(token_type::WORDS); consume(token_type::LPARENT);

                bool is_type = get(0).get_type() == token_type::TYPES
                            || get(0).get_type() == token_type::UN
                            || (get(0).get_type() == token_type::WORDS
                                && (!resolve_class(chain_text(0, chain_len(0))).empty()
                                    || !resolve_class_template(chain_text(0, chain_len(0))).empty()));

                std::unique_ptr<Expression> r = is_type
                    ? std::make_unique<SizeOfExpression>(parse_type())
                    : std::make_unique<SizeOfExpression>(expression());

                consume(token_type::RPARENT);
                return r;
            }
            if (len == 1 && text == "type")
            {
                consume(token_type::WORDS); consume(token_type::LPARENT);

                bool is_type = get(0).get_type() == token_type::TYPES
                            || get(0).get_type() == token_type::UN
                            || (get(0).get_type() == token_type::WORDS
                                && (active_tparams.contains(get(0).get_text())
                                    || !resolve_class(chain_text(0, chain_len(0))).empty()
                                    || !resolve_class_template(chain_text(0, chain_len(0))).empty()
                                    || is_lib_type(get(0).get_text())));

                std::unique_ptr<Expression> r;
                if (is_type)
                {
                    r = std::make_unique<TypeOfExpression>(parse_type());
                }
                else
                {
                    auto expr = expression();
                    bool full = false;
                    if (match(token_type::COMMA))
                    {
                        if (match(token_type::TRUEVAL)) full = true;
                        else if (match(token_type::FALSEVAL)) full = false;
                        else throw std::runtime_error("type(..., full) expects true or false");
                    }
                    r = std::make_unique<TypeOfExpression>(std::move(expr), full);
                }

                consume(token_type::RPARENT);
                return r;
            }

            pos += len;
            consume(token_type::LPARENT);
            auto f = std::make_unique<FunctionalExpression>(text);
            while (!match(token_type::RPARENT))
            {
                if (get(0).get_type() == token_type::WORDS && get(1).get_type() == token_type::EQ)
                {
                    std::string an = get(0).get_text();
                    pos += 2;
                    f->add_arg(an, expression());
                }
                else
                {
                    if (f->has_named())
                        throw std::runtime_error("Positional argument after named argument!");
                    f->add_arg(expression());
                }
                match(token_type::COMMA);
            }
            return f;
        }

        pos += len;
        return std::make_unique<VariableExpression>(text);
    }
    if (current.get_type() == token_type::CAST)
    {
        consume(token_type::CAST);
        consume(token_type::LT);
        std::string type = parse_type();
        consume(token_type::GT);
        consume(token_type::LPARENT);
        std::unique_ptr<Expression> expr = expression();
        consume(token_type::RPARENT);
        return std::make_unique<CastExpression>(type, std::move(expr));
    }

    if (match(token_type::NUMBER))
    {
        std::string t = current.get_text();
        std::string suffix;
        if (isalpha((unsigned char)t.back())) { suffix = t.back(); t.pop_back(); }

        bool has_frac = t.find_first_of(".e") != std::string::npos;

        std::string type;
        if      (suffix == "f") type = "float";
        else if (suffix == "d") type = "double";
        else if (suffix == "s") type = "short";
        else if (suffix == "L") type = has_frac ? "ldouble" : "long";

        if (!has_frac && type.empty())
        {
            try { return std::make_unique<ValueExpression>(std::stoll(t)); }
            catch (...) {}
        }
        return std::make_unique<ValueExpression>(std::stold(t), t, type);
    }
    if (match(token_type::LBRACKET))
    {
        if (match(token_type::RBRACKET))
            return std::make_unique<DictLiteralExpression>();

        auto first = expression();
        if (match(token_type::COLON))
        {
            auto dict = std::make_unique<DictLiteralExpression>();
            auto val = expression();
            dict->add_pair(std::move(first), std::move(val));
            match(token_type::COMMA);
            while (!match(token_type::RBRACKET))
            {
                auto key = expression();
                consume(token_type::COLON);
                auto v = expression();
                dict->add_pair(std::move(key), std::move(v));
                match(token_type::COMMA);
            }
            return dict;
        }

        auto set = std::make_unique<SetLiteralExpression>();
        set->add_item(std::move(first));
        match(token_type::COMMA);
        while (!match(token_type::RBRACKET))
        {
            set->add_item(expression());
            match(token_type::COMMA);
        }
        return set;
    }
    if (match(token_type::LSQUARE))
    {
        auto list = std::make_unique<ListLiteralExpression>();
        while (!match(token_type::RSQUARE))
        {
            list->add_item(expression());
            match(token_type::COMMA);
        }
        return list;
    }
    if (match(token_type::NEW))
    {
        std::string head = get(0).get_text();
        bool scalar = get(0).get_type() == token_type::UN
            || (get(0).get_type() == token_type::TYPES
                && (head == "int" || head == "short" || head == "long" || head == "char"
                    || head == "bool" || head == "float" || head == "double"));

        if (scalar)
        {
            std::string type = parse_type();
            if (type == "void" || is_pointer(type))
                throw std::runtime_error("'new' expects a value type: use 'new int(value)'");

            if (match(token_type::LSQUARE))
            {
                auto count = expression();
                consume(token_type::RSQUARE);
                return std::make_unique<NewArrayExpression>(type, std::move(count));
            }

            std::unique_ptr<Expression> init;
            if (match(token_type::LPARENT))
            {
                if (get(0).get_type() != token_type::RPARENT) init = expression();
                consume(token_type::RPARENT);
            }

            return std::make_unique<NewValueExpression>(type, std::move(init));
        }

        int len = chain_len(0);
        if (!len) throw std::runtime_error("Class name expected after 'new'!");
        std::string text = chain_text(0, len);
        if (!resolve_interface(text).empty() || !resolve_iface_template(text).empty())
            throw FabError("Cannot instantiate interface '" + text + "'", here());
        if (get(len).get_type() == token_type::LT)
        {
            std::string tpl = resolve_class_template(text);
            if (!tpl.empty())
            {
                SrcLoc call_loc = here();
                pos += len;
                consume(token_type::LT);
                std::vector<std::string> targs;
                while (true)
                {
                    targs.push_back(parse_type());
                    if (!match(token_type::COMMA)) break;
                }
                consume(token_type::GT);
                bool dependent = false;
                for (const auto& a : targs)
                    for (const auto& p : active_tparams)
                        if (a.find(p) != std::string::npos) dependent = true;
                std::string cls = dependent ? tpl : instantiate_template(tpl, targs, call_loc);

                consume(token_type::LPARENT);
                auto n = std::make_unique<NewExpression>(cls);
                parse_call_args([&](std::string nm, std::unique_ptr<Expression> e)
                                { n->add_arg(std::move(nm), std::move(e)); });
                return n;
            }
        }
        {
            std::string lt = resolve_lib_type(text);
            if (lt.empty() && is_lib_type(text)) lt = text;
            if (!lt.empty() && !lib_types.at(lt).ctor.empty())
            {
                pos += len;
                return lib_ctor_call(lt);
            }
        }

        std::string cls = resolve_class(text);
        pos += len;

        consume(token_type::LPARENT);
        auto n = std::make_unique<NewExpression>(cls.empty() ? text : cls);
        parse_call_args([&](std::string nm, std::unique_ptr<Expression> e)
                        { n->add_arg(std::move(nm), std::move(e)); });
        return n;
    }
    if (match(token_type::NULLVAL))
        return std::make_unique<ValueExpression>(NullTag{});
    if (match(token_type::TRUEVAL))
        return std::make_unique<ValueExpression>(BoolTag{true});
    if (match(token_type::FALSEVAL))
        return std::make_unique<ValueExpression>(BoolTag{false});
    if (match(token_type::CHARS))
        return std::make_unique<ValueExpression>(current.get_text()[0]);
    if (match(token_type::FSTRING))
        return fstring(current.get_text());
    if (match(token_type::TEXT))
        return std::make_unique<ValueExpression>(current.get_text());
    if (match(token_type::LPARENT))
    {
        std::unique_ptr<Expression> result = expression();
        consume(token_type::RPARENT);
        return result;
    }

    throw std::runtime_error("Unknown expression! " + current.get_text());
}

std::unique_ptr<Expression> Parser::fstring(const std::string& raw)
{
    std::vector<std::unique_ptr<Expression>> parts;
    std::string lit;

    auto flush = [&]
    {
        if (lit.empty()) return;
        parts.push_back(std::make_unique<ValueExpression>(lit));
        lit.clear();
    };

    for (size_t i = 0; i < raw.size(); ++i)
    {
        char c = raw[i];

        if (c == '{' && i + 1 < raw.size() && raw[i + 1] == '{') { lit.push_back('{'); ++i; }
        else if (c == '}' && i + 1 < raw.size() && raw[i + 1] == '}') { lit.push_back('}'); ++i; }
        else if (c == '}')
            throw std::runtime_error("Single '}' in f-string: write '}}'!");
        else if (c == '{')
        {
            int depth = 1;
            bool in_str = false;
            size_t j = i + 1;
            for (; j < raw.size() && depth > 0; ++j)
            {
                if (raw[j] == '"') in_str = !in_str;
                else if (!in_str && raw[j] == '{') depth++;
                else if (!in_str && raw[j] == '}') depth--;
            }
            std::string code = raw.substr(i + 1, j - i - 2);
            if (code.find_first_not_of(" \t") == std::string::npos)
                throw std::runtime_error("Empty expression in f-string!");

            flush();

            auto toks = Lexer(code).tokenize();
            Parser sub(toks, base_dir, exe_dir, manifests);
            sub.file_id = file_id;
            sub.ns_stack = ns_stack;
            sub.usings   = usings;
            auto e = sub.expression();
            if (sub.pos < sub.size)
                throw std::runtime_error("Unexpected token in f-string expression: " + code);

            parts.push_back(std::make_unique<ToStrExpression>(std::move(e)));
            i = j - 1;      // '}'
        }
        else lit.push_back(c);
    }
    flush();

    if (parts.empty())
        return std::make_unique<ValueExpression>(std::string());

    if (parts.size() == 1) return std::move(parts[0]);
    auto cc = std::make_unique<ConcatExpression>();
    for (auto& p : parts) cc->add(std::move(p));
    return cc;
}

Token Parser::get(int relative_position)
{
    int position = pos + relative_position;
    if (position >= size)
        return eof;

    return tokens[position];
}

bool Parser::match(token_type type)
{
    Token t = get(0);

    if (type != t.get_type())
        return false;

    pos++;
    return true;
}

Token Parser::consume(token_type type)
{
    Token t = get(0);

    if (type != t.get_type())
        throw std::runtime_error("Token " + tokens_string[t.get_type()] + " does not match " + tokens_string[type]);

    pos++;
    return t;
}

std::string Parser::consume_name()
{
    Token t = get(0);
    if (is_member_name(t.get_type()))
    {
        pos++;
        return t.get_text();
    }
    throw std::runtime_error("Token " + tokens_string[t.get_type()] + " does not match " + tokens_string[token_type::WORDS]);
}

bool is_known_type(std::string& type)
{
    if (is_unsigned(type)) return true;
    if (type == "string")  return true;
    if (type == "int")     return true;
    if (type == "short")   return true;
    if (type == "long")    return true;
    if (type == "float")   return true;
    if (type == "double")  return true;
    if (type == "bool")    return true;
    if (type == "char")    return true;
    if (type == "list")    return true;
    if (type == "dict")    return true;
    if (type == "ldouble") return true;
    if (type == "set")     return true;
    if (is_lib_type(type)) return true;

    return false;
}

static size_t positional_min(const std::vector<std::string>& defs)
{
    size_t n = 0;
    for (size_t i = 0; i < defs.size(); ++i) if (defs[i].empty()) n = i + 1;
    return n;
}

void Parser::load_stdlib_manifest(const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file.is_open())
        throw std::runtime_error("Library '" + path_to_utf8(path) + "' not found!");

    std::string line;
    std::string manifest_ns;

    auto qualify_manifest_name = [&](const std::string& name) -> std::string {
        if (name.empty() || name.find("::") != std::string::npos || manifest_ns.empty())
            return name;
        return manifest_ns + "::" + name;
    };
    auto register_manifest_ns = [&](const std::string& ns) {
        if (ns.empty()) return;
        for (size_t i = 0; i < ns.size(); ++i)
            if (i + 1 < ns.size() && ns[i] == ':' && ns[i + 1] == ':')
                namespace_names.insert(ns.substr(0, i));
        namespace_names.insert(ns);
    };

    while (std::getline(file, line))
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        bool in_q = false;
        for (size_t i = 0; i < line.size(); ++i)
        {
            if (line[i] == '"' || line[i] == '\'') in_q = !in_q;
            else if (!in_q && line[i] == '#') { line.resize(i); break; }
        }
        std::istringstream iss(line);

        std::string head;
        if (!(iss >> head) || head.empty()) continue;

        if (head == "namespace")
        {
            std::string ns;
            iss >> ns;
            if (ns.empty())
                throw std::runtime_error("Manifest: namespace has no name");
            manifest_ns = ns;
            register_manifest_ns(manifest_ns);
            continue;
        }

        if (head == "implements")
        {
            std::string lt, iface;
            iss >> lt >> iface;
            if (lt.empty() || iface.empty())
                throw std::runtime_error("Manifest: bad implements line (expected: implements <lib_type> <interface>)");
            std::string qlt = qualify_manifest_name(lt);
            if (!lib_types.contains(qlt)) qlt = lt;
            if (!lib_types.contains(qlt))
                throw std::runtime_error("Manifest: implements for unknown lib type '" + lt + "'");
            native_iface_links.push_back({qlt, iface});
            continue;
        }

        if (head == "getter")
        {
            std::string name, symbol, type;
            iss >> name >> symbol >> type;
            if (name.empty() || symbol.empty() || type.empty())
                throw std::runtime_error("Manifest: bad getter line");
            std::string qname = qualify_manifest_name(name);
            if (stdlib_vars.contains(qname))
                throw std::runtime_error("Manifest: duplicate variable " + qname);

            StdlibVarInfo v{symbol, type, "", false};
            v.is_getter = true;
            stdlib_vars[qname] = v;
            continue;
        }

        if (head == "const" || head == "var")
        {
            bool is_const = (head == "const");
            std::string name;
            iss >> name;
            std::string qname = qualify_manifest_name(name);

            if (stdlib_vars.contains(qname))
                throw std::runtime_error("Manifest: duplicate variable " + qname);

            if (is_const)
            {
                std::string type, value;
                iss >> type;
                std::getline(iss, value);

                auto b = value.find_first_not_of(" \t");
                auto e = value.find_last_not_of(" \t\r");
                if (b == std::string::npos)
                    throw std::runtime_error("Manifest: const " + name + " has no value");
                value = value.substr(b, e - b + 1);

                StdlibVarInfo cv{"", type, value, true};
                stdlib_vars[qname] = cv;
                if (qname != name && !stdlib_vars.contains(name)) stdlib_vars[name] = cv;
            }
            else
            {
                std::string symbol, type;
                iss >> symbol >> type;
                StdlibVarInfo vv{symbol, type, "", false};
                stdlib_vars[qname] = vv;
                if (qname != name && !stdlib_vars.contains(name)) stdlib_vars[name] = vv;
            }
            continue;
        }
        if (head == "prop")
        {
            std::string pname, ptype, getter, setter = "-";
            iss >> pname >> ptype >> getter >> setter;
            if (pname.empty() || ptype.empty() || getter.empty())
                throw std::runtime_error("Manifest: bad prop line (expected: prop Type.name type getter setter|-)");
            auto dot = pname.find('.');
            if (dot == std::string::npos)
                throw std::runtime_error("Manifest: prop '" + pname + "' must be Type.name");
            std::string owner = pname.substr(0, dot);
            std::string prop  = pname.substr(dot + 1);
            // qualify owner: Window -> gui::Window (inside manifest namespace)
            std::string qowner = qualify_manifest_name(owner);
            // if owner was already fully qualified, qualify_manifest_name left it; also try resolve
            if (!is_lib_type(qowner) && is_lib_type(owner)) qowner = owner;
            auto isPrim = (ptype=="int"||ptype=="float"||ptype=="double"||ptype=="bool"||ptype=="string"||ptype=="void"||ptype=="char"||ptype=="int64"||ptype=="int32"||ptype=="int16"||ptype=="int8"||ptype=="uint"||ptype=="uint64"||ptype=="uint32"||ptype=="uint16"||ptype=="uint8"||ptype=="long"||ptype=="short"||ptype=="byte"||ptype=="real"||ptype=="number");
            if (!isPrim) ptype = qualify_manifest_name(ptype);
            lib_props[qowner + "::" + prop] = LibPropInfo{
                ptype,
                getter == "-" ? "" : getter,
                setter == "-" ? "" : setter
            };
            continue;
        }

        if (head == "class")
        {
            LibTypeInfo t;
            iss >> t.name;
            if (t.name.empty())
                throw std::runtime_error("Manifest: class has no name");
            t.name = qualify_manifest_name(t.name);

            std::string tok;
            while (iss >> tok)
            {
                if (tok == ":")         { iss >> t.parent; t.parent = qualify_manifest_name(t.parent); }
                else if (tok == "free") iss >> t.free_symbol;
                else if (tok == "new")  { iss >> t.ctor; t.ctor = qualify_manifest_name(t.ctor); }
                else throw std::runtime_error("Manifest: unexpected '" + tok + "' in class " + t.name);
            }

            if (lib_types.contains(t.name) || class_names.contains(t.name) || interface_names.contains(t.name))
                throw std::runtime_error("Manifest: type " + t.name + " already exists");
            if (!t.parent.empty() && !lib_types.contains(t.parent))
            {
                // allow parent to be declared later? no, keep existing behavior but try resolve
                std::string rp;
                for (auto& [k, v] : lib_types)
                {
                    auto p = k.rfind("::");
                    if ((p != std::string::npos && k.substr(p + 2) == t.parent) || k == t.parent) { rp = k; break; }
                }
                if (!rp.empty()) t.parent = rp;
            }
            if (!t.parent.empty() && !lib_types.contains(t.parent))
                throw std::runtime_error("Manifest: unknown parent '" + t.parent + "' of " + t.name);

            // register namespace prefix for names like gui::Window
            if (auto p = t.name.rfind("::"); p != std::string::npos)
            {
                for (size_t i = 0; i + 1 < p; ++i)
                    if (t.name[i] == ':' && t.name[i + 1] == ':')
                        namespace_names.insert(t.name.substr(0, i));
                namespace_names.insert(t.name.substr(0, p));
            }

            lib_types[t.name] = t;
            continue;
        }

        if (head == "struct")
        {
            std::string name;
            iss >> name;
            if (name.empty())
                throw std::runtime_error("Manifest: struct has no name");
            name = qualify_manifest_name(name);
            if (class_names.contains(name) || interface_names.contains(name) || enum_names.contains(name) || is_lib_type(name) || struct_names.contains(name))
                throw std::runtime_error("Manifest: type " + name + " already exists");
            struct_names.insert(name);
            continue;
        }

        if (head == "enum")
        {
            std::string name;
            iss >> name;
            if (name.empty())
                throw std::runtime_error("Manifest: enum has no name");
            name = qualify_manifest_name(name);
            if (enum_names.contains(name) || class_names.contains(name) || interface_names.contains(name) || is_lib_type(name))
                throw std::runtime_error("Manifest: type " + name + " already exists");

            EnumInfo info;
            long long next = 0;
            std::string tok;
            while (iss >> tok)
            {
                if (!tok.empty() && tok.back() == ',') tok.pop_back();
                if (tok.empty()) continue;
                std::string member = tok;
                std::string val;
                if (auto eq = tok.find('='); eq != std::string::npos)
                {
                    member = tok.substr(0, eq);
                    val = tok.substr(eq + 1);
                }
                if (member.empty())
                    throw std::runtime_error("Manifest: bad enum member in " + name);
                if (info.index_of(member) >= 0)
                    throw std::runtime_error("Manifest: duplicate enum member '" + member + "' in " + name);
                if (!val.empty())
                {
                    bool neg = false;
                    size_t vi = 0;
                    if (val[0] == '-') { neg = true; vi = 1; }
                    if (vi >= val.size())
                        throw std::runtime_error("Manifest: bad enum value for " + name + "::" + member);
                    next = std::stoll(val.substr(vi), nullptr, 0);
                    if (neg) next = -next;
                }
                if (next < INT32_MIN || next > INT32_MAX)
                    throw std::runtime_error("Manifest: enum value of '" + member + "' does not fit into int");
                info.names.push_back(member);
                info.values.push_back(next);
                ++next;
            }
            if (info.names.empty())
                throw std::runtime_error("Manifest: enum '" + name + "' must have at least one member");

            enum_names.insert(name);
            enum_table[name] = std::move(info);
            continue;
        }

        if (head == "interface")
        {
            std::string name;
            iss >> name;
            if (name.empty())
                throw std::runtime_error("Manifest: interface has no name");
            name = qualify_manifest_name(name);
            if (interface_names.contains(name) || class_names.contains(name) || is_lib_type(name))
                throw std::runtime_error("Manifest: type " + name + " already exists");

            std::vector<std::string> bases;
            std::string tok;
            if (iss >> tok)
            {
                if (tok == ":")
                {
                    std::string b;
                    while (iss >> b)
                    {
                        if (!b.empty() && b.back() == ',') b.pop_back();
                        if (b.empty()) continue;
                        b = qualify_manifest_name(b);
                        bases.push_back(b);
                    }
                }
                else
                {
                    throw std::runtime_error("Manifest: unexpected '" + tok + "' in interface " + name);
                }
            }

            interface_names.insert(name);
            interface_bases[name] = bases;
            continue;
        }

        if (head == "imethod")
        {
            std::string fab_name, ret, colon, arg;
            iss >> fab_name >> ret >> colon;
            if (fab_name.empty() || ret.empty() || colon != ":")
                throw std::runtime_error("Manifest: bad imethod line (expected: imethod Iface.method ret : args...)");

            fab_name = qualify_manifest_name(fab_name);
            auto dot = fab_name.find('.');
            if (dot == std::string::npos)
                throw std::runtime_error("Manifest: imethod '" + fab_name + "' must be Interface.method");

            std::string owner = fab_name.substr(0, dot);
            std::string mname = fab_name.substr(dot + 1);
            std::string qowner = resolve_interface(owner);
            if (qowner.empty()) qowner = qualify_manifest_name(owner);
            if (!is_interface(qowner))
                throw std::runtime_error("Manifest: imethod owner '" + owner + "' is not an interface");

            auto qualify_manifest_type = [&](const std::string& t) -> std::string {
                if (t.empty() || t.find("::") != std::string::npos) return t;
                std::string cand = qualify_manifest_name(t);
                if (is_lib_type(cand) || is_interface(cand) || is_enum(cand) || is_struct(cand)) return cand;
                if (is_lib_type(t) || is_interface(t) || is_enum(t) || is_struct(t)) return t;
                for (const auto& [k, v] : lib_types)
                {
                    auto p = k.rfind("::");
                    if (p != std::string::npos && k.substr(p + 2) == t) return k;
                }
                return t;
            };

            std::vector<std::string> args;
            while (iss >> arg)
            {
                if (!arg.empty() && arg.back() == ',') arg.pop_back();
                arg = qualify_manifest_type(arg);
                if (!arg.empty()) args.push_back(arg);
            }
            ret = qualify_manifest_type(ret);
            interface_method_sigs[qowner].push_back({mname, ret, args});
            continue;
        }

        if (head == "define")
        {
            std::string rest;
            std::getline(iss, rest);
            if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            if (rest.empty())
                throw std::runtime_error("Manifest: define has no name");
            if (pp) pp->add_define(rest);
            continue;
        }

        iss.clear();
        iss.seekg(0);

        std::string fab_name, symbol, ret, colon, arg;
        iss >> fab_name;
        bool is_static = false;
        if (fab_name == "static") { is_static = true; iss >> fab_name; }
        iss >> symbol >> ret >> colon;

        fab_name = qualify_manifest_name(fab_name);

        auto qualify_manifest_type = [&](const std::string& t) -> std::string {
            if (t.empty() || t.find("::") != std::string::npos) return t;
            // qualify common namespaced lib type refs: Window -> gui::Window (if exists)
            std::string cand = qualify_manifest_name(t);
            if (is_lib_type(cand)) return cand;
            if (is_lib_type(t)) return t;
            for (const auto& [k, v] : lib_types)
            {
                auto p = k.rfind("::");
                if (p != std::string::npos && k.substr(p + 2) == t) return k;
            }
            return t;
        };

        std::vector<std::string> args, defs, nms;
        while (iss >> arg)
        {
            if (arg.back() == ',') arg.pop_back();
            std::string def, nm;
            if (auto eq = arg.find('='); eq != std::string::npos)
            {
                def = arg.substr(eq + 1);
                arg.resize(eq);
                if (def.empty()) throw std::runtime_error("Manifest: empty default in " + fab_name);
            }
            // Named argument syntax is "type:name", but ':' is also used by
            // namespaced lib types ("gui::Window"). Skip "::" pairs.
            size_t c = std::string::npos;
            for (size_t i = 0; i < arg.size(); ++i)
            {
                if (arg[i] != ':') continue;
                if (i + 1 < arg.size() && arg[i + 1] == ':') { ++i; continue; }
                if (i > 0 && arg[i - 1] == ':') continue;
                c = i;
                break;
            }
            if (c != std::string::npos)
            {
                nm = arg.substr(c + 1);
                arg.resize(c);
            }
            arg = qualify_manifest_type(arg);
            args.push_back(arg); defs.push_back(def); nms.push_back(nm);
        }

        ret = qualify_manifest_type(ret);

        size_t first_def = positional_min(defs);

        if (is_static)
        {
            auto d = fab_name.find('.');
            if (d == std::string::npos)
                throw std::runtime_error("Manifest: static " + fab_name + " must look like Class.method");

            std::string cls = fab_name.substr(0, d), name = fab_name.substr(d + 1);
            // A lib class may also expose static methods (e.g. process.get_current()).
            // Only a user-defined Fab class with the same name is a conflict.
            if (class_names.contains(cls))
                throw std::runtime_error("Manifest: type " + cls + " already exists");

            static_classes.insert(cls);

            auto key = mangle_method(cls, name, args);
            if (stdlib_statics.contains(key))
                throw std::runtime_error("Manifest: duplicate static " + fab_name);

            StdlibFunctionInfo info{symbol, ret, args, defs, nms};
            stdlib_statics[key] = info;
            for (size_t n = first_def; n < args.size(); ++n)
                stdlib_statics.emplace(
                    mangle_method(cls, name, std::vector<std::string>(args.begin(), args.begin() + n)), info);
            continue;
        }

        auto dot = fab_name.find('.');
        if (dot == std::string::npos)
        {
            StdlibFunctionInfo info{symbol, ret, args, defs, nms};
            stdlib_symbols[mangle_name(fab_name, args)] = info;

            for (size_t n = first_def; n < args.size(); ++n)
                stdlib_symbols.emplace(
                    mangle_name(fab_name, std::vector<std::string>(args.begin(), args.begin() + n)), info);
            continue;
        }

        std::string type = fab_name.substr(0, dot);
        std::string name = fab_name.substr(dot + 1);

        std::string recv = type;
        if (type == "list<T>")   type = "list";
        if (type == "dict<K,V>") type = "dict";
        if (type == "set<T>")    type = "set";

        // Resolve a short receiver type like "Window" to a namespaced lib type "gui::Window".
        auto resolve_lib_type_name = [](const std::string& t) -> std::string {
            if (is_lib_type(t)) return t;
            for (const auto& [k, v] : lib_types)
            {
                auto p = k.rfind("::");
                if (p != std::string::npos && k.substr(p + 2) == t) return k;
            }
            return "";
        };

        std::string arg0_resolved = args.empty() ? "" : resolve_lib_type_name(args[0]);
        if (!is_known_type(type))
        {
            std::string r = resolve_lib_type_name(type);
            if (!r.empty()) { type = r; recv = r; }
        }
        if (!is_known_type(type))
            throw std::runtime_error("Manifest: unknown receiver type '" + type + "' in " + fab_name);
        if (args.empty())
            throw std::runtime_error("Manifest: method " + fab_name + " must have a receiver argument");

        bool recv_ok = (args[0] == recv) || (args[0] == type) || (!arg0_resolved.empty() && arg0_resolved == type);
        if (!recv_ok)
            throw std::runtime_error("Manifest: first argument of " + fab_name + " must be '" + recv + "'");

        std::vector<std::string> tail(args.begin() + 1, args.end());
        auto key = mangle_method(type, name, tail);

        if (first_def < 1)
            throw std::runtime_error("Manifest: receiver of " + fab_name + " cannot have a default");

        if (stdlib_methods.contains(key))
            throw std::runtime_error("Manifest: duplicate method " + fab_name);

        StdlibFunctionInfo info{symbol, ret, args, defs, nms};
        stdlib_methods[key] = info;

        for (size_t n = first_def; n < args.size(); ++n)
            stdlib_methods.emplace(
                mangle_method(type, name, std::vector<std::string>(args.begin() + 1, args.begin() + n)), info);
    }
}

std::vector<std::unique_ptr<Statement>> Parser::load_fab_module(const std::filesystem::path& path)
{
    std::error_code ec;
    auto canon_path = std::filesystem::canonical(path, ec);
    auto canonical = path_to_utf8(ec ? path.lexically_normal() : canon_path);

    if (loaded_fab_modules.contains(canonical))
        return {};

    loaded_fab_modules.insert(canonical);

    PPSource ps;
    int fid = -1;
    if (pp)
    {
        ps = pp->process_module(path, fid);
    }
    else
    {
        std::ifstream file(path);
        std::stringstream buffer;
        buffer << file.rdbuf();
        ps.text = buffer.str();
        fid = add_source(canonical, ps.text);
    }

    auto tokens = Lexer(ps.text, fid).tokenize();
    if (pp) pp->remap(tokens, ps);

    Parser module_parser(tokens, path.parent_path(), exe_dir, manifests, pp);
    module_parser.file_id = canonical;

    auto result = module_parser.parse();
    adopt_templates(module_parser);
    return result;
}

std::string Parser::cur_ns() const
{
    std::string r;
    for (auto& s : ns_stack) r += (r.empty() ? "" : "::") + s;
    return r;
}

std::string Parser::qualify(const std::string& n) const
{
    auto ns = cur_ns();
    return ns.empty() ? n : ns + "::" + n;
}

std::string Parser::resolve(const std::unordered_set<std::string>& known, const std::string& n) const
{
    for (size_t k = ns_stack.size(); k > 0; --k)
    {
        std::string q;
        for (size_t i = 0; i < k; ++i) q += ns_stack[i] + "::";
        q += n;
        if (known.contains(q)) return q;
    }
    std::string found;
    for (auto& u : usings)
    {
        std::string q = u + "::" + n;
        if (!known.contains(q)) continue;
        if (!found.empty() && found != q)
            throw std::runtime_error("Ambiguous name '" + n + "': found in '" + found
                                     + "' and '" + q + "' (write the full name)");
        found = q;
    }
    if (!found.empty()) return found;
    return known.contains(n) ? n : "";
}

std::string Parser::resolve_lib_type(const std::string& n) const
{
    if (is_lib_type(n)) return n;
    for (size_t k = ns_stack.size(); k > 0; --k)
    {
        std::string q;
        for (size_t i = 0; i < k; ++i) q += ns_stack[i] + "::";
        q += n;
        if (is_lib_type(q)) return q;
    }
    std::string found;
    for (auto& u : usings)
    {
        std::string q = u + "::" + n;
        if (!is_lib_type(q)) continue;
        if (!found.empty() && found != q)
            throw std::runtime_error("Ambiguous type '" + n + "': found in '" + found
                                     + "' and '" + q + "' (write the full name)");
        found = q;
    }
    return found;
}

std::string Parser::resolve_template(const std::string& n) const
{
    return resolve(template_names, n);
}

std::string Parser::resolve_class_template(const std::string& n) const
{
    std::unordered_set<std::string> names;
    for (const auto& [k, v] : template_defs)
        if (v.is_class) names.insert(k);
    return resolve(names, n);
}

std::string Parser::resolve_iface_template(const std::string& n) const
{
    std::unordered_set<std::string> names;
    for (const auto& [k, v] : template_defs)
        if (v.is_interface) names.insert(k);
    return resolve(names, n);
}

static std::string sanitize_symbol(const std::string& t)
{
    std::string out;
    for (char c : t)
        out += (isalnum((unsigned char)c) || c == '_') ? c : '_';
    return out;
}

std::string Parser::instantiate_template(const std::string& full_name,
                                         const std::vector<std::string>& targs,
                                         const SrcLoc& call)
{
    auto it = template_defs.find(full_name);
    if (it == template_defs.end())
        throw FabError("Unknown template '" + full_name + "'", call);
    TemplateDef& d = it->second;
    if (targs.size() != d.params.size())
        throw FabError("Template '" + full_name + "' expects " + std::to_string(d.params.size())
                       + " type argument(s), got " + std::to_string(targs.size()), call);

    std::string suffix;
    for (const auto& t : targs) suffix += "__" + sanitize_symbol(t);
    std::string inst_name = full_name + suffix;

    if (instantiated_names.contains(inst_name))
        return inst_name;
    if (instantiating.contains(inst_name))
        return inst_name; // recursive instantiation, definition comes later

    instantiating.insert(inst_name);
    struct Guard {
        std::unordered_set<std::string>& s;
        std::string k;
        ~Guard() { s.erase(k); }
    } guard{instantiating, inst_name};

    if (d.is_class)
    {
        class_names.insert(inst_name);
        if (d.is_struct) struct_names.insert(inst_name);
    }
    else if (d.is_interface)
    {
        interface_names.insert(inst_name);
    }

    std::string bare = full_name.substr(full_name.rfind("::") == std::string::npos
                                            ? 0 : full_name.rfind("::") + 2);
    std::unordered_map<std::string, std::string> subst;
    for (size_t i = 0; i < d.params.size(); ++i) subst[d.params[i]] = targs[i];

    std::vector<Token> slice;
    slice.reserve(d.tokens.size() + 16);
    bool renamed = false;
    bool tparams_seen = false;
    bool skip_tparams = false;
    int angle_depth = 0;
    for (size_t i = 0; i < d.tokens.size(); ++i)
    {
        Token t = d.tokens[i];
        if (!renamed && t.get_type() == token_type::WORDS)
        {
            t.set_text(bare + suffix);
            renamed = true;
            slice.push_back(t);
            continue;
        }
        // Constructor and destructor names must match the renamed class name.
        if (d.is_class && t.get_type() == token_type::WORDS && t.get_text() == bare)
        {
            bool ctor = i + 1 < d.tokens.size() && d.tokens[i + 1].get_type() == token_type::LPARENT;
            bool dtor = i > 0 && d.tokens[i - 1].get_type() == token_type::TILDE;
            if (ctor || dtor)
            {
                t.set_text(bare + suffix);
                slice.push_back(t);
                continue;
            }
        }
        // Drop the template parameter list (<T, U>) from the instantiated copy.
        if (renamed && !tparams_seen && t.get_type() == token_type::LT)
        {
            tparams_seen = true;
            skip_tparams = true;
            angle_depth = 1;
            continue;
        }
        if (skip_tparams)
        {
            if (t.get_type() == token_type::LT) ++angle_depth;
            else if (t.get_type() == token_type::GT) --angle_depth;
            if (angle_depth == 0) skip_tparams = false;
            continue;
        }
        if (t.get_type() == token_type::WORDS)
        {
            auto s = subst.find(t.get_text());
            if (s != subst.end())
            {
                auto tt = Lexer(s->second, call.file).tokenize();
                for (auto& tk : tt) { tk.loc = call; slice.push_back(tk); }
                continue;
            }
        }
        slice.push_back(t);
    }
    slice.push_back(Token(token_type::eof, ""));

    Parser sub(std::move(slice), base_dir, exe_dir, manifests, pp);
    sub.inherit_templates(*this);
    sub.set_namespace(d.ns);
    std::vector<std::unique_ptr<Statement>> sub_out;
    sub.parse_top(sub_out);
    collect_instantiations(sub);

    std::unique_ptr<Statement> def;
    for (auto& s : sub_out)
        if (dynamic_cast<FunctionDefineStatement*>(s.get())
            || dynamic_cast<ClassDefineStatement*>(s.get())) { def = std::move(s); break; }
    if (!def)
        throw FabError("Failed to instantiate template '" + full_name + "'", call);

    template_instantiations.push_back(std::make_unique<NamespaceScopeStatement>(d.ns));
    template_instantiations.push_back(std::move(def));
    template_instantiations.push_back(std::make_unique<NamespaceScopeStatement>(""));

    instantiated_names[inst_name] = inst_name;
    return inst_name;
}

int Parser::chain_len(int at)
{
    if (get(at).get_type() != token_type::WORDS) return 0;
    int n = 1;
    while (get(at + n).get_type() == token_type::SCOPE && get(at + n + 1).get_type() == token_type::WORDS)
        n += 2;
    return n;
}

std::string Parser::chain_text(int at, int len)
{
    std::string r;
    for (int i = 0; i < len; i += 2) r += (i ? "::" : "") + get(at + i).get_text();
    return r;
}

bool Parser::at_decl()
{
    int len = chain_len(0);
    if (!len) return false;
    std::string t = chain_text(0, len);
    int at = len;
    bool cls_tpl = !resolve_class_template(t).empty();
    bool ic_tpl = !resolve_iface_template(t).empty();
    if ((cls_tpl || ic_tpl) && get(at).get_type() == token_type::LT)
    {
        ++at;
        int depth = 1;
        while (at < size && depth > 0)
        {
            if (get(at).get_type() == token_type::LT) ++depth;
            else if (get(at).get_type() == token_type::GT) --depth;
            ++at;
        }
    }
    while (get(at).get_type() == token_type::MULT || get(at).get_type() == token_type::AMP) ++at;
    return ((len == 1 && active_tparams.contains(t))
            || !resolve_class(t).empty() || cls_tpl || !resolve_interface(t).empty() || ic_tpl
            || !resolve_enum(t).empty()
            || is_lib_type(t) || !resolve_lib_type(t).empty())
        && get(at).get_type() == token_type::WORDS;
}

void Parser::parse_top(std::vector<std::unique_ptr<Statement>>& out)
{
    int start = pos;
    try { parse_top_impl(out); }
    catch (const FabError& e)           { g_diags.push_back(e); synchronize(); }
    catch (const std::runtime_error& e) { g_diags.push_back(FabError(e.what(), here())); synchronize(); }
    if (pos == start) pos++;
}

void Parser::parse_top_impl(std::vector<std::unique_ptr<Statement>>& out)
{
    // compile-time GUI directive: no_console(true/false); or gui::no_console(...);
    if ((get(0).get_type() == token_type::WORDS && get(0).get_text() == "no_console" && get(1).get_type() == token_type::LPARENT)
        || (get(0).get_type() == token_type::WORDS && get(0).get_text() == "gui"
            && get(1).get_type() == token_type::SCOPE && get(2).get_type() == token_type::WORDS && get(2).get_text() == "no_console"
            && get(3).get_type() == token_type::LPARENT))
    {
        int name_len = (get(0).get_text() == "no_console") ? 1 : 3;
        pos += name_len;
        consume(token_type::LPARENT);
        bool val;
        if (match(token_type::TRUEVAL)) val = true;
        else if (match(token_type::FALSEVAL)) val = false;
        else throw std::runtime_error("no_console(...) expects true or false");
        consume(token_type::RPARENT);
        if (!match(token_type::SEMI)) throw std::runtime_error("You miss the ;");
        no_console = val;
        return;
    }

    if (match(token_type::NAMESPACE)) { parse_namespace(out); return; }

    bool is_static = match(token_type::STATIC);
    auto stmt = statement();

    auto* decl = dynamic_cast<AssigementStatement*>(stmt.get());
    auto* list = dynamic_cast<DeclListStatement*>(stmt.get());
    if (decl && decl->is_declaration()) decl->make_global(is_static);
    else if (list) list->make_global(is_static);
    else if (is_static)
        throw std::runtime_error("'static' at top level must be followed by a variable declaration!");

    if (!pending_imports.empty())
    {
        out.push_back(std::make_unique<NamespaceScopeStatement>(""));
        for (auto& s : pending_imports) out.push_back(std::move(s));
        pending_imports.clear();
        out.push_back(std::make_unique<NamespaceScopeStatement>(cur_ns()));
    }
    if (!stmt) return;
    out.push_back(std::move(stmt));
}

void Parser::parse_namespace(std::vector<std::unique_ptr<Statement>>& out)
{
    std::vector<std::string> parts{consume(token_type::WORDS).get_text()};
    while (match(token_type::SCOPE)) parts.push_back(consume(token_type::WORDS).get_text());
    consume(token_type::LBRACKET);

    for (auto& p : parts)
    {
        if (p == "std") throw std::runtime_error("Namespace name 'std' is reserved!");
        ns_stack.push_back(p);
        namespace_names.insert(cur_ns());
    }
    out.push_back(std::make_unique<NamespaceScopeStatement>(cur_ns()));

    while (!match(token_type::RBRACKET)) parse_top(out);

    for (size_t i = 0; i < parts.size(); ++i) ns_stack.pop_back();
    out.push_back(std::make_unique<NamespaceScopeStatement>(cur_ns()));
}

void Parser::fail(const std::string& msg)
{
    throw FabError(msg, here());
}

void Parser::fail_prev(const std::string& msg)
{
    SrcLoc l = pos > 0 ? tokens[pos - 1].loc : here();
    l.col += l.len; l.len = 1;
    throw FabError(msg, l);
}

void Parser::synchronize()
{
    int depth = 0;
    while (get(0).get_type() != token_type::eof)
    {
        auto t = get(0).get_type();
        if (t == token_type::RBRACKET && depth == 0) return;
        pos++;
        if (t == token_type::LBRACKET) depth++;
        else if (t == token_type::RBRACKET) depth--;
        else if (t == token_type::SEMI && depth == 0) return;
    }
}

void Parser::parse_call_args(const std::function<void(std::string, std::unique_ptr<Expression>)>& add)
{
    bool named = false;
    while (!match(token_type::RPARENT))
    {
        std::string n;
        if (get(0).get_type() == token_type::WORDS && get(1).get_type() == token_type::EQ)
        {
            n = get(0).get_text();
            pos += 2;
            named = true;
        }
        else if (named)
            throw std::runtime_error("Positional argument after named argument!");

        add(n, expression());
        match(token_type::COMMA);
    }
}

std::unique_ptr<Expression> Parser::lib_ctor_call(const std::string& type)
{
    const std::string& ctor = lib_types.at(type).ctor;
    if (ctor.empty())
        throw std::runtime_error("Type '" + type + "' has no constructor: use a library function");

    consume(token_type::LPARENT);
    auto f = std::make_unique<FunctionalExpression>(ctor);
    parse_call_args([&](std::string n, std::unique_ptr<Expression> e)
                    { f->add_arg(std::move(n), std::move(e)); });
    return f;
}

