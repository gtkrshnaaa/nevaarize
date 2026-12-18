/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * Grammar.hpp - Nevaarize Static Analyzer
 *
 * Static analysis tool for Nevaarize source code.
 * Validates syntax correctness, naming conventions, semantic integrity,
 * and provides SIMD/AVX-aware performance optimization hints.
 *
 * Usage: nevaarize -grammar file.nva
 *        nevaarize -grammar folder/ (all .nva files)
 */

#ifndef NEVAARIZE_GRAMMAR_HPP
#define NEVAARIZE_GRAMMAR_HPP

#include "ast.hpp"
#include "token.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <unordered_map>
#include <unordered_set>

namespace nevaarize {

/**
 * Return true when the module name is a built-in stdlib module.
 */
bool isKnownStdlibModuleName(const std::string& module);

/**
 * Diagnostic severity levels.
 */
enum class DiagLevel : uint8_t {
    ERROR,      // Must be fixed - code will not run correctly
    WARNING,    // Should be fixed - potential bugs or bad practices
    PERF        // Performance hint - SIMD/AVX optimization opportunity
};

/**
 * Single diagnostic message produced by analysis.
 */
struct Diagnostic {
    DiagLevel level;
    int32_t line;
    int32_t column;
    std::string message;
    std::string ruleId;     // Machine-readable rule identifier (e.g., "naming.camelCase")
};

/**
 * Analysis result for a single file.
 */
struct AnalysisResult {
    std::string filePath;
    std::vector<Diagnostic> diagnostics;
    size_t errorCount = 0;
    size_t warningCount = 0;
    size_t perfCount = 0;
};

/**
 * GrammarChecker - Static analyzer for Nevaarize source code.
 *
 * Performs multi-pass analysis without executing the code:
 *   Pass 1: Syntax & structure validation
 *   Pass 2: Naming convention enforcement
 *   Pass 3: Semantic analysis (scope, types, reachability)
 *   Pass 4: Performance & best practices (SIMD/AVX awareness)
 */
class GrammarChecker {
public:
    GrammarChecker();

    /**
     * Analyze a single source file.
     * Returns the analysis result with all diagnostics.
     */
    AnalysisResult analyzeFile(const std::string& filePath);

    /**
     * Analyze source code from a string (for testing/stdin).
     */
    AnalysisResult analyzeSource(const std::string& source, const std::string& filePath = "<stdin>");

    /**
     * Sorted stdlib module names and method names for tooling/completion.
     */
    std::vector<std::string> stdlibModuleNames() const;
    std::vector<std::string> stdlibMethodNames(const std::string& module) const;

    /**
     * Print formatted diagnostics to stdout.
     * Returns the total error count.
     */
    static int printResult(const AnalysisResult& result);

    /**
     * Print a summary line for batch mode.
     */
    static void printSummary(size_t totalFiles, size_t totalErrors,
                             size_t totalWarnings, size_t totalPerf);

private:
    struct ImportedModuleInfo {
        std::string fullPath;
        std::unordered_set<std::string> functions;
        std::unordered_set<std::string> structs;
        std::unordered_map<std::string, std::vector<std::string>> structFields;
        std::unordered_map<std::string, std::string> exposedStdlibAliases;
        std::unordered_map<std::string, std::string> exposedModuleAliases;
    };

    // Built-in function names that do not require declaration
    std::unordered_set<std::string> builtinFunctions;

    // Known stdlib module names
    std::unordered_set<std::string> knownStdlibModules;

    // Known stdlib method names per module (stored lowercase)
    std::unordered_map<std::string, std::unordered_set<std::string>> stdlibMethods;

    // Scope tracking for semantic analysis
    struct Scope {
        std::unordered_set<std::string> variables;
        std::unordered_set<std::string> functions;
        std::unordered_set<std::string> readVariables;
        bool isFunction = false;
    };

    std::vector<Scope> scopeStack;
    std::unordered_map<std::string, std::vector<std::string>> structFields;
    std::unordered_set<std::string> importAliases;
    std::unordered_map<std::string, std::string> stdlibAliasToModule;
    std::unordered_map<std::string, ImportedModuleInfo> importedModules;
    std::unordered_map<std::string, ImportedModuleInfo> importedModuleCache;
    std::unordered_set<std::string> loadedImportPaths;
    std::unordered_set<std::string> loadingImportPaths;
    std::unordered_set<std::string> handledImportAliases;
    std::unordered_set<std::string> userFunctionNames;
    std::unordered_set<std::string> forwardGlobalNames;
    std::unordered_set<NodeIndex> handledImportNodes;
    std::string analysisFilePath;
    std::vector<Diagnostic> diagnostics;

    // Initialization
    void initBuiltins();
    bool isKnownStdlibModule(const std::string& module) const;
    bool isKnownStdlibMethod(const std::string& module, const std::string& method) const;
    std::string knownStdlibModuleList() const;

    // Import resolution and validation
    std::string resolveImportPath(const std::string& importPath, const std::string& sourceFile) const;
    bool loadImportedModule(const ASTNode& importNode, const std::string& sourceFile,
                            ImportedModuleInfo& out);
    void registerStdlibImport(const ASTNode& node);
    void registerFileImport(const ASTNode& node);
    void exposeModuleInfo(const std::string& alias, const ImportedModuleInfo& info);
    void registerImportNode(const ASTNode& node, NodeIndex idx);

    // Analysis passes
    void passNaming(const AST& ast, NodeIndex idx);
    void passSemantics(const AST& ast, NodeIndex idx);
    void passPerformance(const AST& ast, NodeIndex idx);

    // Scope management
    void pushScope(bool isFunction = false);
    void popScope();
    void declareVariable(const std::string& name);
    void declareFunction(const std::string& name);
    bool isVariableDeclared(const std::string& name) const;
    bool isFunctionDeclared(const std::string& name) const;
    void markVariableRead(const std::string& name);

    // Naming helpers
    bool isLowerCamelCase(const std::string& name) const;
    bool isUpperCamelCase(const std::string& name) const;

    // Diagnostics
    void addDiag(DiagLevel level, int32_t line, int32_t col,
                 const std::string& message, const std::string& ruleId);

    // AST traversal helpers
    void walkBlock(const AST& ast, NodeIndex idx,
                   void (GrammarChecker::*visitor)(const AST&, NodeIndex));
    void walkChildren(const AST& ast, NodeIndex idx,
                      void (GrammarChecker::*visitor)(const AST&, NodeIndex));
    void walkExpression(const AST& ast, NodeIndex idx,
                        void (GrammarChecker::*visitor)(const AST&, NodeIndex));
};

} // namespace nevaarize

#endif // NEVAARIZE_GRAMMAR_HPP
