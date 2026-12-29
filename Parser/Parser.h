//
// Created by Xomagat on 07.08.2026.
//

#ifndef FABSHARP_PARSER_H
#define FABSHARP_PARSER_H

#include <string>
#include <vector>
#include <memory>
#include <fstream>
#include <filesystem>
#include <functional>
#include <unordered_map>
#include <unordered_set>

#include "AST/BinExpression.h"
#include "AST/ConditionalExpression.h"
#include "AST/Expression.h"
#include "AST/UnaryExpression.h"
#include "AST/ValueExpression.h"
#include "AST/VariableExpression.h"
#include "AST/FunctionalExpression.h"
#include "AST/MethodCallExpression.h"
#include "AST/ListLiteralExpression.h"
#include "AST/DictLiteralExpression.h"
#include "AST/SetLiteralExpression.h"
#include "AST/IsExpression.h"

#include "AST/BuiltinExpressionAndStatement.h"
#include "AST/IndexExprAndStat.h"

#include "AST/Statement.h"
#include "AST/IfStatement.h"
#include "AST/LoopStatement.h"
#include "AST/BreakStatement.h"
#include "AST/ClassStatement.h"
#include "AST/ContinueStatement.h"
#include "AST/ReturnStatement.h"
#include "AST/FunctionStatement.h"
#include "AST/AssigementStatement.h"
#include "AST/IOStatement.h"
#include "AST/UseStatement.h"
#include "AST/IncDecExpression.h"
#include "AST/SwitchStatement.h"

#include "AST/NamedCall.h"

#include "../libs/STDLibInfo.h"

#include "Lexer.h"
#include "Preprocessor.h"

#include "Token.h"
#include "TokenType.h"

struct TemplateDef
{
    std::vector<std::string> params;
    std::vector<Token> tokens; // declaration tokens, self-contained for sub-parsers
    std::string ns;
    SrcLoc loc;
    bool is_class = false;
    bool is_struct = false;
    bool is_interface = false;
};

class Parser
{
private:
    Token eof;
    std::vector<Token> tokens;

    std::unordered_map<std::string, TemplateDef> template_defs;
    std::unordered_set<std::string> template_names;
    std::unordered_set<std::string> active_tparams;
    std::unordered_map<std::string, std::string> instantiated_names;
    std::unordered_set<std::string> instantiating;
    std::vector<std::unique_ptr<Statement>> template_instantiations;

    int pos;
    int size;

    std::string file_id;

    std::filesystem::path base_dir;
    std::filesystem::path exe_dir;
    std::vector<std::string> manifests;
    Preprocessor* pp = nullptr;

    std::vector<std::unique_ptr<Statement>> pending_imports;
    std::unordered_map<std::string, int> native_sym_count;

    std::vector<std::string> ns_stack;
    std::vector<std::string> usings;

    bool no_console = false;

    std::string cur_ns() const;
    std::string qualify(const std::string& n) const;
    std::string resolve(const std::unordered_set<std::string>& known, const std::string& n) const;
    std::string resolve_class(const std::string& n) const { return resolve(class_names, n); }
    std::string resolve_interface(const std::string& n) const { return resolve(interface_names, n); }
    std::string resolve_iface_template(const std::string& n) const;
    std::string resolve_enum(const std::string& n) const  { return resolve(enum_names, n); }
    std::string resolve_lib_type(const std::string& n) const;
    std::string resolve_template(const std::string& n) const;
    std::string resolve_class_template(const std::string& n) const;
    std::string instantiate_template(const std::string& full_name,
                                     const std::vector<std::string>& targs,
                                     const SrcLoc& call);
    int  chain_len(int at);
    std::string chain_text(int at, int len);
    bool at_decl();
    void parse_top(std::vector<std::unique_ptr<Statement>>& out);
    void parse_namespace(std::vector<std::unique_ptr<Statement>>& out);

    void parse_call_args(const std::function<void(std::string, std::unique_ptr<Expression>)>& add);
    std::unique_ptr<Expression> lib_ctor_call(const std::string &type);

    Token get(int relative_position);

    bool saw_try = false;

    std::unique_ptr<Statement> statement();
    std::string parse_type();
    std::unique_ptr<Statement> declarators(const std::string &type, bool is_const, bool class_decl, bool no_semi);
    std::unique_ptr<Statement> assigment_statement(bool no_semi = false);
    std::unique_ptr<Statement> if_else();
    std::unique_ptr<Statement> while_statement();
    std::unique_ptr<Statement> do_while_statement();
    std::unique_ptr<Statement> for_statement();
    std::unique_ptr<Statement> class_definition(bool is_struct = false, size_t stmt_begin = 0,
                                                bool is_abstract = false);
    std::unique_ptr<Statement> interface_definition(size_t stmt_begin = 0);
    std::unique_ptr<Statement> enum_definition();
    std::unique_ptr<Statement> try_statement();
    std::unique_ptr<Statement> switch_statement();
    std::unique_ptr<Statement> statement_or_block();
    std::unique_ptr<Statement> block();

    std::unique_ptr<FunctionDefineStatement> define_function(bool qualified = true, size_t stmt_begin = 0,
                                                             bool allow_abstract = false);
    std::unique_ptr<Statement> native_define();

    std::unique_ptr<Expression> function();
    std::unique_ptr<Expression> expression();
    std::unique_ptr<Expression> ternary();
    std::unique_ptr<Expression> conditional();
    std::unique_ptr<Expression> additive();
    std::unique_ptr<Expression> multiply();
    std::unique_ptr<Expression> unary();
    std::unique_ptr<Expression> postfix();
    std::unique_ptr<Expression> primary();
    std::unique_ptr<Expression> equality();
    std::unique_ptr<Expression> logic_or();
    std::unique_ptr<Expression> logic_and();

    std::unique_ptr<Expression> fstring(const std::string& raw);

    bool match(token_type type);

    Token consume(token_type type);
    std::string consume_name();

    void load_stdlib_manifest(const std::filesystem::path &path);

    std::vector<std::unique_ptr<Statement>> load_fab_module(const std::filesystem::path &path);

    SrcLoc here() { return get(0).loc; }
    [[noreturn]] void fail(const std::string& msg);
    [[noreturn]] void fail_prev(const std::string& msg);
    void synchronize();
    std::unique_ptr<Statement>  statement_impl();
    std::unique_ptr<Expression> primary_impl();
    void  parse_top_impl(std::vector<std::unique_ptr<Statement>>& out);

public:
    Parser(std::vector<Token> tokens, std::filesystem::path base_dir,
           std::filesystem::path exe_dir, std::vector<std::string> manifests,
           Preprocessor* pp = nullptr);

    std::vector<std::unique_ptr<Statement>> parse();
    bool wants_no_console() const { return no_console; }

    // Used when re-parsing an instantiated template body.
    void set_namespace(const std::string& ns)
    {
        if (ns.empty()) return;
        size_t i = 0;
        while (i < ns.size())
        {
            size_t j = ns.find("::", i);
            if (j == std::string::npos) j = ns.size();
            ns_stack.push_back(ns.substr(i, j - i));
            i = j + 2;
        }
    }

    void inherit_templates(const Parser& other)
    {
        template_defs        = other.template_defs;
        template_names       = other.template_names;
        instantiated_names   = other.instantiated_names;
        instantiating        = other.instantiating;
    }

    void adopt_templates(Parser& other)
    {
        for (auto& [k, v] : other.template_defs) template_defs[k] = std::move(v);
        template_names.insert(other.template_names.begin(), other.template_names.end());
    }

    void collect_instantiations(Parser& other)
    {
        for (auto& s : other.template_instantiations) template_instantiations.push_back(std::move(s));
        other.template_instantiations.clear();
    }
};

#endif // FABSHARP_PARSER_H