//
// Created by Xomagat on 06.08.2026.
//

#ifndef FABSHARP_LEXER_H
#define FABSHARP_LEXER_H

#include <string>
#include <vector>
#include <unordered_map>

#include "Token.h"
#include "TokenType.h"

class Lexer
{
private:
    std::string OPERATION_CHARS;
    std::unordered_map<std::string, token_type> OPERATORS;

    std::string code;           // code
    std::vector<Token> tokens;  // tokens

    int pos;                    // position now
    int length;                 // code length

    int file, line = 1, line_start = 0;
    [[noreturn]] void error(const std::string& msg);

    // helpers func
    void add_token(token_type type);
    void add_token(token_type type, std::string text);

    char peek(int relative_position);
    char next();

    void tokenize_number();
    void tokenize_hex_number();
    void tokenize_operation();
    void tokenize_word();
    void tokenize_string();
    void tokenize_fstring();
    void tokenize_char();
    void tokenize_radix_number(int base, int s, int sc);
    void tokenize_comment();
    void tokenize_mcomment();
    void append_escape(std::string& buffer, char& current);

public:
    Lexer(std::string code, int file = -1);

    std::vector<Token> tokenize();
};

#endif //FABSHARP_LEXER_H
