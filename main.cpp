#include <cstring>
#include <iostream>
#include <vector>
#include <string>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <filesystem>

#include "Parser/Lexer.h"
#include "Parser/Preprocessor.h"
#include "Parser/Parser.h"

#include "CodeGen/Compile.h"

#ifdef _WIN32
#include <windows.h>
inline std::filesystem::path get_executable_dir()
{
    char buffer[MAX_PATH];
    DWORD len = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
    return std::filesystem::path(std::string(buffer, len)).parent_path();
}
#else
#include <unistd.h>
#include <sys/wait.h>
inline std::filesystem::path get_executable_dir()
{
    char buffer[4096];
    ssize_t len = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (len < 0) return std::filesystem::current_path();
    buffer[len] = '\0';
    return std::filesystem::path(buffer).parent_path();
}
#endif

static int run_process(const std::vector<std::string>& args)
{
    if (args.empty()) return -1;
#ifdef _WIN32
    std::string cmdline;
    for (size_t i = 0; i < args.size(); ++i)
    {
        if (i) cmdline += ' ';
        const std::string& a = args[i];
        bool need_q = a.empty() || a.find_first_of(" \t\"") != std::string::npos;
        if (!need_q) { cmdline += a; continue; }
        cmdline += '"';
        size_t bs = 0;
        for (char c : a)
        {
            if (c == '\\') { ++bs; }
            else if (c == '"') { cmdline.append(bs * 2 + 1, '\\'); cmdline += '"'; bs = 0; }
            else { cmdline.append(bs, '\\'); bs = 0; cmdline += c; }
        }
        cmdline.append(bs * 2, '\\');
        cmdline += '"';
    }
    STARTUPINFOA si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(nullptr, cmdline.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi))
        return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0)
    {
        std::vector<char*> argv;
        argv.reserve(args.size() + 1);
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        execv(argv[0], argv.data());
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
#endif
}

// App Settings
#define VERSION "0.6"

struct CliOptions
{
    std::string input;
    std::string output;
    bool compile_only = false;
    bool emit_asm     = false;
    bool emit_llvm    = false;
    bool check_only   = false;
    bool run          = false;
    bool keep_obj     = false;
    bool verbose      = false;
    bool gui_subsystem = false;
    std::vector<std::string> defines;
    std::vector<std::string> undefines;
    CompileOptions co;
};

std::vector<std::string> libs;
std::vector<std::string> manifests;

#ifdef _WIN32
// Win32 GUI functions live in user32.lib (Windows SDK). Find it at compile time
// so the compiler works both from a plain shell and from a VS developer prompt.
static std::string find_windows_sdk_lib_dir()
{
    namespace fs = std::filesystem;
    fs::path best;

    auto consider = [&](const fs::path& root) {
        std::error_code ec;
        if (!fs::is_directory(root, ec)) return;
        for (auto& e : fs::directory_iterator(root, ec)) {
            if (!e.is_directory(ec)) continue;
            fs::path p = e.path() / "um" / "x64";
            if (fs::exists(p / "user32.lib", ec) &&
                (best.empty() || e.path().filename() > best.parent_path().parent_path().filename()))
                best = p;
        }
    };

    consider("C:/Program Files (x86)/Windows Kits/10/Lib");
    consider("C:/Program Files/Windows Kits/10/Lib");

    if (const char* env_lib = std::getenv("LIB")) {
        std::istringstream iss(env_lib);
        std::string part;
        while (std::getline(iss, part, ';')) {
            fs::path p(part);
            if (!part.empty() && fs::exists(p / "user32.lib")) return p.string();
        }
    }
    return best.string();
}
#endif

void info()
{
    std::cout
        << "FAB# Compiler\tv" << VERSION << "\n\n"
        << "Usage: fab [options] script.fab\n\n"
        << "Options:\n"
        << "  -h, --help        show this message\n"
        << "  -v, --version     show version\n"
        << "  -o <file>         output file name\n"
        << "  -O0 -O1 -O2 -O3   optimization level (default -O2)\n"
        << "  -Os, -Oz          optimize for size\n"
        << "  -c                compile only, do not link (.o)\n"
        << "  -S                emit assembly (.s)\n"
        << "  --emit-llvm       emit LLVM IR (.ll)\n"
        << "  --check           parse only, no code generation\n"
        << "  -r, --run         run the program after build\n"
        << "  --keep-obj        keep the object file after linking\n"
        << "  --cpu=<name>      target CPU (default x86-64-v3)\n"
        << "  --lib=<file>      add a .obj/.lib (or .a) to the link\n"
        << "  --MFT=<file>      load an external .manifest for `use`\n"
        << "  -DNAME[=value]    define a macro (default value: 1)\n"
        << "  -UNAME            undefine a macro\n"
        << "  --emit-manifest=<file>  write exported function manifest (with -c)\n"
        << "  -V, --verbose     print build stages\n";
}

int parse_args(int argc, char** argv, CliOptions& o)
{
    for (int i = 1; i < argc; ++i)
    {
        std::string a = argv[i];

        if      (a == "-h" || a == "--help")    { info(); return 0; }
        else if (a == "-v" || a == "--version") { std::cout << "FAB# v" << VERSION << std::endl; return 0; }
        else if (a == "-o")
        {
            if (i + 1 >= argc) { std::cout << "Option -o needs a file name!" << std::endl; return 2; }
            o.output = argv[++i];
        }
        else if (a == "-O0") o.co.opt_level = 0;
        else if (a == "-O1") o.co.opt_level = 1;
        else if (a == "-O2") o.co.opt_level = 2;
        else if (a == "-O3") o.co.opt_level = 3;
        else if (a == "-Os") o.co.size_opt = 's';
        else if (a == "-Oz") o.co.size_opt = 'z';
        else if (a == "-c")  o.compile_only = true;
        else if (a == "-S")  o.emit_asm = true;
        else if (a == "--emit-llvm") o.emit_llvm = true;
        else if (a == "--check")     o.check_only = true;
        else if (a == "-r" || a == "--run") o.run = true;
        else if (a == "--keep-obj")  o.keep_obj = true;
        else if (a == "-V" || a == "--verbose") o.verbose = o.co.verbose = true;
        else if (a.starts_with("--cpu=")) o.co.cpu = a.substr(6);
        else if (a.starts_with("--emit-manifest=")) o.co.manifest_path = a.substr(16);
        else if (a.starts_with("--lib=")) libs.push_back(a.substr(6));
        else if (a.starts_with("--MFT=")) manifests.push_back(a.substr(6));
        else if (a == "-D")
        {
            if (i + 1 >= argc) { std::cout << "Option -D needs a macro name!" << std::endl; return 2; }
            o.defines.push_back(argv[++i]);
        }
        else if (a.starts_with("-D")) o.defines.push_back(a.substr(2));
        else if (a == "-U")
        {
            if (i + 1 >= argc) { std::cout << "Option -U needs a macro name!" << std::endl; return 2; }
            o.undefines.push_back(argv[++i]);
        }
        else if (a.starts_with("-U")) o.undefines.push_back(a.substr(2));
        else if (a.starts_with("-") && a.size() > 1)
        {
            std::cout << "Unknown option: " << a << " (try --help)" << std::endl;
            return 2;
        }
        else if (o.input.empty()) o.input = a;
        else { std::cout << "Only one input file is supported!" << std::endl; return 2; }
    }

    if (o.input.empty()) { std::cout << "Invalid argument!" << std::endl; return 2; }
    return -1;
}

bool diag_color()
{
    static int on = -1;
    if (on >= 0) return on;
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    DWORD m = 0;
    on = GetConsoleMode(h, &m) && SetConsoleMode(h, m | 0x0004);
#else
    on = isatty(2);
#endif
    return on;
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif

    CliOptions o;
    int rc = parse_args(argc, argv, o);
    if (rc >= 0) return rc;

    std::ifstream file(o.input);
    if (!file.is_open())
    {
        std::cout << "Error opening file!" << std::endl;
        return 1;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    std::string input = buffer.str();

    try
    {
        namespace fs = std::filesystem;
        fs::path in_path = o.input;
        fs::path stem    = in_path;  stem.replace_extension("");

        if (!o.co.manifest_path.empty() && !o.compile_only)
            throw std::runtime_error("--emit-manifest requires -c!");
        o.co.lib_mode = o.compile_only;

        if (o.verbose) std::cout << "[fab] lexing + parsing " << in_path << "\n";
        int fid = add_source(in_path.string(), input);

        std::vector<std::string> builtin_defines = o.defines;
        builtin_defines.insert(builtin_defines.begin(), {"__FAB__=1", "__FAB_VERSION__=\"" VERSION "\""});
        Preprocessor pp(fid, builtin_defines, o.undefines);
        PPSource src = pp.process(input, fid);

        auto tokens = Lexer(src.text, fid).tokenize();
        pp.remap(tokens, src);
        Parser parser(tokens, in_path.parent_path(), get_executable_dir(), manifests, &pp);
        auto statements = parser.parse();
        o.gui_subsystem = o.gui_subsystem || parser.wants_no_console();
        if (!g_diags.empty()) { print_all_diags(); return 1; }

        if (o.check_only)
        {
            std::cout << "OK: no syntax errors" << std::endl;
            return 0;
        }

#ifdef _WIN32
        const std::string obj_ext = ".obj", exe_ext = ".exe";
#else
        const std::string obj_ext = ".o",   exe_ext = "";
#endif
        std::string objFile = in_path.string() + obj_ext;
        std::string exeFile = o.output.empty() ? stem.string() + exe_ext : o.output;

        fs::path out_path = o.output.empty() ? fs::path(objFile) : fs::path(o.output);
        bool archive_output = o.compile_only
            && (out_path.extension() == ".lib" || out_path.extension() == ".a");

        bool only_text = (o.emit_asm || o.emit_llvm) && !o.compile_only;

        if (o.emit_llvm) o.co.ir_path  = (only_text && !o.emit_asm && !o.output.empty()) ? o.output : stem.string() + ".ll";
        if (o.emit_asm)  o.co.asm_path = (only_text && !o.emit_llvm && !o.output.empty()) ? o.output : stem.string() + ".s";
        o.co.skip_obj = only_text;

        if (o.compile_only)
        {
            if (archive_output)
            {
                fs::path tmp = out_path;
                tmp.replace_extension(obj_ext);
                objFile = tmp.string();
            }
            else if (!o.output.empty())
            {
                objFile = o.output;
            }

            if (o.co.manifest_path.empty())
            {
                fs::path manifest = out_path;
                manifest.replace_extension(".manifest");
                o.co.manifest_path = manifest.string();
            }
        }

        if (o.verbose) std::cout << "[fab] generating code (-O" << o.co.opt_level << ")\n";
        compile(statements, objFile, o.co);
        print_warnings();
        if (!g_diags.empty()) { print_all_diags(); return 1; }

        if (only_text)
        {
            std::cout << "Success!" << std::endl;
            return 0;
        }

        auto exe = get_executable_dir();

        if (o.compile_only)
        {
            if (archive_output)
            {
                std::vector<std::string> ar_args;
#ifdef _WIN32
                ar_args = {(exe / "tools" / "lar.exe").string(), "r", o.output, objFile};
#else
                ar_args = {"ar", "rcs", o.output, objFile};
#endif
                if (o.verbose)
                {
                    std::cout << "[fab] archiving: ";
                    for (const auto& a : ar_args) std::cout << a << ' ';
                    std::cout << "\n";
                }
                if (run_process(ar_args) != 0)
                    throw std::runtime_error("Cannot create library '" + o.output + "'!");
                if (!o.keep_obj)
                {
                    std::error_code ec;
                    fs::remove(objFile, ec);
                }
                std::cout << "Success! Library: " << o.output
                          << " (manifest: " << o.co.manifest_path << ")" << std::endl;
            }
            else
            {
                std::cout << "Success! Object file: " << objFile
                          << " (manifest: " << o.co.manifest_path << ")" << std::endl;
            }
            return 0;
        }
        auto tl  = exe / "tools";
        std::vector<std::string> link_args;

#ifndef _WIN32
        auto glib = tl / "glibc";

        std::vector<std::string> libm_files;
        for (auto& e : fs::directory_iterator(glib))
        {
            auto n = e.path().filename().string();
            if (n.starts_with("libm") && n.ends_with(".a"))
                libm_files.push_back(e.path().string());
        }
        std::sort(libm_files.begin(), libm_files.end());
        if (libm_files.empty())
            throw std::runtime_error("libm*.a not found in tools/glibc! Install glibc-static.");

        link_args = {
            (tl / "ld.lld").string(), "-static",
            (glib / "crt1.o").string(), (glib / "crti.o").string(),
            objFile,
            "--start-group",
            (exe / "lib" / "libfabstd.a").string(),
        };
        for (auto& f : libm_files) link_args.push_back(f);
        link_args.push_back((glib / "libc.a").string());
        link_args.push_back((glib / "libgcc.a").string());
        link_args.push_back((glib / "libgcc_eh.a").string());
        for (auto& f : libs) link_args.push_back(f);
        link_args.push_back("--end-group");
        link_args.push_back((glib / "crtn.o").string());
        link_args.push_back("-o");
        link_args.push_back(exeFile);
        // GUI backend on Linux uses X11 via dlopen(), so no extra link lib needed.
#else
        link_args = {
            (tl / "lld-link.exe").string(),
            (tl / "crt" / "crt2.o").string(),
            (tl / "crt" / "crtbegin.o").string(),
            objFile,
            (tl / "crt" / "crtend.o").string(),
            "/out:" + exeFile,
            o.gui_subsystem ? "/subsystem:windows" : "/subsystem:console",
            "/entry:mainCRTStartup",
            "/LIBPATH:" + (tl / "libs").string(),
            "libmingw32.a", "libmingwex.a", "libmsvcrt.a", "libkernel32.a", "libgcc.a",
        };
        std::string sdk_lib = find_windows_sdk_lib_dir();
        if (!sdk_lib.empty()) {
            link_args.push_back("/LIBPATH:" + sdk_lib);
            link_args.push_back("user32.lib");
        } else {
            // Fallback for toolchains that bundle a MinGW import library.
            link_args.push_back("libuser32.a");
        }
        link_args.push_back("/LIBPATH:" + (exe / "lib").string());
        link_args.push_back("fabstd.lib");
        for (auto& f : libs) link_args.push_back(f);
#endif

        if (o.verbose)
        {
            std::cout << "[fab] linking:";
            for (auto& a : link_args) std::cout << ' ' << a;
            std::cout << "\n";
        }
        int code = run_process(link_args);
        if (code != 0)
            throw std::runtime_error("Link failed! Exit code: " + std::to_string(code));

        if (!o.keep_obj) fs::remove(objFile);

        std::cout << "Success! " << exeFile << std::endl;

        if (o.run)
        {
            std::string run_path = fs::absolute(exeFile).string();
            if (o.verbose) std::cout << "[fab] running " << run_path << "\n";
            int r = run_process({run_path});
            std::cout << "\n[fab] program exited with code " << r << std::endl;
            return 0;
        }
    }
    catch (const FabError& e)
    {
        g_diags.push_back(e);
        print_all_diags();
        return 1;
    }
    catch (std::exception& e)
    {
        std::cout << "Compile error: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}