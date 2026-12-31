/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Main.cpp - Nevaarize Entry Point
 *
 * Command-line interface for the Nevaarize JIT Compiler.
 * All execution uses native Linux x86-64 JIT compilation.
 */

#include "lexer.hpp"
#include "console.hpp"
#include "stdio_io.hpp"
#include "path_util.hpp"
#include "lazySource.hpp"
#include "parser.hpp"
#include "astOptimizer.hpp"
#include "jit.hpp"
#include "irGenerator.hpp"
#include "optimizer.hpp"
#include "evaluator.hpp"
#include "model.hpp"
#include "grammar.hpp"
#include "type_checker.hpp"
#include "g006_lowering.hpp"
#include "repl.hpp"
#include "system.hpp"
#include "docs.hpp"
#include "dap.hpp"
#include "formatter.hpp"
#include "aot_compiler.hpp"
#include "aot_elf.hpp"
#include "lsp.hpp"
#include "profile.hpp"
#include "stdio_io.hpp"
#include "resource_budget.hpp"
#include "errno_text.hpp"
#include "memory_trim.hpp"
#include "code_layout.hpp"
#include "crash_report.hpp"
#include "crypto.hpp"
#include "crypto_asymmetric.hpp"
#include "path_util.hpp"
#include <string>
#include <vector>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>


namespace nevaarize {

static bool g_cliProfileMode = false;
static bool g_cliDumpAsmMode = false;

/**
 * Read entire file content.
 */
__attribute__((noinline)) std::string readFile(const std::string& path) {
    std::string content;
    if (!nevaarize::stdio_io::readFile(path, content)) {
        throw std::runtime_error("Cannot open file: " + path);
    }
    return content;
}

static std::string g_embeddedPayloadSource;

/**
 * Run a script file with native JIT compilation, IR optimizer inspection, or C++ reference evaluator oracle.
 */
NEVAARIZE_HOT_CODE int runScript(const std::string& scriptPath, bool disableOpt = false,
              bool useEvalOracle = false, bool runIrOpt = false) {
    std::unique_ptr<JIT> jitPtr;
    if (g_embeddedPayloadSource.empty() && !disableOpt && !useEvalOracle && !runIrOpt &&
        !g_cliProfileMode && !g_cliDumpAsmMode) {
        trimExecutableCodePages();
        try {
            jitPtr = std::make_unique<JIT>();
            jitPtr->setSourcePath(scriptPath);
            if (jitPtr->loadTopLevelCache(scriptPath)) {
                CompiledFunc fn = jitPtr->cachedEntryPoint();
                if (fn) {
                    trimExecutableCodePages();
                    jitPtr->execute(fn);
                    return 0;
                }
            }
        } catch (const std::exception& e) {
            std::string crashMode = useEvalOracle ? "eval" : (runIrOpt ? "ir" : "jit");
            nevaarize::crash_report::emit(e.what(), scriptPath, crashMode);
            nevaarize::console::err << "Runtime error: " << e.what() << nevaarize::console::endl;
            return 1;
        }
    }
    std::string source;
    if (!g_embeddedPayloadSource.empty()) {
        source = g_embeddedPayloadSource;
        g_embeddedPayloadSource.clear();
    } else {
        try {
            source = readFile(scriptPath);
        } catch (const std::exception& e) {
            nevaarize::console::err << "Error: " << e.what() << nevaarize::console::endl;
            return 1;
        }
    }

    bool useLazySource = false;
    nevaarize::LazySourceScanResult lazyScan;
    std::string parseSource;
    if (!disableOpt && !useEvalOracle && !runIrOpt) {
        lazyScan = nevaarize::scanLazySource(source);
        if (lazyScan.ok && lazyScan.hasFunctions) {
            useLazySource = true;
            parseSource = std::move(lazyScan.topLevelSource);
        }
    }
    if (!useLazySource) {
        parseSource = std::move(source);
    } else {
        source.clear();
        source.shrink_to_fit();
    }

    Lexer lexer(parseSource);
    auto tokens = lexer.tokenize();

    if (!lexer.errors().empty()) {
        for (const auto& err : lexer.errors()) {
            nevaarize::console::err << err << nevaarize::console::endl;
        }
        return 1;
    }

    Parser parser(tokens, parseSource);
    parser.parse();

    if (parser.hasErrors()) {
        for (const auto& err : parser.errors()) {
            nevaarize::console::err << err << nevaarize::console::endl;
        }
        return 1;
    }

    try {
        auto ast = std::make_shared<AST>(std::move(parser.getAST()));
        if (TypeChecker::astHasTypeAnnotations(*ast)) {
            TypeChecker typeChecker;
            TypeCheckResult typeResult = typeChecker.check(*ast);
            if (!typeResult.ok()) {
                for (const auto& td : typeResult.diagnostics) {
                    nevaarize::console::err << "error [Line " << td.line
                                            << ", Col " << td.column << "]: "
                                            << td.message << " (" << td.ruleId << ")"
                                            << nevaarize::console::endl;
                }
                return 1;
            }
            lowerG006Ast(*ast);
        }
        tokens.clear();
        tokens.shrink_to_fit();
        parseSource.clear();
        parseSource.shrink_to_fit();
        source.clear();
        source.shrink_to_fit();
        if (!disableOpt && !useEvalOracle) {
            AstOptimizer::optimize(*ast);
        }

        if (runIrOpt) {
            IRGenerator irGen;
            IRModule irMod = irGen.generateModule(*ast);
            Optimizer::optimize(irMod, disableOpt ? OptLevel::O0 : OptLevel::O3);
            if (!useEvalOracle) {
                for (const auto& fn : irMod.getFunctions()) {
                    CodeGenerator cg;
                    cg.generate(fn);
                }
            }
        }

        if (useEvalOracle) {
            Evaluator evaluator;
            evaluator.setSourcePath(scriptPath);
            evaluator.execute(*ast);
            return 0;
        }
        
        if (!jitPtr) jitPtr = std::make_unique<JIT>();
        JIT& jit = *jitPtr;
        jit.setSourcePath(scriptPath);
        if (useLazySource) {
            jit.setLazyFunctions(std::move(lazyScan.functions));
        }
        jit.setDisableOptimizations(disableOpt);
        std::string scriptDir = nevaarize::path_util::parentPath(scriptPath);
        if (scriptDir.empty()) {
            scriptDir = nevaarize::path_util::currentPath();
        } else if (!nevaarize::path_util::isAbsolute(scriptDir)) {
            scriptDir = nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), scriptDir);
        }
        jit.setSourceDir(scriptDir);
        auto compiledFn = jit.compile(*ast);
        if (!disableOpt && !useEvalOracle && !runIrOpt &&
            scriptPath != "<eval>" && scriptPath != "<stdin>" && scriptPath != "<embedded>") {
            jit.saveTopLevelCache(scriptPath);
        }
        jit.execute(compiledFn);
        
    } catch (const std::exception& e) {
        std::string crashMode = useEvalOracle ? "eval" : (runIrOpt ? "ir" : "jit");
        nevaarize::crash_report::emit(e.what(), scriptPath, crashMode);
        nevaarize::console::err << "Runtime error: " << e.what() << nevaarize::console::endl;
        return 1;
    }

    return 0;
}

struct CapturedRun {
    int exitCode = -1;
    std::string output;
    bool failed = false;
    std::string error;
};

__attribute__((noinline)) static std::string resolveSelfPath(const char* argv0) {
    char buffer[4096];
    ssize_t len = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (len > 0) {
        buffer[len] = '\0';
        return std::string(buffer);
    }
    return argv0 ? std::string(argv0) : std::string("./bin/nevaarize");
}

__attribute__((noinline)) static CapturedRun captureSelfRun(const std::string& selfPath,
                                  const std::vector<std::string>& args) {
    CapturedRun result;
    int pipefd[2];
    if (::pipe(pipefd) != 0) {
        result.failed = true;
        result.error = std::string("pipe failed: ") + nevaarize::errnoMessage(errno);
        return result;
    }

    pid_t pid = ::_Fork();
    if (pid < 0) {
        result.failed = true;
        result.error = std::string("fork failed: ") + nevaarize::errnoMessage(errno);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return result;
    }

    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::dup2(pipefd[1], STDERR_FILENO);
        ::close(pipefd[1]);
        std::vector<char*> argv;
        argv.reserve(args.size() + 2);
        std::string execName = selfPath;
        argv.push_back(execName.data());
        for (const std::string& arg : args) {
            argv.push_back(const_cast<char*>(arg.c_str()));
        }
        argv.push_back(nullptr);
        ::execv(selfPath.c_str(), argv.data());
        _exit(127);
    }

    ::close(pipefd[1]);
    char chunk[4096];
    for (;;) {
        ssize_t n = ::read(pipefd[0], chunk, sizeof(chunk));
        if (n > 0) {
            result.output.append(chunk, static_cast<size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        break;
    }
    ::close(pipefd[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) {
            result.failed = true;
            result.error = std::string("waitpid failed: ") + nevaarize::errnoMessage(errno);
            return result;
        }
    }
    if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result.exitCode = 128 + WTERMSIG(status);
    } else {
        result.exitCode = 255;
    }
    return result;
}

__attribute__((noinline)) static int verifyJitParity(const char* argv0, const std::string& scriptPath,
                           const std::vector<std::string>& scriptArgs) {
    const std::string selfPath = resolveSelfPath(argv0);
    std::vector<std::pair<std::string, std::string>> modes = {
        {"jit-opt", ""},
        {"jit-no-opt", "--jit-no-opt"},
        {"eval-oracle", "--eval-oracle"}
    };

    std::vector<CapturedRun> runs;
    runs.reserve(modes.size());
    for (const auto& [name, flag] : modes) {
        std::vector<std::string> args;
        if (!flag.empty()) args.push_back(flag);
        args.push_back(scriptPath);
        for (const std::string& extra : scriptArgs) args.push_back(extra);
        CapturedRun run = captureSelfRun(selfPath, args);
        if (run.failed) {
            nevaarize::console::err << "[FAIL] verify-jit mode " << name << ": " << run.error << nevaarize::console::endl;
            return 1;
        }
        runs.push_back(std::move(run));
    }

    bool mismatch = false;
    for (size_t i = 1; i < runs.size(); ++i) {
        if (runs[i].exitCode != runs[0].exitCode || runs[i].output != runs[0].output) {
            mismatch = true;
            nevaarize::console::err << "[FAIL] verify-jit divergence: " << modes[i].first
                      << " (exit=" << runs[i].exitCode << ", bytes=" << runs[i].output.size()
                      << ") vs " << modes[0].first
                      << " (exit=" << runs[0].exitCode << ", bytes=" << runs[0].output.size()
                      << ")" << nevaarize::console::endl;
            if (runs[i].output != runs[0].output) {
                size_t limit = std::min(runs[0].output.size(), runs[i].output.size());
                size_t diffPos = 0;
                while (diffPos < limit && runs[0].output[diffPos] == runs[i].output[diffPos]) {
                    ++diffPos;
                }
                nevaarize::console::err << "       first output difference at byte " << diffPos << nevaarize::console::endl;
            }
        }
    }
    if (mismatch) {
        return 1;
    }
    nevaarize::console::out << "[PASS] verify-jit: optimized, no-opt, and reference evaluator agree"
              << " (exit=" << runs[0].exitCode << ", bytes=" << runs[0].output.size() << ")"
              << nevaarize::console::endl;
    return 0;
}

/**
 * Run static analysis on one or more files.
 */
__attribute__((noinline)) int runGrammar(int argc, char* argv[], int startIdx) {
    GrammarChecker checker;

    size_t totalFiles = 0;
    size_t totalErrors = 0;
    size_t totalWarnings = 0;
    size_t totalPerf = 0;

    for (int i = startIdx; i < argc; ++i) {
        std::string pPath = argv[i];

        if (!nevaarize::path_util::exists(pPath)) {
            nevaarize::console::err << "Error: path not found: " << pPath << nevaarize::console::endl;
            totalErrors++;
            totalFiles++;
            continue;
        }

        if (nevaarize::path_util::isDirectory(pPath)) {
            auto visitDirectory = [&](auto&& self, const std::string& directory) -> void {
                for (const std::string& name : nevaarize::path_util::listDirectoryNames(directory)) {
                    std::string child = nevaarize::path_util::joinPath(directory, name);
                    if (nevaarize::path_util::isDirectoryLink(child)) {
                        self(self, child);
                    } else if (nevaarize::path_util::isRegularFile(child) &&
                               nevaarize::path_util::extension(name) == ".nva") {
                        auto result = checker.analyzeFile(child);
                        GrammarChecker::printResult(result);

                        totalFiles++;
                        totalErrors += result.errorCount;
                        totalWarnings += result.warningCount;
                        totalPerf += result.perfCount;
                    }
                }
            };
            visitDirectory(visitDirectory, pPath);
        } else {
            auto result = checker.analyzeFile(pPath);
            GrammarChecker::printResult(result);

            totalFiles++;
            totalErrors += result.errorCount;
            totalWarnings += result.warningCount;
            totalPerf += result.perfCount;
        }
    }

    if (totalFiles > 1) {
        GrammarChecker::printSummary(totalFiles, totalErrors, totalWarnings, totalPerf);
    }

    return totalErrors > 0 ? 1 : 0;
}

__attribute__((noinline)) static int runReleaseCli(const std::vector<std::string>& args, const char* program) {
    if (args.empty() || args[0] == "-h" || args[0] == "--help") {
        nevaarize::console::out << "Usage: " << program
            << " release <sign <file>|public-key|verify <file> <signature-hex> <public-key-hex>>"
            << nevaarize::console::endl;
        return args.empty() ? 2 : 0;
    }
    auto readSeed = [&](std::string& seed) -> bool {
        const char* raw = std::getenv("NEVAARIZE_RELEASE_SEED_HEX");
        if (!raw || std::strlen(raw) != 64) {
            nevaarize::console::err << "[x] NEVAARIZE_RELEASE_SEED_HEX must be 64 hex characters"
                                    << nevaarize::console::endl;
            return false;
        }
        if (!nevaarize::stdlib::hexDecode(raw, seed) || seed.size() != 32) {
            nevaarize::console::err << "[x] Invalid NEVAARIZE_RELEASE_SEED_HEX"
                                    << nevaarize::console::endl;
            return false;
        }
        return true;
    };
    auto readBoundedFile = [&](const std::string& path, std::string& data) -> bool {
        int64_t size = nevaarize::path_util::fileSize(path);
        if (size < 0 || size > 128LL * 1024 * 1024) {
            nevaarize::console::err << "[x] File missing or exceeds 128 MiB bound: " << path
                                    << nevaarize::console::endl;
            return false;
        }
        if (!nevaarize::stdio_io::readFile(path, data)) {
            nevaarize::console::err << "[x] Cannot read file: " << path << nevaarize::console::endl;
            return false;
        }
        return true;
    };
    if (args[0] == "public-key") {
        std::string seed;
        if (!readSeed(seed)) return 1;
        try {
            nevaarize::console::out << nevaarize::stdlib::hexEncode(
                nevaarize::stdlib::ed25519PublicKey(seed)) << nevaarize::console::endl;
        } catch (const std::exception& e) {
            nevaarize::console::err << "[x] " << e.what() << nevaarize::console::endl;
            return 1;
        }
        return 0;
    }
    if (args[0] == "sign") {
        if (args.size() != 2) {
            nevaarize::console::err << "Usage: " << program << " release sign <file>"
                                    << nevaarize::console::endl;
            return 2;
        }
        std::string seed;
        std::string data;
        if (!readSeed(seed) || !readBoundedFile(args[1], data)) return 1;
        try {
            nevaarize::console::out << nevaarize::stdlib::hexEncode(
                nevaarize::stdlib::ed25519Sign(seed, data)) << nevaarize::console::endl;
        } catch (const std::exception& e) {
            nevaarize::console::err << "[x] " << e.what() << nevaarize::console::endl;
            return 1;
        }
        return 0;
    }
    if (args[0] == "verify") {
        if (args.size() != 4) {
            nevaarize::console::err << "Usage: " << program
                << " release verify <file> <signature-hex> <public-key-hex>"
                << nevaarize::console::endl;
            return 2;
        }
        std::string data, signature, publicKey;
        if (!readBoundedFile(args[1], data)) return 1;
        if (!nevaarize::stdlib::hexDecode(args[2], signature) || signature.size() != 64 ||
            !nevaarize::stdlib::hexDecode(args[3], publicKey) || publicKey.size() != 32) {
            nevaarize::console::err << "[x] Invalid signature or public key encoding"
                                    << nevaarize::console::endl;
            return 1;
        }
        try {
            if (!nevaarize::stdlib::ed25519Verify(publicKey, data, signature)) {
                nevaarize::console::err << "[x] Release signature verification failed"
                                        << nevaarize::console::endl;
                return 1;
            }
        } catch (...) {
            return 1;
        }
        nevaarize::console::out << "[OK] release signature verified" << nevaarize::console::endl;
        return 0;
    }
    nevaarize::console::err << "[x] Unknown release subcommand: " << args[0] << nevaarize::console::endl;
    return 2;
}

/**
 * Print usage information.
 */
__attribute__((noinline)) void printUsage(const char* program) {
    nevaarize::console::out << "Nevaarize - Native JIT Compiler" << nevaarize::console::endl;
    nevaarize::console::out << nevaarize::console::endl;
    nevaarize::console::out << "Usage: " << program << " [options] [script.nva] [script arguments...]" << nevaarize::console::endl;
    nevaarize::console::out << "       " << program << " -grammar <file.nva|directory> [more paths...]" << nevaarize::console::endl;
    nevaarize::console::out << "       " << program << " docs [topic|command]" << nevaarize::console::endl;
    nevaarize::console::out << "       " << program << " guide [topic|command]" << nevaarize::console::endl;
    nevaarize::console::out << "       " << program << " lsp (Language Server Protocol over stdin/stdout)" << nevaarize::console::endl;
    nevaarize::console::out << nevaarize::console::endl;
    nevaarize::console::out << "Options:" << nevaarize::console::endl;
    nevaarize::console::out << "  -h, --help        Show this help message" << nevaarize::console::endl;
    nevaarize::console::out << "  -v, --version     Show version information" << nevaarize::console::endl;
    nevaarize::console::out << "  -i, --interactive Start interactive REPL session" << nevaarize::console::endl;
    nevaarize::console::out << "  -e, --eval, -c C  Execute inline Nevaarize source string C" << nevaarize::console::endl;
    nevaarize::console::out << "  -                 Read and execute Nevaarize source from stdin" << nevaarize::console::endl;
    nevaarize::console::out << "  fmt [--check] <file...> Format source files deterministically" << nevaarize::console::endl;
    nevaarize::console::out << "  build <file.nva> -o <out> Compile standalone Linux x86-64 ELF64 binary (-to alias, --aot-pure|--aot-bundle)" << nevaarize::console::endl;
    nevaarize::console::out << "  release <sign|public-key|verify> Ed25519 signed release operations" << nevaarize::console::endl;
    nevaarize::console::out << "  --profile         Print deterministic sampling profile JSON on stderr" << nevaarize::console::endl;
    nevaarize::console::out << "  --profile-json P  Write profile JSON to P (implies --profile)" << nevaarize::console::endl;
    nevaarize::console::out << "  --profile-svg P   Write bounded flamegraph SVG to P (implies --profile)" << nevaarize::console::endl;
    nevaarize::console::out << "  --dump-asm        Dump deterministic JIT byte image with source spans on stderr" << nevaarize::console::endl;
    nevaarize::console::out << "  -grammar          Run static analysis (syntax, naming, performance)" << nevaarize::console::endl;
    nevaarize::console::out << "  --jit-no-opt      Disable JIT specialization optimizations (oracle mode)" << nevaarize::console::endl;
    nevaarize::console::out << "  --eval-oracle     Execute via native C++26 reference AST evaluator" << nevaarize::console::endl;
    nevaarize::console::out << "  --ir-opt          Run AST -> IRModule -> Optimizer pipeline" << nevaarize::console::endl;
    nevaarize::console::out << "  --verify-jit      Cross-check optimized JIT, no-opt JIT, and reference evaluator parity" << nevaarize::console::endl;
    nevaarize::console::out << nevaarize::console::endl;
    nevaarize::console::out << "Developer documentation:" << nevaarize::console::endl;
    nevaarize::console::out << "  " << program << " docs [--json]     Show the terminal documentation index (or JSON)" << nevaarize::console::endl;
    nevaarize::console::out << "  " << program << " docs list         List topics, aliases, and stdlib modules" << nevaarize::console::endl;
    nevaarize::console::out << "  " << program << " docs <topic>      Print a topic guide (cli, language, types, testing, ...)" << nevaarize::console::endl;
    nevaarize::console::out << "  " << program << " docs module <m>   Print a standard library module reference" << nevaarize::console::endl;
    nevaarize::console::out << "  " << program << " docs search <q>   Search built-in documentation" << nevaarize::console::endl;
    nevaarize::console::out << "  " << program << " docs all          Print the complete embedded manual" << nevaarize::console::endl;
    nevaarize::console::out << "  Append --json to any docs subcommand for machine-readable AI-agent output." << nevaarize::console::endl;
}

/**
 * Print version information.
 */
__attribute__((noinline)) void printVersion() {
    nevaarize::console::out << "Nevaarize v0.10.0" << nevaarize::console::endl;
    nevaarize::console::out << "Native JIT Compiler for the Nevaarize Programming Language" << nevaarize::console::endl;
    nevaarize::console::out << "Built with C++26, Zero External Dependencies" << nevaarize::console::endl;
}

} // namespace nevaarize

#if defined(__linux__)
extern "C" int mallopt(int param, int value) noexcept;
#endif

namespace nevaarize { void releaseThreadGC(); }

NEVAARIZE_HOT_CODE int main(int argc, char* argv[]) {
    using namespace nevaarize;
    struct ThreadGCCleanupGuard {
        ~ThreadGCCleanupGuard() { nevaarize::releaseThreadGC(); }
    } threadGCCleanupGuard;

#if defined(__linux__)
    constexpr int kMallocArenaMax = -8;
    mallopt(kMallocArenaMax, 1);
#endif

    // Initialize hardware traps for JIT engine
    setup_hardware_traps();

    // Tier 2 standalone ELF64 self-execution check (O(1) tail footer probe)
    {
        std::string embeddedSource;
        if (nevaarize::aot::tryReadEmbeddedPayload(argv[0], embeddedSource)) {
            if (argc > 1) {
                std::vector<std::string> fwdArgs;
                for (int i = 1; i < argc; ++i) fwdArgs.emplace_back(argv[i]);
                nevaarize::stdlib::SystemRuntime::instance().setProgramArgs(std::move(fwdArgs));
            }
            g_embeddedPayloadSource = std::move(embeddedSource);
            nevaarize::logResourceBudgetIfEnabled();
            return runScript("<embedded>", false, false, false);
        }
    }

    if (argc < 2) {
        Repl repl;
        return repl.run();
    }

    bool disableOpt = false;
    bool useEvalOracle = false;
    bool runIrOpt = false;
    bool verifyJit = false;
    bool profileRun = false;
    bool dumpAsm = false;
    std::string profileJsonPath;
    std::string profileSvgPath;
    std::string scriptPath;
    std::vector<std::string> scriptArgs;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage(argv[0]);
            return 0;
        }
        if (arg == "-v" || arg == "--version") {
            printVersion();
            return 0;
        }
        if (arg == "-i" || arg == "--interactive" || arg == "-repl") {
            Repl repl;
            return repl.run();
        }
        if (arg == "-grammar") {
            if (i + 1 >= argc) {
                nevaarize::console::err << "Usage: " << argv[0] << " -grammar <file.nva> [file2.nva ...]" << nevaarize::console::endl;
                return 1;
            }
            return runGrammar(argc, argv, i + 1);
        }
        if (arg == "--jit-no-opt") {
            disableOpt = true;
            continue;
        }
        if (arg == "--eval-oracle") {
            useEvalOracle = true;
            continue;
        }
        if (arg == "--ir-opt") {
            runIrOpt = true;
            continue;
        }
        if (arg == "--verify-jit") {
            verifyJit = true;
            continue;
        }
        if (arg == "--profile") {
            profileRun = true;
            continue;
        }
        if (arg == "--profile-json" && i + 1 < argc) {
            profileRun = true;
            profileJsonPath = argv[++i];
            continue;
        }
        if (arg == "--profile-svg" && i + 1 < argc) {
            profileRun = true;
            profileSvgPath = argv[++i];
            continue;
        }
        if (arg == "--dump-asm") {
            dumpAsm = true;
            continue;
        }
        if (scriptPath.empty() && (arg == "docs" || arg == "guide")) {
            std::vector<std::string> docsArgs;
            for (int j = i + 1; j < argc; ++j) docsArgs.emplace_back(argv[j]);
            return nevaarize::docs::runDocs(docsArgs, argv[0]);
        }
        if (scriptPath.empty() && arg == "fmt") {
            std::vector<std::string> fmtArgs;
            for (int j = i + 1; j < argc; ++j) fmtArgs.emplace_back(argv[j]);
            return nevaarize::formatter::runCli(fmtArgs, argv[0]);
        }
        if (scriptPath.empty() && arg == "build") {
            std::vector<std::string> buildArgs;
            for (int j = i + 1; j < argc; ++j) buildArgs.emplace_back(argv[j]);
            return nevaarize::aot::runBuildCli(buildArgs, argv[0]);
        }
        if (scriptPath.empty() && arg == "lsp") {
            if (i + 1 != argc) {
                nevaarize::console::err << "Usage: " << argv[0] << " lsp" << nevaarize::console::endl;
                return 1;
            }
            return nevaarize::lsp::runServer();
        }
        if (scriptPath.empty() && arg == "release") {
            std::vector<std::string> releaseArgs;
            for (int j = i + 1; j < argc; ++j) releaseArgs.emplace_back(argv[j]);
            return runReleaseCli(releaseArgs, argv[0]);
        }
        if (scriptPath.empty() && (arg == "-e" || arg == "--eval" || arg == "-c")) {
            if (i + 1 >= argc) {
                nevaarize::console::err << "Error: " << arg << " requires a source code argument" << nevaarize::console::endl;
                return 1;
            }
            g_embeddedPayloadSource = argv[++i];
            scriptPath = "<eval>";
            continue;
        }
        if (scriptPath.empty() && arg == "-") {
            std::string stdinSrc;
            char buf[8192];
            for (;;) {
                ssize_t n = ::read(STDIN_FILENO, buf, sizeof(buf));
                if (n > 0) {
                    stdinSrc.append(buf, static_cast<size_t>(n));
                } else if (n == 0) {
                    break;
                } else if (errno != EINTR) {
                    nevaarize::console::err << "Error: failed reading script from stdin" << nevaarize::console::endl;
                    return 1;
                }
            }
            g_embeddedPayloadSource = std::move(stdinSrc);
            scriptPath = "<stdin>";
            continue;
        }
        if (scriptPath.empty() && arg == "dap") {
            if (i + 1 != argc) {
                nevaarize::console::err << "Usage: " << argv[0] << " dap" << nevaarize::console::endl;
                return 1;
            }
            return nevaarize::dap::runServer();
        }
        if (scriptPath.empty()) {
            scriptPath = arg;
        } else {
            scriptArgs.push_back(arg);
        }
    }

    if (scriptPath.empty()) {
        Repl repl;
        return repl.run();
    }

    if (verifyJit) {
        if (disableOpt || useEvalOracle || runIrOpt) {
            nevaarize::console::err << "[x] --verify-jit cannot be combined with another execution mode flag" << nevaarize::console::endl;
            return 1;
        }
        return verifyJitParity(argv[0], scriptPath, scriptArgs);
    }

    if (!scriptArgs.empty()) {
        nevaarize::stdlib::SystemRuntime::instance().setProgramArgs(std::move(scriptArgs));
    }
    nevaarize::logResourceBudgetIfEnabled();
    if (dumpAsm) {
        nevaarize::jitSetDumpAsm(true);
        g_cliDumpAsmMode = true;
    }
    if (profileRun) {
        g_cliProfileMode = true;
        nevaarize::profile::start();
        auto start = std::chrono::steady_clock::now();
        int status = runScript(scriptPath, disableOpt, useEvalOracle, runIrOpt);
        auto elapsedNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start).count();
        nevaarize::profile::stop();
        struct rusage usage {};
        long peakRssKb = 0;
        if (::getrusage(RUSAGE_SELF, &usage) == 0) peakRssKb = usage.ru_maxrss;
        uint64_t codeBytes = 0;
        uint64_t functionCount = 0;
        nevaarize::jitGetLastCompileStats(codeBytes, functionCount);
        std::string mode = useEvalOracle ? "eval" : (disableOpt ? "no-opt" : "jit");
        std::string json = nevaarize::profile::toJson(mode, elapsedNs, peakRssKb,
                                                       codeBytes, functionCount);
        nevaarize::console::err << json << nevaarize::console::endl;
        if (!profileJsonPath.empty() &&
            !nevaarize::stdio_io::writeFileAtomic(profileJsonPath, json + "\n", 0644)) {
            nevaarize::console::err << "[x] Cannot write profile JSON: " << profileJsonPath
                                    << nevaarize::console::endl;
            return 1;
        }
        if (!profileSvgPath.empty()) {
            std::string svg = nevaarize::profile::toSvg(mode, 0);
            if (!nevaarize::stdio_io::writeFileAtomic(profileSvgPath, svg, 0644)) {
                nevaarize::console::err << "[x] Cannot write profile SVG: " << profileSvgPath
                                        << nevaarize::console::endl;
                return 1;
            }
        }
        return status;
    }
    // Run script
    return runScript(scriptPath, disableOpt, useEvalOracle, runIrOpt);
}
