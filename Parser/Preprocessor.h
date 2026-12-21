//
// Preprocessor for FAB#: #define/#undef, conditional compilation and macro expansion.
//

#ifndef FABSHARP_PREPROCESSOR_H
#define FABSHARP_PREPROCESSOR_H

#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Diagnostics.h"

class Token;

struct Macro
{
    bool function_like = false;
    std::vector<std::string> params;
    std::string body;
    SrcLoc def;
};

// Text fed to the Lexer plus a map back to the original source.
// For characters produced by a macro, origin points at the invocation.
struct PPSource
{
    std::string text;
    std::vector<SrcLoc> origin;
};

class Preprocessor
{
private:
    struct IfFrame
    {
        bool parent_active = false; // was the enclosing branch active?
        bool taken = false;         // a branch has already been selected
        bool active = false;        // current branch is being emitted
    };

    std::unordered_map<std::string, Macro> macros;
    std::vector<IfFrame> conds;
    int file = -1;

    [[noreturn]] void fail(int line, int col, const std::string& msg) const;

    PPSource expand(const PPSource& in, const std::unordered_set<std::string>& disabled,
                    int depth, const SrcLoc* force) const;
    PPSource substitute(const Macro& m, const std::vector<PPSource>& args, const SrcLoc& call) const;

    void handle_directive(const std::string& dir, int line, int col, bool active);
    void parse_define(const std::string& rest, int line, int col);

public:
    explicit Preprocessor(int file = -1,
                          const std::vector<std::string>& defines = {},
                          const std::vector<std::string>& undefines = {});

    bool is_defined(const std::string& name) const;

    // Parses "-DNAME", "-DNAME=value" (a plain name means "1").
    void add_define(const std::string& text, int line = 0);

    PPSource process(const std::string& src, int file_id = -1);

    // Token locations are in expanded-text coordinates; translate them back.
    void remap(std::vector<Token>& tokens, const PPSource& src) const;
};

#endif // FABSHARP_PREPROCESSOR_H
