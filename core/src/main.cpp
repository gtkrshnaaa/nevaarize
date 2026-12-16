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
#include "parser.hpp"
#include "jit.hpp"
#include "irGenerator.hpp"
#include "optimizer.hpp"
#include "evaluator.hpp"
#include "model.hpp"
#include "grammar.hpp"
#include "repl.hpp"
#include "system.hpp"
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <filesystem>

namespace fs = std::filesystem;

namespace nevaarize {

/**
 * Read entire file content.
 */
std::string readFile(const std::string& path) {
    std::ifstream file(path);
    if (!file) {
        throw std::runtime_error("Cannot open file: " + path);
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

/**
 * Run a script file with native JIT compilation, IR optimizer inspection, or C++ reference evaluator oracle.
 */
int runScript(const std::string& scriptPath, bool disableOpt = false,
              bool useEvalOracle = false, bool runIrOpt = false) {
    std::string source;
    try {
        source = readFile(scriptPath);
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }

    Lexer lexer(source);
    auto tokens = lexer.tokenize();

    if (!lexer.errors().empty()) {
        for (const auto& err : lexer.errors()) {
            std::cerr << err << std::endl;
        }
        return 1;
    }

    Parser parser(tokens, source);
    parser.parse();

    if (parser.hasErrors()) {
        for (const auto& err : parser.errors()) {
            std::cerr << err << std::endl;
        }
        return 1;
    }

    try {
        auto ast = std::make_shared<AST>(std::move(parser.getAST()));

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
            evaluator.execute(*ast);
            return 0;
        }
        
        JIT jit;
        jit.setDisableOptimizations(disableOpt);
        fs::path scriptDir = fs::path(scriptPath).parent_path();
        if (scriptDir.empty()) {
            scriptDir = fs::current_path();
        } else if (!scriptDir.is_absolute()) {
            scriptDir = fs::current_path() / scriptDir;
        }
        jit.setSourceDir(scriptDir.string());
        auto compiledFn = jit.compile(*ast);
        ast.reset();
        tokens.clear();
        tokens.shrink_to_fit();
        source.clear();
        source.shrink_to_fit();
        jit.execute(compiledFn);
        
    } catch (const std::exception& e) {
        std::cerr << "Runtime error: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}

/**
 * Run static analysis on one or more files.
 */
int runGrammar(int argc, char* argv[], int startIdx) {
    GrammarChecker checker;

    size_t totalFiles = 0;
    size_t totalErrors = 0;
    size_t totalWarnings = 0;
    size_t totalPerf = 0;

    for (int i = startIdx; i < argc; ++i) {
        fs::path p(argv[i]);

        if (!fs::exists(p)) {
            std::cerr << "Error: path not found: " << p.string() << std::endl;
            totalErrors++;
            totalFiles++;
            continue;
        }

        if (fs::is_directory(p)) {
            for (const auto& entry : fs::recursive_directory_iterator(p)) {
                if (fs::is_regular_file(entry) && entry.path().extension() == ".nva") {
                    auto result = checker.analyzeFile(entry.path().string());
                    GrammarChecker::printResult(result);

                    totalFiles++;
                    totalErrors += result.errorCount;
                    totalWarnings += result.warningCount;
                    totalPerf += result.perfCount;
                }
            }
        } else {
            auto result = checker.analyzeFile(p.string());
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

/**
 * Print usage information.
 */
void printUsage(const char* program) {
    std::cout << "Nevaarize - Native JIT Compiler" << std::endl;
    std::cout << std::endl;
    std::cout << "Usage: " << program << " [options] [script.nva]" << std::endl;
    std::cout << "       " << program << " -grammar <file.nva> [file2.nva ...]" << std::endl;
    std::cout << std::endl;
    std::cout << "Options:" << std::endl;
    std::cout << "  -h, --help        Show this help message" << std::endl;
    std::cout << "  -v, --version     Show version information" << std::endl;
    std::cout << "  -i, --interactive Start interactive REPL session" << std::endl;
    std::cout << "  -grammar          Run static analysis (syntax, naming, performance)" << std::endl;
    std::cout << "  --jit-no-opt      Disable JIT specialization optimizations (oracle mode)" << std::endl;
    std::cout << "  --eval-oracle     Execute via native C++26 reference AST evaluator" << std::endl;
    std::cout << "  --ir-opt          Run AST -> IRModule -> Optimizer pipeline" << std::endl;
}

/**
 * Print version information.
 */
void printVersion() {
    std::cout << "Nevaarize v0.2.3" << std::endl;
    std::cout << "Native JIT Compiler for the Nevaarize Programming Language" << std::endl;
    std::cout << "Built with C++26, Zero External Dependencies" << std::endl;
}

} // namespace nevaarize

int main(int argc, char* argv[]) {
    using namespace nevaarize;

    // Initialize hardware traps for JIT engine
    setup_hardware_traps();

    if (argc < 2) {
        Repl repl;
        return repl.run();
    }

    bool disableOpt = false;
    bool useEvalOracle = false;
    bool runIrOpt = false;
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
                std::cerr << "Usage: " << argv[0] << " -grammar <file.nva> [file2.nva ...]" << std::endl;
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

    nevaarize::stdlib::SystemRuntime::instance().setProgramArgs(std::move(scriptArgs));
    // Run script
    return runScript(scriptPath, disableOpt, useEvalOracle, runIrOpt);
}
