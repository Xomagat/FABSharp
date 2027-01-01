//
// Created by Xomagat on 06.08.2026.
//

#include "Lexer.h"

#include <stdexcept>

// vars

// funcs
Lexer::Lexer(std::string code, int file)
{
    OPERATION_CHARS = "+-*/%(){}[]=;:.,<>!&|~?";
    OPERATORS = {
        {"++", token_type::INC},
        {"--", token_type::DEC},
        {"::", token_type::SCOPE},

        {"+", token_type::PLUS},
        {"-", token_type::MINUS},
        {"*", token_type::MULT},
        {"/", token_type::DIV},
        {"%", token_type::MOD},
        {"=", token_type::EQ},
        {";", token_type::SEMI},
        {":", token_type::COLON},
        {",", token_type::COMMA},
        {".", token_type::DOT},
        {"?", token_type::QMARK},

        {"+=", token_type::PLUSEQ},
        {"-=", token_type::MINUSEQ},
        {"*=", token_type::MULTEQ},
        {"/=", token_type::DIVEQ},
        {"%=", token_type::MODEQ},

        {"{", token_type::LBRACKET},
        {"}", token_type::RBRACKET},
        {"(", token_type::LPARENT},
        {")", token_type::RPARENT},
        {"[", token_type::LSQUARE},
        {"]", token_type::RSQUARE},

        {"!", token_type::NOT},
        {"&", token_type::AMP},
        {"|", token_type::BAR},

        {"==", token_type::CEQ},
        {"!=", token_type::NEQ},
        {"<", token_type::LT},
        {">", token_type::GT},
        {"<=", token_type::LTEQ},
        {">=", token_type::GTEQ},

        {"&&", token_type::AND},
        {"||", token_type::OR},
        {"->", token_type::ARROW},
        {"~",  token_type::TILDE},
    };

    this->code = code;
    this->file = file;

    length = code.length();
    pos = 0;

    tokens = std::vector<Token>();
    tokens.reserve(code.size() / 4 + 16);
}

std::vector<Token> Lexer::tokenize()
{
    while (pos < length)
    {
        char current = peek(0);
        size_t before = tokens.size();
        int s = pos, sl = line, sc = pos - line_start + 1;

        if (isdigit((unsigned char)current))
        {
            tokenize_number();
        }
        else if (current == '"')
        {
            tokenize_string();

            while (true)
            {
                int temp_pos = pos;
                int temp_line = line;
                int temp_line_start = line_start;

                while (temp_pos < length && isspace((unsigned char)code[temp_pos]))
                {
                    if (code[temp_pos] == '\n') {
                        temp_line++;
                        temp_line_start = temp_pos + 1;
                    }
                    temp_pos++;
                }

                if (temp_pos < length && code[temp_pos] == '"')
                {
                    pos = temp_pos;
                    line = temp_line;
                    line_start = temp_line_start;

                    std::string old_text = tokens.back().get_text();
                    tokens.pop_back();

                    tokenize_string();

                    std::string new_text = tokens.back().get_text();
                    tokens.back().set_text(old_text + new_text);
                }
                else
                {
                    break;
                }
            }
        }
        else if (current == '\'')
        {
            tokenize_char();
        }
        else if (isalpha((unsigned char)current) || current == '_')
        {
            tokenize_word();
        }
        else if (current == '$' && peek(1) == '"')
        {
            next();                 // skip $
            tokenize_fstring();
        }
        else if (OPERATION_CHARS.find(current) != std::string::npos)
        {
            tokenize_operation();
        }
        else
        {
            next(); // whitespaces
        }

        for (size_t i = before; i < tokens.size(); ++i)
            tokens[i].loc = {file, sl, sc, pos - s};
    }

    return tokens;
}

void Lexer::append_escape(std::string& buffer, char& current)
{
    // current is the char after '\'
    switch (current)
    {
    case '"':  current = next(); buffer.push_back('"');   return;
    case '\'': current = next(); buffer.push_back('\'');  return;
    case 'n':  current = next(); buffer.push_back('\n');  return;
    case 'r':  current = next(); buffer.push_back('\r');  return;
    case 't':  current = next(); buffer.push_back('\t');  return;
    case '0':  current = next(); buffer.push_back('\0');  return;
    case 'a':  current = next(); buffer.push_back('\a');  return;
    case 'b':  current = next(); buffer.push_back('\b');  return;
    case 'f':  current = next(); buffer.push_back('\f');  return;
    case 'v':  current = next(); buffer.push_back('\v');  return;
    case '\\': current = next(); buffer.push_back('\\');  return;
    case 'x': case 'X':
    {
        auto hex = [&](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
            return -1;
        };

        char prefix = current;
        char h1 = next(); // consume prefix, get first hex digit
        int v1 = hex(h1);
        if (v1 < 0)
            error(std::string("Invalid \\") + prefix + " escape: expected hex digit");

        int value = v1;
        char h2 = next(); // consume first hex digit, get next char
        int v2 = hex(h2);
        if (v2 >= 0)
        {
            value = (v1 << 4) | v2;
            current = next(); // consume second hex digit
        }
        else
        {
            current = h2;
        }
        buffer.push_back(static_cast<char>(value));
        return;
    }
    case 'o': case 'O':
    {
        char prefix = current;
        char d = next(); // consume prefix, get first octal digit
        if (d < '0' || d > '7')
            error(std::string("Invalid \\") + prefix + " escape: expected octal digit");

        int value = d - '0';
        for (int i = 0; i < 2; ++i)
        {
            char nd = peek(1);
            if (nd < '0' || nd > '7') break;
            int next_val = value * 8 + (nd - '0');
            if (next_val > 255)
                error(std::string("Invalid \\") + prefix + " escape: value out of range");
            d = next();
            value = next_val;
        }
        current = next(); // consume last octal digit
        buffer.push_back(static_cast<char>(value));
        return;
    }
    case 'B':
    {
        char d = next(); // consume 'B', get first binary digit
        if (d != '0' && d != '1')
            error("Invalid \\B escape: expected binary digit");

        int value = d - '0';
        for (int i = 0; i < 7; ++i)
        {
            char nd = peek(1);
            if (nd != '0' && nd != '1') break;
            d = next();
            value = value * 2 + (nd - '0');
        }
        current = next(); // consume last binary digit
        buffer.push_back(static_cast<char>(value));
        return;
    }
    }

    buffer.push_back('\\');
}

void Lexer::tokenize_word()
{
    std::string buffer;
    char current = peek(0);

    while (true)
    {
        if (!isalnum((unsigned char)current) && current != '_')
            break;
        buffer.push_back(current);
        current = next();
    }

    static const std::unordered_map<std::string, token_type> keywords = {
        {"use",        token_type::USE},
        {"write",      token_type::WRITE},
        {"writeln",    token_type::WRITELN},
        {"input_in",   token_type::INPUT_IN},
        {"if",         token_type::IF},
        {"else",       token_type::ELSE},
        {"while",      token_type::WHILE},
        {"for",        token_type::FOR},
        {"do",         token_type::DO},
        {"break",      token_type::BREAK},
        {"continue",   token_type::CONTINUE},
        {"define",     token_type::DEFINE},
        {"native",     token_type::NATIVE},
        {"return",     token_type::RETURN},
        {"null",       token_type::NULLVAL},
        {"true",       token_type::TRUEVAL},
        {"false",      token_type::FALSEVAL},
        {"int",        token_type::TYPES},
        {"double",     token_type::TYPES},
        {"float",      token_type::TYPES},
        {"short",      token_type::TYPES},
        {"long",       token_type::TYPES},
        {"string",     token_type::TYPES},
        {"bool",       token_type::TYPES},
        {"void",       token_type::TYPES},
        {"char",       token_type::TYPES},
        {"list",       token_type::TYPES},
        {"dict",       token_type::TYPES},
        {"set",        token_type::TYPES},
        {"auto",       token_type::TYPES},
        {"const",      token_type::CONST},
        {"class",      token_type::CLASS},
        {"abstract",   token_type::ABSTRACT},
        {"new",        token_type::NEW},
        {"static",     token_type::STATIC},
        {"private",    token_type::PRIVATE},
        {"public",     token_type::PUBLIC},
        {"protected",  token_type::PROTECTED},
        {"delete",     token_type::DELETE_KW},
        {"namespace",  token_type::NAMESPACE},
        {"throw",      token_type::THROW},
        {"cast",       token_type::CAST},
        {"try",        token_type::TRY},
        {"catch",      token_type::CATCH},
        {"finally",    token_type::FINALLY},
        {"struct",     token_type::STRUCT},
        {"await",      token_type::AWAIT},
        {"un",         token_type::UN},
        {"enum",       token_type::ENUM},
        {"switch",     token_type::SWITCH},
        {"case",       token_type::CASE},
        {"default",    token_type::DEFAULT},
        {"is",         token_type::IS},
        {"override",   token_type::OVERRIDE},
        {"interface",  token_type::INTERFACE},
    };

    auto it = keywords.find(buffer);
    if (it != keywords.end())
    {
        add_token(it->second, buffer);
    }
    else
    {
        add_token(token_type::WORDS, buffer);
    }
}

void Lexer::tokenize_fstring()
{
    next(); // skip "
    std::string buffer;
    char current = peek(0);
    int depth = 0;
    bool in_str = false;

    while (current != '\0')
    {
        if (depth == 0)
        {
            if (current == '"') break;

            if (current == '{' && peek(1) == '{') { buffer += "{{"; next(); current = next(); continue; }
            if (current == '}' && peek(1) == '}') { buffer += "}}"; next(); current = next(); continue; }

            if (current == '{')
            {
                depth = 1;
                buffer.push_back(current);
                current = next();
                continue;
            }

            if (current == '\\')
            {
                current = next();
                append_escape(buffer, current);
                continue;
            }

            buffer.push_back(current);
            current = next();
        }
        else
        {
            if (current == '"') in_str = !in_str;
            else if (!in_str && current == '{') depth++;
            else if (!in_str && current == '}') depth--;

            buffer.push_back(current);
            current = next();
        }
    }

    if (current == '\0' || depth != 0)
        error("Unterminated f-string!");

    next(); // skip "
    add_token(token_type::FSTRING, buffer);
}

void Lexer::tokenize_string()
{
    next(); // skip "
    std::string buffer;
    char current = peek(0);

    while (current != '"' && current != '\0')
    {
        if (current == '\\')
        {
            current = next();
            append_escape(buffer, current);
            continue;
        }

        buffer.push_back(current);
        current = next();
    }
    next(); // skip "

    add_token(token_type::TEXT, buffer);
}

void Lexer::tokenize_char()
{
    next(); // skip '
    std::string buffer;
    char current = peek(0);

    while (current != '\'' && current != '\0')
    {
        if (current == '\\')
        {
            current = next();
            append_escape(buffer, current);
            continue;
        }

        buffer.push_back(current);
        current = next();
    }
    next(); // skip '

    add_token(token_type::CHARS, buffer);
}

void Lexer::tokenize_radix_number(int base, int s, int sc)
{
    std::string digits;
    char current = peek(0);

    auto is_valid_digit = [&](char c) -> bool {
        c = tolower((unsigned char)c);
        if (base == 2)  return c == '0' || c == '1';
        if (base == 8)  return c >= '0' && c <= '7';
        if (base == 16) return isdigit((unsigned char)c) || (c >= 'a' && c <= 'f');
        return false;
    };

    while (true)
    {
        if (current == '_')
        {
            if (!is_valid_digit(peek(1))) break;
            current = next();
            continue;
        }
        if (!is_valid_digit(current))
            break;

        digits.push_back(current);
        current = next();
    }

    if (digits.empty())
    {
        g_diags.push_back(FabError("Expected digits after base prefix!",
                                   {file, line, sc, pos - s}));
        add_token(token_type::NUMBER, "0");
        return;
    }

    if (isdigit((unsigned char)current))
    {
        while (isalnum((unsigned char)peek(0)) || peek(0) == '_') next();
        g_diags.push_back(FabError("Invalid digit for this number base!",
                                   {file, line, sc, pos - s}));
        add_token(token_type::NUMBER, "0");
        return;
    }

    std::string decimal_str;
    try
    {
        unsigned long long val = std::stoull(digits, nullptr, base);
        decimal_str = std::to_string(val);
    }
    catch (...)
    {
        g_diags.push_back(FabError("Integer literal is too large!",
                                   {file, line, sc, pos - s}));
        decimal_str = "0";
    }

    char sf = peek(0);
    if ((sf == 'L' || sf == 'l' || sf == 's' || sf == 'S')
        && !isalnum((unsigned char)peek(1)) && peek(1) != '_')
    {
        decimal_str.push_back((sf == 'l' || sf == 'L') ? 'L' : 's');
        next();
    }

    add_token(token_type::NUMBER, decimal_str);
}

void Lexer::tokenize_number()
{
    int s = pos, sc = pos - line_start + 1;

    if (peek(0) == '0')
    {
        char p1 = tolower((unsigned char)peek(1));
        if (p1 == 'x' || p1 == 'b' || p1 == 'o')
        {
            next();
            next();
            int base = (p1 == 'x') ? 16 : (p1 == 'b' ? 2 : 8);
            tokenize_radix_number(base, s, sc);
            return;
        }
    }
    std::string buffer;
    bool is_float = false;
    char current = peek(0);

    while (true)
    {
        if (current == '_')
        {
            if (!isdigit((unsigned char)peek(1))) break;
            current = next();
            continue;
        }
        if (current == '.')
        {
            if (!isdigit((unsigned char)peek(1))) break;
            if (is_float)
            {
                int ec = pos - line_start + 1;
                while (isdigit((unsigned char)peek(0)) || peek(0) == '.' || peek(0) == '_') next();

                g_diags.push_back(FabError("Incorrect notation of a real number!",
                                           {file, line, sc, pos - s}));
                add_token(token_type::NUMBER, "0");
                return;
            }
            is_float = true;
        }
        else if (!isdigit((unsigned char)current))
            break;

        buffer.push_back(current);
        current = next();
    }

    if ((current == 'e' || current == 'E') &&
        (isdigit((unsigned char)peek(1)) || ((peek(1) == '+' || peek(1) == '-') && isdigit((unsigned char)peek(2)))))
    {
        buffer.push_back('e');
        current = next();
        if (current == '+' || current == '-') { buffer.push_back(current); current = next(); }
        while (isdigit((unsigned char)current)) { buffer.push_back(current); current = next(); }
    }

    char sf = current;
    if ((sf == 'f' || sf == 'F' || sf == 'd' || sf == 'D' || sf == 'L' || sf == 'l' || sf == 's' || sf == 'S')
        && !isalnum((unsigned char)peek(1)) && peek(1) != '_')
    {
        buffer.push_back(sf == 'l' ? 'L' : (char)tolower(sf) == 'l' ? 'L' : (char)tolower(sf));
        next();
    }

    add_token(token_type::NUMBER, buffer);
}

void Lexer::tokenize_operation()
{
    if (peek(0) == '/')
    {
        if (peek(1) == '/') { next(); next(); tokenize_comment(); return; }
        if (peek(1) == '*') { next(); next(); tokenize_mcomment(); return; }
    }

    std::string one(1, peek(0));
    std::string two = one + peek(1);

    if (OPERATORS.contains(two))
    {
        add_token(OPERATORS.at(two));
        next(); next();
        return;
    }

    if (OPERATORS.contains(one))
    {
        add_token(OPERATORS.at(one));
        next();
        return;
    }

    error("Unknown operator: " + one);
}

void Lexer::add_token(token_type type)
{
    add_token(type, "");
}

void Lexer::add_token(token_type type, std::string text)
{
    tokens.push_back(Token(type, text));
}

char Lexer::peek(int relative_position)
{
    int position = pos + relative_position;
    if (position >= length)
        return '\0';

    return code[position];
}

char Lexer::next()
{
    if (pos < length && code[pos] == '\n') { line++; line_start = pos + 1; }
    pos++;
    return peek(0);
}

void Lexer::tokenize_comment()
{
    char current = peek(0);

    while (current != '\n' && current != '\0')
    {
        current = next();
    }
}

void Lexer::tokenize_mcomment()
{
    char current = peek(0);

    while (true)
    {
        if (current == '\0') error("Missing close tag: '*/'!");
        if (current == '*' && peek(1) == '/') break;
        current = next();
    }

    next(); next();
}

void Lexer::error(const std::string& msg)
{
    throw FabError(msg, {file, line, pos - line_start + 1, 1});
}