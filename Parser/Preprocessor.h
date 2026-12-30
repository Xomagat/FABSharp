//
// Preprocessor for FAB#: #define/#undef, conditional compilation and macro expansion.
//

#ifndef FABSHARP_PREPROCESSOR_H
#define FABSHARP_PREPROCESSOR_H

#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "Diagnostics.h"

class Token;

struct Macro
{
    bool function_like = false;
    bool variadic = false;
    std::string va_name = "__VA_ARGS__";
    std::vector<std::string> params; // fixed parameters (variadic part is not stored here)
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

    struct CachedModule
    {
        PPSource src;
        int fid = -1;
    };

    std::unordered_map<std::string, Macro> macros;
    // Preprocessed modules keyed by canonical path, so directives of a module
    // are executed once even though `use "..."` loads modules lazily in Parser.
    std::unordered_map<std::string, CachedModule> module_cache;
    std::unordered_set<std::string> visited_modules;
    std::filesystem::path exe_dir;
    int file = -1;

    [[noreturn]] void fail(int line, int col, const std::string& msg) const;

    PPSource expand(const PPSource& in, const std::unordered_set<std::string>& disabled,
                    int depth, const SrcLoc* force) const;
    PPSource substitute(const Macro& m, const std::vector<PPSource>& args,
                        const std::vector<PPSource>& raw_args, const SrcLoc& call) const;

    void handle_directive(const std::string& dir, int line, int col, bool active,
                          std::vector<IfFrame>& conds);
    void parse_define(const std::string& rest, int line, int col);
    // Expands macros in a #if/#elif expression, leaving `defined` operands alone.
    std::string expand_condition(const std::string& expr, int line, int col) const;

    // Processes one file once, splitting it at active `use "..."` boundaries
    // (when follow_uses is true) and recursively expanding imported modules in
    // source order so their #define/#undef apply to the rest of the file.
    PPSource run_file(const std::string& src, int file_id,
                      const std::filesystem::path& base_dir, bool follow_uses);

public:
    explicit Preprocessor(int file = -1,
                          const std::vector<std::string>& defines = {},
                          const std::vector<std::string>& undefines = {});

    bool is_defined(const std::string& name) const;

    // Parses "-DNAME", "-DNAME=value" (a plain name means "1").
    void add_define(const std::string& text, int line = 0);

    // Single file, no module traversal.
    PPSource process(const std::string& src, int file_id = -1);

    // Entry point for a compilation: shares macros across the root file and all
    // imported `use "..."` modules. Modules expanded here are cached for Parser.
    PPSource process_root(const std::string& src, int file_id,
                          const std::filesystem::path& root_path,
                          const std::filesystem::path& exec_dir);

    // Returns preprocessed source of an imported module (from cache when the
    // `use "..."` was already visited during process_root).
    PPSource process_module(const std::filesystem::path& path, int& out_fid);

    // Token locations are in expanded-text coordinates; translate them back.
    void remap(std::vector<Token>& tokens, const PPSource& src) const;
};

#endif // FABSHARP_PREPROCESSOR_H
