/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * GrammarImports.cpp - Local import resolution, validation, and exports for the validator.
 */

#include "grammar.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "path_util.hpp"
#include "stdio_io.hpp"
#include <iterator>

namespace nevaarize {

std::string GrammarChecker::resolveImportPath(const std::string& importPath,
                                               const std::string& sourceFile) const {
    if (path_util::isAbsolute(importPath)) {
        return path_util::weaklyCanonical(importPath);
    }
    std::string base;
    if (!sourceFile.empty() && sourceFile[0] != '<') {
        base = path_util::parentPath(sourceFile);
        if (!base.empty() && !path_util::isAbsolute(base)) {
            base = path_util::joinPath(path_util::currentPath(), base);
        }
    }
    if (base.empty()) {
        base = path_util::currentPath();
    }
    return path_util::weaklyCanonical(path_util::joinPath(base, importPath));
}

bool GrammarChecker::loadImportedModule(const ASTNode& importNode,
                                        const std::string& sourceFile,
                                        ImportedModuleInfo& out) {
    out = ImportedModuleInfo{};
    const std::string rawPath = importNode.name;
    std::string fullPath = resolveImportPath(rawPath, sourceFile);
    if (fullPath.empty() || !path_util::exists(fullPath) ||
        !path_util::isRegularFile(fullPath)) {
        addDiag(DiagLevel::ERROR, importNode.line, importNode.column,
                "Imported file not found: " + rawPath, "semantic.importNotFound");
        return false;
    }
    if (loadingImportPaths.count(fullPath)) {
        addDiag(DiagLevel::ERROR, importNode.line, importNode.column,
                "Circular import detected: " + rawPath, "semantic.circularImport");
        return false;
    }
    auto cached = importedModuleCache.find(fullPath);
    if (cached != importedModuleCache.end()) {
        out = cached->second;
        return true;
    }

    std::string source;
    if (!stdio_io::readFile(fullPath, source)) {
        addDiag(DiagLevel::ERROR, importNode.line, importNode.column,
                "Failed to read imported file: " + rawPath, "semantic.importReadError");
        return false;
    }

    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    if (!lexer.errors().empty()) {
        for (const std::string& err : lexer.errors()) {
            addDiag(DiagLevel::ERROR, 0, 0,
                    "Imported file '" + rawPath + "' has lexical errors:\n" + err,
                    "syntax.import");
        }
        return false;
    }

    Parser parser(tokens, source);
    parser.parse();
    if (parser.hasErrors()) {
        for (const std::string& err : parser.errors()) {
            addDiag(DiagLevel::ERROR, 0, 0,
                    "Imported file '" + rawPath + "' has syntax errors:\n" + err,
                    "syntax.import");
        }
        return false;
    }

    const AST& importedAst = parser.getAST();
    NodeIndex root = importedAst.root();

    loadingImportPaths.insert(fullPath);

    auto savedScopeStack = std::move(scopeStack);
    auto savedStructFields = std::move(structFields);
    auto savedImportAliases = std::move(importAliases);
    auto savedStdlibAliases = std::move(stdlibAliasToModule);
    auto savedImportedModules = std::move(importedModules);
    auto savedHandledAliases = std::move(handledImportAliases);
    auto savedUserFunctions = std::move(userFunctionNames);
    auto savedForwardGlobals = std::move(forwardGlobalNames);
    auto savedHandledNodes = std::move(handledImportNodes);
    auto savedAnalysisPath = std::move(analysisFilePath);

    scopeStack.clear();
    structFields.clear();
    importAliases.clear();
    stdlibAliasToModule.clear();
    importedModules.clear();
    handledImportAliases.clear();
    userFunctionNames.clear();
    forwardGlobalNames.clear();
    handledImportNodes.clear();
    analysisFilePath = fullPath;

    pushScope(false);
    stdlibAliasToModule["simd"] = "simd";
    importAliases.insert("simd");
    size_t diagStart = diagnostics.size();
    if (root != INVALID_NODE) {
        passSemantics(importedAst, root);
    }
    popScope();

    out.fullPath = fullPath;
    if (root != INVALID_NODE) {
        const ASTNode& rootNode = importedAst.get(root);
        for (NodeIndex childIdx : rootNode.children) {
            const ASTNode& child = importedAst.get(childIdx);
            if (child.type == NodeType::FUNC_DECL || child.type == NodeType::ASYNC_FUNC_DECL) {
                out.functions.insert(child.name);
            } else if (child.type == NodeType::STRUCT_DECL) {
                out.structs.insert(child.name);
                out.structFields[child.name] = child.paramNames;
            }
        }
    }
    for (const auto& [alias, module] : stdlibAliasToModule) {
        if (!alias.empty()) out.exposedStdlibAliases[alias] = module;
    }
    for (const auto& [alias, info] : importedModules) {
        if (!alias.empty()) out.exposedModuleAliases[alias] = info.fullPath;
    }

    std::vector<Diagnostic> keptErrors;
    keptErrors.reserve(diagnostics.size() - diagStart);
    for (size_t i = diagStart; i < diagnostics.size(); ++i) {
        if (diagnostics[i].level != DiagLevel::ERROR) continue;
        Diagnostic diag = std::move(diagnostics[i]);
        diag.message = "Imported file '" + rawPath + "': " + diag.message;
        keptErrors.push_back(std::move(diag));
    }
    diagnostics.resize(diagStart);
    for (Diagnostic& diag : keptErrors) {
        diagnostics.push_back(std::move(diag));
    }

    scopeStack = std::move(savedScopeStack);
    structFields = std::move(savedStructFields);
    importAliases = std::move(savedImportAliases);
    stdlibAliasToModule = std::move(savedStdlibAliases);
    importedModules = std::move(savedImportedModules);
    handledImportAliases = std::move(savedHandledAliases);
    userFunctionNames = std::move(savedUserFunctions);
    forwardGlobalNames = std::move(savedForwardGlobals);
    handledImportNodes = std::move(savedHandledNodes);
    analysisFilePath = std::move(savedAnalysisPath);

    loadingImportPaths.erase(fullPath);
    importedModuleCache[fullPath] = out;
    return true;
}

void GrammarChecker::registerStdlibImport(const ASTNode& node) {
    const std::string& module = node.name;
    bool known = isKnownStdlibModule(module);
    if (!known) {
        addDiag(DiagLevel::ERROR, node.line, node.column,
                "Unknown stdlib module '" + module + "' - known modules: " + knownStdlibModuleList(),
                "semantic.unknownStdlib");
    }

    std::string alias = node.paramNames.empty() ? std::string() : node.paramNames[0];
    if (!alias.empty()) {
        if (handledImportAliases.count(alias)) {
            addDiag(DiagLevel::ERROR, node.line, node.column,
                    "Duplicate import alias '" + alias + "'", "semantic.duplicateImportAlias");
        } else {
            handledImportAliases.insert(alias);
        }
    }

    importAliases.insert(module);
    if (!alias.empty()) importAliases.insert(alias);
    if (!known) return;

    stdlibAliasToModule[module] = module;
    if (!alias.empty()) stdlibAliasToModule[alias] = module;
}

void GrammarChecker::exposeModuleInfo(const std::string& alias,
                                      const ImportedModuleInfo& info) {
    if (!alias.empty()) {
        // Direct imports take precedence over any transitively leaked alias
        // (both local module aliases and leaked stdlib module names).
        importedModules[alias] = info;
        stdlibAliasToModule.erase(alias);
        importAliases.insert(alias);
    }

    for (const std::string& functionName : info.functions) {
        declareFunction(functionName);
    }
    for (const std::string& structName : info.structs) {
        auto fieldIt = info.structFields.find(structName);
        if (fieldIt != info.structFields.end() && !structFields.count(structName)) {
            structFields[structName] = fieldIt->second;
        }
        declareFunction(structName);
    }
    for (const auto& [stdlibAlias, module] : info.exposedStdlibAliases) {
        if (stdlibAlias.empty()) continue;
        if (!stdlibAliasToModule.count(stdlibAlias) && !importedModules.count(stdlibAlias)) {
            stdlibAliasToModule[stdlibAlias] = module;
        }
        importAliases.insert(stdlibAlias);
    }
    for (const auto& [nestedAlias, nestedPath] : info.exposedModuleAliases) {
        if (nestedAlias.empty()) continue;
        if (!importedModules.count(nestedAlias)) {
            auto cacheIt = importedModuleCache.find(nestedPath);
            if (cacheIt != importedModuleCache.end()) {
                importedModules[nestedAlias] = cacheIt->second;
            }
        }
        importAliases.insert(nestedAlias);
        auto nestedIt = importedModules.find(nestedAlias);
        if (nestedIt == importedModules.end()) continue;
        for (const std::string& functionName : nestedIt->second.functions) {
            declareFunction(functionName);
        }
        for (const std::string& structName : nestedIt->second.structs) {
            auto fieldIt = nestedIt->second.structFields.find(structName);
            if (fieldIt != nestedIt->second.structFields.end() &&
                !structFields.count(structName)) {
                structFields[structName] = fieldIt->second;
            }
            declareFunction(structName);
        }
    }
}

void GrammarChecker::registerFileImport(const ASTNode& node) {
    std::string alias = node.paramNames.empty() ? std::string() : node.paramNames[0];
    if (!alias.empty()) {
        if (handledImportAliases.count(alias)) {
            addDiag(DiagLevel::ERROR, node.line, node.column,
                    "Duplicate import alias '" + alias + "'", "semantic.duplicateImportAlias");
        } else {
            handledImportAliases.insert(alias);
        }
    }

    ImportedModuleInfo info;
    if (!loadImportedModule(node, analysisFilePath, info)) {
        return;
    }
    if (alias.empty()) {
        return;
    }
    exposeModuleInfo(alias, info);
}

void GrammarChecker::registerImportNode(const ASTNode& node, NodeIndex idx) {
    if (!handledImportNodes.insert(idx).second) {
        return;
    }
    if (node.type == NodeType::IMPORT_STDLIB) {
        registerStdlibImport(node);
    } else if (node.type == NodeType::IMPORT_FILE) {
        registerFileImport(node);
    }
}

} // namespace nevaarize
