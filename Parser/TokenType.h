//
// Created by Xomagat on 06.08.2026.
//

#ifndef FABSHARP_TOKENTYPE_H
#define FABSHARP_TOKENTYPE_H

#include <string>
#include <unordered_map>

// Real tokens
enum token_type
{
    NUMBER,         // 1, 2, 3, 4 ,5 ...
    WORDS,          // For const and vars
    TEXT,           // Base string
    CHARS,          // Base chars
    FSTRING,        // Format string

    // keywords
    USE,            // Import files or libs
    WRITE,          // Output command
    WRITELN,        // Output command whit newline
    INPUT_IN,       // Input command
    IF,             // Conditional command (if)
    ELSE,           // Conditional command (else)
    TYPES,          // Types: int, string, bool and another
    CONST,          // Create constants variables
    WHILE,          // Loop command (while)
    FOR,            // Loop command (for)
    DO,             // Loop command (do)
    BREAK,          // For loop command (break)
    CONTINUE,       // For loop command (continue)
    DEFINE,         // Functions command (define)
    NATIVE,         // Native/external declaration
    RETURN,         // Functions command (return)
    CLASS,          // Class
    NEW,            // New class
    STATIC,         // Static class
    PRIVATE,        // Private methods
    PUBLIC,         // Public methods
    PROTECTED,      // Protected methods
    DELETE_KW,      // Delete command
    NAMESPACE,      // Namespace
    THROW,          // Called errors
    CAST,           // Change value type (don`t supported lists, dicts and classes)
    TRY,            // try
    CATCH,          // catch
    FINALLY,        // finally
    STRUCT,         // Struct
    AWAIT,          // Await
    UN,             // unsigned vars
    ENUM,           // enums
    SWITCH,         // switch
    CASE,           // case
    DEFAULT,        // default
    IS,             // Command is
    ABSTRACT,       // Abstract class or method
    OVERRIDE,       // Explicit method override
    INTERFACE,      // Interface declaration

    NULLVAL,        // Value null
    TRUEVAL,        // Value true
    FALSEVAL,       // Value false

    PLUS,           // +
    MINUS,          // -
    MULT,           // *
    DIV,            // /
    MOD,            // %
    EQ,             // =
    PLUSEQ,         // +=
    MINUSEQ,        // -=
    MULTEQ,         // *=
    DIVEQ,          // /=
    MODEQ,          // %=
    CEQ,            // ==
    NOT,            // !
    NEQ,            // !=
    SEMI,           // ;
    COLON,          // :
    COMMA,          // ,
    DOT,            // .
    LT,             // <
    GT,             // >
    LTEQ,           // <=
    GTEQ,           // >=
    AMP,            // &
    AND,            // &&
    BAR,            // |
    OR,             // ||
    ARROW,          // ->
    TILDE,          // ~
    INC,            // ++
    DEC,            // --
    SCOPE,          // ::
    QMARK,          // ?

    LPARENT,        // (
    RPARENT,        // )
    LBRACKET,       // {
    RBRACKET,       // }
    LSQUARE,        // [
    RSQUARE,        // ]

    eof,            // End of File
};

// Tokens for error
inline std::unordered_map<token_type, std::string> tokens_string = {
    {NUMBER,     "number"},
    {WORDS,      "var_id"},
    {TEXT,       "text"},
    {CHARS,      "symbol"},
    {FSTRING,    "f-string"},

    {WRITE,      "write"},
    {WRITELN,    "writeln"},
    {INPUT_IN,   "input_in"},
    {IF,         "if"},
    {ELSE,       "else"},
    {TYPES,      "type"},
    {CONST,      "const"},
    {WHILE,      "while"},
    {FOR,        "for"},
    {DO,         "do"},
    {BREAK,      "break"},
    {CONTINUE,   "continue"},
    {DEFINE,     "define"},
    {NATIVE,     "native"},
    {RETURN,     "return"},
    {CLASS,      "class"},
    {NEW,        "new"},
    {PRIVATE,    "private"},
    {PUBLIC,     "public"},
    {DELETE_KW,  "delete"},
    {NAMESPACE,  "namespace"},
    {THROW,      "throw"},
    {CAST,       "cast"},
    {TRY,        "try"},
    {CATCH,      "catch"},
    {FINALLY,    "finally"},
    {STRUCT,     "struct"},
    {AWAIT,      "await"},
    {UN,         "un"},
    {ENUM,       "enum"},
    {SWITCH,     "switch"},
    {CASE,       "case"},
    {DEFAULT,    "default"},
    {IS,         "is"},
    {ABSTRACT,   "abstract"},
    {OVERRIDE,   "override"},
    {INTERFACE,  "interface"},

    {NULLVAL,    "null"},
    {TRUEVAL,    "true"},
    {FALSEVAL,   "false"},

    {PLUS,       "+"},
    {MINUS,      "-"},
    {MULT,       "*"},
    {DIV,        "/"},
    {MOD,        "%"},
    {EQ,         "="},
    {PLUSEQ,     "+="},
    {MINUSEQ,    "-="},
    {MULTEQ,     "*="},
    {DIVEQ,      "/="},
    {MODEQ,      "%="},
    {CEQ,        "=="},
    {NOT,        "!"},
    {NEQ,        "!="},
    {SEMI,       ";"},
    {COLON,      ":"},
    {COMMA,      ","},
    {DOT,        "."},
    {LT,         "<"},
    {GT,         ">"},
    {LTEQ,       "<="},
    {GTEQ,       ">="},
    {AMP,        "&"},
    {AND,        "&&"},
    {BAR,        "|"},
    {OR,         "||"},
    {ARROW,      "->"},
    {TILDE,      "~"},
    {INC,        "++"},
    {DEC,        "--"},
    {SCOPE,      "::"},
    {QMARK,      "?"},

    {LPARENT,    "("},
    {RPARENT,    ")"},
    {LBRACKET,   "{"},
    {RBRACKET,   "}"},
    {LSQUARE,    "["},
    {RSQUARE,    "]"},

    {eof,        "end of file"},
};

#endif //FABSHARP_TOKENTYPE_H
