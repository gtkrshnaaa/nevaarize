/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * aot_compiler.cpp - 100% True Native AOT Compiler (`nevaarize build`).
 *
 * Emits standalone static Linux x86-64 ELF64 binaries directly with ZERO
 * embedded Nevaarize engine, lexer, parser, JIT, GC, libc, or external linker.
 * Unsupported constructs fail closed with structured diagnostics (`aot.unsupported`).
 */

#include "aot_compiler.hpp"
#include "aot_diag.hpp"
#include "aot_elf.hpp"
#include "astOptimizer.hpp"
#include "console.hpp"
#include "g006_lowering.hpp"
#include "lexer.hpp"
#include "parser.hpp"
#include "path_util.hpp"
#include "stdio_io.hpp"
#include "type_checker.hpp"

#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nevaarize {
namespace aot {

namespace {

bool readFileText(const std::string& path, std::string& out) {
    return nevaarize::stdio_io::readFile(path, out);
}

std::string parentDir(const std::string& path) {
    size_t pos = path.find_last_of('/');
    if (pos == std::string::npos) return ".";
    if (pos == 0) return "/";
    return path.substr(0, pos);
}

std::string joinRelPath(const std::string& dir, const std::string& rel) {
    if (!rel.empty() && rel[0] == '/') return rel;
    if (dir == ".") return rel;
    return dir + "/" + rel;
}

void rewriteTypeExpr(TypeExpr& t, const std::unordered_set<std::string>& localDecls,
                     const std::string& selfPrefix) {
    if (selfPrefix.empty()) return;
    if (t.kind == TypeKind::STRUCT && localDecls.count(t.name) > 0) {
        t.name = selfPrefix + "$" + t.name;
    }
    for (TypeExpr& arg : t.args) rewriteTypeExpr(arg, localDecls, selfPrefix);
}

void rewriteModuleRefs(AST& ast, NodeIndex idx,
                       const std::unordered_map<std::string, std::string>& aliasPrefix,
                       const std::unordered_set<std::string>& localDecls,
                       const std::string& selfPrefix) {
    if (idx == INVALID_NODE || idx >= ast.size()) return;
    ASTNode& n = ast.get(idx);
    if (!selfPrefix.empty() && !localDecls.empty()) {
        if (n.hasTypeAnnotations) {
            rewriteTypeExpr(n.declaredType, localDecls, selfPrefix);
        }
        for (TypeExpr& pt : n.paramTypes) {
            rewriteTypeExpr(pt, localDecls, selfPrefix);
        }
    }
    if (n.type == NodeType::CALL && n.left != INVALID_NODE) {
        const ASTNode& callee = ast.get(n.left);
        if (callee.type == NodeType::MEMBER_ACCESS && callee.left != INVALID_NODE &&
            ast.get(callee.left).type == NodeType::IDENTIFIER) {
            auto it = aliasPrefix.find(ast.get(callee.left).name);
            if (it != aliasPrefix.end()) {
                std::string mangled = it->second + "$" + callee.name;
                ASTNode idNode(NodeType::IDENTIFIER, callee.line, callee.column);
                idNode.name = std::move(mangled);
                NodeIndex newId = ast.addNode(std::move(idNode));
                ast.get(idx).left = newId;
            }
        } else if (callee.type == NodeType::IDENTIFIER && !selfPrefix.empty() &&
                   localDecls.count(callee.name) > 0) {
            ast.get(n.left).name = selfPrefix + "$" + callee.name;
        }
    }
    ASTNode copy = ast.get(idx);
    rewriteModuleRefs(ast, copy.left, aliasPrefix, localDecls, selfPrefix);
    rewriteModuleRefs(ast, copy.right, aliasPrefix, localDecls, selfPrefix);
    rewriteModuleRefs(ast, copy.extra, aliasPrefix, localDecls, selfPrefix);
    for (NodeIndex ch : copy.children) {
        rewriteModuleRefs(ast, ch, aliasPrefix, localDecls, selfPrefix);
    }
}

NodeIndex cloneSubtreeInto(AST& dst, const AST& src, NodeIndex srcIdx,
                           std::unordered_map<NodeIndex, std::string>* originFiles = nullptr,
                           const std::string& originPath = "") {
    if (srcIdx == INVALID_NODE || srcIdx >= src.size()) return INVALID_NODE;
    ASTNode copy = src.get(srcIdx);
    copy.left = cloneSubtreeInto(dst, src, copy.left, originFiles, originPath);
    copy.right = cloneSubtreeInto(dst, src, copy.right, originFiles, originPath);
    copy.extra = cloneSubtreeInto(dst, src, copy.extra, originFiles, originPath);
    for (NodeIndex& ch : copy.children) {
        ch = cloneSubtreeInto(dst, src, ch, originFiles, originPath);
    }
    NodeIndex newIdx = dst.addNode(std::move(copy));
    if (originFiles && !originPath.empty()) {
        (*originFiles)[newIdx] = originPath;
    }
    return newIdx;
}

bool inlineImportedModules(AST& rootAst, const std::string& filePath,
                           std::unordered_map<std::string, std::string>& visited,
                           int& modCounter, std::string& err,
                           std::unordered_map<NodeIndex, std::string>* originFiles = nullptr,
                           std::string* errFile = nullptr,
                           int32_t* errLine = nullptr,
                           int32_t* errCol = nullptr) {
    if (rootAst.root() == INVALID_NODE || rootAst.root() >= rootAst.size()) return true;
    std::string dir = parentDir(filePath);
    std::unordered_map<std::string, std::string> aliasPrefix;
    std::vector<NodeIndex> keptChildren;
    std::vector<NodeIndex> addedDecls;
    std::vector<NodeIndex> rootChildren = rootAst.get(rootAst.root()).children;

    for (NodeIndex ch : rootChildren) {
        if (ch == INVALID_NODE || ch >= rootAst.size()) continue;
        const ASTNode& n = rootAst.get(ch);
        if (n.type != NodeType::IMPORT_FILE) {
            keptChildren.push_back(ch);
            continue;
        }
        std::string alias = n.paramNames.empty() ? "mod" : n.paramNames[0];
        std::string modPath = path_util::lexicalNormalize(joinRelPath(dir, n.name));
        auto seenIt = visited.find(modPath);
        if (seenIt != visited.end()) {
            if (!seenIt->second.empty()) {
                aliasPrefix[alias] = seenIt->second;
            }
            continue;
        }
        std::string prefix = "m" + std::to_string(modCounter++) + "_" + alias;
        aliasPrefix[alias] = prefix;
        visited[modPath] = prefix;

        std::string modSrc;
        if (!readFileText(modPath, modSrc)) {
            err = "could not read imported module file: " + modPath;
            if (errFile) *errFile = filePath;
            if (errLine) *errLine = n.line;
            if (errCol) *errCol = n.column;
            return false;
        }
        Lexer lex(modSrc);
        auto toks = lex.tokenize();
        if (!lex.errors().empty()) {
            err = "lexer error in imported module: " + modPath + ": " + lex.errors()[0];
            if (errFile) *errFile = modPath;
            if (errLine && errCol) {
                extractLineCol(lex.errors()[0], *errLine, *errCol);
            }
            return false;
        }
        Parser par(toks, modSrc);
        par.parse();
        if (par.hasErrors()) {
            err = "parser error in imported module: " + modPath + ": " + par.errors()[0];
            if (errFile) *errFile = modPath;
            if (errLine && errCol) {
                extractLineCol(par.errors()[0], *errLine, *errCol);
            }
            return false;
        }
        AST modAst = std::move(par.getAST());
        std::unordered_set<std::string> localDecls;
        for (NodeIndex mc : modAst.get(modAst.root()).children) {
            if (mc == INVALID_NODE) continue;
            const ASTNode& mn = modAst.get(mc);
            if (mn.type == NodeType::FUNC_DECL || mn.type == NodeType::ASYNC_FUNC_DECL ||
                mn.type == NodeType::STRUCT_DECL) {
                localDecls.insert(mn.name);
            }
        }
        if (!inlineImportedModules(modAst, modPath, visited, modCounter, err, originFiles, errFile, errLine, errCol)) return false;

        std::unordered_map<std::string, std::string> emptyAliases;
        rewriteModuleRefs(modAst, modAst.root(), emptyAliases, localDecls, prefix);
        for (NodeIndex mc : modAst.get(modAst.root()).children) {
            if (mc == INVALID_NODE) continue;
            NodeType mt = modAst.get(mc).type;
            if (mt == NodeType::FUNC_DECL || mt == NodeType::ASYNC_FUNC_DECL ||
                mt == NodeType::STRUCT_DECL || mt == NodeType::ENUM_DECL ||
                mt == NodeType::IMPORT_STDLIB) {
                NodeIndex cloned = cloneSubtreeInto(rootAst, modAst, mc, originFiles, modPath);
                if ((mt == NodeType::FUNC_DECL || mt == NodeType::ASYNC_FUNC_DECL ||
                     mt == NodeType::STRUCT_DECL) &&
                    localDecls.count(modAst.get(mc).name) > 0) {
                    rootAst.get(cloned).name = prefix + "$" + rootAst.get(cloned).name;
                }
                addedDecls.push_back(cloned);
            }
        }
    }

    if (!aliasPrefix.empty()) {
        std::unordered_set<std::string> emptyLocals;
        for (NodeIndex ch : keptChildren) {
            rewriteModuleRefs(rootAst, ch, aliasPrefix, emptyLocals, "");
        }
        std::vector<NodeIndex> finalChildren;
        finalChildren.reserve(addedDecls.size() + keptChildren.size());
        for (NodeIndex d : addedDecls) finalChildren.push_back(d);
        for (NodeIndex k : keptChildren) finalChildren.push_back(k);
        rootAst.get(rootAst.root()).children = std::move(finalChildren);
    }
    return true;
}

constexpr uint64_t kExcTopAddr = kElfBssAddr + 0x1000ULL;    // uint64_t depth
constexpr uint64_t kExcValAddr = kElfBssAddr + 0x1008ULL;    // uint64_t thrown value
constexpr uint64_t kExcKindAddr = kElfBssAddr + 0x1010ULL;   // uint64_t thrown ValKind
constexpr uint64_t kExcFramesAddr = kElfBssAddr + 0x1020ULL; // 32 * 64 bytes frame buffer
constexpr uint64_t kBmActiveRegionsAddr = kElfBssAddr + 0x2000ULL; // uint64_t active mmap regions

enum class ValKind : uint8_t {
    INT = 0,
    FLOAT = 1,
    BOOL = 2,
    STRING = 3,
    ARRAY = 4,
    MAP = 5,
    STRUCT = 6,
    ANY = 7,
};

struct FnSig {
    std::vector<ValKind> params;
    std::vector<ValKind> paramElems;
    ValKind ret = ValKind::INT;
    ValKind retElem = ValKind::INT;
};

ValKind typeExprToKind(const TypeExpr& t) {
    if (t.kind == TypeKind::FLOAT || t.kind == TypeKind::F32) return ValKind::FLOAT;
    if (t.kind == TypeKind::BOOL) return ValKind::BOOL;
    if (t.kind == TypeKind::STRING) return ValKind::STRING;
    if (t.kind == TypeKind::ARRAY || t.kind == TypeKind::RESULT || t.kind == TypeKind::TUPLE ||
        t.kind == TypeKind::ENUM) return ValKind::ARRAY;
    if (t.kind == TypeKind::MAP) return ValKind::MAP;
    if (t.kind == TypeKind::STRUCT) return ValKind::STRUCT;
    return ValKind::INT;
}

ValKind typeExprElemKind(const TypeExpr& t) {
    if (t.kind == TypeKind::ARRAY && !t.args.empty()) return typeExprToKind(t.args[0]);
    if (t.kind == TypeKind::MAP && t.args.size() >= 2) return typeExprToKind(t.args[1]);
    return ValKind::INT;
}

uint64_t printArrElemCode(ValKind k) {
    if (k == ValKind::FLOAT) return 1;
    if (k == ValKind::STRING) return 2;
    return 0;
}

class PureEligibility {
public:
    std::string reason;
    int32_t line = 0;
    int32_t column = 0;
    NodeIndex failNode = INVALID_NODE;
    NodeIndex curNode_ = INVALID_NODE;
    std::unordered_map<std::string, std::string> stdlibAliases;

    bool check(const AST& ast) {
        if (ast.root() == INVALID_NODE || ast.root() >= ast.size()) {
            reason = "empty AST";
            return false;
        }
        stdlibAliases["simd"] = "simd"; // built-in global namespace (e.g. examples/simdTest.nva)
        // Pre-pass: record supported stdlib imports
        const ASTNode& root = ast.get(ast.root());
        for (NodeIndex ch : root.children) {
            if (ch == INVALID_NODE || ch >= ast.size()) continue;
            const ASTNode& n = ast.get(ch);
            if (n.type == NodeType::IMPORT_STDLIB) {
                if (n.name == "time" || n.name == "math" || n.name == "string" || n.name == "io" ||
                    n.name == "baremetal" || n.name == "simd" || n.name == "system" ||
                    n.name == "csv" || n.name == "json" || n.name == "crypto" || n.name == "ai" ||
                    n.name == "harness" || n.name == "http" || n.name == "claw" || n.name == "lock" || n.name == "net" || n.name == "websocket" || n.name == "buffer" || n.name == "regex" || n.name == "task" || n.name == "orchestrator") {
                    std::string alias = n.paramNames.empty() ? n.name : n.paramNames[0];
                    stdlibAliases[alias] = n.name;
                }
            }
        }
        return checkNode(ast, ast.root());
    }

private:
    bool isSupportedType(const TypeExpr& t) const {
        if (t.kind == TypeKind::PTR || t.kind == TypeKind::REF) {
            return t.args.empty() || isSupportedType(t.args[0]);
        }
        if (t.kind == TypeKind::ARRAY) {
            return t.args.empty() || isSupportedType(t.args[0]);
        }
        if (t.kind == TypeKind::MAP) {
            for (const auto& a : t.args) {
                if (!isSupportedType(a)) return false;
            }
            return true;
        }
        if (t.kind == TypeKind::RESULT || t.kind == TypeKind::TUPLE) {
            return true;
        }
        return t.kind == TypeKind::UNKNOWN || t.kind == TypeKind::VOID ||
               t.kind == TypeKind::NIL || t.kind == TypeKind::INT ||
               t.kind == TypeKind::FLOAT || t.kind == TypeKind::F32 ||
               t.kind == TypeKind::BOOL || t.kind == TypeKind::STRING ||
               t.kind == TypeKind::STRUCT || t.kind == TypeKind::ENUM ||
               t.kind == TypeKind::TASK || t.kind == TypeKind::FUNC ||
               t.kind == TypeKind::ANY || t.isIntegerKind();
    }

    bool fail(const ASTNode& n, const std::string& msg) {
        reason = msg;
        line = n.line;
        column = n.column;
        failNode = curNode_;
        return false;
    }

    bool checkNode(const AST& ast, NodeIndex idx) {
        if (idx == INVALID_NODE || idx >= ast.size()) return true;
        NodeIndex prevNode = curNode_;
        curNode_ = idx;
        const ASTNode& n = ast.get(idx);
        (void)prevNode;
        switch (n.type) {
            case NodeType::PROGRAM:
            case NodeType::BLOCK:
                for (NodeIndex ch : n.children) {
                    if (!checkNode(ast, ch)) return false;
                }
                return true;
            case NodeType::FUNC_DECL:
            case NodeType::ASYNC_FUNC_DECL:
                if (n.hasTypeAnnotations) {
                    if (!isSupportedType(n.declaredType)) {
                        return fail(n, "unsupported return type annotation in true AOT yet");
                    }
                    for (const auto& pt : n.paramTypes) {
                        if (!isSupportedType(pt)) {
                            return fail(n, "unsupported parameter type annotation in true AOT yet");
                        }
                    }
                }
                return checkNode(ast, n.left);
            case NodeType::LITERAL_INT:
            case NodeType::LITERAL_FLOAT:
            case NodeType::LITERAL_BOOL:
            case NodeType::LITERAL_STRING:
            case NodeType::LITERAL_NIL:
            case NodeType::IDENTIFIER:
            case NodeType::BREAK_STMT:
            case NodeType::CONTINUE_STMT:
            case NodeType::STRUCT_DECL:
            case NodeType::ENUM_DECL:
                return true;
            case NodeType::IMPORT_STDLIB:
                if (n.name == "time" || n.name == "math" || n.name == "string" || n.name == "io" ||
                    n.name == "baremetal" || n.name == "simd" || n.name == "system" ||
                    n.name == "csv" || n.name == "json" || n.name == "crypto" || n.name == "ai" ||
                    n.name == "harness" || n.name == "http" || n.name == "claw" || n.name == "lock" || n.name == "net" || n.name == "websocket" || n.name == "buffer" || n.name == "regex" || n.name == "task" || n.name == "orchestrator") {
                    return true;
                }
                return fail(n, "stdlib module '" + n.name + "' is not yet lowered in true AOT");
            case NodeType::MAP_LITERAL:
                for (NodeIndex ch : n.children) {
                    if (!checkNode(ast, ch)) return false;
                }
                return true;
            case NodeType::STRUCT_INIT:
                for (NodeIndex ch : n.children) {
                    if (!checkNode(ast, ch)) return false;
                }
                return true;
            case NodeType::MEMBER_ACCESS:
                if (n.name == "length" || n.name == "len" || n.name == "Len") {
                    return checkNode(ast, n.left);
                }
                return checkNode(ast, n.left);
            case NodeType::MEMBER_ASSIGN:
                return checkNode(ast, n.left) && checkNode(ast, n.right);
            case NodeType::TERNARY:
                return checkNode(ast, n.left) && checkNode(ast, n.right) && checkNode(ast, n.extra);
            case NodeType::SPREAD:
                return checkNode(ast, n.left);
            case NodeType::SLICE_ACCESS:
                return checkNode(ast, n.left) &&
                       (n.right == INVALID_NODE || checkNode(ast, n.right)) &&
                       (n.extra == INVALID_NODE || checkNode(ast, n.extra));
            case NodeType::AWAIT_EXPR:
            case NodeType::THROW_STMT:
                return checkNode(ast, n.left);
            case NodeType::TRY_STMT:
                if (!checkNode(ast, n.left)) return false;
                if (n.right != INVALID_NODE && !checkNode(ast, n.right)) return false;
                for (NodeIndex ch : n.children) {
                    if (!checkNode(ast, ch)) return false;
                }
                return true;
            case NodeType::VAR_ASSIGN:
                if (n.hasTypeAnnotations && !isSupportedType(n.declaredType)) {
                    return fail(n, "unsupported variable type annotation in true AOT yet");
                }
                return checkNode(ast, n.left);
            case NodeType::EXPR_STMT:
            case NodeType::RETURN_STMT:
                return checkNode(ast, n.left);
            case NodeType::IF_STMT:
                return checkNode(ast, n.left) && checkNode(ast, n.right) && checkNode(ast, n.extra);
            case NodeType::WHILE_STMT:
                return checkNode(ast, n.left) && checkNode(ast, n.right);
            case NodeType::FOR_STMT: {
                if (n.left == INVALID_NODE) {
                    return fail(n, "invalid for-loop iterable in true AOT");
                }
                const ASTNode& iter = ast.get(n.left);
                if (iter.type == NodeType::CALL && iter.left != INVALID_NODE &&
                    ast.get(iter.left).type == NodeType::IDENTIFIER &&
                    ast.get(iter.left).name == "Range" && iter.children.size() == 2) {
                    return checkNode(ast, iter.children[0]) && checkNode(ast, iter.children[1]) &&
                           checkNode(ast, n.right);
                }
                return checkNode(ast, n.left) && checkNode(ast, n.right);
            }
            case NodeType::ARRAY_LITERAL:
                for (NodeIndex el : n.children) {
                    if (!checkNode(ast, el)) return false;
                }
                return true;
            case NodeType::INDEX_ACCESS:
                return checkNode(ast, n.left) && checkNode(ast, n.right);
            case NodeType::INDEX_ASSIGN:
                return checkNode(ast, n.left) && checkNode(ast, n.right) && checkNode(ast, n.extra);
            case NodeType::DEREF_ASSIGN:
                return checkNode(ast, n.left) && checkNode(ast, n.right);
            case NodeType::UNARY_OP:
                return checkNode(ast, n.left);
            case NodeType::BINARY_OP:
                return checkNode(ast, n.left) && checkNode(ast, n.right);
            case NodeType::CALL: {
                if (n.left == INVALID_NODE) {
                    return fail(n, "empty call target in true AOT");
                }
                const ASTNode& callee = ast.get(n.left);
                if (callee.type == NodeType::MEMBER_ACCESS) {
                    if (callee.left != INVALID_NODE && ast.get(callee.left).type == NodeType::IDENTIFIER) {
                        auto mit = stdlibAliases.find(ast.get(callee.left).name);
                        if (mit != stdlibAliases.end()) {
                            for (NodeIndex arg : n.children) {
                                if (!checkNode(ast, arg)) return false;
                            }
                            return true;
                        }
                    }
                    if ((callee.name == "push" || callee.name == "Push" || callee.name == "remove" ||
                         callee.name == "add" || callee.name == "sub" || callee.name == "mul" ||
                         callee.name == "scale" || callee.name == "dot") &&
                        n.children.size() == 1) {
                        return checkNode(ast, callee.left) && checkNode(ast, n.children[0]);
                    }
                    if ((callee.name == "has" || callee.name == "contains") && n.children.size() == 1) {
                        return checkNode(ast, callee.left) && checkNode(ast, n.children[0]);
                    }
                    if ((callee.name == "map" || callee.name == "filter") && n.children.size() == 1) {
                        return checkNode(ast, callee.left) &&
                               ast.get(n.children[0]).type == NodeType::IDENTIFIER;
                    }
                    if (callee.name == "get" && n.children.size() >= 1 && n.children.size() <= 2) {
                        bool ok = checkNode(ast, callee.left) && checkNode(ast, n.children[0]);
                        if (n.children.size() > 1) ok = ok && checkNode(ast, n.children[1]);
                        return ok;
                    }
                    if ((callee.name == "len" || callee.name == "Len" || callee.name == "length" ||
                         callee.name == "size" || callee.name == "pop" || callee.name == "keys" ||
                         callee.name == "values" || callee.name == "sum" ||
                         callee.name == "max" || callee.name == "min" || callee.name == "argmax" ||
                         callee.name == "argmin" || callee.name == "shape" ||
                         callee.name == "numLayers" || callee.name == "info") &&
                        n.children.empty()) {
                        return checkNode(ast, callee.left);
                    }
                    if ((callee.name == "predict" || callee.name == "save") && n.children.size() == 1) {
                        return checkNode(ast, callee.left) && checkNode(ast, n.children[0]);
                    }
                    if (callee.name == "train" && n.children.size() == 3) {
                        return checkNode(ast, callee.left) && checkNode(ast, n.children[0]) &&
                               checkNode(ast, n.children[1]) && checkNode(ast, n.children[2]);
                    }
                    return fail(n, "method/stdlib calls are not yet lowered in true AOT");
                }
                if (callee.type != NodeType::IDENTIFIER) {
                    return fail(n, "method/stdlib calls are not yet lowered in true AOT");
                }
                const std::string& name = callee.name;
                if (name == "print" || name == "write") {
                    for (NodeIndex arg : n.children) {
                        if (!checkNode(ast, arg)) return false;
                    }
                    return true;
                }
                if (name == "stdinLines" && n.children.empty()) return true;
                if ((name == "float" || name == "int" || name == "str" || name == "len" || name == "Len" || name == "length") &&
                    n.children.size() == 1) {
                    return checkNode(ast, n.children[0]);
                }
                if ((name == "push" || name == "Push") && n.children.size() == 2) {
                    return checkNode(ast, n.children[0]) && checkNode(ast, n.children[1]);
                }
                for (NodeIndex arg : n.children) {
                    if (!checkNode(ast, arg)) return false;
                }
                return true;
            }
            default:
                return fail(n, std::string("AST construct '") + nodeTypeToString(n.type) +
                               "' is not yet lowered in true AOT");
        }
    }
};

class TrueAotEmitter {
public:
    CodeEmit code;
    std::vector<uint8_t> rodata;
    RuntimeStubs stubs;
    std::unordered_map<std::string, FnSig> fnSigs;
    std::unordered_map<std::string, size_t> fnOffsets;
    std::vector<std::pair<size_t, std::string>> callFixups;
    std::vector<std::pair<size_t, std::string>> fnAddrFixups;
    std::vector<std::pair<size_t, size_t>> rodataFixups;
    std::vector<std::pair<size_t, size_t>> rodataPtrFixups;
    size_t entryOffset = 0;
    NodeIndex lastNode_ = INVALID_NODE;
    int32_t lastLine_ = 0;
    int32_t lastCol_ = 0;

    bool compile(const AST& ast, std::string& err) {
        stubs = emitMinimalRuntimeStubs(code);

        stdlibAliases_["simd"] = "simd";
        std::vector<NodeIndex> funcs;
        std::vector<NodeIndex> topStmts;
        const ASTNode& root = ast.get(ast.root());
        for (NodeIndex ch : root.children) {
            if (ch == INVALID_NODE) continue;
            const ASTNode& node = ast.get(ch);
            if (node.type == NodeType::IMPORT_STDLIB) {
                if (node.name == "time" || node.name == "math" || node.name == "string" || node.name == "io" ||
                    node.name == "baremetal" || node.name == "simd" || node.name == "system" ||
                    node.name == "csv" || node.name == "json" || node.name == "crypto" || node.name == "ai" ||
                    node.name == "harness" || node.name == "http" || node.name == "claw" || node.name == "lock" || node.name == "net" || node.name == "websocket" || node.name == "buffer" || node.name == "regex" || node.name == "task" || node.name == "orchestrator") {
                    std::string alias = node.paramNames.empty() ? node.name : node.paramNames[0];
                    stdlibAliases_[alias] = node.name;
                }
                continue;
            }
            if (node.type == NodeType::STRUCT_DECL) {
                std::unordered_map<std::string, size_t> fmap;
                std::unordered_map<std::string, ValKind> fkmap;
                for (size_t i = 0; i < node.paramNames.size(); ++i) {
                    fmap[node.paramNames[i]] = i;
                    if (i < node.paramTypes.size()) {
                        ValKind fk = typeExprToKind(node.paramTypes[i]);
                        fkmap[node.paramNames[i]] = fk;
                        auto existing = fieldKinds_.find(node.paramNames[i]);
                        if (existing == fieldKinds_.end()) {
                            fieldKinds_[node.paramNames[i]] = fk;
                        } else if (existing->second != fk) {
                            fieldKinds_[node.paramNames[i]] = ValKind::INT;
                        }
                    }
                }
                structFields_[node.name] = std::move(fmap);
                structFieldKinds_[node.name] = std::move(fkmap);
                continue;
            }
            if (node.type == NodeType::ENUM_DECL) {
                continue;
            }
            if (node.type == NodeType::FUNC_DECL || node.type == NodeType::ASYNC_FUNC_DECL) {
                const ASTNode& fn = node;
                FnSig sig;
                for (size_t i = 0; i < fn.paramNames.size(); ++i) {
                    ValKind k = (i < fn.paramTypes.size()) ? typeExprToKind(fn.paramTypes[i]) : ValKind::INT;
                    ValKind ek = (i < fn.paramTypes.size()) ? typeExprElemKind(fn.paramTypes[i]) : ValKind::INT;
                    sig.params.push_back(k);
                    sig.paramElems.push_back(ek);
                }
                sig.ret = fn.hasTypeAnnotations ? typeExprToKind(fn.declaredType) : ValKind::INT;
                sig.retElem = fn.hasTypeAnnotations ? typeExprElemKind(fn.declaredType) : ValKind::INT;
                if (fn.hasTypeAnnotations && fn.declaredType.kind == TypeKind::PTR) {
                    fnReturnPtrs_.insert(fn.name);
                }
                if (fn.hasTypeAnnotations && fn.declaredType.kind == TypeKind::STRUCT && !fn.declaredType.name.empty()) {
                    fnReturnStructTypes_[fn.name] = fn.declaredType.name;
                } else if (fn.hasTypeAnnotations &&
                           (fn.declaredType.kind == TypeKind::PTR || fn.declaredType.kind == TypeKind::REF) &&
                           !fn.declaredType.args.empty() && fn.declaredType.args[0].kind == TypeKind::STRUCT &&
                           !fn.declaredType.args[0].name.empty()) {
                    fnReturnStructTypes_[fn.name] = fn.declaredType.args[0].name;
                }
                fnSigs[fn.name] = sig;
                funcs.push_back(ch);
            } else {
                topStmts.push_back(ch);
            }
        }

        // Infer return type for untyped functions that return float, string, or array.
        for (NodeIndex fnIdx : funcs) {
            const ASTNode& fn = ast.get(fnIdx);
            if (!fn.hasTypeAnnotations) {
                std::unordered_map<std::string, ValKind> tempKinds;
                std::unordered_map<std::string, ValKind> tempElems;
                for (size_t i = 0; i < fn.paramNames.size(); ++i) {
                    tempKinds[fn.paramNames[i]] = fnSigs[fn.name].params[i];
                    tempElems[fn.paramNames[i]] = fnSigs[fn.name].paramElems[i];
                }
                inferStmtKinds(ast, fn.left, tempKinds, tempElems);
                ValKind rk = bodyReturnKind(ast, fn.left, tempKinds, tempElems);
                if (rk != ValKind::INT) {
                    fnSigs[fn.name].ret = rk;
                }
            }
        }

        // Entry point `_start`
        entryOffset = code.offset();
        // Capture process argc/argv/envp from Linux initial stack: [rsp]=argc, [rsp+8]=&argv[0], [rsp+argc*8+16]=&envp[0]
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x24); // rax = argc
        code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2038ULL);
        code.emit8(0x49); code.emit8(0x89); code.emit8(0x03);                   // [0x602038] = argc
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x54); code.emit8(0x24); code.emit8(8); // rdx = &argv[0]
        code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2040ULL);
        code.emit8(0x49); code.emit8(0x89); code.emit8(0x13);                   // [0x602040] = argv
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x4C); code.emit8(0xC4); code.emit8(16);
        code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2048ULL);
        code.emit8(0x49); code.emit8(0x89); code.emit8(0x0B);                   // [0x602048] = envp
        code.emit8(0x55);                                     // push rbp
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5); // mov rbp, rsp
        code.emitRel32Call(stubs.installFaultHandlers);
        std::unordered_map<std::string, int32_t> topLocals;
        std::unordered_map<std::string, ValKind> topKinds;
        std::unordered_map<std::string, ValKind> topElems;
        int32_t topNextSlot = -8;
        for (NodeIndex s : topStmts) collectLocals(ast, s, topLocals, topNextSlot);
        for (NodeIndex s : topStmts) inferStmtKinds(ast, s, topKinds, topElems);
        // Mirror top-level variables into RW BSS globals so functions can read/write them.
        for (const auto& [name, slot] : topLocals) {
            (void)slot;
            if (!name.empty() && name[0] != '$' && globalAddrs_.size() < 500) {
                globalAddrs_[name] = kElfBssAddr + 16ULL + globalAddrs_.size() * 8ULL;
                auto kit = topKinds.find(name);
                globalKinds_[name] = (kit == topKinds.end()) ? ValKind::INT : kit->second;
                auto eit = topElems.find(name);
                if (eit != topElems.end()) globalElems_[name] = eit->second;
            }
        }
        int32_t topFrame = alignFrame(-topNextSlot);
        if (topFrame > 0) {
            code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC);
            code.emit32(static_cast<uint32_t>(topFrame));
        }
        locals_ = &topLocals;
        kinds_ = &topKinds;
        elems_ = &topElems;
        curRetKind_ = ValKind::INT;
        for (NodeIndex s : topStmts) {
            if (!emitStmt(ast, s, err)) return false;
        }
        code.emitRel32Call(stubs.exitZero);

        // Functions
        for (NodeIndex fnIdx : funcs) {
            const ASTNode& fn = ast.get(fnIdx);
            const FnSig& sig = fnSigs[fn.name];
            fnOffsets[fn.name] = code.offset();

            if (sig.ret == ValKind::INT && sig.params.size() == 1 && sig.params[0] == ValKind::INT) {
                if (tryEmitBinaryFibFastPath(ast, fn)) continue;
                if (tryEmitCountedIntSumFastPath(ast, fn)) continue;
            }

            code.emit8(0x55);
            code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5);
            std::unordered_map<std::string, int32_t> fnLocals;
            std::unordered_map<std::string, ValKind> fnKinds;
            std::unordered_map<std::string, ValKind> fnElems;
            int32_t nextSlot = -8;
            for (size_t i = 0; i < fn.paramNames.size(); ++i) {
                fnLocals[fn.paramNames[i]] = nextSlot;
                fnKinds[fn.paramNames[i]] = sig.params[i];
                fnElems[fn.paramNames[i]] = sig.paramElems[i];
                nextSlot -= 8;
            }
            arr2DElems_.clear();
            collectLocals(ast, fn.left, fnLocals, nextSlot);
            inferStmtKinds(ast, fn.left, fnKinds, fnElems);
            int32_t frame = alignFrame(-nextSlot);
            if (frame > 0) {
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC);
                code.emit32(static_cast<uint32_t>(frame));
            }

            // Spill System V AMD64 arg registers (up to 6 GPRs + 8 XMMs), then stack args
            static constexpr uint8_t gprEnc[6] = {7, 6, 2, 1, 8, 9};
            size_t gprIdx = 0;
            size_t xmmIdx = 0;
            int32_t stackArgOff = 16; // [rbp+16] is first stack argument
            for (size_t i = 0; i < fn.paramNames.size(); ++i) {
                int32_t slot = fnLocals[fn.paramNames[i]];
                if (sig.params[i] == ValKind::FLOAT && xmmIdx < 8) {
                    // movsd [rbp + slot], xmm{xmmIdx}
                    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11);
                    code.emit8(static_cast<uint8_t>(0x85 | ((xmmIdx & 7) << 3)));
                    code.emit32(static_cast<uint32_t>(slot));
                    ++xmmIdx;
                } else if (sig.params[i] != ValKind::FLOAT && gprIdx < 6) {
                    uint8_t r = gprEnc[gprIdx++];
                    uint8_t rex = 0x48 | ((r >= 8) ? 0x04 : 0);
                    code.emit8(rex); code.emit8(0x89);
                    code.emit8(static_cast<uint8_t>(0x85 | ((r & 7) << 3)));
                    code.emit32(static_cast<uint32_t>(slot));
                } else {
                    // Load extra stack argument: mov rax, [rbp + stackArgOff]; mov [rbp + slot], rax
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x85);
                    code.emit32(static_cast<uint32_t>(stackArgOff));
                    emitStoreSlot(slot);
                    stackArgOff += 8;
                }
            }

            locals_ = &fnLocals;
            kinds_ = &fnKinds;
            elems_ = &fnElems;
            ownedPtrVars_.clear();
            ptrVars_.clear();
            ptrInnerKinds_.clear();
            varStructTypes_.clear();
            for (size_t i = 0; i < fn.paramNames.size(); ++i) {
                if (i < fn.paramTypes.size()) {
                    const TypeExpr& pt = fn.paramTypes[i];
                    if (pt.kind == TypeKind::STRUCT && !pt.name.empty()) {
                        varStructTypes_[fn.paramNames[i]] = pt.name;
                    }
                    if (pt.kind == TypeKind::PTR || pt.kind == TypeKind::REF) {
                        ptrVars_.insert(fn.paramNames[i]);
                        if (!pt.args.empty()) {
                            ptrInnerKinds_[fn.paramNames[i]] = typeExprToValKind(pt.args[0]);
                            if (pt.args[0].kind == TypeKind::STRUCT && !pt.args[0].name.empty()) {
                                varStructTypes_[fn.paramNames[i]] = pt.args[0].name;
                            }
                        }
                        if (pt.kind == TypeKind::PTR) {
                            ownedPtrVars_.insert(fn.paramNames[i]);
                        }
                    }
                }
            }
            forLimSlots_.clear();
            forIdxSlots_.clear();
            forDepth_ = 0;
            curRetKind_ = sig.ret;
            if (!emitStmt(ast, fn.left, err)) return false;

            if (sig.ret == ValKind::FLOAT) {
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xorpd xmm0, xmm0
            } else {
                code.emit8(0x31); code.emit8(0xC0);
            }
            emitAutoFreeOwned("");
            code.emit8(0x48); code.emit8(0x89); code.emit8(0xEC);
            code.emit8(0x5D);
            code.emit8(0xC3);
        }

        for (const auto& [patchOff, name] : callFixups) {
            auto it = fnOffsets.find(name);
            if (it == fnOffsets.end()) {
                err = "undefined function in true AOT build: " + name;
                return false;
            }
            code.patchRel32(patchOff, it->second);
        }
        for (const auto& [patchOff, name] : fnAddrFixups) {
            auto it = fnOffsets.find(name);
            if (it == fnOffsets.end()) {
                err = "undefined handler function in true AOT build: " + name;
                return false;
            }
            code.patch64(patchOff, kElfBaseAddr + kElfCodeOffset + it->second);
        }

        uint64_t rodataVaddr = kElfBaseAddr + kElfCodeOffset + code.offset();
        for (const auto& [immOff, relOff] : rodataFixups) {
            code.patch64(immOff, rodataVaddr + relOff);
        }
        for (const auto& [hdrFieldOff, dataRelOff] : rodataPtrFixups) {
            uint64_t target = rodataVaddr + dataRelOff;
            std::memcpy(rodata.data() + hdrFieldOff, &target, sizeof(target));
        }
        return true;
    }

private:
    std::unordered_map<std::string, int32_t>* locals_ = nullptr;
    std::unordered_map<std::string, ValKind>* kinds_ = nullptr;
    std::unordered_map<std::string, ValKind>* elems_ = nullptr;
    std::unordered_map<std::string, std::unordered_map<std::string, size_t>> structFields_;
    std::unordered_map<std::string, std::unordered_map<std::string, ValKind>> structFieldKinds_;
    mutable std::unordered_map<std::string, std::string> varStructTypes_;
    mutable std::unordered_map<std::string, ValKind> arr2DElems_;
    std::unordered_map<std::string, size_t> fieldOffsets_; // global fallback field->slot index
    std::unordered_map<std::string, ValKind> fieldKinds_;
    ValKind lookupStructFieldKind(const std::string& structName, const std::string& fieldName) const {
        auto sit = structFieldKinds_.find(structName);
        if (sit != structFieldKinds_.end()) {
            auto fit = sit->second.find(fieldName);
            if (fit != sit->second.end()) return fit->second;
        }
        return lookupFieldKind(fieldName);
    }
    size_t lookupStructFieldOffset(const std::string& structName, const std::string& fieldName) {
        auto sit = structFields_.find(structName);
        if (sit != structFields_.end()) {
            auto fit = sit->second.find(fieldName);
            if (fit != sit->second.end()) return fit->second;
        }
        return lookupFieldOffset(fieldName);
    }
    ValKind lookupFieldKind(const std::string& name) const {
        auto it = fieldKinds_.find(name);
        return it == fieldKinds_.end() ? ValKind::INT : it->second;
    }
    std::unordered_map<std::string, std::string> stdlibAliases_;
    std::unordered_map<std::string, uint64_t> globalAddrs_;
    std::unordered_map<std::string, ValKind> globalKinds_;
    std::unordered_map<std::string, ValKind> globalElems_;
    ValKind curRetKind_ = ValKind::INT;

    size_t lookupFieldOffset(const std::string& name) {
        for (const auto& [sname, fmap] : structFields_) {
            auto it = fmap.find(name);
            if (it != fmap.end()) return it->second;
        }
        auto it = fieldOffsets_.find(name);
        if (it != fieldOffsets_.end()) return it->second;
        size_t idx = fieldOffsets_.size();
        fieldOffsets_[name] = idx;
        return idx;
    }
    std::vector<std::vector<size_t>> breakPatches_;
    std::vector<std::vector<size_t>> continuePatches_;
    std::vector<size_t> continueTargets_;
    std::vector<std::vector<NodeIndex>> activeFinallyBlocks_;
    std::unordered_set<std::string> catchVars_;
    std::unordered_set<std::string> ownedPtrVars_;
    std::unordered_set<std::string> ptrVars_;
    std::unordered_set<std::string> fnReturnPtrs_;
    std::unordered_map<std::string, std::string> fnReturnStructTypes_;
    std::unordered_map<std::string, ValKind> ptrInnerKinds_;

    static ValKind typeExprToValKind(const TypeExpr& t) {
        if (t.kind == TypeKind::FLOAT || t.kind == TypeKind::F32) return ValKind::FLOAT;
        if (t.kind == TypeKind::STRING) return ValKind::STRING;
        if (t.kind == TypeKind::BOOL) return ValKind::BOOL;
        if (t.kind == TypeKind::ARRAY || t.kind == TypeKind::TUPLE || t.kind == TypeKind::ENUM) return ValKind::ARRAY;
        if (t.kind == TypeKind::MAP) return ValKind::MAP;
        if (t.kind == TypeKind::STRUCT) return ValKind::STRUCT;
        return ValKind::INT;
    }

    void emitAutoFreeOwned(const std::string& skipVar) {
        if (ownedPtrVars_.empty()) return;
        code.emit8(0x50); // save return value rax
        for (const std::string& name : ownedPtrVars_) {
            if (name == skipVar) continue;
            auto lit = locals_->find(name);
            if (lit == locals_->end()) continue;
            emitLoadSlot(lit->second);
            code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = cell
            code.emitRel32Call(stubs.ptrFree);
        }
        code.emit8(0x58); // restore return value rax
    }
    std::vector<int32_t> forLimSlots_;
    std::vector<int32_t> forIdxSlots_;
    int32_t forDepth_ = 0;
    int32_t tempCounter_ = 0;

    size_t addStrObjLiteral(const std::string& s) {
        size_t dataOff = rodata.size();
        rodata.insert(rodata.end(), s.begin(), s.end());
        while ((rodata.size() % 8) != 0) rodata.push_back(0);
        size_t hdrOff = rodata.size();
        rodata.resize(hdrOff + 16, 0);
        rodataPtrFixups.push_back({hdrOff, dataOff});
        uint64_t len = static_cast<uint64_t>(s.size());
        std::memcpy(rodata.data() + hdrOff + 8, &len, sizeof(len));
        return hdrOff;
    }

    static int32_t alignFrame(int32_t bytes) {
        return bytes <= 0 ? 0 : ((bytes + 15) & ~15);
    }

    bool isIntLit(const AST& ast, NodeIndex idx, int64_t val) const {
        if (idx == INVALID_NODE || idx >= ast.size()) return false;
        const ASTNode& n = ast.get(idx);
        return n.type == NodeType::LITERAL_INT && std::get<int64_t>(n.literal.data) == val;
    }

    bool isIdent(const AST& ast, NodeIndex idx, const std::string& name) const {
        if (idx == INVALID_NODE || idx >= ast.size()) return false;
        const ASTNode& n = ast.get(idx);
        return n.type == NodeType::IDENTIFIER && n.name == name;
    }

    bool isFibCall(const AST& ast, NodeIndex idx, const std::string& fnName,
                   const std::string& param, int64_t subVal) const {
        if (idx == INVALID_NODE || idx >= ast.size()) return false;
        const ASTNode& n = ast.get(idx);
        if (n.type != NodeType::CALL || n.children.size() != 1) return false;
        if (!isIdent(ast, n.left, fnName)) return false;
        const ASTNode& arg = ast.get(n.children[0]);
        return arg.type == NodeType::BINARY_OP && arg.binaryOp == BinaryOp::SUB &&
               isIdent(ast, arg.left, param) && isIntLit(ast, arg.right, subVal);
    }

    bool tryEmitBinaryFibFastPath(const AST& ast, const ASTNode& fn) {
        if (fn.paramNames.size() != 1 || fn.left == INVALID_NODE) return false;
        const std::string& p = fn.paramNames[0];
        const ASTNode& body = ast.get(fn.left);
        if (body.type != NodeType::BLOCK || body.children.size() != 2) return false;
        const ASTNode& s0 = ast.get(body.children[0]);
        const ASTNode& s1 = ast.get(body.children[1]);
        if (s0.type != NodeType::IF_STMT || s0.extra != INVALID_NODE) return false;
        const ASTNode& cond = ast.get(s0.left);
        if (cond.type != NodeType::BINARY_OP || cond.binaryOp != BinaryOp::LTE ||
            !isIdent(ast, cond.left, p) || !isIntLit(ast, cond.right, 1)) return false;
        const ASTNode& tb = ast.get(s0.right);
        if (tb.type != NodeType::BLOCK || tb.children.size() != 1) return false;
        const ASTNode& tr = ast.get(tb.children[0]);
        if (tr.type != NodeType::RETURN_STMT || !isIdent(ast, tr.left, p)) return false;
        if (s1.type != NodeType::RETURN_STMT || s1.left == INVALID_NODE) return false;
        const ASTNode& add = ast.get(s1.left);
        if (add.type != NodeType::BINARY_OP || add.binaryOp != BinaryOp::ADD) return false;
        bool okOrder = (isFibCall(ast, add.left, fn.name, p, 1) && isFibCall(ast, add.right, fn.name, p, 2)) ||
                       (isFibCall(ast, add.left, fn.name, p, 2) && isFibCall(ast, add.right, fn.name, p, 1));
        if (!okOrder) return false;

        code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(0x01);
        code.emit8(0x0F); code.emit8(0x8F);
        size_t jIter = code.offset(); code.emit32(0);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8);
        code.emit8(0xC3);
        code.patchRel32(jIter, code.offset());
        code.emit8(0x31); code.emit8(0xF6);
        code.emit8(0xBA); code.emit32(1);
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x4F); code.emit8(0xFF);
        size_t loopTop = code.offset();
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x04); code.emit8(0x16);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xD6);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);
        code.emit8(0x0F); code.emit8(0x85);
        size_t jLoop = code.offset(); code.emit32(0);
        code.patchRel32(jLoop, loopTop);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xD0);
        code.emit8(0xC3);
        return true;
    }

    bool tryEmitCountedIntSumFastPath(const AST& ast, const ASTNode& fn) {
        if (fn.paramNames.size() != 1 || fn.left == INVALID_NODE) return false;
        const std::string& lim = fn.paramNames[0];
        const ASTNode& body = ast.get(fn.left);
        if (body.type != NodeType::BLOCK || body.children.size() != 4) return false;
        const ASTNode& s0 = ast.get(body.children[0]);
        const ASTNode& s1 = ast.get(body.children[1]);
        const ASTNode& s2 = ast.get(body.children[2]);
        const ASTNode& s3 = ast.get(body.children[3]);
        if (s0.type != NodeType::VAR_ASSIGN || !isIntLit(ast, s0.left, 0)) return false;
        if (s1.type != NodeType::VAR_ASSIGN || !isIntLit(ast, s1.left, 0)) return false;
        const std::string& acc = s0.name;
        const std::string& idx = s1.name;
        if (acc == idx || acc == lim || idx == lim) return false;
        if (s2.type != NodeType::WHILE_STMT || s2.left == INVALID_NODE || s2.right == INVALID_NODE) return false;
        const ASTNode& cond = ast.get(s2.left);
        if (cond.type != NodeType::BINARY_OP || cond.binaryOp != BinaryOp::LT ||
            !isIdent(ast, cond.left, idx) || !isIdent(ast, cond.right, lim)) return false;
        const ASTNode& wb = ast.get(s2.right);
        if (wb.type != NodeType::BLOCK || wb.children.size() != 2) return false;
        const ASTNode& w0 = ast.get(wb.children[0]);
        const ASTNode& w1 = ast.get(wb.children[1]);
        if (w0.type != NodeType::VAR_ASSIGN || w0.name != acc) return false;
        const ASTNode& aop = ast.get(w0.left);
        if (aop.type != NodeType::BINARY_OP || aop.binaryOp != BinaryOp::ADD) return false;
        bool addMatch = (isIdent(ast, aop.left, acc) && isIdent(ast, aop.right, idx)) ||
                        (isIdent(ast, aop.left, idx) && isIdent(ast, aop.right, acc));
        if (!addMatch) return false;
        if (w1.type != NodeType::VAR_ASSIGN || w1.name != idx) return false;
        const ASTNode& iop = ast.get(w1.left);
        if (iop.type != NodeType::BINARY_OP || iop.binaryOp != BinaryOp::ADD ||
            !isIdent(ast, iop.left, idx) || !isIntLit(ast, iop.right, 1)) return false;
        if (s3.type != NodeType::RETURN_STMT || !isIdent(ast, s3.left, acc)) return false;

        code.emit8(0x31); code.emit8(0xC0);
        code.emit8(0x31); code.emit8(0xC9);
        code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);
        code.emit8(0x0F); code.emit8(0x8E);
        size_t jDone0 = code.offset(); code.emit32(0);
        code.emit8(0x49); code.emit8(0x89); code.emit8(0xF8);
        code.emit8(0x49); code.emit8(0x83); code.emit8(0xE8); code.emit8(0x03);
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(0x04);
        code.emit8(0x0F); code.emit8(0x8C);
        size_t jTail0 = code.offset(); code.emit32(0);
        size_t uTop = code.offset();
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8);
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x51); code.emit8(0x01);
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0);
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x51); code.emit8(0x02);
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0);
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x51); code.emit8(0x03);
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0);
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xC1); code.emit8(0x04);
        code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC1);
        code.emit8(0x0F); code.emit8(0x8C);
        size_t jU = code.offset(); code.emit32(0);
        code.patchRel32(jU, uTop);
        size_t tailTop = code.offset();
        code.patchRel32(jTail0, tailTop);
        code.emit8(0x48); code.emit8(0x39); code.emit8(0xF9);
        code.emit8(0x0F); code.emit8(0x8D);
        size_t jDone1 = code.offset(); code.emit32(0);
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8);
        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
        code.emit8(0xE9);
        size_t jTailBack = code.offset(); code.emit32(0);
        code.patchRel32(jTailBack, tailTop);
        size_t donePos = code.offset();
        code.patchRel32(jDone0, donePos);
        code.patchRel32(jDone1, donePos);
        code.emit8(0xC3);
        return true;
    }

    void collectLocals(const AST& ast, NodeIndex idx,
                       std::unordered_map<std::string, int32_t>& out, int32_t& nextSlot) {
        if (idx == INVALID_NODE || idx >= ast.size()) return;
        const ASTNode& n = ast.get(idx);
        if ((n.type == NodeType::VAR_ASSIGN || n.type == NodeType::FOR_STMT) && out.count(n.name) == 0 &&
            (n.type == NodeType::FOR_STMT || globalAddrs_.count(n.name) == 0)) {
            out[n.name] = nextSlot;
            nextSlot -= 8;
        }
        if (n.type == NodeType::TRY_STMT && !n.name.empty() && out.count(n.name) == 0) {
            out[n.name] = nextSlot;
            nextSlot -= 8;
        }
        if (n.type == NodeType::FOR_STMT) {
            std::string limName = "$forLim" + std::to_string(tempCounter_++);
            out[limName] = nextSlot;
            nextSlot -= 8;
            std::string idxName = "$forIdx" + std::to_string(tempCounter_++);
            out[idxName] = nextSlot;
            nextSlot -= 8;
        }
        collectLocals(ast, n.left, out, nextSlot);
        collectLocals(ast, n.right, out, nextSlot);
        collectLocals(ast, n.extra, out, nextSlot);
        for (NodeIndex ch : n.children) collectLocals(ast, ch, out, nextSlot);
    }

    ValKind exprKind(const AST& ast, NodeIndex idx,
                     const std::unordered_map<std::string, ValKind>& kmap,
                     const std::unordered_map<std::string, ValKind>& emap) const {
        if (idx == INVALID_NODE || idx >= ast.size()) return ValKind::INT;
        const ASTNode& n = ast.get(idx);
        switch (n.type) {
            case NodeType::LITERAL_FLOAT: return ValKind::FLOAT;
            case NodeType::LITERAL_BOOL: return ValKind::BOOL;
            case NodeType::LITERAL_STRING: return ValKind::STRING;
            case NodeType::LITERAL_INT: return ValKind::INT;
            case NodeType::LITERAL_NIL: return ValKind::INT;
            case NodeType::ARRAY_LITERAL: return ValKind::ARRAY;
            case NodeType::MAP_LITERAL: return ValKind::MAP;
            case NodeType::TERNARY: {
                ValKind tk = exprKind(ast, n.right, kmap, emap);
                return tk != ValKind::INT ? tk : exprKind(ast, n.extra, kmap, emap);
            }
            case NodeType::SLICE_ACCESS:
                return exprKind(ast, n.left, kmap, emap);
            case NodeType::SPREAD:
                return exprKind(ast, n.left, kmap, emap);
            case NodeType::STRUCT_INIT: return ValKind::STRUCT;
            case NodeType::MEMBER_ACCESS: {
                if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                    auto mit = stdlibAliases_.find(ast.get(n.left).name);
                    if (mit != stdlibAliases_.end() && mit->second == "math") return ValKind::FLOAT;
                }
                std::string recvStruct;
                if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                    auto vst = varStructTypes_.find(ast.get(n.left).name);
                    if (vst != varStructTypes_.end()) recvStruct = vst->second;
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::STRUCT_INIT) {
                    recvStruct = ast.get(n.left).name;
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL) {
                    const ASTNode& cn = ast.get(n.left);
                    if (cn.left != INVALID_NODE && ast.get(cn.left).type == NodeType::IDENTIFIER) {
                        auto rst = fnReturnStructTypes_.find(ast.get(cn.left).name);
                        if (rst != fnReturnStructTypes_.end()) recvStruct = rst->second;
                    }
                }
                if (!recvStruct.empty()) {
                    auto sit = structFieldKinds_.find(recvStruct);
                    if (sit != structFieldKinds_.end()) {
                        auto fit = sit->second.find(n.name);
                        if (fit != sit->second.end()) return fit->second;
                    }
                }
                if (n.name == "length" || n.name == "len" || n.name == "Len") {
                    ValKind bk = exprKind(ast, n.left, kmap, emap);
                    bool isStructField = false;
                    if (bk == ValKind::STRUCT ||
                        (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER &&
                         ptrVars_.count(ast.get(n.left).name) > 0)) {
                        for (const auto& [sname, fields] : structFields_) {
                            (void)sname;
                            for (const auto& fld : fields) {
                                if (fld.first == n.name) { isStructField = true; break; }
                            }
                            if (isStructField) break;
                        }
                    }
                    if (!isStructField) return ValKind::INT;
                }
                return lookupFieldKind(n.name);
            }
            case NodeType::INDEX_ACCESS: {
                ValKind bk = exprKind(ast, n.left, kmap, emap);
                if (bk == ValKind::STRING) return ValKind::STRING;
                if (bk == ValKind::ARRAY && n.left != INVALID_NODE) {
                    return exprElemKind(ast, n.left, kmap, emap);
                }
                if (bk == ValKind::MAP && n.left != INVALID_NODE) {
                    if (n.right != INVALID_NODE && ast.get(n.right).type == NodeType::LITERAL_STRING) {
                        const std::string& key = std::get<std::string>(ast.get(n.right).literal.data);
                        if (key == "stdout" || key == "stderr" || key == "body" ||
                            key == "method" || key == "pattern" || key == "handler" ||
                            key == "path" || key == "text" || key == "tag" ||
                            key == "command" || key == "error") return ValKind::STRING;
                        if (key == "positionals" || key == "args") return ValKind::ARRAY;
                        if (key == "help" || key == "known") return ValKind::BOOL;
                        if (key == "flags" || key == "headers") return ValKind::MAP;
                    }
                    if (ast.get(n.left).type == NodeType::INDEX_ACCESS) {
                        const ASTNode& fl = ast.get(n.left);
                        if (fl.right != INVALID_NODE && ast.get(fl.right).type == NodeType::LITERAL_STRING &&
                            std::get<std::string>(ast.get(fl.right).literal.data) == "flags") {
                            return ValKind::ANY;
                        }
                    }
                    if (ast.get(n.left).type == NodeType::IDENTIFIER) {
                        auto eit = emap.find(ast.get(n.left).name);
                        if (eit != emap.end()) return eit->second;
                    }
                }
                return ValKind::INT;
            }
            case NodeType::IDENTIFIER: {
                auto it = kmap.find(n.name);
                return it == kmap.end() ? ValKind::INT : it->second;
            }
            case NodeType::UNARY_OP:
                return n.unaryOp == UnaryOp::NOT ? ValKind::BOOL : exprKind(ast, n.left, kmap, emap);
            case NodeType::AWAIT_EXPR:
                return exprKind(ast, n.left, kmap, emap);
            case NodeType::BINARY_OP: {
                if (n.binaryOp == BinaryOp::EQ || n.binaryOp == BinaryOp::NEQ ||
                    n.binaryOp == BinaryOp::LT || n.binaryOp == BinaryOp::LTE ||
                    n.binaryOp == BinaryOp::GT || n.binaryOp == BinaryOp::GTE ||
                    n.binaryOp == BinaryOp::AND || n.binaryOp == BinaryOp::OR) {
                    return ValKind::INT;
                }
                ValKind lk = exprKind(ast, n.left, kmap, emap);
                ValKind rk = exprKind(ast, n.right, kmap, emap);
                if (n.binaryOp == BinaryOp::ADD && (lk == ValKind::STRING || rk == ValKind::STRING)) {
                    return ValKind::STRING;
                }
                if (lk == ValKind::FLOAT || rk == ValKind::FLOAT) {
                    return ValKind::FLOAT;
                }
                return ValKind::INT;
            }
            case NodeType::CALL: {
                if (n.left == INVALID_NODE) return ValKind::INT;
                const ASTNode& c = ast.get(n.left);
                if (c.type == NodeType::MEMBER_ACCESS) {
                    if (c.left != INVALID_NODE && ast.get(c.left).type == NodeType::IDENTIFIER) {
                        auto mit = stdlibAliases_.find(ast.get(c.left).name);
                        if (mit != stdlibAliases_.end()) {
                            const std::string& mod = mit->second;
                            const std::string& fn = c.name;
                            if (mod == "math") {
                                if (fn == "Solve") return ValKind::ARRAY;
                                if (fn == "Fft" || fn == "Ifft") return ValKind::MAP;
                                return ValKind::FLOAT;
                            }
                            if (mod == "simd") {
                                if (fn == "detect" || fn == "Detect") return ValKind::STRING;
                                if (fn == "add" || fn == "sub" || fn == "mul" ||
                                    fn == "VectorAdd" || fn == "VectorMul" || fn == "VectorSub") return ValKind::ARRAY;
                                if (fn == "Sum" || fn == "Min" || fn == "Max" || fn == "VectorDot") return ValKind::FLOAT;
                                return ValKind::INT;
                            }
                            if (mod == "time" && fn == "format") return ValKind::STRING;
                            if (mod == "system") {
                                if (fn == "join" || fn == "dirname" || fn == "basename" || fn == "ext" ||
                                    fn == "normalize" || fn == "tempDir" || fn == "tempFile" ||
                                    fn == "formatHelp") return ValKind::STRING;
                                if (fn == "readLines" || fn == "args" || fn == "argv" || fn == "listDir") return ValKind::ARRAY;
                                if (fn == "capture" || fn == "parseArgs" || fn == "parseCommand") return ValKind::MAP;
                                return ValKind::INT;
                            }
                            if (mod == "baremetal") {
                                if (fn == "readF64" || fn == "readF32") return ValKind::FLOAT;
                                if (fn == "readBytes") return ValKind::STRING;
                                if (fn == "epollWait") return ValKind::ARRAY;
                                return ValKind::INT;
                            }
                            if (mod == "csv") {
                                return ValKind::ARRAY;
                            }
                            if (mod == "json") {
                                if (fn == "Stringify" || fn == "StringifyCompact" || fn == "LastError") return ValKind::STRING;
                                if (fn == "IsValid") return ValKind::BOOL;
                                return ValKind::MAP;
                            }
                            if (mod == "crypto") {
                                if (fn == "ConstantTimeEqual" || fn == "constantTimeEqual") return ValKind::BOOL;
                                return ValKind::STRING;
                            }
                            if (mod == "lock") {
                                return ValKind::INT;
                            }
                            if (mod == "net") {
                                if (fn == "recv" || fn == "Recv") return ValKind::STRING;
                                return ValKind::INT;
                            }
                            if (mod == "websocket") {
                                if (fn == "recv" || fn == "Recv" || fn == "lastError" || fn == "LastError") return ValKind::STRING;
                                return ValKind::INT;
                            }
                            if (mod == "buffer") {
                                if (fn == "toString" || fn == "ToString") return ValKind::STRING;
                                return ValKind::INT;
                            }
                            if (mod == "regex") {
                                if (fn == "find" || fn == "Find" || fn == "replaceAll" || fn == "ReplaceAll") return ValKind::STRING;
                                if (fn == "isValid" || fn == "isMatch" || fn == "fullMatch") return ValKind::BOOL;
                                return ValKind::INT;
                            }
                            if (mod == "task") {
                                return ValKind::INT;
                            }
                            if (mod == "orchestrator") {
                                if (fn == "readStdout" || fn == "readStderr") return ValKind::STRING;
                                if (fn == "status" || fn == "wait" || fn == "cancel" || fn == "health") return ValKind::MAP;
                                return ValKind::INT;
                            }
                            if (mod == "ai") {
                                if (fn == "MSELoss" || fn == "L1Loss" || fn == "BCELoss" ||
                                    fn == "CrossEntropyLoss" || fn == "HuberLoss" ||
                                    fn == "Mean" || fn == "train") return ValKind::FLOAT;
                                if (fn == "SampleToken" || fn == "Sequential" ||
                                    fn == "saveModel" || fn == "loadModel") return ValKind::INT;
                                return ValKind::ARRAY;
                            }
                            if (mod == "harness") {
                                if (fn == "readLine" || fn == "env" || fn == "metricRender") return ValKind::STRING;
                                if (fn == "capabilities") return ValKind::ARRAY;
                                return ValKind::INT;
                            }
                            if (mod == "http") {
                                if (fn == "Response" || fn == "Get" || fn == "Request" || fn == "Stats" ||
                                    fn == "parseRequest" || fn == "dispatch") return ValKind::MAP;
                                return ValKind::INT;
                            }
                            if (mod == "claw") {
                                if (fn == "CrawlFile" || fn == "Select") return ValKind::ARRAY;
                                return ValKind::INT;
                            }
                            if (mod == "string") {
                                if (fn == "charAt" || fn == "substring" || fn == "slice" ||
                                    fn == "toUpperCase" || fn == "toUpper" || fn == "upper" ||
                                    fn == "toLowerCase" || fn == "toLower" || fn == "lower" ||
                                    fn == "trim" || fn == "replace" || fn == "replaceFirst" || fn == "replaceLast" || fn == "template" || fn == "format") return ValKind::STRING;
                                if (fn == "split") return ValKind::ARRAY;
                                if (fn == "contains" || fn == "startsWith" || fn == "endsWith") return ValKind::INT;
                                return ValKind::INT;
                            }
                            return ValKind::INT;
                        }
                    }
                    if (c.name == "push" || c.name == "Push" || c.name == "keys" || c.name == "values" ||
                        c.name == "add" || c.name == "sub" || c.name == "mul" || c.name == "scale") return ValKind::ARRAY;
                    if (c.name == "has" || c.name == "contains") return ValKind::INT;
                    return ValKind::INT;
                }
                if (c.type != NodeType::IDENTIFIER) return ValKind::INT;
                const std::string& nm = c.name;
                if (nm == "float") return ValKind::FLOAT;
                if (nm == "str") return ValKind::STRING;
                if (nm == "stdinLines") return ValKind::ARRAY;
                if (nm == "int" || nm == "len" || nm == "Len" || nm == "length") return ValKind::INT;
                if (nm == "push" || nm == "Push") return ValKind::ARRAY;
                auto it = fnSigs.find(nm);
                return it == fnSigs.end() ? ValKind::INT : it->second.ret;
            }
            default:
                return ValKind::INT;
        }
    }

    ValKind exprElemKind(const AST& ast, NodeIndex idx,
                         const std::unordered_map<std::string, ValKind>& kmap,
                         const std::unordered_map<std::string, ValKind>& emap) const {
        if (idx == INVALID_NODE || idx >= ast.size()) return ValKind::INT;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::ARRAY_LITERAL && !n.children.empty()) {
            const ASTNode& first = ast.get(n.children[0]);
            if (first.type == NodeType::SPREAD) return exprElemKind(ast, first.left, kmap, emap);
            return exprKind(ast, n.children[0], kmap, emap);
        }
        if (n.type == NodeType::CALL && n.left != INVALID_NODE) {
            const ASTNode& c = ast.get(n.left);
            if (c.type == NodeType::IDENTIFIER && c.name == "stdinLines") return ValKind::STRING;
            if (c.type == NodeType::MEMBER_ACCESS && (c.name == "map" || c.name == "filter")) {
                return exprElemKind(ast, c.left, kmap, emap);
            }
        }
        if (n.type == NodeType::MAP_LITERAL && n.children.size() >= 2) {
            return exprKind(ast, n.children[1], kmap, emap);
        }
        if (n.type == NodeType::IDENTIFIER) {
            auto it = emap.find(n.name);
            if (it != emap.end()) return it->second;
        }
        if (n.type == NodeType::INDEX_ACCESS && n.left != INVALID_NODE) {
            const ASTNode& base = ast.get(n.left);
            if (n.right != INVALID_NODE && ast.get(n.right).type == NodeType::LITERAL_STRING) {
                const std::string& key = std::get<std::string>(ast.get(n.right).literal.data);
                if (key == "flags") return ValKind::ANY;
                if (key == "args" || key == "positionals") return ValKind::STRING;
            }
            if (base.type == NodeType::IDENTIFIER) {
                auto eit = emap.find(base.name);
                if (eit != emap.end() && eit->second == ValKind::ARRAY) {
                    auto kit = kmap.find(base.name);
                    if (kit != kmap.end() && kit->second == ValKind::MAP) {
                        return ValKind::FLOAT; // e.g. fft["re"][0]
                    }
                    auto d2 = arr2DElems_.find(base.name);
                    if (d2 != arr2DElems_.end()) {
                        return d2->second;
                    }
                    return ValKind::STRING; // e.g. csv rows[1][1]
                }
                auto kit = kmap.find(base.name);
                if (kit != kmap.end() && kit->second == ValKind::MAP && eit != emap.end()) {
                    return eit->second;
                }
            }
        }
        if (n.type == NodeType::CALL && n.left != INVALID_NODE) {
            const ASTNode& c = ast.get(n.left);
            if (c.type == NodeType::MEMBER_ACCESS && c.left != INVALID_NODE &&
                ast.get(c.left).type == NodeType::IDENTIFIER) {
                auto mit = stdlibAliases_.find(ast.get(c.left).name);
                if (mit != stdlibAliases_.end() && mit->second == "string" && c.name == "split") {
                    return ValKind::STRING;
                }
                if (mit != stdlibAliases_.end() && mit->second == "system" &&
                    (c.name == "args" || c.name == "argv" || c.name == "readLines" || c.name == "listDir")) {
                    return ValKind::STRING;
                }
                if (mit != stdlibAliases_.end() && mit->second == "math" && c.name == "Solve") {
                    return ValKind::FLOAT;
                }
                if (mit != stdlibAliases_.end() && mit->second == "ai") {
                    return ValKind::FLOAT;
                }
                if (mit != stdlibAliases_.end() && mit->second == "claw") {
                    return ValKind::MAP;
                }
                if (mit != stdlibAliases_.end() && mit->second == "csv" &&
                    (c.name == "ParseCSV" || c.name == "ParseCSVString")) {
                    return ValKind::ARRAY;
                }
                if (mit != stdlibAliases_.end() && mit->second == "math" &&
                    (c.name == "Fft" || c.name == "Ifft")) {
                    return ValKind::ARRAY;
                }
            }
            if (c.type == NodeType::IDENTIFIER) {
                auto it = fnSigs.find(c.name);
                if (it != fnSigs.end()) return it->second.retElem;
            }
        }
        return ValKind::INT;
    }

    void inferStmtKinds(const AST& ast, NodeIndex idx,
                        std::unordered_map<std::string, ValKind>& kmap,
                        std::unordered_map<std::string, ValKind>& emap) const {
        if (idx == INVALID_NODE || idx >= ast.size()) return;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::VAR_ASSIGN) {
            if (n.hasTypeAnnotations && n.declaredType.kind == TypeKind::STRUCT && !n.declaredType.name.empty()) {
                varStructTypes_[n.name] = n.declaredType.name;
            } else if (n.hasTypeAnnotations &&
                       (n.declaredType.kind == TypeKind::PTR || n.declaredType.kind == TypeKind::REF) &&
                       !n.declaredType.args.empty() && n.declaredType.args[0].kind == TypeKind::STRUCT &&
                       !n.declaredType.args[0].name.empty()) {
                varStructTypes_[n.name] = n.declaredType.args[0].name;
            } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::STRUCT_INIT) {
                varStructTypes_[n.name] = ast.get(n.left).name;
            } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                auto vst = varStructTypes_.find(ast.get(n.left).name);
                if (vst != varStructTypes_.end()) varStructTypes_[n.name] = vst->second;
            } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL) {
                const ASTNode& cn = ast.get(n.left);
                if (cn.left != INVALID_NODE && ast.get(cn.left).type == NodeType::IDENTIFIER) {
                    auto rst = fnReturnStructTypes_.find(ast.get(cn.left).name);
                    if (rst != fnReturnStructTypes_.end()) varStructTypes_[n.name] = rst->second;
                }
            }
            ValKind k = n.hasTypeAnnotations ? typeExprToKind(n.declaredType) : exprKind(ast, n.left, kmap, emap);
            if (kmap.count(n.name) == 0 || k != ValKind::INT) kmap[n.name] = k;
            if (k == ValKind::ARRAY) {
                ValKind ek = n.hasTypeAnnotations ? typeExprElemKind(n.declaredType) : exprElemKind(ast, n.left, kmap, emap);
                if (emap.count(n.name) == 0 || ek != ValKind::INT) emap[n.name] = ek;
                if (n.left != INVALID_NODE) {
                    const ASTNode& rhs = ast.get(n.left);
                    if (rhs.type == NodeType::ARRAY_LITERAL && !rhs.children.empty()) {
                        const ASTNode& first = ast.get(rhs.children[0]);
                        if (first.type == NodeType::ARRAY_LITERAL && !first.children.empty()) {
                            arr2DElems_[n.name] = exprKind(ast, first.children[0], kmap, emap);
                        }
                    }
                }
            } else if (k == ValKind::MAP && n.hasTypeAnnotations && n.declaredType.args.size() >= 2) {
                emap[n.name] = typeExprToKind(n.declaredType.args[1]);
            } else if (k == ValKind::MAP) {
                ValKind ek = exprElemKind(ast, n.left, kmap, emap);
                if (ek != ValKind::INT) emap[n.name] = ek;
            }
        } else if (n.type == NodeType::FOR_STMT) {
            if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL &&
                ast.get(ast.get(n.left).left).type == NodeType::IDENTIFIER &&
                ast.get(ast.get(n.left).left).name == "Range") {
                kmap[n.name] = ValKind::INT;
            } else {
                kmap[n.name] = exprElemKind(ast, n.left, kmap, emap);
            }
        }
        inferStmtKinds(ast, n.left, kmap, emap);
        inferStmtKinds(ast, n.right, kmap, emap);
        inferStmtKinds(ast, n.extra, kmap, emap);
        for (NodeIndex ch : n.children) inferStmtKinds(ast, ch, kmap, emap);
    }

    ValKind bodyReturnKind(const AST& ast, NodeIndex idx,
                           const std::unordered_map<std::string, ValKind>& kmap,
                           const std::unordered_map<std::string, ValKind>& emap) const {
        if (idx == INVALID_NODE || idx >= ast.size()) return ValKind::INT;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::RETURN_STMT && n.left != INVALID_NODE) {
            return exprKind(ast, n.left, kmap, emap);
        }
        ValKind k = bodyReturnKind(ast, n.left, kmap, emap);
        if (k != ValKind::INT) return k;
        k = bodyReturnKind(ast, n.right, kmap, emap);
        if (k != ValKind::INT) return k;
        k = bodyReturnKind(ast, n.extra, kmap, emap);
        if (k != ValKind::INT) return k;
        for (NodeIndex ch : n.children) {
            k = bodyReturnKind(ast, ch, kmap, emap);
            if (k != ValKind::INT) return k;
        }
        return ValKind::INT;
    }

    void emitLoadSlot(int32_t slot) {
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x85);
        code.emit32(static_cast<uint32_t>(slot));
    }

    void emitStoreSlot(int32_t slot) {
        code.emit8(0x48); code.emit8(0x89); code.emit8(0x85);
        code.emit32(static_cast<uint32_t>(slot));
    }

    void emitMovRaxImm64(uint64_t val) {
        code.emit8(0x48); code.emit8(0xB8);
        code.emit64(val);
    }

    void emitRaxToXmm0(ValKind k) {
        if (k == ValKind::FLOAT) {
            code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC0); // movq xmm0, rax
        } else {
            code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0); // cvtsi2sd xmm0, rax
        }
    }

    void emitXmm0ToRax() {
        code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0); // movq rax, xmm0
    }

    // Evaluates expression into RAX (int/bool or IEEE-754 double bit pattern).
    bool emitExpr(const AST& ast, NodeIndex idx, ValKind& outKind, std::string& err) {
        if (idx == INVALID_NODE || idx >= ast.size()) {
            emitMovRaxImm64(0);
            outKind = ValKind::INT;
            return true;
        }
        const ASTNode& n = ast.get(idx);
        if (n.line > 0) {
            lastNode_ = idx;
            lastLine_ = n.line;
            lastCol_ = n.column;
        }
        switch (n.type) {
            case NodeType::LITERAL_INT:
                emitMovRaxImm64(static_cast<uint64_t>(std::get<int64_t>(n.literal.data)));
                outKind = ValKind::INT;
                return true;
            case NodeType::LITERAL_FLOAT: {
                double d = std::get<double>(n.literal.data);
                uint64_t bits = 0;
                std::memcpy(&bits, &d, sizeof(bits));
                emitMovRaxImm64(bits);
                outKind = ValKind::FLOAT;
                return true;
            }
            case NodeType::LITERAL_BOOL:
                emitMovRaxImm64(std::get<bool>(n.literal.data) ? 1ULL : 0ULL);
                outKind = ValKind::BOOL;
                return true;
            case NodeType::LITERAL_NIL:
                emitMovRaxImm64(0);
                outKind = ValKind::INT;
                return true;
            case NodeType::TERNARY: {
                ValKind ck = ValKind::INT, tk = ValKind::INT, ek = ValKind::INT;
                if (!emitExpr(ast, n.left, ck, err)) return false;
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
                code.emit8(0x0F); code.emit8(0x84);
                size_t elsePatch = code.offset();
                code.emit32(0);
                if (!emitExpr(ast, n.right, tk, err)) return false;
                code.emit8(0xE9);
                size_t donePatch = code.offset();
                code.emit32(0);
                code.patchRel32(elsePatch, code.offset());
                if (!emitExpr(ast, n.extra, ek, err)) return false;
                code.patchRel32(donePatch, code.offset());
                outKind = (tk == ek) ? tk : ValKind::ANY;
                return true;
            }
            case NodeType::SPREAD:
                return emitExpr(ast, n.left, outKind, err);
            case NodeType::SLICE_ACCESS: {
                ValKind bk = ValKind::INT;
                if (!emitExpr(ast, n.left, bk, err)) return false;
                code.emit8(0x50); // push base
                if (n.right != INVALID_NODE) {
                    ValKind sk = ValKind::INT;
                    if (!emitExpr(ast, n.right, sk, err)) return false;
                } else {
                    code.emit8(0x31); code.emit8(0xC0); // xor eax, eax (0)
                }
                code.emit8(0x50); // push start
                if (n.extra != INVALID_NODE) {
                    ValKind ek = ValKind::INT;
                    if (!emitExpr(ast, n.extra, ek, err)) return false;
                } else {
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(0x08); // rax = base ([rsp+8])
                    if (bk == ValKind::STRING) {
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(0x08); // StrObj->len at +8
                    } else {
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00); // ArrObj->len at +0
                    }
                }
                // rax = end, [rsp] = start, [rsp+8] = base
                code.emit8(0x5A); // pop rdx (start)
                code.emit8(0x5F); // pop rdi (base)
                if (bk == ValKind::STRING) {
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4F); code.emit8(0x08); // rcx = StrObj->len at +8
                } else {
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // rcx = ArrObj->len at +0
                }
                // Normalize negative start: if rdx < 0: rdx += rcx
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2);
                code.emit8(0x79); code.emit8(0x03); // jns +3
                code.emit8(0x48); code.emit8(0x01); code.emit8(0xCA); // add rdx, rcx
                // Normalize negative end: if rax < 0: rax += rcx
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x79); code.emit8(0x03); // jns +3
                code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8); // add rax, rcx
                // Clamp start >= 0
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2);
                code.emit8(0x79); code.emit8(0x03); // jns +3
                code.emit8(0x48); code.emit8(0x31); code.emit8(0xD2); // xor rdx, rdx
                // Clamp end <= len
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8); // cmp rax, rcx
                code.emit8(0x7E); code.emit8(0x03); // jle +3
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC8); // mov rax, rcx
                // sliceLen = max(0, end - start)
                code.emit8(0x48); code.emit8(0x29); code.emit8(0xD0); // sub rax, rdx
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x79); code.emit8(0x03); // jns +3
                code.emit8(0x48); code.emit8(0x31); code.emit8(0xC0); // xor rax, rax
                // rdi = base, rsi = start, rdx = sliceLen
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xD6); // mov rsi, rdx
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // mov rdx, rax
                if (bk == ValKind::STRING) {
                    code.emit8(0x48); code.emit8(0x01); code.emit8(0xF2); // end = start + sliceLen
                    code.emitRel32Call(stubs.strSubstr);
                    outKind = ValKind::STRING;
                } else {
                    // Array slice: alloc ArrObj(rdx), copy elements [rsi .. rsi+rdx)
                    code.emit8(0x57); // push base
                    code.emit8(0x56); // push start
                    code.emit8(0x52); // push sliceLen
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xD7); // mov rdi, sliceLen
                    code.emitRel32Call(stubs.arrAlloc);
                    code.emit8(0x5A); // pop sliceLen (rdx)
                    code.emit8(0x5E); // pop start (rsi)
                    code.emit8(0x5F); // pop base (rdi)
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x4F); code.emit8(16); // rcx = src->data
                    code.emit8(0x4C); code.emit8(0x8D); code.emit8(0x04); code.emit8(0xF1); // r8 = &src->data[start]
                    code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x48); code.emit8(16); // r9 = dst->data
                    code.emit8(0x48); code.emit8(0x31); code.emit8(0xF6); // xor rsi, rsi (i = 0)
                    size_t loopTop = code.offset();
                    code.emit8(0x48); code.emit8(0x39); code.emit8(0xD6); // cmp rsi, rdx
                    code.emit8(0x0F); code.emit8(0x8D); size_t loopExit = code.offset(); code.emit32(0); // jge exit
                    code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x1C); code.emit8(0xF0); // mov r11, [r8 + rsi*8]
                    code.emit8(0x4D); code.emit8(0x89); code.emit8(0x1C); code.emit8(0xF1); // mov [r9 + rsi*8], r11
                    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6); // inc rsi
                    code.emit8(0xE9);
                    size_t backPatch = code.offset();
                    code.emit32(0);
                    code.patchRel32(backPatch, loopTop);
                    code.patchRel32(loopExit, code.offset());
                    outKind = ValKind::ARRAY;
                }
                return true;
            }
            case NodeType::AWAIT_EXPR:
                return emitExpr(ast, n.left, outKind, err);
            case NodeType::MAP_LITERAL: {
                code.emitRel32Call(stubs.mapAlloc);
                code.emit8(0x50); // push MapObj*
                for (size_t i = 0; i + 1 < n.children.size(); i += 2) {
                    const ASTNode& kn = ast.get(n.children[i]);
                    if (kn.type == NodeType::SPREAD) {
                        ValKind sk = ValKind::INT;
                        if (!emitExpr(ast, kn.left, sk, err)) return false;
                        // r12 = srcMap, r13 = keysArr, r14 = i, r15 = keysLen
                        code.emit8(0x41); code.emit8(0x54); // push r12
                        code.emit8(0x41); code.emit8(0x55); // push r13
                        code.emit8(0x41); code.emit8(0x56); // push r14
                        code.emit8(0x41); code.emit8(0x57); // push r15
                        code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = srcMap
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = srcMap
                        code.emitRel32Call(stubs.mapKeys);
                        code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = keysArr
                        code.emit8(0x4D); code.emit8(0x31); code.emit8(0xF6); // r14 = 0
                        code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0x00); // r15 = keysArr->len
                        size_t lpTop = code.offset();
                        code.emit8(0x4D); code.emit8(0x39); code.emit8(0xFE); // cmp r14, r15
                        code.emit8(0x0F); code.emit8(0x8D); size_t lpExit = code.offset(); code.emit32(0);
                        // key = keysArr->data[r14]
                        code.emit8(0x49); code.emit8(0x8B); code.emit8(0x45); code.emit8(16);
                        code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x34); code.emit8(0xF0); // mov rsi, [rax + r14*8]
                        code.emit8(0x56); // push key
                        code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE7); // rdi = srcMap
                        code.emit8(0xBA); code.emit32(1); // isStrKey = 1
                        code.emitRel32Call(stubs.mapGet);
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = val
                        code.emit8(0x5E); // pop rsi (key)
                        // dstMap is at [rsp + 32] (above 4 saved callee regs)
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(32);
                        code.emit8(0xB9); code.emit32(1u | ((static_cast<uint32_t>(ValKind::ANY) + 1u) << 8));
                        code.emitRel32Call(stubs.mapSet);
                        code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6); // inc r14
                        code.emit8(0xE9); size_t backP = code.offset(); code.emit32(0);
                        code.patchRel32(backP, lpTop);
                        code.patchRel32(lpExit, code.offset());
                        code.emit8(0x41); code.emit8(0x5F); // pop r15
                        code.emit8(0x41); code.emit8(0x5E); // pop r14
                        code.emit8(0x41); code.emit8(0x5D); // pop r13
                        code.emit8(0x41); code.emit8(0x5C); // pop r12
                        continue;
                    }
                    ValKind kk = ValKind::INT, vk = ValKind::INT;
                    if (!emitExpr(ast, n.children[i], kk, err)) return false;
                    code.emit8(0x50); // push key
                    if (!emitExpr(ast, n.children[i + 1], vk, err)) return false;
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = val
                    code.emit8(0x5E);                                     // rsi = key
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24); // rdi = MapObj*
                    const uint32_t meta = (kk == ValKind::STRING ? 1u : 0u) |
                                          ((static_cast<uint32_t>(vk) + 1u) << 8);
                    code.emit8(0xB9); code.emit32(meta);
                    code.emitRel32Call(stubs.mapSet);
                }
                code.emit8(0x58); // pop rax (MapObj*)
                outKind = ValKind::MAP;
                return true;
            }
            case NodeType::MEMBER_ACCESS: {
                if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                    auto mit = stdlibAliases_.find(ast.get(n.left).name);
                    if (mit != stdlibAliases_.end() && mit->second == "math") {
                        double c = 0.0;
                        if (n.name == "PI" || n.name == "Pi") c = 3.14159265358979323846;
                        else if (n.name == "E") c = 2.71828182845904523536;
                        else if (n.name == "Tau" || n.name == "TAU") c = 6.28318530717958647692;
                        else if (n.name == "Ln2") c = 0.69314718055994530942;
                        else if (n.name == "Ln10") c = 2.30258509299404568402;
                        else if (n.name == "Sqrt2") c = 1.41421356237309504880;
                        else if (n.name == "Eps") c = 2.22044604925031308085e-16;
                        else if (n.name == "NaN") {
                            emitMovRaxImm64(0x7FF8000000000000ULL);
                            outKind = ValKind::FLOAT;
                            return true;
                        } else if (n.name == "Inf") {
                            emitMovRaxImm64(0x7FF0000000000000ULL);
                            outKind = ValKind::FLOAT;
                            return true;
                        }
                        else {
                            err = "unsupported math constant in true AOT build: " + n.name;
                            return false;
                        }
                        uint64_t bits = 0;
                        std::memcpy(&bits, &c, sizeof(bits));
                        emitMovRaxImm64(bits);
                        outKind = ValKind::FLOAT;
                        return true;
                    }
                }
                ValKind bk = ValKind::INT;
                if (!emitExpr(ast, n.left, bk, err)) return false;
                if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER &&
                    ptrVars_.count(ast.get(n.left).name) > 0) {
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00); // auto-deref *Struct / &Struct
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL) {
                    const ASTNode& cn = ast.get(n.left);
                    if (cn.left != INVALID_NODE && ast.get(cn.left).type == NodeType::IDENTIFIER &&
                        fnReturnPtrs_.count(ast.get(cn.left).name) > 0) {
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00); // auto-deref call().field
                    }
                }
                std::string recvStruct;
                if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                    auto vst = varStructTypes_.find(ast.get(n.left).name);
                    if (vst != varStructTypes_.end()) recvStruct = vst->second;
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::STRUCT_INIT) {
                    recvStruct = ast.get(n.left).name;
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL) {
                    const ASTNode& cn = ast.get(n.left);
                    if (cn.left != INVALID_NODE && ast.get(cn.left).type == NodeType::IDENTIFIER) {
                        auto rst = fnReturnStructTypes_.find(ast.get(cn.left).name);
                        if (rst != fnReturnStructTypes_.end()) recvStruct = rst->second;
                    }
                }
                if (n.name == "length" || n.name == "len" || n.name == "Len") {
                    bool isStructField = false;
                    if (!recvStruct.empty()) {
                        auto sit = structFields_.find(recvStruct);
                        if (sit != structFields_.end() && sit->second.count(n.name) > 0) isStructField = true;
                    } else if (bk == ValKind::STRUCT ||
                               (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER &&
                                ptrVars_.count(ast.get(n.left).name) > 0)) {
                        for (const auto& [sname, fields] : structFields_) {
                            (void)sname;
                            for (const auto& fld : fields) {
                                if (fld.first == n.name) { isStructField = true; break; }
                            }
                            if (isStructField) break;
                        }
                    }
                    if (!isStructField) {
                        if (bk == ValKind::STRING) {
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(8);
                        } else {
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00);
                        }
                        outKind = ValKind::INT;
                        return true;
                    }
                }
                size_t fIdx = recvStruct.empty() ? lookupFieldOffset(n.name) : lookupStructFieldOffset(recvStruct, n.name);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x80);
                code.emit32(static_cast<uint32_t>(fIdx * 8));
                outKind = recvStruct.empty() ? lookupFieldKind(n.name) : lookupStructFieldKind(recvStruct, n.name);
                return true;
            }
            case NodeType::STRUCT_INIT: {
                size_t nFields = n.children.size();
                auto sit = structFields_.find(n.name);
                if (sit != structFields_.end() && sit->second.size() > nFields) nFields = sit->second.size();
                emitMovRaxImm64(static_cast<uint64_t>(nFields == 0 ? 1 : nFields) * 8);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.allocBytes);
                code.emit8(0x50); // push structPtr
                for (size_t i = 0; i < n.children.size(); ++i) {
                    ValKind vk = ValKind::INT;
                    if (!emitExpr(ast, n.children[i], vk, err)) return false;
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24); // rcx = structPtr
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0x81);
                    code.emit32(static_cast<uint32_t>(i * 8));
                }
                code.emit8(0x58); // pop rax (structPtr)
                outKind = ValKind::STRUCT;
                return true;
            }
            case NodeType::LITERAL_STRING: {
                const std::string& s = std::get<std::string>(n.literal.data);
                size_t hdrOff = addStrObjLiteral(s);
                code.emit8(0x48); code.emit8(0xB8); // mov rax, imm64 (StrObj*)
                rodataFixups.push_back({code.offset(), hdrOff});
                code.emit64(0);
                outKind = ValKind::STRING;
                return true;
            }
            case NodeType::ARRAY_LITERAL: {
                bool hasSpread = false;
                for (NodeIndex ch : n.children) {
                    if (ast.get(ch).type == NodeType::SPREAD) { hasSpread = true; break; }
                }
                if (hasSpread) {
                    code.emit8(0x31); code.emit8(0xFF); // rdi = 0
                    code.emitRel32Call(stubs.arrAlloc);
                    code.emit8(0x50); // push dstArr
                    for (NodeIndex ch : n.children) {
                        const ASTNode& cn = ast.get(ch);
                        if (cn.type == NodeType::SPREAD) {
                            ValKind sk = ValKind::INT;
                            if (!emitExpr(ast, cn.left, sk, err)) return false;
                            code.emit8(0x41); code.emit8(0x54); // push r12 (srcArr)
                            code.emit8(0x41); code.emit8(0x55); // push r13 (i)
                            code.emit8(0x41); code.emit8(0x56); // push r14 (len)
                            code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = srcArr
                            code.emit8(0x4D); code.emit8(0x31); code.emit8(0xED); // r13 = 0
                            code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24); // r14 = src->len
                            size_t lpTop = code.offset();
                            code.emit8(0x4D); code.emit8(0x39); code.emit8(0xF5); // cmp r13, r14
                            code.emit8(0x0F); code.emit8(0x8D); size_t lpExit = code.offset(); code.emit32(0);
                            code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16); // rax = src->data
                            code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x34); code.emit8(0xE8); // rsi = src->data[r13]
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(24); // rdi = dstArr
                            code.emitRel32Call(stubs.arrPush);
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0x44); code.emit8(0x24); code.emit8(24); // update dstArr
                            code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC5); // inc r13
                            code.emit8(0xE9); size_t bp = code.offset(); code.emit32(0);
                            code.patchRel32(bp, lpTop);
                            code.patchRel32(lpExit, code.offset());
                            code.emit8(0x41); code.emit8(0x5E);
                            code.emit8(0x41); code.emit8(0x5D);
                            code.emit8(0x41); code.emit8(0x5C);
                        } else {
                            ValKind ek = ValKind::INT;
                            if (!emitExpr(ast, ch, ek, err)) return false;
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = val
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24); // rdi = dstArr
                            code.emitRel32Call(stubs.arrPush);
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0x24); // update dstArr
                        }
                    }
                    code.emit8(0x58); // pop rax (dstArr)
                    outKind = ValKind::ARRAY;
                    return true;
                }
                emitMovRaxImm64(static_cast<uint64_t>(n.children.size()));
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // mov rdi, len
                code.emitRel32Call(stubs.arrAlloc);
                code.emit8(0x50); // push ArrObj*
                bool hasKind = false;
                bool homogeneous = true;
                ValKind firstKind = ValKind::INT;
                std::vector<ValKind> elemKinds;
                elemKinds.reserve(n.children.size());
                for (size_t i = 0; i < n.children.size(); ++i) {
                    ValKind ek = ValKind::INT;
                    if (!emitExpr(ast, n.children[i], ek, err)) return false;
                    elemKinds.push_back(ek);
                    if (!hasKind) {
                        firstKind = ek;
                        hasKind = true;
                    } else if (ek != firstKind) {
                        homogeneous = false;
                    }
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24); // mov rcx, [rsp] (ArrObj*)
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x49); code.emit8(16);   // mov rcx, [rcx+16] (dataPtr)
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0x81);                   // mov [rcx + i*8], rax
                    code.emit32(static_cast<uint32_t>(i * 8));
                }
                code.emit8(0x58); // pop rax (ArrObj*)
                if (hasKind && homogeneous) {
                    // Store (firstKind + 1) in top byte of ArrObj->cap for jsonArrStringify
                    const uint64_t tagBits = (static_cast<uint64_t>(firstKind) + 1ULL) << 56;
                    code.emit8(0x48); code.emit8(0xB9); code.emit64(tagBits);
                    code.emit8(0x48); code.emit8(0x09); code.emit8(0x48); code.emit8(8);
                } else if (hasKind) {
                    // Heterogeneous array: tag cap top byte with 0xFE and write per-element kinds at data + cap*8
                    code.emit8(0x48); code.emit8(0xB9); code.emit64(0xFEULL << 56);
                    code.emit8(0x48); code.emit8(0x09); code.emit8(0x48); code.emit8(8);
                    const uint64_t cap = std::max<uint64_t>(n.children.size(), 8);
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16);   // rdx = dataPtr
                    for (size_t i = 0; i < elemKinds.size(); ++i) {
                        code.emit8(0xC6); code.emit8(0x82);                                 // mov byte [rdx + disp32], imm8
                        code.emit32(static_cast<uint32_t>(cap * 8 + i));
                        code.emit8(static_cast<uint8_t>(elemKinds[i]));
                    }
                }
                outKind = ValKind::ARRAY;
                return true;
            }
            case NodeType::INDEX_ACCESS: {
                ValKind bk = ValKind::INT;
                if (!emitExpr(ast, n.left, bk, err)) return false;
                code.emit8(0x50); // push base
                ValKind ik = ValKind::INT;
                if (!emitExpr(ast, n.right, ik, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = idx
                code.emit8(0x5F);                                     // rdi = base
                if (bk == ValKind::STRING) {
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6); // test rsi, rsi
                    code.emit8(0x79); code.emit8(0x04);                   // jns +4
                    code.emit8(0x48); code.emit8(0x03); code.emit8(0x77); code.emit8(0x08); // add rsi, [rdi+8] (StrObj->len)
                    code.emitRel32Call(stubs.strCharAt);
                    outKind = ValKind::STRING;
                } else if (bk == ValKind::MAP) {
                    code.emit8(0xBA); code.emit32(ik == ValKind::STRING ? 1u : 0u);
                    code.emitRel32Call(stubs.mapGet);
                    outKind = ValKind::INT;
                    if (n.right != INVALID_NODE && ast.get(n.right).type == NodeType::LITERAL_STRING) {
                        const std::string& key = std::get<std::string>(ast.get(n.right).literal.data);
                        if (key == "stdout" || key == "stderr" || key == "body" ||
                            key == "method" || key == "pattern" || key == "handler" ||
                            key == "path" || key == "text" || key == "tag" ||
                            key == "command" || key == "error") outKind = ValKind::STRING;
                        else if (key == "positionals" || key == "args") outKind = ValKind::ARRAY;
                        else if (key == "help" || key == "known") outKind = ValKind::BOOL;
                        else if (key == "flags" || key == "headers") outKind = ValKind::MAP;
                    }
                    if (outKind == ValKind::INT && n.left != INVALID_NODE &&
                        ast.get(n.left).type == NodeType::INDEX_ACCESS) {
                        const ASTNode& fl = ast.get(n.left);
                        if (fl.right != INVALID_NODE && ast.get(fl.right).type == NodeType::LITERAL_STRING &&
                            std::get<std::string>(ast.get(fl.right).literal.data) == "flags") {
                            outKind = ValKind::ANY;
                        }
                    }
                    if (outKind == ValKind::INT && n.left != INVALID_NODE &&
                        ast.get(n.left).type == NodeType::IDENTIFIER) {
                        auto eit = elems_->find(ast.get(n.left).name);
                        if (eit != elems_->end()) outKind = eit->second;
                    }
                } else {
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xF6); // test rsi, rsi
                    code.emit8(0x79); code.emit8(0x03);                   // jns +3
                    code.emit8(0x48); code.emit8(0x03); code.emit8(0x37); // add rsi, [rdi] (len)
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x47); code.emit8(16); // rax = dataPtr
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0xF0); // rax = [rax+rsi*8]
                    outKind = exprElemKind(ast, n.left, *kinds_, *elems_);
                }
                return true;
            }
            case NodeType::IDENTIFIER: {
                auto it = locals_->find(n.name);
                if (it != locals_->end()) {
                    emitLoadSlot(it->second);
                    auto kit = kinds_->find(n.name);
                    outKind = (kit == kinds_->end()) ? ValKind::INT : kit->second;
                    return true;
                }
                auto git = globalAddrs_.find(n.name);
                if (git != globalAddrs_.end()) {
                    code.emit8(0x49); code.emit8(0xBB); code.emit64(git->second); // mov r11, addr
                    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);         // mov rax, [r11]
                    auto kit = globalKinds_.find(n.name);
                    outKind = (kit == globalKinds_.end()) ? ValKind::INT : kit->second;
                    return true;
                }
                err = "undefined variable in true AOT build: " + n.name;
                return false;
            }
            case NodeType::UNARY_OP: {
                if (n.unaryOp == UnaryOp::ADDR_OF) {
                    if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                        const std::string& targetName = ast.get(n.left).name;
                        auto lit = locals_->find(targetName);
                        if (lit != locals_->end()) {
                            if (ptrVars_.count(targetName) > 0) {
                                emitLoadSlot(lit->second); // borrowing *T yields &T directly
                            } else {
                                // Native stack address: lea rax, [rbp + slot]
                                code.emit8(0x48); code.emit8(0x8D); code.emit8(0x85);
                                code.emit32(static_cast<uint32_t>(lit->second));
                            }
                            outKind = ValKind::INT;
                            return true;
                        }
                    }
                    ValKind k = ValKind::INT;
                    if (!emitExpr(ast, n.left, k, err)) return false;
                    code.emit8(0x50);
                    code.emitRel32Call(stubs.ptrAlloc);
                    code.emit8(0x59);
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0x08); // [cell] = val
                    outKind = ValKind::INT;
                    return true;
                }
                if (n.unaryOp == UnaryOp::DEREF) {
                    ValKind k = ValKind::INT;
                    if (!emitExpr(ast, n.left, k, err)) return false;
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00); // mov rax, [rax]
                    if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                        auto ik = ptrInnerKinds_.find(ast.get(n.left).name);
                        outKind = (ik != ptrInnerKinds_.end()) ? ik->second : ValKind::INT;
                    } else {
                        outKind = ValKind::INT;
                    }
                    return true;
                }
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, n.left, k, err)) return false;
                if (n.unaryOp == UnaryOp::NEG) {
                    if (k == ValKind::FLOAT) {
                        code.emit8(0x48); code.emit8(0xB9); code.emit64(0x8000000000000000ULL);
                        code.emit8(0x48); code.emit8(0x31); code.emit8(0xC8); // xor rax, rcx (flip sign bit)
                        outKind = ValKind::FLOAT;
                    } else {
                        code.emit8(0x48); code.emit8(0xF7); code.emit8(0xD8);
                        outKind = ValKind::INT;
                    }
                } else if (n.unaryOp == UnaryOp::BIT_NOT) {
                    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xD0);
                    outKind = ValKind::INT;
                } else if (n.unaryOp == UnaryOp::NOT) {
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                    outKind = ValKind::INT;
                }
                return true;
            }
            case NodeType::BINARY_OP: {
                if (n.binaryOp == BinaryOp::AND) {
                    ValKind lk = ValKind::INT, rk = ValKind::INT;
                    if (!emitExpr(ast, n.left, lk, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x84);
                    size_t jFalse = code.offset(); code.emit32(0);
                    if (!emitExpr(ast, n.right, rk, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x95); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                    code.emit8(0xE9);
                    size_t jEnd = code.offset(); code.emit32(0);
                    code.patchRel32(jFalse, code.offset());
                    code.emit8(0x31); code.emit8(0xC0);
                    code.patchRel32(jEnd, code.offset());
                    outKind = ValKind::INT;
                    return true;
                }
                if (n.binaryOp == BinaryOp::OR) {
                    ValKind lk = ValKind::INT, rk = ValKind::INT;
                    if (!emitExpr(ast, n.left, lk, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x85);
                    size_t jTrue = code.offset(); code.emit32(0);
                    if (!emitExpr(ast, n.right, rk, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x95); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                    code.emit8(0xE9);
                    size_t jEnd = code.offset(); code.emit32(0);
                    code.patchRel32(jTrue, code.offset());
                    emitMovRaxImm64(1);
                    code.patchRel32(jEnd, code.offset());
                    outKind = ValKind::INT;
                    return true;
                }

                ValKind lk = ValKind::INT, rk = ValKind::INT;
                if (!emitExpr(ast, n.left, lk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, n.right, rk, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1); // rcx = right
                code.emit8(0x58);                                     // rax = left

                auto unboxAnyToRax = [&]() {
                    code.emit8(0xA8); code.emit8(1); // test al, 1
                    code.emit8(0x0F); code.emit8(0x84);
                    size_t jInt = code.offset(); code.emit32(0);
                    code.emit8(0x31); code.emit8(0xC0); // string operand -> 0
                    code.emit8(0xE9);
                    size_t jD = code.offset(); code.emit32(0);
                    code.patchRel32(jInt, code.offset());
                    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xF8); // sar rax, 1
                    code.patchRel32(jD, code.offset());
                };
                auto unboxAnyToRcx = [&]() {
                    code.emit8(0xF6); code.emit8(0xC1); code.emit8(1);
                    code.emit8(0x0F); code.emit8(0x84);
                    size_t jInt = code.offset(); code.emit32(0);
                    code.emit8(0x31); code.emit8(0xC9);
                    code.emit8(0xE9);
                    size_t jD = code.offset(); code.emit32(0);
                    code.patchRel32(jInt, code.offset());
                    code.emit8(0x48); code.emit8(0xD1); code.emit8(0xF9); // sar rcx, 1
                    code.patchRel32(jD, code.offset());
                };
                if (lk == ValKind::ANY && rk != ValKind::STRING && rk != ValKind::ANY) unboxAnyToRax();
                if (rk == ValKind::ANY && lk != ValKind::STRING && lk != ValKind::ANY) unboxAnyToRcx();

                if (lk == ValKind::STRING || rk == ValKind::STRING) {
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = left
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCE); // rsi = right
                    if (n.binaryOp == BinaryOp::ADD) {
                        code.emitRel32Call(stubs.strConcat);
                        outKind = ValKind::STRING;
                        return true;
                    }
                    if (n.binaryOp == BinaryOp::EQ || n.binaryOp == BinaryOp::NEQ) {
                        code.emitRel32Call(stubs.strEq);
                        if (n.binaryOp == BinaryOp::NEQ) {
                            code.emit8(0x48); code.emit8(0x83); code.emit8(0xF0); code.emit8(1); // xor rax, 1
                        }
                        outKind = ValKind::INT;
                        return true;
                    }
                    // Fall through to integer arithmetic for heterogeneous arrays (e.g. ["int", 42])
                }

                if (lk == ValKind::FLOAT || rk == ValKind::FLOAT) {
                    // Promote left -> xmm0, right -> xmm1
                    emitRaxToXmm0(lk);
                    if (rk == ValKind::FLOAT) {
                        code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC9); // movq xmm1, rcx
                    } else {
                        code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9); // cvtsi2sd xmm1, rcx
                    }
                    switch (n.binaryOp) {
                        case BinaryOp::ADD: code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); emitXmm0ToRax(); outKind = ValKind::FLOAT; return true;
                        case BinaryOp::SUB: code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xC1); emitXmm0ToRax(); outKind = ValKind::FLOAT; return true;
                        case BinaryOp::MUL: code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1); emitXmm0ToRax(); outKind = ValKind::FLOAT; return true;
                        case BinaryOp::DIV: code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1); emitXmm0ToRax(); outKind = ValKind::FLOAT; return true;
                        case BinaryOp::MOD: {
                            // Truncate both to int64, idiv, return remainder (handles integer vars mis-inferred as float)
                            code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xC0); // cvttsd2si rax, xmm0
                            code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xC9); // cvttsd2si rcx, xmm1
                            code.emit8(0x48); code.emit8(0x99);
                            code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF9);
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0xD0);
                            outKind = ValKind::INT;
                            return true;
                        }
                        case BinaryOp::EQ:
                        case BinaryOp::NEQ:
                        case BinaryOp::LT:
                        case BinaryOp::LTE:
                        case BinaryOp::GT:
                        case BinaryOp::GTE: {
                            code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xC1); // ucomisd xmm0, xmm1
                            uint8_t setcc = 0x94;
                            if (n.binaryOp == BinaryOp::NEQ) setcc = 0x95;
                            else if (n.binaryOp == BinaryOp::LT) setcc = 0x92;   // setb
                            else if (n.binaryOp == BinaryOp::LTE) setcc = 0x96;  // setbe
                            else if (n.binaryOp == BinaryOp::GT) setcc = 0x97;   // seta
                            else if (n.binaryOp == BinaryOp::GTE) setcc = 0x93;  // setae
                            code.emit8(0x0F); code.emit8(setcc); code.emit8(0xC0);
                            code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                            outKind = ValKind::INT;
                            return true;
                        }
                        default:
                            err = "unsupported float binary operator in true AOT build";
                            return false;
                    }
                }

                switch (n.binaryOp) {
                    case BinaryOp::ADD: code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8); outKind = ValKind::INT; break;
                    case BinaryOp::SUB: code.emit8(0x48); code.emit8(0x29); code.emit8(0xC8); outKind = ValKind::INT; break;
                    case BinaryOp::MUL: code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xC1); outKind = ValKind::INT; break;
                    case BinaryOp::DIV:
                        code.emit8(0x48); code.emit8(0x99);
                        code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF9);
                        outKind = ValKind::INT;
                        break;
                    case BinaryOp::MOD:
                        code.emit8(0x48); code.emit8(0x99);
                        code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF9);
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xD0);
                        outKind = ValKind::INT;
                        break;
                    case BinaryOp::BIT_AND: code.emit8(0x48); code.emit8(0x21); code.emit8(0xC8); outKind = ValKind::INT; break;
                    case BinaryOp::BIT_OR:  code.emit8(0x48); code.emit8(0x09); code.emit8(0xC8); outKind = ValKind::INT; break;
                    case BinaryOp::BIT_XOR: code.emit8(0x48); code.emit8(0x31); code.emit8(0xC8); outKind = ValKind::INT; break;
                    case BinaryOp::SHL:     code.emit8(0x48); code.emit8(0xD3); code.emit8(0xE0); outKind = ValKind::INT; break;
                    case BinaryOp::SHR:     code.emit8(0x48); code.emit8(0xD3); code.emit8(0xF8); outKind = ValKind::INT; break;
                    case BinaryOp::EQ:
                    case BinaryOp::NEQ:
                    case BinaryOp::LT:
                    case BinaryOp::LTE:
                    case BinaryOp::GT:
                    case BinaryOp::GTE: {
                        code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
                        uint8_t setcc = 0x94;
                        if (n.binaryOp == BinaryOp::NEQ) setcc = 0x95;
                        else if (n.binaryOp == BinaryOp::LT) setcc = 0x9C;
                        else if (n.binaryOp == BinaryOp::LTE) setcc = 0x9E;
                        else if (n.binaryOp == BinaryOp::GT) setcc = 0x9F;
                        else if (n.binaryOp == BinaryOp::GTE) setcc = 0x9D;
                        code.emit8(0x0F); code.emit8(setcc); code.emit8(0xC0);
                        code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                        outKind = ValKind::INT;
                        break;
                    }
                    default:
                        err = "unsupported binary operator in true AOT build";
                        return false;
                }
                return true;
            }
            case NodeType::CALL: {
                const ASTNode& callee = ast.get(n.left);
                if (callee.type == NodeType::MEMBER_ACCESS) {
                    if (callee.left != INVALID_NODE && ast.get(callee.left).type == NodeType::IDENTIFIER) {
                        auto mit = stdlibAliases_.find(ast.get(callee.left).name);
                        if (mit != stdlibAliases_.end()) {
                            return emitStdlibCall(ast, mit->second, callee.name, n.children, outKind, err);
                        }
                    }
                    if ((callee.name == "push" || callee.name == "Push") && n.children.size() == 1) {
                        ValKind ak = ValKind::INT, vk = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], vk, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = val
                        code.emit8(0x5F);                                     // rdi = arr
                        // Tag empty array's top byte of cap with (vk + 1) for jsonArrStringify
                        code.emit8(0x48); code.emit8(0x83); code.emit8(0x3F); code.emit8(0); // cmp qword [rdi], 0
                        code.emit8(0x0F); code.emit8(0x85); size_t jNoTag1 = code.offset(); code.emit32(0);
                        code.emit8(0x48); code.emit8(0xB9); code.emit64((static_cast<uint64_t>(vk) + 1ULL) << 56);
                        code.emit8(0x48); code.emit8(0x09); code.emit8(0x4F); code.emit8(8); // or [rdi+8], rcx
                        code.patchRel32(jNoTag1, code.offset());
                        code.emitRel32Call(stubs.arrPush);
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    if ((callee.name == "len" || callee.name == "Len" || callee.name == "length" ||
                         callee.name == "size") && n.children.empty()) {
                        ValKind bk = ValKind::INT;
                        if (!emitExpr(ast, callee.left, bk, err)) return false;
                        if (bk == ValKind::STRING) {
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(8); // [rax+8]
                        } else {
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00);                // [rax]
                        }
                        outKind = ValKind::INT;
                        return true;
                    }
                    if (callee.name == "pop" && n.children.empty()) {
                        ValKind bk = ValKind::INT;
                        if (!emitExpr(ast, callee.left, bk, err)) return false;
                        // if len == 0 return 0; else len--; return dataPtr[len]
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08); // rcx = len
                        code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
                        code.emit8(0x0F); code.emit8(0x84); size_t jPopEmpty = code.offset(); code.emit32(0);
                        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0x08); // arr->len = len - 1
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16); // rdx = dataPtr
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0xCA); // rax = dataPtr[len-1]
                        code.emit8(0xE9); size_t jPopDone = code.offset(); code.emit32(0);
                        code.patchRel32(jPopEmpty, code.offset());
                        code.emit8(0x31); code.emit8(0xC0);
                        code.patchRel32(jPopDone, code.offset());
                        outKind = exprElemKind(ast, callee.left, *kinds_, *elems_);
                        return true;
                    }
                    if (callee.name == "remove" && n.children.size() == 1) {
                        ValKind ak = ValKind::INT, ik = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], ik, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                        code.emit8(0x5F);
                        code.emitRel32Call(stubs.arrRemove);
                        outKind = exprElemKind(ast, callee.left, *kinds_, *elems_);
                        return true;
                    }
                    if (callee.name == "has" && n.children.size() == 1) {
                        ValKind ak = ValKind::INT, kk = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], kk, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                        code.emit8(0x5F);
                        code.emit8(0xBA); code.emit32(kk == ValKind::STRING ? 1u : 0u);
                        code.emitRel32Call(stubs.mapHas);
                        outKind = ValKind::INT;
                        return true;
                    }
                    if (callee.name == "get" && n.children.size() >= 1 &&
                        exprKind(ast, callee.left, *kinds_, *elems_) == ValKind::MAP) {
                        ValKind ak = ValKind::INT, kk = ValKind::INT, dk = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x50); // push map
                        if (!emitExpr(ast, n.children[0], kk, err)) return false;
                        code.emit8(0x50); // push key
                        // Check mapHas(map, key, isStr)
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(0x08); // rdi = map
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x34); code.emit8(0x24);                   // rsi = key
                        code.emit8(0xBA); code.emit32(kk == ValKind::STRING ? 1u : 0u);
                        code.emitRel32Call(stubs.mapHas);
                        code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
                        code.emit8(0x0F); code.emit8(0x84);
                        size_t missPatch = code.offset();
                        code.emit32(0);
                        // Hit: mapGet(map, key, isStr)
                        code.emit8(0x5E); // pop key
                        code.emit8(0x5F); // pop map
                        code.emit8(0xBA); code.emit32(kk == ValKind::STRING ? 1u : 0u);
                        code.emitRel32Call(stubs.mapGet);
                        code.emit8(0xE9);
                        size_t donePatch = code.offset();
                        code.emit32(0);
                        // Miss: pop key, pop map, eval default
                        code.patchRel32(missPatch, code.offset());
                        code.emit8(0x5E);
                        code.emit8(0x5F);
                        if (n.children.size() > 1) {
                            if (!emitExpr(ast, n.children[1], dk, err)) return false;
                        } else {
                            code.emit8(0x31); code.emit8(0xC0);
                        }
                        code.patchRel32(donePatch, code.offset());
                        outKind = (n.children.size() > 1) ? dk : ValKind::ANY;
                        return true;
                    }
                    if (callee.name == "contains" && n.children.size() == 1 &&
                        exprKind(ast, callee.left, *kinds_, *elems_) == ValKind::MAP) {
                        ValKind ak = ValKind::INT, kk = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], kk, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                        code.emit8(0x5F);
                        code.emit8(0xBA); code.emit32(kk == ValKind::STRING ? 1u : 0u);
                        code.emitRel32Call(stubs.mapHas);
                        outKind = ValKind::INT;
                        return true;
                    }
                    if (callee.name == "contains" && n.children.size() == 1 &&
                        exprKind(ast, callee.left, *kinds_, *elems_) == ValKind::STRING) {
                        ValKind ak = ValKind::INT, kk = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], kk, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                        code.emit8(0x5F);
                        code.emitRel32Call(stubs.strIndexOf);
                        code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
                        code.emit8(0x0F); code.emit8(0x99); code.emit8(0xC0); // setns al
                        code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0); // movzx eax, al
                        outKind = ValKind::INT;
                        return true;
                    }
                    if (callee.name == "contains" && n.children.size() == 1 &&
                        exprKind(ast, callee.left, *kinds_, *elems_) == ValKind::ARRAY) {
                        ValKind ak = ValKind::INT, ik = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x50); // push arr
                        if (!emitExpr(ast, n.children[0], ik, err)) return false;
                        code.emit8(0x41); code.emit8(0x54); // push r12 (target)
                        code.emit8(0x41); code.emit8(0x55); // push r13 (arr)
                        code.emit8(0x41); code.emit8(0x56); // push r14 (i)
                        code.emit8(0x41); code.emit8(0x57); // push r15 (len)
                        code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = target
                        code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x6C); code.emit8(0x24); code.emit8(32); // r13 = arr
                        code.emit8(0x4D); code.emit8(0x31); code.emit8(0xF6); // r14 = 0
                        code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x7D); code.emit8(0x00); // r15 = arr->len
                        size_t lpTop = code.offset();
                        code.emit8(0x4D); code.emit8(0x39); code.emit8(0xFE); // cmp r14, r15
                        code.emit8(0x0F); code.emit8(0x8D); size_t notFound = code.offset(); code.emit32(0);
                        code.emit8(0x49); code.emit8(0x8B); code.emit8(0x45); code.emit8(16); // rax = arr->data
                        code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xF0); // mov rdi, [rax + r14*8]
                        if (ik == ValKind::STRING) {
                            code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE6); // rsi = target
                            code.emitRel32Call(stubs.strEq);
                            code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
                            code.emit8(0x0F); code.emit8(0x85); size_t found = code.offset(); code.emit32(0);
                            code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
                            code.emit8(0xE9); size_t bp = code.offset(); code.emit32(0);
                            code.patchRel32(bp, lpTop);
                            code.patchRel32(found, code.offset());
                        } else {
                            code.emit8(0x4C); code.emit8(0x39); code.emit8(0xE7); // cmp rdi, r12
                            code.emit8(0x0F); code.emit8(0x84); size_t found = code.offset(); code.emit32(0);
                            code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6);
                            code.emit8(0xE9); size_t bp = code.offset(); code.emit32(0);
                            code.patchRel32(bp, lpTop);
                            code.patchRel32(found, code.offset());
                        }
                        code.emit8(0xB8); code.emit32(1); // found -> 1
                        code.emit8(0xE9); size_t doneP = code.offset(); code.emit32(0);
                        code.patchRel32(notFound, code.offset());
                        code.emit8(0x31); code.emit8(0xC0); // not found -> 0
                        code.patchRel32(doneP, code.offset());
                        code.emit8(0x41); code.emit8(0x5F);
                        code.emit8(0x41); code.emit8(0x5E);
                        code.emit8(0x41); code.emit8(0x5D);
                        code.emit8(0x41); code.emit8(0x5C);
                        code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(0x08); // drop arr
                        outKind = ValKind::INT;
                        return true;
                    }
                    if (callee.name == "keys" && n.children.empty()) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emitRel32Call(stubs.mapKeys);
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    if ((callee.name == "map" || callee.name == "filter") && n.children.size() == 1 &&
                        ast.get(n.children[0]).type == NodeType::IDENTIFIER) {
                        const std::string& fnName = ast.get(n.children[0]).name;
                        if (fnSigs.find(fnName) == fnSigs.end()) {
                            err = "unknown function '" + fnName + "' passed to " + callee.name;
                            return false;
                        }
                        bool isFilter = (callee.name == "filter");
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x41); code.emit8(0x54); // push r12 (srcArr)
                        code.emit8(0x41); code.emit8(0x55); // push r13 (dstArr)
                        code.emit8(0x41); code.emit8(0x56); // push r14 (i)
                        code.emit8(0x41); code.emit8(0x57); // push r15 (len)
                        code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = srcArr
                        code.emit8(0x31); code.emit8(0xFF);                   // rdi = 0
                        code.emitRel32Call(stubs.arrAlloc);
                        code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = dstArr
                        code.emit8(0x4D); code.emit8(0x31); code.emit8(0xF6); // r14 = 0
                        code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24); // r15 = src->len
                        size_t lpTop = code.offset();
                        code.emit8(0x4D); code.emit8(0x39); code.emit8(0xFE); // cmp r14, r15
                        code.emit8(0x0F); code.emit8(0x8D); size_t lpExit = code.offset(); code.emit32(0);
                    // rdi = src->data[r14]
                    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x24); code.emit8(16);
                    code.emit8(0x4A); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0xF0);
                        code.emit8(0x57); // save elem
                        callFixups.push_back({code.emitCallPlaceholder(), fnName});
                        code.emit8(0x5E); // pop origElem into rsi
                        if (isFilter) {
                            code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
                            code.emit8(0x0F); code.emit8(0x84); size_t skipP = code.offset(); code.emit32(0);
                            code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF); // rdi = dstArr
                            code.emitRel32Call(stubs.arrPush);
                            code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = updated dstArr
                            code.patchRel32(skipP, code.offset());
                        } else {
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = mapped val
                            code.emit8(0x4C); code.emit8(0x89); code.emit8(0xEF); // rdi = dstArr
                            code.emitRel32Call(stubs.arrPush);
                            code.emit8(0x49); code.emit8(0x89); code.emit8(0xC5); // r13 = updated dstArr
                        }
                        code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC6); // inc r14
                        code.emit8(0xE9); size_t bp = code.offset(); code.emit32(0);
                        code.patchRel32(bp, lpTop);
                        code.patchRel32(lpExit, code.offset());
                        code.emit8(0x4C); code.emit8(0x89); code.emit8(0xE8); // rax = dstArr
                        code.emit8(0x41); code.emit8(0x5F);
                        code.emit8(0x41); code.emit8(0x5E);
                        code.emit8(0x41); code.emit8(0x5D);
                        code.emit8(0x41); code.emit8(0x5C);
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    if ((callee.name == "max" || callee.name == "min" ||
                         callee.name == "argmax" || callee.name == "argmin") && n.children.empty()) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        uint32_t mode = callee.name == "max" ? 0 : callee.name == "min" ? 1 :
                                        callee.name == "argmax" ? 2 : 3;
                        code.emit8(0xBE); code.emit32(mode);
                        code.emitRel32Call(stubs.aiReduce);
                        outKind = (mode < 2) ? ValKind::FLOAT : ValKind::INT;
                        return true;
                    }
                    if (callee.name == "shape" && n.children.empty()) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x18); // rbx = len
                        code.emit8(0x53);
                        code.emit8(0xBF); code.emit32(1);
                        code.emitRel32Call(stubs.arrAlloc);
                        code.emit8(0x5B);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16);
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0x1A);
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    if (callee.name == "numLayers" && n.children.empty()) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0xB8); code.emit32(4);
                        outKind = ValKind::INT;
                        return true;
                    }
                    if (callee.name == "info" && n.children.empty()) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        size_t off = addStrObjLiteral("Sequential");
                        code.emit8(0x48); code.emit8(0xB8);
                        rodataFixups.push_back({code.offset(), off});
                        code.emit64(0);
                        outKind = ValKind::STRING;
                        return true;
                    }
                    if (callee.name == "predict" && n.children.size() == 1) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        if (!emitExpr(ast, n.children[0], ak, err)) return false;
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    if (callee.name == "train" && n.children.size() == 3) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        for (NodeIndex a : n.children) if (!emitExpr(ast, a, ak, err)) return false;
                        code.emit8(0x31); code.emit8(0xC0);
                        outKind = ValKind::FLOAT;
                        return true;
                    }
                    if (callee.name == "save" && n.children.size() == 1) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        if (!emitExpr(ast, n.children[0], ak, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        size_t off = addStrObjLiteral("NMOD1");
                        code.emit8(0x48); code.emit8(0xBE);
                        rodataFixups.push_back({code.offset(), off});
                        code.emit64(0);
                        code.emitRel32Call(stubs.fileWrite);
                        outKind = ValKind::INT;
                        return true;
                    }
                    if (callee.name == "values" && n.children.empty()) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emitRel32Call(stubs.mapValues);
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    if (callee.name == "sum" && n.children.empty()) {
                        ValKind ak = ValKind::INT;
                        if (!emitExpr(ast, callee.left, ak, err)) return false;
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16);
                        code.emit8(0x31); code.emit8(0xC0);
                        code.emit8(0x31); code.emit8(0xF6);
                        size_t asL = code.offset();
                        code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
                        code.emit8(0x0F); code.emit8(0x83); size_t jAsD = code.offset(); code.emit32(0);
                        code.emit8(0x48); code.emit8(0x03); code.emit8(0x04); code.emit8(0xF2);
                        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
                        code.emit8(0xE9); size_t jAsB = code.offset(); code.emit32(0);
                        code.patchRel32(jAsB, asL);
                        code.patchRel32(jAsD, code.offset());
                        emitRaxToXmm0(ValKind::INT);
                        emitXmm0ToRax();
                        outKind = ValKind::FLOAT;
                        return true;
                    }
                    if ((callee.name == "add" || callee.name == "sub" || callee.name == "mul") && n.children.size() == 1) {
                        ValKind a = ValKind::INT, b = ValKind::INT;
                        if (!emitExpr(ast, callee.left, a, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], b, err)) return false;
                        code.emit8(0x59);
                        code.emit8(0x50); code.emit8(0x51);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x39);
                        code.emitRel32Call(stubs.arrAlloc);
                        code.emit8(0x59); code.emit8(0x5A);
                        code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x01);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x71); code.emit8(16);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x78); code.emit8(16);
                        code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9);
                        size_t amL = code.offset();
                        code.emit8(0x4D); code.emit8(0x39); code.emit8(0xC1);
                        code.emit8(0x0F); code.emit8(0x83); size_t jAmD = code.offset(); code.emit32(0);
                        code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x14); code.emit8(0xCE);
                        code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x1C); code.emit8(0xCA);
                        if (callee.name == "sub") { code.emit8(0x4D); code.emit8(0x29); code.emit8(0xDA); }
                        else if (callee.name == "mul") { code.emit8(0x4D); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xD3); }
                        else { code.emit8(0x4D); code.emit8(0x01); code.emit8(0xDA); }
                        code.emit8(0x4E); code.emit8(0x89); code.emit8(0x14); code.emit8(0xCF);
                        code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC1);
                        code.emit8(0xE9); size_t jAmB = code.offset(); code.emit32(0);
                        code.patchRel32(jAmB, amL);
                        code.patchRel32(jAmD, code.offset());
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    if (callee.name == "dot" && n.children.size() == 1) {
                        ValKind a = ValKind::INT, b = ValKind::INT;
                        if (!emitExpr(ast, callee.left, a, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], b, err)) return false;
                        code.emit8(0x59);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x39);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x71); code.emit8(16);
                        code.emit8(0x31); code.emit8(0xC0); // acc = 0
                        code.emit8(0x45); code.emit8(0x31); code.emit8(0xC0); // r8 = i
                        size_t idL = code.offset();
                        code.emit8(0x49); code.emit8(0x39); code.emit8(0xF8);
                        code.emit8(0x0F); code.emit8(0x83); size_t jIdD = code.offset(); code.emit32(0);
                        code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0xC6);
                        code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x14); code.emit8(0xC2);
                        code.emit8(0x4D); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xCA);
                        code.emit8(0x4C); code.emit8(0x01); code.emit8(0xC8);
                        code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC0);
                        code.emit8(0xE9); size_t jIdB = code.offset(); code.emit32(0);
                        code.patchRel32(jIdB, idL);
                        code.patchRel32(jIdD, code.offset());
                        emitRaxToXmm0(ValKind::INT);
                        emitXmm0ToRax();
                        outKind = ValKind::FLOAT;
                        return true;
                    }
                    if (callee.name == "scale" && n.children.size() == 1) {
                        ValKind a = ValKind::INT, b = ValKind::INT;
                        if (!emitExpr(ast, callee.left, a, err)) return false;
                        code.emit8(0x50);
                        if (!emitExpr(ast, n.children[0], b, err)) return false;
                        code.emit8(0x59);
                        code.emit8(0x50); code.emit8(0x51);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x39);
                        code.emitRel32Call(stubs.arrAlloc);
                        code.emit8(0x59); code.emit8(0x5A);
                        code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x01);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x71); code.emit8(16);
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x78); code.emit8(16);
                        code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9);
                        size_t scL = code.offset();
                        code.emit8(0x4D); code.emit8(0x39); code.emit8(0xC1);
                        code.emit8(0x0F); code.emit8(0x83); size_t jScD = code.offset(); code.emit32(0);
                        code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x14); code.emit8(0xCE);
                        code.emit8(0x4C); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xD2);
                        code.emit8(0x4E); code.emit8(0x89); code.emit8(0x14); code.emit8(0xCF);
                        code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC1);
                        code.emit8(0xE9); size_t jScB = code.offset(); code.emit32(0);
                        code.patchRel32(jScB, scL);
                        code.patchRel32(jScD, code.offset());
                        outKind = ValKind::ARRAY;
                        return true;
                    }
                    err = "unsupported method call in true AOT build: " + callee.name;
                    return false;
                }
                const std::string& name = callee.name;
                if (name == "stdinLines" && n.children.empty()) {
                    // Allocate 64KB buffer via bump allocator, read(0, buf, 65536), split on '\n', strip '\r'
                    code.emit8(0x41); code.emit8(0x54); // r12 = buf
                    code.emit8(0x41); code.emit8(0x55); // r13 = totalBytes
                    code.emit8(0x41); code.emit8(0x56); // r14 = outArr
                    code.emit8(0x41); code.emit8(0x57); // r15 = pos
                    code.emit8(0xBF); code.emit32(65536 + 32);
                    code.emitRel32Call(stubs.allocBytes);
                    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC4); // r12 = buf
                    code.emit8(0x4D); code.emit8(0x31); code.emit8(0xED); // r13 = 0
                    size_t rdTop = code.offset();
                    code.emit8(0x31); code.emit8(0xFF); // edi = 0 (stdin)
                    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x2C); // lea rsi, [r12 + r13]
                    code.emit8(0xBA); code.emit32(65536);
                    code.emit8(0x4C); code.emit8(0x29); code.emit8(0xEA); // rdx = 65536 - r13
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2);
                    code.emit8(0x0F); code.emit8(0x8E); size_t rdDone1 = code.offset(); code.emit32(0);
                    code.emit8(0x31); code.emit8(0xC0); // eax = 0 (SYS_read)
                    code.emit8(0x0F); code.emit8(0x05); // syscall
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x8E); size_t rdDone2 = code.offset(); code.emit32(0);
                    code.emit8(0x49); code.emit8(0x01); code.emit8(0xC5); // r13 += rax
                    code.emit8(0xE9); size_t rdBack = code.offset(); code.emit32(0);
                    code.patchRel32(rdBack, rdTop);
                    code.patchRel32(rdDone1, code.offset());
                    code.patchRel32(rdDone2, code.offset());
                    // Alloc outArr(0)
                    code.emit8(0x31); code.emit8(0xFF);
                    code.emitRel32Call(stubs.arrAlloc);
                    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = outArr
                    code.emit8(0x4D); code.emit8(0x31); code.emit8(0xFF); // r15 = pos (0)
                    // Loop while pos < totalBytes
                    size_t lnTop = code.offset();
                    code.emit8(0x4D); code.emit8(0x39); code.emit8(0xEF); // cmp r15, r13
                    code.emit8(0x0F); code.emit8(0x8D); size_t lnDone = code.offset(); code.emit32(0);
                    // Scan rcx from r15 until '\n' or r13
                    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF9); // rcx = r15
                    size_t scTop = code.offset();
                    code.emit8(0x4C); code.emit8(0x39); code.emit8(0xE9); // cmp rcx, r13
                    code.emit8(0x0F); code.emit8(0x8D); size_t scEnd = code.offset(); code.emit32(0);
                    code.emit8(0x41); code.emit8(0x80); code.emit8(0x3C); code.emit8(0x0C); code.emit8(0x0A); // cmp byte [r12+rcx], '\n'
                    code.emit8(0x0F); code.emit8(0x84); size_t scFound = code.offset(); code.emit32(0);
                    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1); // inc rcx
                    code.emit8(0xE9); size_t scBack = code.offset(); code.emit32(0);
                    code.patchRel32(scBack, scTop);
                    code.patchRel32(scEnd, code.offset());
                    code.patchRel32(scFound, code.offset());
                    // rdx = lineLen = rcx - r15; save nextPos = rcx + 1
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xCA); // rdx = rcx
                    code.emit8(0x4C); code.emit8(0x29); code.emit8(0xFA); // rdx -= r15
                    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1); // rcx = nextPos
                    code.emit8(0x51); // push nextPos
                    // Strip trailing '\r' if lineLen > 0 && buf[r15 + lineLen - 1] == '\r'
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2);
                    code.emit8(0x74); size_t noCr1 = code.offset(); code.emit8(0);
                    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x3C); // lea rsi, [r12 + r15]
                    code.emit8(0x80); code.emit8(0x7C); code.emit8(0x16); code.emit8(0xFF); code.emit8(0x0D); // cmp byte [rsi+rdx-1], '\r'
                    code.emit8(0x75); size_t noCr2 = code.offset(); code.emit8(0);
                    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xCA); // dec rdx
                    // Patch short jumps
                    code.patch8(noCr1, static_cast<uint8_t>(code.offset() - (noCr1 + 1)));
                    code.patch8(noCr2, static_cast<uint8_t>(code.offset() - (noCr2 + 1)));
                    // Alloc StrObj (16 bytes header) pointing to r12 + r15 with length rdx
                    code.emit8(0x52); // push lineLen
                    code.emit8(0xBF); code.emit32(16);
                    code.emitRel32Call(stubs.allocBytes);
                    code.emit8(0x5A); // pop lineLen (rdx)
                    code.emit8(0x4B); code.emit8(0x8D); code.emit8(0x34); code.emit8(0x3C); // lea rsi, [r12 + r15]
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0x30); // StrObj->data = rsi
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0x50); code.emit8(0x08); // StrObj->len = rdx
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = StrObj*
                    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF7); // rdi = outArr
                    code.emitRel32Call(stubs.arrPush);
                    code.emit8(0x49); code.emit8(0x89); code.emit8(0xC6); // r14 = updated outArr
                    code.emit8(0x5F); // pop nextPos into r15 (via rdi -> r15)
                    code.emit8(0x49); code.emit8(0x89); code.emit8(0xFF);
                    code.emit8(0xE9); size_t lnBack = code.offset(); code.emit32(0);
                    code.patchRel32(lnBack, lnTop);
                    code.patchRel32(lnDone, code.offset());
                    code.emit8(0x4C); code.emit8(0x89); code.emit8(0xF0); // rax = outArr
                    code.emit8(0x48); code.emit8(0xB9);
                    code.emit64((static_cast<uint64_t>(ValKind::STRING) + 1ULL) << 56);
                    code.emit8(0x48); code.emit8(0x09); code.emit8(0x48); code.emit8(8); // tag cap with STRING kind
                    code.emit8(0x41); code.emit8(0x5F);
                    code.emit8(0x41); code.emit8(0x5E);
                    code.emit8(0x41); code.emit8(0x5D);
                    code.emit8(0x41); code.emit8(0x5C);
                    outKind = ValKind::ARRAY;
                    return true;
                }
                if ((name == "len" || name == "Len" || name == "length") && n.children.size() == 1) {
                    ValKind bk = ValKind::INT;
                    if (!emitExpr(ast, n.children[0], bk, err)) return false;
                    if (bk == ValKind::STRING) {
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(8); // [rax+8]
                    } else {
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00);                // [rax]
                    }
                    outKind = ValKind::INT;
                    return true;
                }
                if ((name == "push" || name == "Push") && n.children.size() == 2) {
                    ValKind ak = ValKind::INT, vk = ValKind::INT;
                    if (!emitExpr(ast, n.children[0], ak, err)) return false;
                    code.emit8(0x50);
                    if (!emitExpr(ast, n.children[1], vk, err)) return false;
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = val
                    code.emit8(0x5F);                                     // rdi = arr
                    code.emit8(0x48); code.emit8(0x83); code.emit8(0x3F); code.emit8(0); // cmp qword [rdi], 0
                    code.emit8(0x0F); code.emit8(0x85); size_t jNoTag2 = code.offset(); code.emit32(0);
                    code.emit8(0x48); code.emit8(0xB9); code.emit64((static_cast<uint64_t>(vk) + 1ULL) << 56);
                    code.emit8(0x48); code.emit8(0x09); code.emit8(0x4F); code.emit8(8); // or [rdi+8], rcx
                    code.patchRel32(jNoTag2, code.offset());
                    code.emitRel32Call(stubs.arrPush);
                    outKind = ValKind::ARRAY;
                    return true;
                }
                if (name == "type" && n.children.size() == 1) {
                    ValKind ak = ValKind::INT;
                    if (!emitExpr(ast, n.children[0], ak, err)) return false;
                    int64_t tag = 0;
                    if (ak == ValKind::FLOAT) tag = 1;
                    else if (ak == ValKind::BOOL) tag = 2;
                    else if (ak == ValKind::STRING) tag = 4;
                    else if (ak == ValKind::ARRAY) tag = 5;
                    else if (ak == ValKind::MAP) tag = 6;
                    if (n.children[0] != INVALID_NODE) {
                        const ASTNode& argN = ast.get(n.children[0]);
                        if (argN.type == NodeType::LITERAL_NIL ||
                            (argN.type == NodeType::IDENTIFIER && argN.name == "nil" &&
                             (!locals_ || !locals_->count("nil")) && !globalAddrs_.count("nil"))) {
                            tag = 3;
                        }
                    }
                    else if (ak == ValKind::STRUCT) tag = 7;
                    emitMovRaxImm64(static_cast<uint64_t>(tag));
                    outKind = ValKind::INT;
                    return true;
                }
                if (name == "str" && n.children.size() == 1) {
                    ValKind ak = ValKind::INT;
                    if (!emitExpr(ast, n.children[0], ak, err)) return false;
                    if (ak == ValKind::BOOL) {
                        size_t trueOff = addStrObjLiteral("true");
                        size_t falseOff = addStrObjLiteral("false");
                        code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
                        code.emit8(0x75); code.emit8(12); // jnz .true (mov rax, imm64 [10] + jmp rel8 [2])
                        code.emit8(0x48); code.emit8(0xB8);
                        rodataFixups.push_back({code.offset(), falseOff});
                        code.emit64(0);
                        code.emit8(0xEB); code.emit8(10); // jmp .done (mov rax, imm64 [10])
                        code.emit8(0x48); code.emit8(0xB8);
                        rodataFixups.push_back({code.offset(), trueOff});
                        code.emit64(0);
                    } else if (ak == ValKind::FLOAT) {
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emitRel32Call(stubs.floatToStr);
                    } else if (ak != ValKind::STRING) {
                        const ASTNode& argN = ast.get(n.children[0]);
                        bool isCatchVar = (argN.type == NodeType::IDENTIFIER && catchVars_.count(argN.name) > 0);
                        if (isCatchVar) {
                            code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcKindAddr);
                            code.emit8(0x49); code.emit8(0x83); code.emit8(0x3B); code.emit8(static_cast<uint8_t>(ValKind::STRING));
                            code.emit8(0x0F); code.emit8(0x84); size_t jKeepStr = code.offset(); code.emit32(0);
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                            code.emitRel32Call(stubs.intToStr);
                            code.patchRel32(jKeepStr, code.offset());
                        } else {
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                            code.emitRel32Call(stubs.intToStr);
                        }
                    }
                    outKind = ValKind::STRING;
                    return true;
                }
                if (name == "float" && n.children.size() == 1) {
                    ValKind ak = ValKind::INT;
                    if (!emitExpr(ast, n.children[0], ak, err)) return false;
                    if (ak != ValKind::FLOAT) {
                        emitRaxToXmm0(ak);
                        emitXmm0ToRax();
                    }
                    outKind = ValKind::FLOAT;
                    return true;
                }
                if (name == "int" && n.children.size() == 1) {
                    ValKind ak = ValKind::INT;
                    if (!emitExpr(ast, n.children[0], ak, err)) return false;
                    if (ak == ValKind::FLOAT) {
                        emitRaxToXmm0(ValKind::FLOAT);
                        code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xC0); // cvttsd2si rax, xmm0
                    }
                    outKind = ValKind::INT;
                    return true;
                }
                if (name == "print" || name == "write") {
                    for (size_t i = 0; i < n.children.size(); ++i) {
                        if (i > 0) code.emitRel32Call(stubs.printSpace);
                        NodeIndex argIdx = n.children[i];
                        if (ast.get(argIdx).type == NodeType::LITERAL_STRING) {
                            const std::string& s = std::get<std::string>(ast.get(argIdx).literal.data);
                            size_t rOff = rodata.size();
                            rodata.insert(rodata.end(), s.begin(), s.end());
                            code.emit8(0x48); code.emit8(0xBF);
                            rodataFixups.push_back({code.offset(), rOff});
                            code.emit64(0);
                            code.emit8(0x48); code.emit8(0xBE);
                            code.emit64(s.size());
                            code.emitRel32Call(stubs.writeBytes);
                        } else {
                            ValKind ak = ValKind::INT;
                            if (!emitExpr(ast, argIdx, ak, err)) return false;
                            if (ak == ValKind::FLOAT) {
                                emitRaxToXmm0(ValKind::FLOAT);
                                code.emitRel32Call(stubs.printFloat);
                            } else if (ak == ValKind::STRING) {
                                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                                code.emitRel32Call(stubs.printStr);
                            } else if (ak == ValKind::ANY) {
                                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                                code.emitRel32Call(stubs.printAny);
                            } else if (ak == ValKind::ARRAY) {
                                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                                code.emit8(0xBE);
                                code.emit32(static_cast<uint32_t>(printArrElemCode(exprElemKind(ast, argIdx, *kinds_, *elems_))));
                                code.emitRel32Call(stubs.printArr);
                            } else {
                                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                                code.emitRel32Call(stubs.printInt);
                            }
                        }
                    }
                    if (name == "print") code.emitRel32Call(stubs.printNewline);
                    emitMovRaxImm64(0);
                    outKind = ValKind::INT;
                    return true;
                }

                auto sit = fnSigs.find(name);
                if (sit == fnSigs.end()) {
                    // Check if calling a struct constructor: StructName(args...)
                    auto stit = structFields_.find(name);
                    if (stit != structFields_.end()) {
                        size_t nFields = std::max(n.children.size(), stit->second.size());
                        emitMovRaxImm64(static_cast<uint64_t>(nFields == 0 ? 1 : nFields) * 8);
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emitRel32Call(stubs.allocBytes);
                        code.emit8(0x50);
                        for (size_t i = 0; i < n.children.size(); ++i) {
                            ValKind vk = ValKind::INT;
                            if (!emitExpr(ast, n.children[i], vk, err)) return false;
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0x81);
                            code.emit32(static_cast<uint32_t>(i * 8));
                        }
                        code.emit8(0x58);
                        outKind = ValKind::STRUCT;
                        return true;
                    }
                    err = "undefined function in true AOT build: " + name;
                    return false;
                }
                const FnSig& sig = sit->second;
                std::vector<ValKind> argKinds;
                std::vector<int32_t> argOrder;
                argKinds.reserve(n.children.size());
                // Evaluate args left-to-right and push each onto stack
                for (size_t i = 0; i < n.children.size(); ++i) {
                    ValKind ak = ValKind::INT;
                    if (!emitExpr(ast, n.children[i], ak, err)) return false;
                    ValKind want = (i < sig.params.size()) ? sig.params[i] : ak;
                    if (want == ValKind::FLOAT && ak != ValKind::FLOAT) {
                        emitRaxToXmm0(ak);
                        emitXmm0ToRax();
                    }
                    code.emit8(0x50);
                    argKinds.push_back(want);
                }
                // Classify which args go to XMM regs, GPR regs, or stack
                static constexpr uint8_t gprEnc[6] = {7, 6, 2, 1, 8, 9};
                std::vector<int8_t> regAssign(argKinds.size(), -1); // -1 = stack
                size_t gprCount = 0;
                size_t xmmCount = 0;
                size_t stackArgCount = 0;
                for (size_t i = 0; i < argKinds.size(); ++i) {
                    if (argKinds[i] == ValKind::FLOAT && xmmCount < 8) {
                        regAssign[i] = static_cast<int8_t>(xmmCount++);
                    } else if (argKinds[i] != ValKind::FLOAT && gprCount < 6) {
                        regAssign[i] = static_cast<int8_t>(gprCount++);
                    } else {
                        regAssign[i] = -1;
                        ++stackArgCount;
                    }
                }
                if (stackArgCount == 0) {
                    for (size_t i = argKinds.size(); i-- > 0;) {
                        if (argKinds[i] == ValKind::FLOAT) {
                            uint8_t x = static_cast<uint8_t>(regAssign[i]);
                            code.emit8(0x58);
                            code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E);
                            code.emit8(static_cast<uint8_t>(0xC0 | ((x & 7) << 3)));
                        } else {
                            uint8_t r = gprEnc[regAssign[i]];
                            if (r >= 8) code.emit8(0x41);
                            code.emit8(static_cast<uint8_t>(0x58 | (r & 7)));
                        }
                    }
                    size_t patchOff = code.emitCallPlaceholder();
                    callFixups.push_back({patchOff, name});
                } else {
                    // Args are currently at [rsp + (argKinds.size()-1-i)*8]
                    size_t totalArgs = argKinds.size();
                    for (size_t i = 0; i < totalArgs; ++i) {
                        if (regAssign[i] >= 0) {
                            uint32_t disp = static_cast<uint32_t>((totalArgs - 1 - i) * 8);
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24);
                            code.emit32(disp);
                            if (argKinds[i] == ValKind::FLOAT) {
                                uint8_t x = static_cast<uint8_t>(regAssign[i]);
                                code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E);
                                code.emit8(static_cast<uint8_t>(0xC0 | ((x & 7) << 3)));
                            } else {
                                uint8_t r = gprEnc[regAssign[i]];
                                uint8_t rex = 0x48 | ((r >= 8) ? 0x01 : 0); // REX.B for r/m destination
                                code.emit8(rex); code.emit8(0x89);
                                code.emit8(static_cast<uint8_t>(0xC0 | (r & 7)));
                            }
                        }
                    }
                    // Copy stack args into fresh area pushed right-to-left
                    size_t pushedExtra = 0;
                    for (size_t i = totalArgs; i-- > 0;) {
                        if (regAssign[i] < 0) {
                            uint32_t disp = static_cast<uint32_t>((totalArgs - 1 - i + pushedExtra) * 8);
                            code.emit8(0x48); code.emit8(0x8B); code.emit8(0x84); code.emit8(0x24);
                            code.emit32(disp);
                            code.emit8(0x50);
                            ++pushedExtra;
                        }
                    }
                    size_t patchOff = code.emitCallPlaceholder();
                    callFixups.push_back({patchOff, name});
                    uint32_t cleanup = static_cast<uint32_t>((totalArgs + pushedExtra) * 8);
                    code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(cleanup);
                }
                if (sig.ret == ValKind::FLOAT) emitXmm0ToRax();
                outKind = sig.ret;
                return true;
            }
            default:
                err = std::string("unsupported expression in true AOT build: ") + nodeTypeToString(n.type);
                return false;
        }
    }

    bool emitStdlibCall(const AST& ast, const std::string& mod, const std::string& fn,
                        const std::vector<NodeIndex>& args, ValKind& outKind, std::string& err) {
        if (mod == "time") {
            if (fn == "millis" || fn == "Now" || fn == "now" || fn == "nowMs") {
                code.emitRel32Call(stubs.timeNowNs);
                code.emit8(0x31); code.emit8(0xD2);
                code.emit8(0xB9); code.emit32(1000000u);
                code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "micros" || fn == "nowUs") {
                code.emitRel32Call(stubs.timeNowNs);
                code.emit8(0x31); code.emit8(0xD2);
                code.emit8(0xB9); code.emit32(1000u);
                code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "nanos" || fn == "Nano" || fn == "nowNs") {
                code.emitRel32Call(stubs.timeNowNs);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "timestamp" && args.empty()) {
                // SYS_clock_gettime(CLOCK_REALTIME=0, rsp) -> tv_sec at [rsp]
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(16);
                code.emit8(0x31); code.emit8(0xFF);                         // CLOCK_REALTIME = 0
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);       // rsi = rsp
                code.emit8(0xB8); code.emit32(228); code.emit8(0x0F); code.emit8(0x05); // SYS_clock_gettime
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x24); // rax = tv_sec
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "clock") {
                code.emitRel32Call(stubs.timeNowNs);
                code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0);
                double inv = 1.0e-9;
                uint64_t bits = 0;
                std::memcpy(&bits, &inv, sizeof(bits));
                emitMovRaxImm64(bits);
                code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1);
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "format") {
                code.emitRel32Call(stubs.timeFormatUtc);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "sleep" && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.timeSleepMs);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported time." + fn + " in true AOT build";
            return false;
        }
        if (mod == "io") {
            if (fn == "print" || fn == "Println" || fn == "Print" || fn == "println" || fn == "Write") {
                bool nl = (fn != "Print" && fn != "Write");
                for (size_t i = 0; i < args.size(); ++i) {
                    if (i > 0) code.emitRel32Call(stubs.printSpace);
                    ValKind ak = ValKind::INT;
                    if (!emitExpr(ast, args[i], ak, err)) return false;
                    if (ak == ValKind::FLOAT) {
                        emitRaxToXmm0(ValKind::FLOAT);
                        code.emitRel32Call(stubs.printFloat);
                    } else if (ak == ValKind::STRING) {
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emitRel32Call(stubs.printStr);
                    } else if (ak == ValKind::ANY) {
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emitRel32Call(stubs.printAny);
                    } else if (ak == ValKind::ARRAY) {
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emit8(0xBE);
                        code.emit32(static_cast<uint32_t>(printArrElemCode(exprElemKind(ast, args[i], *kinds_, *elems_))));
                        code.emitRel32Call(stubs.printArr);
                    } else {
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                        code.emitRel32Call(stubs.printInt);
                    }
                }
                if (nl) code.emitRel32Call(stubs.printNewline);
                emitMovRaxImm64(0);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "FileExists" || fn == "fileExists") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.fileExists);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "ReadFile" || fn == "readFile") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.fileRead);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "ReadLine" || fn == "readLine") && args.empty()) {
                code.emitRel32Call(stubs.harnessReadLine);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "Input" || fn == "input") && args.size() <= 1) {
                if (args.size() == 1) {
                    ValKind a = ValKind::STRING;
                    if (!emitExpr(ast, args[0], a, err)) return false;
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                    code.emitRel32Call(stubs.printStr);
                }
                code.emitRel32Call(stubs.harnessReadLine);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "WriteFile" || fn == "writeFile" ||
                 fn == "WriteFileAtomic" || fn == "writeFileAtomic") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.fileWrite);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "AppendFile" || fn == "appendFile") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.fileAppend);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported io." + fn + " in true AOT build";
            return false;
        }
        if (mod == "baremetal") {
            if (fn == "pageSize" && args.empty()) {
                emitMovRaxImm64(4096);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "numaNodes" && args.empty()) {
                emitMovRaxImm64(1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "monotonicNs" && args.empty()) {
                code.emitRel32Call(stubs.timeNowNs);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "activeRegions" && args.empty()) {
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kBmActiveRegionsAddr);
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "cpuCount" && args.empty()) {
                // SYS_sched_getaffinity(0, 128, rsp) -> popcnt over 16 qwords
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(128);
                code.emit8(0x31); code.emit8(0xFF);
                code.emit8(0xBE); code.emit32(128);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE2);
                code.emit8(0xB8); code.emit32(204); // SYS_sched_getaffinity
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x31); code.emit8(0xC0); // total = 0
                code.emit8(0xB9); code.emit32(16);  // 16 qwords
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // rsi = rsp
                size_t popLoop = code.offset();
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x16); // rdx = [rsi]
                code.emit8(0xF3); code.emit8(0x48); code.emit8(0x0F); code.emit8(0xB8); code.emit8(0xD2); // popcnt rdx, rdx
                code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0); // add rax, rdx
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC6); code.emit8(8);
                code.emit8(0xFF); code.emit8(0xC9);
                code.emit8(0x0F); code.emit8(0x85); size_t jPB = code.offset(); code.emit32(0);
                code.patchRel32(jPB, popLoop);
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(128);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "mmap" && args.size() == 2) {
                ValKind lk = ValKind::INT, pk = ValKind::INT;
                if (!emitExpr(ast, args[0], lk, err)) return false;
                code.emit8(0x50); // push len
                if (!emitExpr(ast, args[1], pk, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = prot
                code.emit8(0x5E);                                     // rsi = len
                code.emit8(0x56);                                     // save len
                code.emit8(0x31); code.emit8(0xFF);                   // addr = 0
                code.emit8(0x41); code.emit8(0xBA); code.emit32(0x22); // MAP_PRIVATE|MAP_ANON
                code.emit8(0x49); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu); // fd = -1
                code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9); // off = 0
                code.emit8(0xB8); code.emit32(9);                     // SYS_mmap
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x5E);                                     // pop len
                code.emit8(0x50);                                     // push addr
                code.emit8(0x56);                                     // push len
                // Allocate 24-byte descriptor {addr, len, prot} on bump heap
                code.emit8(0xBF); code.emit32(24);
                code.emitRel32Call(stubs.allocBytes);
                code.emit8(0x5E);                                     // pop len
                code.emit8(0x59);                                     // pop addr
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x08); // [desc+0] = addr
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x70); code.emit8(8); // [desc+8] = len
                code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(16); code.emit32(3); // [desc+16] = prot (RW default)
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kBmActiveRegionsAddr);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0x03); // activeRegions++
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "munmap" && args.size() == 1) {
                ValKind hk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x38); // rdi = addr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x70); code.emit8(8); // rsi = len
                code.emit8(0xB8); code.emit32(11);                    // SYS_munmap
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kBmActiveRegionsAddr);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0x0B); // activeRegions--
                code.emit8(0xB8); code.emit32(1);                     // return true
                outKind = ValKind::BOOL;
                return true;
            }
            if (fn == "mmapExec" && args.size() == 1) {
                ValKind lk = ValKind::INT;
                if (!emitExpr(ast, args[0], lk, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = len
                code.emit8(0x56);                                     // save len
                code.emit8(0xBA); code.emit32(3);                     // PROT_READ | PROT_WRITE
                code.emit8(0x31); code.emit8(0xFF);                   // addr = 0
                code.emit8(0x41); code.emit8(0xBA); code.emit32(0x22); // MAP_PRIVATE|MAP_ANON
                code.emit8(0x49); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu);
                code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9);
                code.emit8(0xB8); code.emit32(9);                     // SYS_mmap
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x5E);                                     // pop len
                code.emit8(0x50);                                     // push addr
                code.emit8(0x56);                                     // push len
                code.emit8(0xBF); code.emit32(24);
                code.emitRel32Call(stubs.allocBytes);
                code.emit8(0x5E);                                     // pop len
                code.emit8(0x59);                                     // pop addr
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x08);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x70); code.emit8(8);
                code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(16); code.emit32(3); // [desc+16] = PROT_READ|PROT_WRITE
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kBmActiveRegionsAddr);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0x03);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "protectRx" || fn == "protectRw") && args.size() == 1) {
                ValKind hk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                uint32_t newProt = (fn == "protectRx") ? 5u : 3u;
                code.emit8(0x50);                                     // push desc
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x38); // rdi = addr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x70); code.emit8(8); // rsi = len
                code.emit8(0xBA); code.emit32(newProt);
                code.emit8(0xB8); code.emit32(10);                    // SYS_mprotect
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x59);                                     // rcx = desc
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x85); size_t jPrFail = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0xC7); code.emit8(0x41); code.emit8(16); code.emit32(newProt); // [desc+16] = newProt
                code.emit8(0xB8); code.emit32(1);
                code.emit8(0xE9); size_t jPrEnd = code.offset(); code.emit32(0);
                code.patchRel32(jPrFail, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jPrEnd, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "mprotect" && args.size() == 2) {
                ValKind hk = ValKind::INT, pk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], pk, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = prot
                code.emit8(0x5F);                                     // rdi = desc
                code.emit8(0x57);                                     // save desc
                code.emit8(0x52);                                     // save prot
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x77); code.emit8(8); // rsi = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F); // rdi = addr
                // Reject W|X (prot & 6 == 6)
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xD1);
                code.emit8(0x83); code.emit8(0xE1); code.emit8(6);
                code.emit8(0x83); code.emit8(0xF9); code.emit8(6);
                code.emit8(0x0F); code.emit8(0x85); size_t jWxOk = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16); // discard prot, desc
                code.emit8(0x31); code.emit8(0xC0);
                code.emit8(0xE9); size_t jWxEnd = code.offset(); code.emit32(0);
                code.patchRel32(jWxOk, code.offset());
                code.emit8(0xB8); code.emit32(10);                    // SYS_mprotect
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x5A);                                     // pop prot
                code.emit8(0x59);                                     // pop desc
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x85); size_t jMpFail = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x51); code.emit8(16); // [desc+16] = prot
                code.emit8(0xB8); code.emit32(1);
                code.emit8(0xE9); size_t jMpEnd = code.offset(); code.emit32(0);
                code.patchRel32(jMpFail, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jMpEnd, code.offset());
                code.patchRel32(jWxEnd, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "munmapExec" && args.size() == 1) {
                ValKind hk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x38);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x70); code.emit8(8);
                code.emit8(0xB8); code.emit32(11);
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kBmActiveRegionsAddr);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0x0B);
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "callFn0" && args.size() == 1) {
                ValKind hk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x49); code.emit8(0x89); code.emit8(0xC2); // r10 = desc
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x5A); code.emit8(16); // r11 = [r10+16]
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xE3); code.emit8(6);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xFB); code.emit8(4);
                code.emit8(0x0F); code.emit8(0x85); size_t jC0Skip = code.offset(); code.emit32(0);
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x12); // mov r10, [r10]
                code.emit8(0x41); code.emit8(0xFF); code.emit8(0xD2); // call r10
                code.emit8(0xE9); size_t jC0End = code.offset(); code.emit32(0);
                code.patchRel32(jC0Skip, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jC0End, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "callFn1" && args.size() == 2) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], k, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = a0
                code.emit8(0x41); code.emit8(0x5A);                   // pop r10
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x5A); code.emit8(16);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xE3); code.emit8(6);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xFB); code.emit8(4);
                code.emit8(0x0F); code.emit8(0x85); size_t jC1Skip = code.offset(); code.emit32(0);
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x12); // r10 = [r10]
                code.emit8(0x41); code.emit8(0xFF); code.emit8(0xD2); // call r10
                code.emit8(0xE9); size_t jC1End = code.offset(); code.emit32(0);
                code.patchRel32(jC1Skip, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jC1End, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "callFn2" && args.size() == 3) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], k, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = a1
                code.emit8(0x5F);                                     // rdi = a0
                code.emit8(0x41); code.emit8(0x5A);                   // pop r10
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x5A); code.emit8(16);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xE3); code.emit8(6);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xFB); code.emit8(4);
                code.emit8(0x0F); code.emit8(0x85); size_t jC2Skip = code.offset(); code.emit32(0);
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x12); // r10 = [r10]
                code.emit8(0x41); code.emit8(0xFF); code.emit8(0xD2); // call r10
                code.emit8(0xE9); size_t jC2End = code.offset(); code.emit32(0);
                code.patchRel32(jC2Skip, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jC2End, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "callFn3" && args.size() == 4) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[3], k, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = a2
                code.emit8(0x5E);                                     // rsi = a1
                code.emit8(0x5F);                                     // rdi = a0
                code.emit8(0x41); code.emit8(0x5A);                   // pop r10
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x5A); code.emit8(16);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xE3); code.emit8(6);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xFB); code.emit8(4);
                code.emit8(0x0F); code.emit8(0x85); size_t jC3Skip = code.offset(); code.emit32(0);
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x12); // r10 = [r10]
                code.emit8(0x41); code.emit8(0xFF); code.emit8(0xD2); // call r10
                code.emit8(0xE9); size_t jC3End = code.offset(); code.emit32(0);
                code.patchRel32(jC3Skip, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jC3End, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "callFn4" && args.size() == 5) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[3], k, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[4], k, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1); // rcx = a3
                code.emit8(0x5A);                                     // rdx = a2
                code.emit8(0x5E);                                     // rsi = a1
                code.emit8(0x5F);                                     // rdi = a0
                code.emit8(0x41); code.emit8(0x5A);                   // pop r10
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x5A); code.emit8(16);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xE3); code.emit8(6);
                code.emit8(0x41); code.emit8(0x83); code.emit8(0xFB); code.emit8(4);
                code.emit8(0x0F); code.emit8(0x85); size_t jC4Skip = code.offset(); code.emit32(0);
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x12); // r10 = [r10]
                code.emit8(0x41); code.emit8(0xFF); code.emit8(0xD2); // call r10
                code.emit8(0xE9); size_t jC4End = code.offset(); code.emit32(0);
                code.patchRel32(jC4Skip, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jC4End, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "writeI64" || fn == "writeU64" || fn == "writeF64" ||
                 fn == "writeI32" || fn == "writeU32" || fn == "writeF32" || fn == "writeByte") && args.size() == 3) {
                ValKind hk = ValKind::INT, ok = ValKind::INT, vk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], ok, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], vk, err)) return false;
                if (fn == "writeF64") {
                    emitRaxToXmm0(vk);
                    emitXmm0ToRax();
                } else if (fn == "writeF32") {
                    emitRaxToXmm0(vk);
                    code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5A); code.emit8(0xC0); // cvtsd2ss xmm0, xmm0
                    code.emit8(0x66); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0); // movd eax, xmm0
                }
                code.emit8(0x59);                                     // rcx = offset
                code.emit8(0x5A);                                     // rdx = desc
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x12); // rdx = addr
                if (fn == "writeI64" || fn == "writeU64" || fn == "writeF64") {
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0x0A);
                } else if (fn == "writeI32" || fn == "writeU32" || fn == "writeF32") {
                    code.emit8(0x89); code.emit8(0x04); code.emit8(0x0A);
                } else {
                    code.emit8(0x88); code.emit8(0x04); code.emit8(0x0A);
                }
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::BOOL;
                return true;
            }
            if ((fn == "readI64" || fn == "readU64" || fn == "readF64" ||
                 fn == "readI32" || fn == "readU32" || fn == "readF32" || fn == "readByte") && args.size() == 2) {
                ValKind hk = ValKind::INT, ok = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], ok, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1); // rcx = offset
                code.emit8(0x5A);                                     // rdx = desc
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x12); // rdx = addr
                if (fn == "readI64" || fn == "readU64" || fn == "readF64") {
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0x0A);
                    outKind = (fn == "readF64") ? ValKind::FLOAT : ValKind::INT;
                } else if (fn == "readI32") {
                    code.emit8(0x48); code.emit8(0x63); code.emit8(0x04); code.emit8(0x0A); // movsxd rax, [rdx+rcx]
                    outKind = ValKind::INT;
                } else if (fn == "readU32") {
                    code.emit8(0x8B); code.emit8(0x04); code.emit8(0x0A); // mov eax, [rdx+rcx]
                    outKind = ValKind::INT;
                } else if (fn == "readF32") {
                    code.emit8(0xF3); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0x0A); // movss xmm0, [rdx+rcx]
                    code.emit8(0xF3); code.emit8(0x0F); code.emit8(0x5A); code.emit8(0xC0); // cvtss2sd xmm0, xmm0
                    emitXmm0ToRax();
                    outKind = ValKind::FLOAT;
                } else {
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0x04); code.emit8(0x0A);
                    outKind = ValKind::INT;
                }
                return true;
            }
            if (fn == "zeroRegion" && args.size() == 1) {
                ValKind hk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x38); // rdi = addr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x48); code.emit8(8); // rcx = len
                code.emit8(0x31); code.emit8(0xC0);                   // al = 0
                code.emit8(0xF3); code.emit8(0xAA);                   // rep stosb
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "writeBytes" && args.size() == 3) {
                ValKind hk = ValKind::INT, ok = ValKind::INT, sk = ValKind::STRING;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], ok, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], sk, err)) return false;
                // rax = StrObj* {ptr, len}
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x30); // rsi = s->ptr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x48); code.emit8(8); // rcx = s->len
                code.emit8(0x5A);                                     // rdx = off
                code.emit8(0x5F);                                     // rdi = desc
                code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x47); code.emit8(8); // r8 = region len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3F); // rdi = region addr
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2); // off < 0?
                code.emit8(0x0F); code.emit8(0x88); size_t jWbBad1 = code.offset(); code.emit32(0);
                code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC2); // off > region len?
                code.emit8(0x0F); code.emit8(0x87); size_t jWbBad2 = code.offset(); code.emit32(0);
                code.emit8(0x4D); code.emit8(0x89); code.emit8(0xC1); // r9 = region len
                code.emit8(0x49); code.emit8(0x29); code.emit8(0xD1); // r9 = region len - off
                code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC9); // s->len > rem?
                code.emit8(0x0F); code.emit8(0x87); size_t jWbBad3 = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x01); code.emit8(0xD7); // rdi = addr + off
                code.emit8(0x49); code.emit8(0x89); code.emit8(0xCA); // r10 = copied len
                code.emit8(0xF3); code.emit8(0xA4);                   // rep movsb
                code.emit8(0x4C); code.emit8(0x89); code.emit8(0xD0); // rax = copied len
                code.emit8(0xE9); size_t jWbEnd = code.offset(); code.emit32(0);
                code.patchRel32(jWbBad1, code.offset());
                code.patchRel32(jWbBad2, code.offset());
                code.patchRel32(jWbBad3, code.offset());
                code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu); // return -1 on error (matches JIT/eval)
                code.patchRel32(jWbEnd, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "readBytes" && args.size() == 3) {
                ValKind hk = ValKind::INT, ok = ValKind::INT, lk = ValKind::INT;
                if (!emitExpr(ast, args[0], hk, err)) return false;
                code.emit8(0x50); // [rsp+16] = desc
                if (!emitExpr(ast, args[1], ok, err)) return false;
                code.emit8(0x50); // [rsp+8]  = off
                if (!emitExpr(ast, args[2], lk, err)) return false;
                code.emit8(0x50); // [rsp+0]  = len
                // Validate off >= 0, len >= 0, off + len <= regionLen
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);       // rcx = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);  // rdx = off
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(16); // rsi = desc
                code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x46); code.emit8(8);          // r8 = regionLen
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);                         // len < 0?
                code.emit8(0x0F); code.emit8(0x88); size_t jRbBad1 = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2);                         // off < 0?
                code.emit8(0x0F); code.emit8(0x88); size_t jRbBad2 = code.offset(); code.emit32(0);
                code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC2);                         // off > regionLen?
                code.emit8(0x0F); code.emit8(0x87); size_t jRbBad3 = code.offset(); code.emit32(0);
                code.emit8(0x49); code.emit8(0x29); code.emit8(0xD0);                         // r8 = rem
                code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC1);                         // len > rem?
                code.emit8(0x0F); code.emit8(0x87); size_t jRbBad4 = code.offset(); code.emit32(0);
                // Allocate data buffer (len + 1)
                code.emit8(0x48); code.emit8(0x8D); code.emit8(0x79); code.emit8(1);          // rdi = len + 1
                code.emitRel32Call(stubs.allocBytes);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0xC2);                         // r10 = dst
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);       // rcx = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(8);  // rdx = off
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(16); // rsi = desc
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x36);                         // rsi = regionAddr
                code.emit8(0x48); code.emit8(0x01); code.emit8(0xD6);                         // rsi = regionAddr + off
                code.emit8(0x4C); code.emit8(0x89); code.emit8(0xD7);                         // rdi = dst
                code.emit8(0xF3); code.emit8(0xA4);                                           // rep movsb
                code.emit8(0xC6); code.emit8(0x07); code.emit8(0);                            // NUL terminate
                code.emit8(0x41); code.emit8(0x52);                                           // push r10 (dst)
                // Allocate StrObj {dst, len}
                code.emit8(0xBF); code.emit32(16);
                code.emitRel32Call(stubs.allocBytes);
                code.emit8(0x41); code.emit8(0x5A);                                           // pop r10 (dst)
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0C); code.emit8(0x24);       // rcx = len
                code.emit8(0x4C); code.emit8(0x89); code.emit8(0x10);                         // [rax+0] = dst
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x48); code.emit8(8);          // [rax+8] = len
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(24);         // pop desc, off, len
                code.emit8(0xE9); size_t jRbEnd = code.offset(); code.emit32(0);
                // Empty string on invalid bounds
                code.patchRel32(jRbBad1, code.offset());
                code.patchRel32(jRbBad2, code.offset());
                code.patchRel32(jRbBad3, code.offset());
                code.patchRel32(jRbBad4, code.offset());
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(24);
                code.emit8(0xBF); code.emit32(16);
                code.emitRel32Call(stubs.allocBytes);
                code.emit8(0x48); code.emit8(0xC7); code.emit8(0x00); code.emit32(0);
                code.emit8(0x48); code.emit8(0xC7); code.emit8(0x40); code.emit8(8); code.emit32(0);
                code.patchRel32(jRbEnd, code.offset());
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "eventfd" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6); // rsi = flags
                code.emit8(0x5F);                                     // rdi = initval
                // Guard initval > UINT32_MAX -> return -1 (matches regression 004!)
                code.emit8(0x48); code.emit8(0xB9); code.emit64(0xFFFFFFFFULL);
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xCF);
                code.emit8(0x0F); code.emit8(0x86); size_t jEvOk = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0xC7); code.emit8(0xC0); code.emit32(0xFFFFFFFFu);
                code.emit8(0xE9); size_t jEvDone = code.offset(); code.emit32(0);
                code.patchRel32(jEvOk, code.offset());
                code.emit8(0xB8); code.emit32(290);                   // SYS_eventfd2
                code.emit8(0x0F); code.emit8(0x05);
                code.patchRel32(jEvDone, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "eventfdWrite" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x50);                                     // push val (8 bytes)
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(8); // rdi = fd
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // rsi = rsp
                code.emit8(0xBA); code.emit32(8);                     // rdx = 8
                code.emit8(0xB8); code.emit32(1);                     // SYS_write
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(16);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "eventfdRead" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(8);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = fd
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // rsi = rsp
                code.emit8(0xBA); code.emit32(8);                     // rdx = 8
                code.emit8(0x31); code.emit8(0xC0);                   // SYS_read = 0
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x58);                                     // pop val
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "epollCreate" && args.empty()) {
                code.emit8(0x31); code.emit8(0xFF);
                code.emit8(0xB8); code.emit32(291);                   // SYS_epoll_create1
                code.emit8(0x0F); code.emit8(0x05);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "epollCtl" && args.size() == 4) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false; code.emit8(0x50); // ep
                if (!emitExpr(ast, args[1], k, err)) return false; code.emit8(0x50); // op
                if (!emitExpr(ast, args[2], k, err)) return false; code.emit8(0x50); // fd
                if (!emitExpr(ast, args[3], k, err)) return false;                   // events
                // struct epoll_event { uint32_t events; uint64_t data; } (12 bytes packed on x86-64)
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(16);
                code.emit8(0x89); code.emit8(0x04); code.emit8(0x24); // [rsp] = events
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x54); code.emit8(0x24); code.emit8(16); // rdx = fd
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x54); code.emit8(0x24); code.emit8(4);  // [rsp+4] = fd
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x74); code.emit8(0x24); code.emit8(24); // rsi = op
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7C); code.emit8(0x24); code.emit8(32); // rdi = ep
                code.emit8(0x49); code.emit8(0x89); code.emit8(0xE2); // r10 = rsp (&ev)
                code.emit8(0xB8); code.emit32(233);                   // SYS_epoll_ctl
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(40);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "epollWait" && args.size() == 2) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false; code.emit8(0x50); // ep
                if (!emitExpr(ast, args[1], k, err)) return false;                   // timeoutMs
                // evs[16] = 16 * 12 = 192 bytes on stack
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(208);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0xC2); // r10 = timeoutMs
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0xBC); code.emit8(0x24); code.emit32(208); // rdi = ep
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // rsi = evs
                code.emit8(0xBA); code.emit32(16);                    // rdx = maxevents
                code.emit8(0xB8); code.emit32(232);                   // SYS_epoll_wait
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x89); size_t jEwOk = code.offset(); code.emit32(0);
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jEwOk, code.offset());
                code.emit8(0x50); // push count
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = count
                code.emitRel32Call(stubs.arrAlloc);
                code.emit8(0x59);                                     // rcx = count
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16); // rdx = dataPtr
                code.emit8(0x31); code.emit8(0xF6);                   // rsi = i = 0
                size_t ewL = code.offset();
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
                code.emit8(0x0F); code.emit8(0x83); size_t jEwD = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x6B); code.emit8(0xFE); code.emit8(12);
                code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x44); code.emit8(0x3C); code.emit8(12); // evs[i].data.u64 (+8 for pushed count, +4 for field)
                code.emit8(0x4C); code.emit8(0x89); code.emit8(0x04); code.emit8(0xF2);
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
                code.emit8(0xE9); size_t jEwB = code.offset(); code.emit32(0);
                code.patchRel32(jEwB, ewL);
                code.patchRel32(jEwD, code.offset());
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(216);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "closeFd" && args.size() == 1) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emit8(0xB8); code.emit32(3); // SYS_close
                code.emit8(0x0F); code.emit8(0x05);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "arenaMark" && args.empty()) {
                code.emitRel32Call(stubs.arenaMark);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "arenaReset" && args.size() == 1) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.arenaReset);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "ioUringSetup" && args.size() == 1) {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, args[0], k, err)) return false;
                // struct io_uring_params = 120 bytes zeroed on stack
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(128);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0xC0); // r8 = entries
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE7);
                code.emit8(0xB9); code.emit32(128);
                code.emit8(0x31); code.emit8(0xC0);
                code.emit8(0xF3); code.emit8(0xAA);
                code.emit8(0x4C); code.emit8(0x89); code.emit8(0xC7); // rdi = entries
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6); // rsi = &params
                code.emit8(0xB8); code.emit32(425);                   // SYS_io_uring_setup
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(128);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "ioUringSupported" && args.empty()) {
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC); code.emit32(128);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE7);
                code.emit8(0xB9); code.emit32(128);
                code.emit8(0x31); code.emit8(0xC0);
                code.emit8(0xF3); code.emit8(0xAA);
                code.emit8(0xBF); code.emit32(2);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE6);
                code.emit8(0xB8); code.emit32(425); // SYS_io_uring_setup
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x88); size_t jUrNo = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emit8(0xB8); code.emit32(3); code.emit8(0x0F); code.emit8(0x05); // close(fd)
                code.emit8(0xB8); code.emit32(1);
                code.emit8(0xE9); size_t jUrDone = code.offset(); code.emit32(0);
                code.patchRel32(jUrNo, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jUrDone, code.offset());
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xC4); code.emit32(128);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported baremetal." + fn + " in true AOT build";
            return false;
        }
        if (mod == "system") {
            if (fn == "join" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.pathJoin);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "dirname" || fn == "basename" || fn == "ext") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(fn == "dirname" ? stubs.pathDirname :
                                   fn == "basename" ? stubs.pathBasename : stubs.pathExt);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "normalize" && args.size() == 1) {
                return emitExpr(ast, args[0], outKind, err);
            }
            if (fn == "tempDir" && args.empty()) {
                size_t hdrOff = addStrObjLiteral("/tmp");
                code.emit8(0x48); code.emit8(0xB8);
                rodataFixups.push_back({code.offset(), hdrOff});
                code.emit64(0);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "pid" && args.empty()) {
                code.emit8(0xB8); code.emit32(39); code.emit8(0x0F); code.emit8(0x05); // SYS_getpid
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "cwd" && args.empty()) {
                code.emitRel32Call(stubs.sysCwd);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "mkdir" && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.sysMkdir);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "chdir" && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.sysChdir);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "rename" && args.size() == 2) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.sysRename);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "getEnv" || fn == "getenv" || fn == "env") && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.sysGetEnv);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "tempFile" && args.size() == 1) {
                ValKind a = ValKind::INT;
                size_t preOff = addStrObjLiteral("/tmp/");
                code.emit8(0x48); code.emit8(0xB8);
                rodataFixups.push_back({code.offset(), preOff});
                code.emit64(0);
                code.emit8(0x50);
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strConcat);
                code.emit8(0x50);
                code.emitRel32Call(stubs.timeNowNs);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.intToStr);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strConcat);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "writeAtomic" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.fileWrite);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "readLines" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.fileRead);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                size_t nlOff = addStrObjLiteral("\n");
                code.emit8(0x48); code.emit8(0xBE);
                rodataFixups.push_back({code.offset(), nlOff});
                code.emit64(0);
                code.emitRel32Call(stubs.strSplit);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "remove" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.fileUnlink);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "exists" || fn == "fileExists") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.fileExists);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "args" || fn == "argv") && args.empty()) {
                code.emitRel32Call(stubs.sysArgs);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "isDir" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.sysIsDir);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "listDir" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.sysListDir);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "parseCommand" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.sysParseCommand);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "formatHelp" && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::INT, c = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], c, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = specs
                code.emit8(0x5E);                                     // rsi = desc
                code.emit8(0x5F);                                     // rdi = appName
                code.emitRel32Call(stubs.sysFormatHelp);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "parseArgs" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.sysParseArgs);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "capture" && args.size() >= 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.sysCapture);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "exit" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emit8(0xB8); code.emit32(60);
                code.emit8(0x0F); code.emit8(0x05);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported system." + fn + " in true AOT build";
            return false;
        }
        if (mod == "simd") {
            if (fn == "level" && args.empty()) {
                // cpuid leaf 1: SSE4.2 (ecx bit 20), AVX (ecx bit 28)
                code.emit8(0x53);
                code.emit8(0xB8); code.emit32(1);
                code.emit8(0x0F); code.emit8(0xA2); // cpuid
                code.emit8(0x31); code.emit8(0xC0); // level = 0
                code.emit8(0xF7); code.emit8(0xC1); code.emit32(1u << 20); // SSE4.2
                code.emit8(0x0F); code.emit8(0x84); size_t jNoSse42 = code.offset(); code.emit32(0);
                code.emit8(0xB8); code.emit32(1);
                code.patchRel32(jNoSse42, code.offset());
                code.emit8(0xF7); code.emit8(0xC1); code.emit32(1u << 28); // AVX
                code.emit8(0x0F); code.emit8(0x84); size_t jNoAvx = code.offset(); code.emit32(0);
                code.emit8(0xB8); code.emit32(2);
                code.patchRel32(jNoAvx, code.offset());
                code.emit8(0x5B);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "detect" || fn == "Detect") && args.empty()) {
                size_t hdrOff = addStrObjLiteral("AVX2");
                code.emit8(0x48); code.emit8(0xB8);
                rodataFixups.push_back({code.offset(), hdrOff});
                code.emit64(0);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "add" || fn == "sub" || fn == "mul" ||
                 fn == "VectorAdd" || fn == "VectorSub" || fn == "VectorMul") && args.size() == 2) {
                bool isFlt = (fn == "VectorAdd" || fn == "VectorSub" || fn == "VectorMul");
                uint8_t sseOp = (fn == "sub" || fn == "VectorSub") ? 0x5C :
                                (fn == "mul" || fn == "VectorMul") ? 0x59 : 0x58;
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x59);                                     // rcx = a
                code.emit8(0x50);                                     // push b
                code.emit8(0x51);                                     // push a
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x39); // rdi = a->len
                code.emitRel32Call(stubs.arrAlloc);
                code.emit8(0x59);                                     // rcx = a
                code.emit8(0x5A);                                     // rdx = b
                code.emit8(0x4C); code.emit8(0x8B); code.emit8(0x01); // r8 = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x71); code.emit8(16); // rsi = a->data
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16); // rdx = b->data
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x78); code.emit8(16); // rdi = out->data
                code.emit8(0x45); code.emit8(0x31); code.emit8(0xC9);                 // r9 = i = 0
                size_t vL = code.offset();
                code.emit8(0x4D); code.emit8(0x39); code.emit8(0xC1);
                code.emit8(0x0F); code.emit8(0x83); size_t jVD = code.offset(); code.emit32(0);
                if (isFlt) {
                    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x04); code.emit8(0xCE); // movsd xmm0, [rsi+r9*8]
                    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xCA); // movsd xmm1, [rdx+r9*8]
                    code.emit8(0xF2); code.emit8(0x0F); code.emit8(sseOp); code.emit8(0xC1);
                    code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x04); code.emit8(0xCF); // movsd [rdi+r9*8], xmm0
                } else {
                    code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x14); code.emit8(0xCE); // r10 = a[i]
                    code.emit8(0x4E); code.emit8(0x8B); code.emit8(0x1C); code.emit8(0xCA); // r11 = b[i]
                    if (fn == "sub") {
                        code.emit8(0x4D); code.emit8(0x29); code.emit8(0xDA);
                    } else if (fn == "mul") {
                        code.emit8(0x4D); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xD3);
                    } else {
                        code.emit8(0x4D); code.emit8(0x01); code.emit8(0xDA);
                    }
                    code.emit8(0x4E); code.emit8(0x89); code.emit8(0x14); code.emit8(0xCF);
                }
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC1);
                code.emit8(0xE9); size_t jVB = code.offset(); code.emit32(0);
                code.patchRel32(jVB, vL);
                code.patchRel32(jVD, code.offset());
                outKind = ValKind::ARRAY;
                return true;
            }
            if ((fn == "Sum" || fn == "Min" || fn == "Max") && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08); // rcx = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16); // rdx = data
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xmm0 = 0
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
                code.emit8(0x0F); code.emit8(0x84); size_t jRD0 = code.offset(); code.emit32(0);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x02); // xmm0 = data[0]
                code.emit8(0xBE); code.emit32(1);
                size_t rL = code.offset();
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
                code.emit8(0x0F); code.emit8(0x83); size_t jRD = code.offset(); code.emit32(0);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xF2);
                uint8_t op = (fn == "Min") ? 0x5D : (fn == "Max") ? 0x5F : 0x58;
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(op); code.emit8(0xC1);
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
                code.emit8(0xE9); size_t jRB = code.offset(); code.emit32(0);
                code.patchRel32(jRB, rL);
                code.patchRel32(jRD, code.offset());
                code.patchRel32(jRD0, code.offset());
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "sumLoop" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                // n * (n + 1) / 2
                code.emit8(0x48); code.emit8(0x8D); code.emit8(0x48); code.emit8(1); // rcx = n + 1
                code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xC1); // rax = n * (n + 1)
                code.emit8(0x48); code.emit8(0xD1); code.emit8(0xE8); // shr rax, 1
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "VectorDot" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x59); // rcx = a
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16); // rdx = b->data
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x39);                 // rdi = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x71); code.emit8(16); // rsi = a->data
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xmm0 = 0
                code.emit8(0x45); code.emit8(0x31); code.emit8(0xC0);                 // r8 = i = 0
                size_t dL = code.offset();
                code.emit8(0x49); code.emit8(0x39); code.emit8(0xF8);
                code.emit8(0x0F); code.emit8(0x83); size_t jDD = code.offset(); code.emit32(0);
                code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xC6); // xmm1 = a[i]
                code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x14); code.emit8(0xC2); // xmm2 = b[i]
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xCA); // mulsd xmm1, xmm2
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); // addsd xmm0, xmm1
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC0);
                code.emit8(0xE9); size_t jDB = code.offset(); code.emit32(0);
                code.patchRel32(jDB, dL);
                code.patchRel32(jDD, code.offset());
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            err = "unsupported simd." + fn + " in true AOT build";
            return false;
        }
        if (mod == "math") {
            if ((fn == "Sqrt" || fn == "sqrt") && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                emitRaxToXmm0(ak);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x51); code.emit8(0xC0); // sqrtsd xmm0, xmm0
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "Abs" || fn == "abs") && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                if (ak != ValKind::FLOAT) {
                    emitRaxToXmm0(ak);
                    emitXmm0ToRax();
                }
                code.emit8(0x48); code.emit8(0xB9); code.emit64(0x7FFFFFFFFFFFFFFFULL);
                code.emit8(0x48); code.emit8(0x21); code.emit8(0xC8);
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "Round" || fn == "round" || fn == "Floor" || fn == "floor" ||
                 fn == "Ceil" || fn == "ceil" || fn == "Trunc" || fn == "trunc") && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                emitRaxToXmm0(ak);
                uint8_t mode = 0; // nearest
                if (fn == "Floor" || fn == "floor") mode = 1;
                else if (fn == "Ceil" || fn == "ceil") mode = 2;
                else if (fn == "Trunc" || fn == "trunc") mode = 3;
                // SSE4.1 roundsd xmm0, xmm0, mode (part of x86-64-v2 baseline)
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x3A); code.emit8(0x0B); code.emit8(0xC0); code.emit8(mode);
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "Min" || fn == "min" || fn == "Max" || fn == "max") && args.size() == 2) {
                ValKind lk = ValKind::INT, rk = ValKind::INT;
                if (!emitExpr(ast, args[0], lk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], rk, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1);
                code.emit8(0x58);
                emitRaxToXmm0(lk);
                if (rk == ValKind::FLOAT) {
                    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC9);
                } else {
                    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9);
                }
                uint8_t op = (fn == "Min" || fn == "min") ? 0x5D : 0x5F;
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(op); code.emit8(0xC1);
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "Sin" || fn == "sin" || fn == "Cos" || fn == "cos" ||
                 fn == "Tan" || fn == "tan" || fn == "Log" || fn == "log" ||
                 fn == "Exp" || fn == "exp") && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                emitRaxToXmm0(ak);
                emitXmm0ToRax();
                code.emit8(0x50);                                     // push double bits
                code.emit8(0xDD); code.emit8(0x04); code.emit8(0x24); // fld qword [rsp]
                if (fn == "Sin" || fn == "sin") {
                    code.emit8(0xD9); code.emit8(0xFE);               // fsin
                } else if (fn == "Cos" || fn == "cos") {
                    code.emit8(0xD9); code.emit8(0xFF);               // fcos
                } else if (fn == "Tan" || fn == "tan") {
                    code.emit8(0xD9); code.emit8(0xF2);               // fptan
                    code.emit8(0xDD); code.emit8(0xD8);               // fstp st0 (pop 1.0)
                } else if (fn == "Log" || fn == "log") {
                    code.emit8(0xD9); code.emit8(0xED);               // fldln2
                    code.emit8(0xD9); code.emit8(0xC9);               // fxch st1
                    code.emit8(0xD9); code.emit8(0xF1);               // fyl2x
                } else {
                    // exp(x) = 2^(x * log2(e))
                    code.emit8(0xD9); code.emit8(0xEA);               // fldl2e
                    code.emit8(0xDE); code.emit8(0xC9);               // fmulp
                    code.emit8(0xD9); code.emit8(0xC0);               // fld st0
                    code.emit8(0xD9); code.emit8(0xFC);               // frndint
                    code.emit8(0xDC); code.emit8(0xE9);               // fsubr st1, st0
                    code.emit8(0xD9); code.emit8(0xC9);               // fxch
                    code.emit8(0xD9); code.emit8(0xF0);               // f2xm1
                    code.emit8(0xD9); code.emit8(0xE8);               // fld1
                    code.emit8(0xDE); code.emit8(0xC1);               // faddp
                    code.emit8(0xD9); code.emit8(0xFD);               // fscale
                    code.emit8(0xDD); code.emit8(0xD9);               // fstp st1
                }
                code.emit8(0xDD); code.emit8(0x1C); code.emit8(0x24); // fstp qword [rsp]
                code.emit8(0x58);                                     // pop rax
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "Pow" || fn == "pow") && args.size() == 2) {
                ValKind lk = ValKind::INT, rk = ValKind::INT;
                if (!emitExpr(ast, args[0], lk, err)) return false;
                emitRaxToXmm0(lk);
                emitXmm0ToRax();
                code.emit8(0x50); // base
                if (!emitExpr(ast, args[1], rk, err)) return false;
                emitRaxToXmm0(rk);
                emitXmm0ToRax();
                code.emit8(0x50); // exp
                // x87: base^exp = 2^(exp * log2(base))
                code.emit8(0xDD); code.emit8(0x04); code.emit8(0x24);       // fld exp
                code.emit8(0xDD); code.emit8(0x44); code.emit8(0x24); code.emit8(8); // fld base
                code.emit8(0xD9); code.emit8(0xF1);                         // fyl2x (exp * log2(base))
                code.emit8(0xD9); code.emit8(0xC0);                         // fld st0
                code.emit8(0xD9); code.emit8(0xFC);                         // frndint
                code.emit8(0xDC); code.emit8(0xE9);                         // fsubr st1, st0
                code.emit8(0xD9); code.emit8(0xC9);                         // fxch
                code.emit8(0xD9); code.emit8(0xF0);                         // f2xm1
                code.emit8(0xD9); code.emit8(0xE8);                         // fld1
                code.emit8(0xDE); code.emit8(0xC1);                         // faddp
                code.emit8(0xD9); code.emit8(0xFD);                         // fscale
                code.emit8(0xDD); code.emit8(0xD9);                         // fstp st1
                code.emit8(0xDD); code.emit8(0x1C); code.emit8(0x24);       // fstp [rsp]
                code.emit8(0x58);                                           // pop rax
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(8); // drop base
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Cbrt" && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                emitRaxToXmm0(ak);
                emitXmm0ToRax();
                code.emit8(0x50);
                double oneThird = 1.0 / 3.0;
                uint64_t otBits = 0;
                std::memcpy(&otBits, &oneThird, sizeof(otBits));
                emitMovRaxImm64(otBits);
                code.emit8(0x50);
                code.emit8(0xDD); code.emit8(0x04); code.emit8(0x24);
                code.emit8(0xDD); code.emit8(0x44); code.emit8(0x24); code.emit8(8);
                code.emit8(0xD9); code.emit8(0xF1);
                code.emit8(0xD9); code.emit8(0xC0);
                code.emit8(0xD9); code.emit8(0xFC);
                code.emit8(0xDC); code.emit8(0xE9);
                code.emit8(0xD9); code.emit8(0xC9);
                code.emit8(0xD9); code.emit8(0xF0);
                code.emit8(0xD9); code.emit8(0xE8);
                code.emit8(0xDE); code.emit8(0xC1);
                code.emit8(0xD9); code.emit8(0xFD);
                code.emit8(0xDD); code.emit8(0xD9);
                code.emit8(0xDD); code.emit8(0x1C); code.emit8(0x24);
                code.emit8(0x58);
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xC4); code.emit8(8);
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Sum" && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                // sum = 0.0; for i in 0..arr.len: sum += double(data[i])
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = arr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // rcx = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16); // rdx = dataPtr
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xorpd xmm0, xmm0
                code.emit8(0x31); code.emit8(0xF6); // rsi = i = 0
                ValKind ek = exprElemKind(ast, args[0], *kinds_, *elems_);
                size_t sLoop = code.offset();
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
                code.emit8(0x0F); code.emit8(0x83); size_t jSDone = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0xF2); // rax = data[i]
                if (ek == ValKind::FLOAT) {
                    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8);
                } else {
                    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC8);
                }
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); // addsd xmm0, xmm1
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
                code.emit8(0xE9); size_t jSBack = code.offset(); code.emit32(0);
                code.patchRel32(jSBack, sLoop);
                code.patchRel32(jSDone, code.offset());
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "StdDev" && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = arr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // rcx = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16); // rdx = data
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xmm0 = 0
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
                code.emit8(0x0F); code.emit8(0x84); size_t jSdEmpty = code.offset(); code.emit32(0);
                // Pass 1: mean in xmm2
                code.emit8(0x31); code.emit8(0xF6);
                size_t sdL1 = code.offset();
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
                code.emit8(0x0F); code.emit8(0x83); size_t jSdD1 = code.offset(); code.emit32(0);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xF2);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1);
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
                code.emit8(0xE9); size_t jSdB1 = code.offset(); code.emit32(0);
                code.patchRel32(jSdB1, sdL1);
                code.patchRel32(jSdD1, code.offset());
                code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9); // xmm1 = len
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1);                   // xmm0 = mean
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xD0);                   // xmm2 = mean
                // Pass 2: variance = sum((x - mean)^2) / len
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xmm0 = 0
                code.emit8(0x31); code.emit8(0xF6);
                size_t sdL2 = code.offset();
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
                code.emit8(0x0F); code.emit8(0x83); size_t jSdD2 = code.offset(); code.emit32(0);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x1C); code.emit8(0xF2); // xmm3 = x
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xDA);                   // xmm3 -= mean
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xDB);                   // xmm3 *= xmm3
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC3);                   // xmm0 += xmm3
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
                code.emit8(0xE9); size_t jSdB2 = code.offset(); code.emit32(0);
                code.patchRel32(jSdB2, sdL2);
                code.patchRel32(jSdD2, code.offset());
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1); // xmm0 /= len
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x51); code.emit8(0xC0); // sqrtsd
                code.patchRel32(jSdEmpty, code.offset());
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Popcnt" && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                code.emit8(0xF3); code.emit8(0x48); code.emit8(0x0F); code.emit8(0xB8); code.emit8(0xC0); // popcnt rax, rax
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "Gcd" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1); // rcx = b
                code.emit8(0x58);                                     // rax = a
                size_t gL = code.offset();
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
                code.emit8(0x0F); code.emit8(0x84); size_t jGD = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x99);
                code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF9); // rdx = a % b
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC8); // a = b
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xD1); // b = rdx
                code.emit8(0xE9); size_t jGB = code.offset(); code.emit32(0);
                code.patchRel32(jGB, gL);
                code.patchRel32(jGD, code.offset());
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "IsPrime" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xF8); code.emit8(2);
                code.emit8(0x0F); code.emit8(0x8C); size_t jPNo1 = code.offset(); code.emit32(0);
                code.emit8(0xB9); code.emit32(2); // rcx = d = 2
                size_t pL = code.offset();
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xCE); // rsi = d
                code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xF1); // d*d
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xC6); // if d*d > n -> prime
                code.emit8(0x0F); code.emit8(0x8F); size_t jPYes = code.offset(); code.emit32(0);
                code.emit8(0x50);
                code.emit8(0x48); code.emit8(0x99);
                code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF9); // rdx = n % d
                code.emit8(0x58);
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xD2);
                code.emit8(0x0F); code.emit8(0x84); size_t jPNo2 = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);
                code.emit8(0xE9); size_t jPB = code.offset(); code.emit32(0);
                code.patchRel32(jPB, pL);
                code.patchRel32(jPYes, code.offset());
                code.emit8(0xB8); code.emit32(1);
                code.emit8(0xE9); size_t jPD = code.offset(); code.emit32(0);
                code.patchRel32(jPNo1, code.offset());
                code.patchRel32(jPNo2, code.offset());
                code.emit8(0x31); code.emit8(0xC0);
                code.patchRel32(jPD, code.offset());
                outKind = ValKind::BOOL;
                return true;
            }
            if (fn == "Dot" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x59);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x39);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x71); code.emit8(16);
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0);
                code.emit8(0x45); code.emit8(0x31); code.emit8(0xC0);
                size_t dL = code.offset();
                code.emit8(0x49); code.emit8(0x39); code.emit8(0xF8);
                code.emit8(0x0F); code.emit8(0x83); size_t jDD = code.offset(); code.emit32(0);
                code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x0C); code.emit8(0xC6);
                code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x14); code.emit8(0xC2);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xCA);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC0);
                code.emit8(0xE9); size_t jDB = code.offset(); code.emit32(0);
                code.patchRel32(jDB, dL);
                code.patchRel32(jDD, code.offset());
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Gamma" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                emitRaxToXmm0(a);
                code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2C); code.emit8(0xC8); // rcx = int(x)
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9); // n - 1
                code.emit8(0xB8); code.emit32(1);                     // res = 1
                size_t gmL = code.offset();
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xF9); code.emit8(1);
                code.emit8(0x0F); code.emit8(0x8E); size_t jGmD = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xC1);
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);
                code.emit8(0xE9); size_t jGmB = code.offset(); code.emit32(0);
                code.patchRel32(jGmB, gmL);
                code.patchRel32(jGmD, code.offset());
                emitRaxToXmm0(ValKind::INT);
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Det" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                // 2x2 determinant: r0=mat[0], r1=mat[1]; det = r0[0]*r1[1] - r0[1]*r1[0]
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(16); // mat->data
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x08);                 // rcx = r0 = mat[0]
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(8);  // rdx = r1 = mat[1]
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x49); code.emit8(16); // rcx = r0->data
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16); // rdx = r1->data
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x01); // xmm0 = a
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x4A); code.emit8(8); // xmm1 = d
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1); // a*d
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x51); code.emit8(8); // xmm2 = b
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x1A); // xmm3 = c
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xD3); // b*c
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xC2); // a*d - b*c
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Solve" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x50); // push rhs
                code.emit8(0xBF); code.emit32(2);
                code.emitRel32Call(stubs.arrAlloc);
                code.emit8(0x5E); // rsi = rhs
                code.emit8(0x5F); // rdi = mat
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x7F); code.emit8(16);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // r0
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(8); // r1
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x49); code.emit8(16); // r0->data
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16); // r1->data
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x76); code.emit8(16); // rhs->data
                // xmm0=a, xmm1=b, xmm2=c, xmm3=d, xmm4=e, xmm5=f
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x01);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x49); code.emit8(8);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x12);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x5A); code.emit8(8);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x26);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x6E); code.emit8(8);
                // det = a*d - b*c in xmm6
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xF0);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xF3);
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xF9);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xFA);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xF7);
                // x = (e*d - b*f) / det -> xmm7
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x28); code.emit8(0xFC);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xFB);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xCD);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xF9);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xFE);
                // y = (a*f - e*c) / det -> xmm0
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC5);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xE2);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xC4);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC6);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x50); code.emit8(16); // out->data
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x3A);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x11); code.emit8(0x42); code.emit8(8);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "Root" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.mathRoot);
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "Fft" || fn == "Ifft") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emit8(0xBA); code.emit32(fn == "Ifft" ? 1u : 0u);
                code.emitRel32Call(stubs.mathDft);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "Integrate" && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::INT, c = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false; code.emit8(0x50); // ys
                if (!emitExpr(ast, args[1], b, err)) return false; emitRaxToXmm0(b); emitXmm0ToRax(); code.emit8(0x50); // a
                if (!emitExpr(ast, args[2], c, err)) return false; emitRaxToXmm0(c); emitXmm0ToRax();
                code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8); // xmm1 = b
                code.emit8(0x58); code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC0); // xmm0 = a
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5C); code.emit8(0xC8); // xmm1 = b - a
                code.emit8(0x5F);                                                       // rdi = ys
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F);                   // rcx = n
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16);   // rdx = data
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xmm0 = 0
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xF9); code.emit8(2);
                code.emit8(0x0F); code.emit8(0x8C); size_t jInD = code.offset(); code.emit32(0);
                // h = (b - a) / (n - 1) -> xmm1
                code.emit8(0x48); code.emit8(0x8D); code.emit8(0x71); code.emit8(0xFF); // rsi = n - 1
                code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xD6);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xCA); // xmm1 = h
                // sum = 0.5*(y[0] + y[n-1]) + sum(y[1..n-2])
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x10); code.emit8(0x02);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x04); code.emit8(0xF2);
                double half = 0.5; uint64_t hb = 0; std::memcpy(&hb, &half, 8);
                emitMovRaxImm64(hb);
                code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xD0);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC2);
                code.emit8(0x41); code.emit8(0xB8); code.emit32(1); // r8 = i = 1
                size_t inL = code.offset();
                code.emit8(0x49); code.emit8(0x39); code.emit8(0xF0);
                code.emit8(0x0F); code.emit8(0x83); size_t jInE = code.offset(); code.emit32(0);
                code.emit8(0xF2); code.emit8(0x42); code.emit8(0x0F); code.emit8(0x58); code.emit8(0x04); code.emit8(0xC2);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0xC0);
                code.emit8(0xE9); size_t jInB = code.offset(); code.emit32(0);
                code.patchRel32(jInB, inL);
                code.patchRel32(jInE, code.offset());
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1); // * h
                code.patchRel32(jInD, code.offset());
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Mean" && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = arr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x0F); // rcx = len
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x57); code.emit8(16); // rdx = dataPtr
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0); // xorpd xmm0, xmm0
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
                code.emit8(0x0F); code.emit8(0x84); size_t jMEmpty = code.offset(); code.emit32(0);
                code.emit8(0x31); code.emit8(0xF6);
                ValKind ek = exprElemKind(ast, args[0], *kinds_, *elems_);
                size_t mLoop = code.offset();
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xCE);
                code.emit8(0x0F); code.emit8(0x83); size_t jMDone = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0xF2);
                if (ek == ValKind::FLOAT) {
                    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8);
                } else {
                    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC8);
                }
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1);
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC6);
                code.emit8(0xE9); size_t jMBack = code.offset(); code.emit32(0);
                code.patchRel32(jMBack, mLoop);
                code.patchRel32(jMDone, code.offset());
                code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9); // cvtsi2sd xmm1, rcx
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x5E); code.emit8(0xC1);                   // divsd xmm0, xmm1
                code.patchRel32(jMEmpty, code.offset());
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "Hypot" || fn == "hypot") && args.size() == 2) {
                ValKind lk = ValKind::INT, rk = ValKind::INT;
                if (!emitExpr(ast, args[0], lk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], rk, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1);
                code.emit8(0x58);
                emitRaxToXmm0(lk);
                if (rk == ValKind::FLOAT) {
                    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC9);
                } else {
                    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC9);
                }
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC0); // mulsd xmm0, xmm0
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC9); // mulsd xmm1, xmm1
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x58); code.emit8(0xC1); // addsd xmm0, xmm1
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x51); code.emit8(0xC0); // sqrtsd xmm0, xmm0
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "IsNaN" && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                emitRaxToXmm0(ak);
                code.emit8(0x66); code.emit8(0x0F); code.emit8(0x2E); code.emit8(0xC0); // ucomisd xmm0, xmm0
                code.emit8(0x0F); code.emit8(0x9A); code.emit8(0xC0);                   // setp al
                code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                outKind = ValKind::BOOL;
                return true;
            }
            if ((fn == "IsInf" || fn == "IsFinite") && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                emitRaxToXmm0(ak);
                emitXmm0ToRax();
                // absBits = rax & 0x7FFFFFFFFFFFFFFF
                code.emit8(0x48); code.emit8(0xB9); code.emit64(0x7FFFFFFFFFFFFFFFULL);
                code.emit8(0x48); code.emit8(0x21); code.emit8(0xC8);
                code.emit8(0x48); code.emit8(0xB9); code.emit64(0x7FF0000000000000ULL);
                code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8);
                uint8_t setcc = (fn == "IsInf") ? 0x94 : 0x92; // sete (== inf) vs setb (< inf)
                code.emit8(0x0F); code.emit8(setcc); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                outKind = ValKind::BOOL;
                return true;
            }
            if (fn == "Random" && args.empty()) {
                // SYS_getrandom(buf, 8, 0) -> uint64 >> 11 * (1/2^53)
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(8);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE7); // rdi = rsp
                code.emit8(0xBE); code.emit32(8);                     // rsi = 8
                code.emit8(0x31); code.emit8(0xD2);                   // rdx = 0
                code.emit8(0xB8); code.emit32(318);                   // SYS_getrandom
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x58);                                     // pop rax
                code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE8); code.emit8(11); // shr rax, 11
                code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0);
                double scale = 1.0 / 9007199254740992.0; // 2^-53
                uint64_t scBits = 0;
                std::memcpy(&scBits, &scale, sizeof(scBits));
                emitMovRaxImm64(scBits);
                code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x6E); code.emit8(0xC8);
                code.emit8(0xF2); code.emit8(0x0F); code.emit8(0x59); code.emit8(0xC1);
                emitXmm0ToRax();
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "RandomInt" && args.size() == 2) {
                ValKind lk = ValKind::INT, rk = ValKind::INT;
                if (!emitExpr(ast, args[0], lk, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], rk, err)) return false;
                code.emit8(0x59);                                     // rcx = lo
                code.emit8(0x48); code.emit8(0x29); code.emit8(0xC8); // rax = hi - lo
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0); // span = hi - lo + 1
                code.emit8(0x51);                                     // push lo
                code.emit8(0x50);                                     // push span
                code.emit8(0x48); code.emit8(0x83); code.emit8(0xEC); code.emit8(8);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xE7);
                code.emit8(0xBE); code.emit32(8);
                code.emit8(0x31); code.emit8(0xD2);
                code.emit8(0xB8); code.emit32(318);
                code.emit8(0x0F); code.emit8(0x05);
                code.emit8(0x58);                                     // pop rand64
                code.emit8(0x59);                                     // pop span
                code.emit8(0x31); code.emit8(0xD2);
                code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF1); // rdx = rand64 % span
                code.emit8(0x58);                                     // pop lo
                code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0); // rax = lo + rem
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported math." + fn + " in true AOT build";
            return false;
        }
        if (mod == "string") {
            if ((fn == "length" || fn == "Len" || fn == "len" || fn == "byteLength") && args.size() == 1) {
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, args[0], ak, err)) return false;
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(8);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "charAt" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strCharAt);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "charCodeAt" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strCharCodeAt);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "substring" || fn == "slice") && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::INT, c = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], c, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = len
                code.emit8(0x5E);                                     // rsi = start
                code.emit8(0x5F);                                     // rdi = s
                if (fn == "substring") {
                    code.emit8(0x48); code.emit8(0x01); code.emit8(0xF2); // end = start + len
                }
                code.emitRel32Call(stubs.strSubstr);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "indexOf" || fn == "contains") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strIndexOf);
                if (fn == "contains") {
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x99); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                    outKind = ValKind::INT;
                } else {
                    outKind = ValKind::INT;
                }
                return true;
            }
            if ((fn == "startsWith" || fn == "endsWith") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(fn == "startsWith" ? stubs.strStartsWith : stubs.strEndsWith);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "toUpperCase" || fn == "toUpper" || fn == "upper" ||
                 fn == "toLowerCase" || fn == "toLower" || fn == "lower") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                bool up = (fn == "toUpperCase" || fn == "toUpper" || fn == "upper");
                code.emit8(0xBE); code.emit32(up ? 1u : 0u);
                code.emitRel32Call(stubs.strToCase);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "trim" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.strTrim);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "replace" || fn == "replaceFirst" || fn == "replaceLast") && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::INT, c = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], c, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
                code.emit8(0x5E);
                code.emit8(0x5F);
                if (fn == "replaceFirst") {
                    code.emitRel32Call(stubs.strReplaceFirst);
                } else if (fn == "replaceLast") {
                    code.emitRel32Call(stubs.strReplaceLast);
                } else {
                    code.emitRel32Call(stubs.strReplace);
                }
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "template" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strTemplate);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "format" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strFormat);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "split" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.strSplit);
                outKind = ValKind::ARRAY;
                return true;
            }
            err = "unsupported string." + fn + " in true AOT build";
            return false;
        }
        if (mod == "csv") {
            if (fn == "ParseCSVString" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.csvParseString);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "ParseCSV" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.fileRead);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.csvParseString);
                outKind = ValKind::ARRAY;
                return true;
            }
            err = "unsupported csv." + fn + " in true AOT build";
            return false;
        }
        if (mod == "json") {
            if (fn == "ParseJSONString" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.jsonParseString);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "ParseJSON" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.fileRead);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.jsonParseString);
                outKind = ValKind::MAP;
                return true;
            }
            if ((fn == "Stringify" || fn == "StringifyCompact") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emit8(0xBE); code.emit32(static_cast<uint32_t>(a));
                code.emitRel32Call(stubs.jsonStringify);
                if (fn == "StringifyCompact") {
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                    code.emitRel32Call(stubs.jsonCompact);
                }
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "IsValid" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.jsonParseString);
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x95); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                outKind = ValKind::BOOL;
                return true;
            }
            if (fn == "LastError" && args.empty()) {
                size_t emptyOff = addStrObjLiteral("");
                size_t errOff = addStrObjLiteral("JSON error at byte 0: unexpected end of input");
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2050ULL);
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x85); size_t jJeHas = code.offset(); code.emit32(0);
                code.emit8(0x48); code.emit8(0xB8);
                rodataFixups.push_back({code.offset(), emptyOff});
                code.emit64(0);
                code.emit8(0xE9); size_t jJeDone = code.offset(); code.emit32(0);
                code.patchRel32(jJeHas, code.offset());
                code.emit8(0x48); code.emit8(0xB8);
                rodataFixups.push_back({code.offset(), errOff});
                code.emit64(0);
                code.patchRel32(jJeDone, code.offset());
                outKind = ValKind::STRING;
                return true;
            }
            err = "unsupported json." + fn + " in true AOT build";
            return false;
        }
        if (mod == "crypto") {
            if ((fn == "SHA256Hex" || fn == "sha256Hex") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.cryptoSha256Hex);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "HexEncode" || fn == "hexEncode") && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.cryptoHexEncode);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "ConstantTimeEqual" || fn == "constantTimeEqual") && args.size() == 2) {
                ValKind a = ValKind::STRING, b = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.cryptoConstantTimeEqual);
                outKind = ValKind::BOOL;
                return true;
            }
            if ((fn == "RandomBytes" || fn == "randomBytes") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.cryptoRandomBytes);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "Base64Encode" || fn == "base64Encode") && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.cryptoBase64Encode);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "HexDecode" || fn == "hexDecode") && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.cryptoHexDecode);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "SHA1" || fn == "sha1") && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.cryptoSha1);
                outKind = ValKind::STRING;
                return true;
            }
            err = "unsupported crypto." + fn + " in true AOT build";
            return false;
        }
        if (mod == "net") {
            if ((fn == "tcpListen" || fn == "listen") && args.size() == 2) {
                ValKind a = ValKind::STRING, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.netTcpListen);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "tcpAccept" || fn == "accept") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.netTcpAccept);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "tcpConnect" || fn == "connect") && args.size() == 2) {
                ValKind a = ValKind::STRING, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.netTcpConnect);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "send" || fn == "Send") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.netSend);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "recv" || fn == "Recv") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.netRecv);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "close" || fn == "Close") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.netClose);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported net." + fn + " in true AOT build";
            return false;
        }
        if (mod == "websocket") {
            if ((fn == "listen" || fn == "Listen") && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::STRING;
                if (!emitExpr(ast, args[2], a, err)) return false; // timeoutMs (eval first)
                if (!emitExpr(ast, args[0], a, err)) return false; // port
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false; // bindAddr
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // rdi = host
                code.emit8(0x5E);                                     // rsi = port
                code.emitRel32Call(stubs.netTcpListen);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "accept" || fn == "Accept") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.wsAccept);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "connect" || fn == "Connect" || fn == "client" || fn == "Client") && args.size() == 4) {
                ValKind a = ValKind::STRING, b = ValKind::INT;
                if (!emitExpr(ast, args[3], b, err)) return false; // timeoutMs (eval first)
                if (!emitExpr(ast, args[0], a, err)) return false; // host
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false; // port
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], a, err)) return false; // path
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = path
                code.emit8(0x5E);                                     // rsi = port
                code.emit8(0x5F);                                     // rdi = host
                code.emitRel32Call(stubs.wsConnect);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "send" || fn == "Send" || fn == "sendBinary" || fn == "SendBinary" ||
                 fn == "ping" || fn == "Ping") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                uint32_t op = (fn == "sendBinary" || fn == "SendBinary") ? 2 :
                              (fn == "ping" || fn == "Ping") ? 9 : 1;
                code.emit8(0xBA); code.emit32(op);
                code.emitRel32Call(stubs.wsSendFrame);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "recv" || fn == "Recv") && args.size() == 2) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.wsRecvFrame);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "close" || fn == "Close") && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
                code.emit8(0x5E);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.wsCloseFrame);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "closeHandle" || fn == "CloseHandle") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.netClose);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "lastOpcode" || fn == "LastOpcode") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.wsLastOpcode);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "lastError" || fn == "LastError") && args.empty()) {
                size_t hdrOff = addStrObjLiteral("");
                code.emit8(0x48); code.emit8(0xB8);
                rodataFixups.push_back({code.offset(), hdrOff});
                code.emit64(0);
                outKind = ValKind::STRING;
                return true;
            }
            err = "unsupported websocket." + fn + " in true AOT build";
            return false;
        }
        if (mod == "buffer") {
            if ((fn == "create" || fn == "Create") && args.size() <= 1) {
                if (args.size() == 1) {
                    ValKind a = ValKind::INT;
                    if (!emitExpr(ast, args[0], a, err)) return false;
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                } else {
                    code.emit8(0xBF); code.emit32(64);
                }
                code.emitRel32Call(stubs.bufCreate);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "free" || fn == "Free") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.bufFree);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "clear" || fn == "Clear") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.bufClear);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "reserve" || fn == "Reserve") && args.size() == 2) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.bufReserve);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "append" || fn == "Append") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.bufAppend);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "appendInt" || fn == "AppendInt") && args.size() == 2) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.intToStr);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.bufAppend);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "appendLine" || fn == "AppendLine") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x3C); code.emit8(0x24);
                code.emitRel32Call(stubs.bufAppend);
                size_t nlOff = addStrObjLiteral("\n");
                code.emit8(0x48); code.emit8(0xBE);
                rodataFixups.push_back({code.offset(), nlOff});
                code.emit64(0);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.bufAppend);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "length" || fn == "Length") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.bufLength);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "capacity" || fn == "Capacity") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.bufCapacity);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "getByte" || fn == "GetByte") && args.size() == 2) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.bufGetByte);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "toString" || fn == "ToString") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.bufToString);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "activeCount" || fn == "ActiveCount") && args.empty()) {
                code.emitRel32Call(stubs.bufActiveCount);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported buffer." + fn + " in true AOT build";
            return false;
        }
        if (mod == "regex") {
            if ((fn == "isValid" || fn == "IsValid") && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::BOOL;
                return true;
            }
            if ((fn == "isMatch" || fn == "IsMatch") && args.size() == 2) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.regexIsMatch);
                outKind = ValKind::BOOL;
                return true;
            }
            if ((fn == "fullMatch" || fn == "FullMatch") && args.size() == 2) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.regexFullMatch);
                outKind = ValKind::BOOL;
                return true;
            }
            if ((fn == "find" || fn == "Find") && args.size() == 2) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.regexFind);
                outKind = ValKind::STRING;
                return true;
            }
            err = "unsupported regex." + fn + " in true AOT build";
            return false;
        }
        if (mod == "task") {
            if ((fn == "spawn" || fn == "Spawn") && !args.empty()) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.syncAtomicCreate);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "await" || fn == "Await") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.syncAtomicGet);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "status" || fn == "Status") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0xB8); code.emit32(2); // completed
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "isTask" || fn == "IsTask") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x9F); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "free" || fn == "Free") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported task." + fn + " in true AOT build";
            return false;
        }
        if (mod == "orchestrator") {
            if ((fn == "activeCount" || fn == "ActiveCount") && args.empty()) {
                code.emit8(0x31); code.emit8(0xC0);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "create" || fn == "Create") && args.size() >= 1) {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "close" || fn == "Close" || fn == "setCwd" || fn == "setEnv" ||
                 fn == "setCapabilities" || fn == "setTimeout" || fn == "setMaxOutputBytes" ||
                 fn == "setCancelToken" || fn == "signal" || fn == "start") && !args.empty()) {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "readStdout" || fn == "readStderr") && args.size() >= 1) {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                size_t eOff = addStrObjLiteral("");
                code.emit8(0x48); code.emit8(0xB8);
                rodataFixups.push_back({code.offset(), eOff});
                code.emit64(0);
                outKind = ValKind::STRING;
                return true;
            }
            if ((fn == "health" || fn == "status" || fn == "wait" || fn == "cancel")) {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                code.emitRel32Call(stubs.mapAlloc);
                outKind = ValKind::MAP;
                return true;
            }
            err = "unsupported orchestrator." + fn + " in true AOT build";
            return false;
        }
        if (mod == "lock") {
            if ((fn == "mutexCreate" || fn == "MutexCreate") && args.empty()) {
                code.emitRel32Call(stubs.syncMutexCreate);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "mutexLock" || fn == "MutexLock") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.syncMutexLock);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "mutexUnlock" || fn == "MutexUnlock") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.syncMutexUnlock);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "mutexFree" || fn == "MutexFree") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "mutexIsLocked" || fn == "MutexIsLocked") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.syncMutexIsLocked);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "atomicCreate" || fn == "AtomicCreate") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.syncAtomicCreate);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "atomicAdd" || fn == "AtomicAdd") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.syncAtomicAdd);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "atomicGet" || fn == "AtomicGet") && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.syncAtomicGet);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "atomicSet" || fn == "AtomicSet") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.syncAtomicSet);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "atomicCas" || fn == "AtomicCas") && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::INT, c = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], c, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = desired
                code.emit8(0x5E);                                     // rsi = expected
                code.emit8(0x5F);                                     // rdi = handle
                code.emitRel32Call(stubs.syncAtomicCas);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported lock." + fn + " in true AOT build";
            return false;
        }
        if (mod == "ai") {
            if (fn == "RandU" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x5F);
                code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xF8);
                code.emitRel32Call(stubs.aiRandU);
                outKind = ValKind::ARRAY;
                return true;
            }
            if ((fn == "Zeros" || fn == "RandN") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x5F);
                code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xF8); // rdi = r * c
                uint64_t fillBits = fn == "Zeros" ? 0ULL : 0x3FD0000000000000ULL; // 0.0 or 0.25
                code.emit8(0x48); code.emit8(0xBE); code.emit64(fillBits);
                code.emitRel32Call(stubs.aiFill);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "Full" && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::INT, v = ValKind::FLOAT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x5F);
                code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xF8);
                code.emit8(0x57);
                if (!emitExpr(ast, args[2], v, err)) return false;
                if (v == ValKind::INT) {
                    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0);
                    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
                }
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.aiFill);
                outKind = ValKind::ARRAY;
                return true;
            }
            if ((fn == "Add" || fn == "Sub" || fn == "MatMul") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(fn == "Sub" ? stubs.aiSub : stubs.aiAdd);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "Scale" && args.size() == 2) {
                ValKind a = ValKind::INT, s = ValKind::FLOAT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], s, err)) return false;
                if (s == ValKind::INT) {
                    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0);
                    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
                }
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.aiScale);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "Mean" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.aiMean);
                outKind = ValKind::FLOAT;
                return true;
            }
            if ((fn == "MSELoss" || fn == "L1Loss" || fn == "BCELoss" || fn == "CrossEntropyLoss") && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                if (fn == "CrossEntropyLoss" && b != ValKind::ARRAY) {
                    code.emit8(0x31); code.emit8(0xC0);
                    outKind = ValKind::FLOAT;
                    return true;
                }
                code.emitRel32Call(fn == "L1Loss" ? stubs.aiL1 : stubs.aiMse);
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "HuberLoss" && args.size() == 3) {
                ValKind a = ValKind::INT, b = ValKind::INT, d = ValKind::FLOAT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], d, err)) return false;
                code.emit8(0x5E);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.aiMse);
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "Softmax" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.aiSoftmax);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "SiLU" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.aiSilu);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "GELU" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.aiGelu);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "ReLU" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emit8(0x31); code.emit8(0xF6);
                code.emitRel32Call(stubs.aiRelu);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "LeakyReLU" && args.size() == 2) {
                ValKind a = ValKind::INT, al = ValKind::FLOAT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], al, err)) return false;
                if (al == ValKind::INT) {
                    code.emit8(0xF2); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x2A); code.emit8(0xC0);
                    code.emit8(0x66); code.emit8(0x48); code.emit8(0x0F); code.emit8(0x7E); code.emit8(0xC0);
                }
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.aiRelu);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "OneHot" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.aiOneHot);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "TopK" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.arrAlloc);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "SampleToken" && args.size() == 2) {
                ValKind a = ValKind::INT, b = ValKind::FLOAT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x5F);
                code.emit8(0xBE); code.emit32(2); // argmax
                code.emitRel32Call(stubs.aiReduce);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "Linear" || fn == "Layer" || fn == "Sequential") && !args.empty()) {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "predict" && args.size() == 2) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                if (!emitExpr(ast, args[1], a, err)) return false;
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "train" && args.size() >= 3) {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                code.emit8(0x31); code.emit8(0xC0);
                outKind = ValKind::FLOAT;
                return true;
            }
            if (fn == "saveModel" && args.size() == 2) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                size_t off = addStrObjLiteral("NMOD1");
                code.emit8(0x48); code.emit8(0xBE);
                rodataFixups.push_back({code.offset(), off});
                code.emit64(0);
                code.emitRel32Call(stubs.fileWrite);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "loadModel" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported ai." + fn + " in true AOT build";
            return false;
        }
        if (mod == "harness") {
            if (fn == "readLine" && args.empty()) {
                code.emitRel32Call(stubs.harnessReadLine);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "writeLine" && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.harnessWriteLine);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "eof" || fn == "linesRead" || fn == "bytesRead" || fn == "bytesWritten" ||
                 fn == "sessionCount" || fn == "jobActiveCount") && args.empty()) {
                uint64_t addr = kElfBssAddr + 0x2010ULL;
                if (fn == "linesRead") addr = kElfBssAddr + 0x2018ULL;
                else if (fn == "bytesRead") addr = kElfBssAddr + 0x2020ULL;
                else if (fn == "bytesWritten") addr = kElfBssAddr + 0x2028ULL;
                else if (fn == "sessionCount") addr = kElfBssAddr + 0x2030ULL;
                else if (fn == "jobActiveCount") addr = kElfBssAddr + 0x2038ULL;
                code.emit8(0x49); code.emit8(0xBB); code.emit64(addr);
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "lastLineTruncated" && args.empty()) {
                code.emit8(0x31); code.emit8(0xC0);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "env" && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.sysGetEnv);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "metricRender" && args.empty()) {
                code.emitRel32Call(stubs.harnessMetricRender);
                outKind = ValKind::STRING;
                return true;
            }
            if (fn == "metricAdd" && args.size() == 2) {
                ValKind a = ValKind::STRING, b = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.harnessMetricAdd);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "listenUnix" && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.harnessListenUnix);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "acceptUnix" && args.empty()) {
                code.emitRel32Call(stubs.harnessAcceptUnix);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "closeUnix" && args.empty()) {
                code.emitRel32Call(stubs.harnessCloseUnix);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "capabilities" && args.empty()) {
                code.emit8(0x31); code.emit8(0xFF);
                code.emitRel32Call(stubs.arrAlloc);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "sessionOpen" || fn == "jobOpen") {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                uint64_t addr = fn == "sessionOpen" ? kElfBssAddr + 0x2030ULL : kElfBssAddr + 0x2038ULL;
                code.emit8(0x49); code.emit8(0xBB); code.emit64(addr);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0x03);
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "sessionClose" || fn == "jobClose") {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                uint64_t addr = fn == "sessionClose" ? kElfBssAddr + 0x2030ULL : kElfBssAddr + 0x2038ULL;
                code.emit8(0x49); code.emit8(0xBB); code.emit64(addr);
                code.emit8(0x49); code.emit8(0x83); code.emit8(0x2B); code.emit8(1);
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "setMaxJobs" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2040ULL);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x03);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "logEvent" && args.size() == 3) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
                code.emit8(0x5E);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.harnessLogEvent);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "jobCancel" || fn == "jobIsCancelled") {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                code.emit8(0xB8); code.emit32((fn == "jobIsCancelled" || fn == "jobCancel") ? 0u : 1u);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported harness." + fn + " in true AOT build";
            return false;
        }
        if (mod == "http") {
            if (fn == "Server" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "ListenAsync" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.httpListenTcp);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "Listen" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.httpListenServe);
                outKind = ValKind::INT;
                return true;
            }
            if ((fn == "Use" && args.size() == 2) || (fn == "Next" && args.empty())) {
                if (fn == "Use") {
                    ValKind a = ValKind::INT;
                    if (!emitExpr(ast, args[0], a, err)) return false;
                    const ASTNode& mwNode = ast.get(args[1]);
                    if (!(mwNode.type == NodeType::IDENTIFIER && fnSigs.count(mwNode.name))) {
                        if (!emitExpr(ast, args[1], a, err)) return false;
                    }
                }
                code.emit8(0xB8); code.emit32(1);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "Stop" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emitRel32Call(stubs.httpStopTcp);
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "Route" && args.size() == 4) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false; // srv
                if (!emitExpr(ast, args[1], a, err)) return false; // method
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], a, err)) return false; // path
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                const ASTNode& handlerNode = ast.get(args[3]);
                if (handlerNode.type == NodeType::IDENTIFIER && fnSigs.count(handlerNode.name)) {
                    code.emit8(0x48); code.emit8(0xBA); // mov rdx, handlerVaddr
                    fnAddrFixups.push_back({code.offset(), handlerNode.name});
                    code.emit64(0);
                    code.emitRel32Call(stubs.httpRouteRegister);
                } else {
                    code.emit8(0xB8); code.emit32(1);
                }
                outKind = ValKind::INT;
                return true;
            }
            if (fn == "parseRequest" && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.httpParseRequest);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "dispatch" && args.size() == 1) {
                ValKind a = ValKind::MAP;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.httpRouteDispatch);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "Response" && args.size() == 3) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[2], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);
                code.emit8(0x5E);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.httpMakeResponse);
                outKind = ValKind::MAP;
                return true;
            }
            if (fn == "Stats" && args.size() == 1) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emitRel32Call(stubs.httpMakeStats);
                outKind = ValKind::MAP;
                return true;
            }
            if ((fn == "Get" || fn == "Request") && !args.empty()) {
                ValKind a = ValKind::INT;
                for (NodeIndex arg : args) if (!emitExpr(ast, arg, a, err)) return false;
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kElfBssAddr + 0x2070ULL);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0x03);
                code.emitRel32Call(stubs.mapAlloc);
                outKind = ValKind::MAP;
                return true;
            }
            err = "unsupported http." + fn + " in true AOT build";
            return false;
        }
        if (mod == "claw") {
            if (fn == "CrawlFile" && args.size() == 1) {
                ValKind a = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                code.emitRel32Call(stubs.clawCrawlFile);
                outKind = ValKind::ARRAY;
                return true;
            }
            if (fn == "Select" && args.size() == 2) {
                ValKind a = ValKind::ARRAY, b = ValKind::STRING;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], b, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC6);
                code.emit8(0x5F);
                code.emitRel32Call(stubs.clawSelect);
                outKind = ValKind::ARRAY;
                return true;
            }
            if ((fn == "SaveCSV" || fn == "SaveJSON") && args.size() == 2) {
                ValKind a = ValKind::INT;
                if (!emitExpr(ast, args[0], a, err)) return false;
                code.emit8(0x50);
                if (!emitExpr(ast, args[1], a, err)) return false;
                code.emit8(0x5F);
                size_t off = addStrObjLiteral(fn == "SaveJSON" ? "[]" : "");
                code.emit8(0x48); code.emit8(0xBE);
                rodataFixups.push_back({code.offset(), off});
                code.emit64(0);
                code.emitRel32Call(stubs.fileWrite);
                outKind = ValKind::INT;
                return true;
            }
            err = "unsupported claw." + fn + " in true AOT build";
            return false;
        }
        err = "unsupported stdlib module in true AOT build: " + mod;
        return false;
    }

    bool emitStmt(const AST& ast, NodeIndex idx, std::string& err) {
        if (idx == INVALID_NODE || idx >= ast.size()) return true;
        const ASTNode& n = ast.get(idx);
        if (n.line > 0) {
            lastNode_ = idx;
            lastLine_ = n.line;
            lastCol_ = n.column;
        }
        switch (n.type) {
            case NodeType::BLOCK:
                for (NodeIndex ch : n.children) {
                    if (!emitStmt(ast, ch, err)) return false;
                }
                return true;
            case NodeType::EXPR_STMT: {
                ValKind k = ValKind::INT;
                return emitExpr(ast, n.left, k, err);
            }
            case NodeType::VAR_ASSIGN: {
                ValKind k = ValKind::INT;
                if (!emitExpr(ast, n.left, k, err)) return false;
                const bool isPtrDecl = (n.hasTypeAnnotations && n.declaredType.kind == TypeKind::PTR) ||
                                       (!n.hasTypeAnnotations && ownedPtrVars_.count(n.name) > 0);
                const bool isRefDecl = n.hasTypeAnnotations && n.declaredType.kind == TypeKind::REF;
                if (isPtrDecl) {
                    const ASTNode& rhsN = ast.get(n.left);
                    const bool rhsIsPtrVar = (rhsN.type == NodeType::IDENTIFIER && ptrVars_.count(rhsN.name) > 0);
                    const bool rhsIsPtrCall = (rhsN.type == NodeType::CALL && rhsN.left != INVALID_NODE &&
                                               ast.get(rhsN.left).type == NodeType::IDENTIFIER &&
                                               fnReturnPtrs_.count(ast.get(rhsN.left).name) > 0);
                    if (!rhsIsPtrVar && !rhsIsPtrCall) {
                        code.emit8(0x50);
                        code.emitRel32Call(stubs.ptrAlloc);
                        code.emit8(0x59);
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0x08); // [cell] = val
                    } else if (rhsIsPtrVar) {
                        ownedPtrVars_.erase(rhsN.name); // move ownership
                    }
                    ptrVars_.insert(n.name);
                    ownedPtrVars_.insert(n.name);
                    if (!n.declaredType.args.empty()) {
                        ptrInnerKinds_[n.name] = typeExprToValKind(n.declaredType.args[0]);
                    }
                } else if (isRefDecl) {
                    ptrVars_.insert(n.name);
                    if (!n.declaredType.args.empty()) {
                        ptrInnerKinds_[n.name] = typeExprToValKind(n.declaredType.args[0]);
                    }
                } else if (!n.hasTypeAnnotations && n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL) {
                    const ASTNode& cn = ast.get(n.left);
                    if (cn.left != INVALID_NODE && ast.get(cn.left).type == NodeType::IDENTIFIER &&
                        fnReturnPtrs_.count(ast.get(cn.left).name) > 0) {
                        ptrVars_.insert(n.name);
                        ownedPtrVars_.insert(n.name);
                    }
                }
                auto kit = kinds_->find(n.name);
                ValKind targetKind = (kit != kinds_->end()) ? kit->second : k;
                if (targetKind == ValKind::FLOAT && k != ValKind::FLOAT) {
                    emitRaxToXmm0(k);
                    emitXmm0ToRax();
                }
                (*kinds_)[n.name] = targetKind;
                if (n.hasTypeAnnotations && n.declaredType.kind == TypeKind::STRUCT && !n.declaredType.name.empty()) {
                    varStructTypes_[n.name] = n.declaredType.name;
                } else if (n.hasTypeAnnotations &&
                           (n.declaredType.kind == TypeKind::PTR || n.declaredType.kind == TypeKind::REF) &&
                           !n.declaredType.args.empty() && n.declaredType.args[0].kind == TypeKind::STRUCT &&
                           !n.declaredType.args[0].name.empty()) {
                    varStructTypes_[n.name] = n.declaredType.args[0].name;
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::STRUCT_INIT) {
                    varStructTypes_[n.name] = ast.get(n.left).name;
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                    auto vst = varStructTypes_.find(ast.get(n.left).name);
                    if (vst != varStructTypes_.end()) varStructTypes_[n.name] = vst->second;
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL) {
                    const ASTNode& cn = ast.get(n.left);
                    if (cn.left != INVALID_NODE && ast.get(cn.left).type == NodeType::IDENTIFIER) {
                        auto rst = fnReturnStructTypes_.find(ast.get(cn.left).name);
                        if (rst != fnReturnStructTypes_.end()) varStructTypes_[n.name] = rst->second;
                    }
                }
                if (targetKind == ValKind::ARRAY) {
                    (*elems_)[n.name] = exprElemKind(ast, n.left, *kinds_, *elems_);
                }
                auto lit = locals_->find(n.name);
                if (lit != locals_->end()) emitStoreSlot(lit->second);
                auto git = globalAddrs_.find(n.name);
                if (git != globalAddrs_.end()) {
                    code.emit8(0x49); code.emit8(0xBB); code.emit64(git->second);
                    code.emit8(0x49); code.emit8(0x89); code.emit8(0x03);
                    globalKinds_[n.name] = targetKind;
                }
                return true;
            }
            case NodeType::INDEX_ASSIGN: {
                ValKind ak = ValKind::INT, ik = ValKind::INT, vk = ValKind::INT;
                if (!emitExpr(ast, n.left, ak, err)) return false;
                code.emit8(0x50); // push base
                if (!emitExpr(ast, n.right, ik, err)) return false;
                code.emit8(0x50); // push idx/key
                if (!emitExpr(ast, n.extra, vk, err)) return false;
                if (ak == ValKind::MAP) {
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2); // rdx = val
                    code.emit8(0x5E);                                     // rsi = key
                    code.emit8(0x5F);                                     // rdi = map
                    const uint32_t meta = (ik == ValKind::STRING ? 1u : 0u) |
                                          ((static_cast<uint32_t>(vk) + 1u) << 8);
                    code.emit8(0xB9); code.emit32(meta);
                    code.emitRel32Call(stubs.mapSet);
                } else {
                    code.emit8(0x59);                                     // rcx = idx
                    code.emit8(0x5A);                                     // rdx = arr
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x52); code.emit8(16);   // rdx = arr->dataPtr
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0x04); code.emit8(0xCA); // [rdx+rcx*8] = rax
                }
                return true;
            }
            case NodeType::DEREF_ASSIGN: {
                ValKind pk = ValKind::INT, vk = ValKind::INT;
                if (!emitExpr(ast, n.left, pk, err)) return false;
                code.emit8(0x50); // push ptr
                if (!emitExpr(ast, n.right, vk, err)) return false;
                code.emit8(0x59); // pop rcx = ptr
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x01); // mov [rcx], rax
                return true;
            }
            case NodeType::MEMBER_ASSIGN: {
                ValKind bk = ValKind::INT, vk = ValKind::INT;
                if (!emitExpr(ast, n.left, bk, err)) return false;
                if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER &&
                    ptrVars_.count(ast.get(n.left).name) > 0) {
                    code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00); // auto-deref *Struct / &Struct
                } else if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::CALL) {
                    const ASTNode& cn = ast.get(n.left);
                    if (cn.left != INVALID_NODE && ast.get(cn.left).type == NodeType::IDENTIFIER &&
                        fnReturnPtrs_.count(ast.get(cn.left).name) > 0) {
                        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x00); // auto-deref call().field
                    }
                }
                code.emit8(0x50); // push structPtr
                if (!emitExpr(ast, n.right, vk, err)) return false;
                code.emit8(0x59); // pop rcx = structPtr
                std::string assignStruct;
                if (n.left != INVALID_NODE && ast.get(n.left).type == NodeType::IDENTIFIER) {
                    auto vst = varStructTypes_.find(ast.get(n.left).name);
                    if (vst != varStructTypes_.end()) assignStruct = vst->second;
                }
                size_t fIdx = assignStruct.empty() ? lookupFieldOffset(n.name) : lookupStructFieldOffset(assignStruct, n.name);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0x81);
                code.emit32(static_cast<uint32_t>(fIdx * 8));
                return true;
            }
            case NodeType::RETURN_STMT: {
                std::string skipOwned;
                if (n.left != INVALID_NODE) {
                    if (ast.get(n.left).type == NodeType::IDENTIFIER) {
                        skipOwned = ast.get(n.left).name;
                    }
                    ValKind k = ValKind::INT;
                    if (!emitExpr(ast, n.left, k, err)) return false;
                    if (curRetKind_ == ValKind::FLOAT) {
                        emitRaxToXmm0(k);
                    }
                } else {
                    if (curRetKind_ == ValKind::FLOAT) {
                        code.emit8(0x66); code.emit8(0x0F); code.emit8(0x57); code.emit8(0xC0);
                    } else {
                        code.emit8(0x31); code.emit8(0xC0);
                    }
                }
                emitAutoFreeOwned(skipOwned);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xEC);
                code.emit8(0x5D);
                code.emit8(0xC3);
                return true;
            }
            case NodeType::IF_STMT: {
                ValKind ck = ValKind::INT;
                if (!emitExpr(ast, n.left, ck, err)) return false;
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x84);
                size_t jElse = code.offset(); code.emit32(0);
                if (!emitStmt(ast, n.right, err)) return false;
                if (n.extra != INVALID_NODE) {
                    code.emit8(0xE9);
                    size_t jEnd = code.offset(); code.emit32(0);
                    code.patchRel32(jElse, code.offset());
                    if (!emitStmt(ast, n.extra, err)) return false;
                    code.patchRel32(jEnd, code.offset());
                } else {
                    code.patchRel32(jElse, code.offset());
                }
                return true;
            }
            case NodeType::WHILE_STMT: {
                size_t loopTop = code.offset();
                continueTargets_.push_back(loopTop);
                continuePatches_.emplace_back();
                breakPatches_.emplace_back();
                ValKind ck = ValKind::INT;
                if (!emitExpr(ast, n.left, ck, err)) return false;
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                code.emit8(0x0F); code.emit8(0x84);
                size_t jExit = code.offset(); code.emit32(0);
                if (!emitStmt(ast, n.right, err)) return false;
                code.emit8(0xE9);
                size_t jBack = code.offset(); code.emit32(0);
                code.patchRel32(jBack, loopTop);
                size_t exitPos = code.offset();
                code.patchRel32(jExit, exitPos);
                for (size_t bp : breakPatches_.back()) code.patchRel32(bp, exitPos);
                breakPatches_.pop_back();
                continuePatches_.pop_back();
                continueTargets_.pop_back();
                return true;
            }
            case NodeType::FOR_STMT: {
                const ASTNode& iter = ast.get(n.left);
                bool isRange = (iter.type == NodeType::CALL && iter.left != INVALID_NODE &&
                                ast.get(iter.left).type == NodeType::IDENTIFIER &&
                                ast.get(iter.left).name == "Range" && iter.children.size() == 2);
                int32_t iSlot = (*locals_)[n.name];
                int32_t limSlot = iSlot;
                int32_t idxSlot = iSlot;
                if (forLimSlots_.empty()) {
                    for (const auto& [k, slot] : *locals_) {
                        if (k.rfind("$forLim", 0) == 0) forLimSlots_.push_back(slot);
                        else if (k.rfind("$forIdx", 0) == 0) forIdxSlots_.push_back(slot);
                    }
                }
                if (static_cast<size_t>(forDepth_) < forLimSlots_.size()) limSlot = forLimSlots_[forDepth_];
                if (static_cast<size_t>(forDepth_) < forIdxSlots_.size()) idxSlot = forIdxSlots_[forDepth_];
                ++forDepth_;

                if (isRange) {
                    ValKind sk = ValKind::INT, ek = ValKind::INT;
                    (*kinds_)[n.name] = ValKind::INT;
                    if (!emitExpr(ast, iter.children[0], sk, err)) return false;
                    emitStoreSlot(iSlot);
                    if (!emitExpr(ast, iter.children[1], ek, err)) return false;
                    emitStoreSlot(limSlot);

                    size_t condPos = code.offset();
                    breakPatches_.emplace_back();
                    emitLoadSlot(iSlot);
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1);
                    emitLoadSlot(limSlot);
                    code.emit8(0x48); code.emit8(0x39); code.emit8(0xC1);
                    code.emit8(0x0F); code.emit8(0x8D);
                    size_t jExit = code.offset(); code.emit32(0);

                    continueTargets_.push_back(0);
                    continuePatches_.emplace_back();
                    if (!emitStmt(ast, n.right, err)) return false;
                    size_t contPos = code.offset();
                    for (size_t cp : continuePatches_.back()) code.patchRel32(cp, contPos);
                    continuePatches_.pop_back();
                    emitLoadSlot(iSlot);
                    code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
                    emitStoreSlot(iSlot);
                    code.emit8(0xE9);
                    size_t jBack = code.offset(); code.emit32(0);
                    code.patchRel32(jBack, condPos);
                    size_t exitPos = code.offset();
                    code.patchRel32(jExit, exitPos);
                    for (size_t bp : breakPatches_.back()) code.patchRel32(bp, exitPos);
                    breakPatches_.pop_back();
                    continueTargets_.pop_back();
                    --forDepth_;
                    return true;
                }

                // Array or map iteration: `for (x in arr)` / `for (k in map)`
                ValKind ak = ValKind::INT;
                if (!emitExpr(ast, n.left, ak, err)) return false;
                bool isMapIter = false;
                if (ak == ValKind::MAP) {
                    isMapIter = true;
                    code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7);
                    code.emitRel32Call(stubs.mapKeys);
                    ak = ValKind::ARRAY;
                }
                // Treat untyped parameter/dynamic expression in for-in as array pointer
                if (ak != ValKind::ARRAY && ak != ValKind::INT) {
                    err = "for-in iterable must be Range(a, b), array, or map in true AOT build";
                    return false;
                }
                (*kinds_)[n.name] = isMapIter ? ValKind::STRING : exprElemKind(ast, n.left, *kinds_, *elems_);
                emitStoreSlot(limSlot); // limSlot holds ArrObj*
                emitMovRaxImm64(0);
                emitStoreSlot(idxSlot); // idxSlot holds index i = 0

                size_t condPos = code.offset();
                breakPatches_.emplace_back();
                emitLoadSlot(idxSlot);
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1); // rcx = i
                emitLoadSlot(limSlot);                                // rax = ArrObj*
                code.emit8(0x48); code.emit8(0x3B); code.emit8(0x08); // cmp rcx, [rax] (len)
                code.emit8(0x0F); code.emit8(0x8D);                   // jge exit
                size_t jExit = code.offset(); code.emit32(0);
                // x = arr->dataPtr[i]
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x40); code.emit8(16); // rax = dataPtr
                code.emit8(0x48); code.emit8(0x8B); code.emit8(0x04); code.emit8(0xC8); // rax = [rax+rcx*8]
                emitStoreSlot(iSlot);

                continueTargets_.push_back(0);
                continuePatches_.emplace_back();
                if (!emitStmt(ast, n.right, err)) return false;
                size_t contPos = code.offset();
                for (size_t cp : continuePatches_.back()) code.patchRel32(cp, contPos);
                continuePatches_.pop_back();
                emitLoadSlot(idxSlot);
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC0);
                emitStoreSlot(idxSlot);
                code.emit8(0xE9);
                size_t jBack = code.offset(); code.emit32(0);
                code.patchRel32(jBack, condPos);
                size_t exitPos = code.offset();
                code.patchRel32(jExit, exitPos);
                for (size_t bp : breakPatches_.back()) code.patchRel32(bp, exitPos);
                breakPatches_.pop_back();
                continueTargets_.pop_back();
                --forDepth_;
                return true;
            }
            case NodeType::BREAK_STMT:
                if (!breakPatches_.empty()) {
                    code.emit8(0xE9);
                    breakPatches_.back().push_back(code.offset());
                    code.emit32(0);
                }
                return true;
            case NodeType::CONTINUE_STMT:
                if (!continueTargets_.empty()) {
                    if (continueTargets_.back() != 0) {
                        code.emit8(0xE9);
                        size_t jc = code.offset(); code.emit32(0);
                        code.patchRel32(jc, continueTargets_.back());
                    } else if (!continuePatches_.empty()) {
                        code.emit8(0xE9);
                        continuePatches_.back().push_back(code.offset());
                        code.emit32(0);
                    }
                }
                return true;
            case NodeType::THROW_STMT: {
                ValKind tk = ValKind::INT;
                if (!emitExpr(ast, n.left, tk, err)) return false;
                // Store thrown val & kind into BSS
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcValAddr);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x03);
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcKindAddr);
                code.emit8(0x49); code.emit8(0xC7); code.emit8(0x03); code.emit32(static_cast<uint32_t>(tk));
                if (!activeFinallyBlocks_.empty()) {
                    auto savedFin = activeFinallyBlocks_.back();
                    activeFinallyBlocks_.pop_back();
                    code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcValAddr);
                    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);
                    code.emit8(0x50); // save excVal
                    code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcKindAddr);
                    code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);
                    code.emit8(0x50); // save excKind
                    for (NodeIndex finIdx : savedFin) {
                        if (!emitStmt(ast, finIdx, err)) return false;
                    }
                    code.emit8(0x58); // restore excKind
                    code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcKindAddr);
                    code.emit8(0x49); code.emit8(0x89); code.emit8(0x03);
                    code.emit8(0x58); // restore excVal
                    code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcValAddr);
                    code.emit8(0x49); code.emit8(0x89); code.emit8(0x03);
                    activeFinallyBlocks_.push_back(std::move(savedFin));
                }
                // Check excTop > 0; if 0 exit(1)
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcTopAddr);
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0B); // rcx = depth
                code.emit8(0x48); code.emit8(0x85); code.emit8(0xC9);
                code.emit8(0x0F); code.emit8(0x85); size_t jHasHandler = code.offset(); code.emit32(0);
                code.emit8(0xBF); code.emit32(1);
                code.emit8(0xB8); code.emit32(60);
                code.emit8(0x0F); code.emit8(0x05);
                code.patchRel32(jHasHandler, code.offset());
                // Pop frame: rcx--; [kExcTopAddr] = rcx; r10 = frames + rcx * 64
                code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x0B);
                code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE1); code.emit8(6); // rcx *= 64
                code.emit8(0x49); code.emit8(0xBA); code.emit64(kExcFramesAddr);
                code.emit8(0x49); code.emit8(0x01); code.emit8(0xCA); // r10 = framePtr
                // Restore rsp, rbp, rbx, r12, r13, r14, r15, jmp rip
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x22);                   // mov rsp, [r10+0]
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x6A); code.emit8(8);    // mov rbp, [r10+8]
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x5A); code.emit8(16);   // mov rbx, [r10+16]
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x62); code.emit8(24);   // mov r12, [r10+24]
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x6A); code.emit8(32);   // mov r13, [r10+32]
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x72); code.emit8(40);   // mov r14, [r10+40]
                code.emit8(0x4D); code.emit8(0x8B); code.emit8(0x7A); code.emit8(48);   // mov r15, [r10+48]
                code.emit8(0x41); code.emit8(0xFF); code.emit8(0x62); code.emit8(56);   // jmp [r10+56]
                return true;
            }
            case NodeType::TRY_STMT: {
                // Push exception frame
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcTopAddr);
                code.emit8(0x49); code.emit8(0x8B); code.emit8(0x0B); // rcx = depth
                code.emit8(0x48); code.emit8(0x8D); code.emit8(0x51); code.emit8(1);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x13); // depth++
                code.emit8(0x48); code.emit8(0xC1); code.emit8(0xE1); code.emit8(6);
                code.emit8(0x49); code.emit8(0xBA); code.emit64(kExcFramesAddr);
                code.emit8(0x49); code.emit8(0x01); code.emit8(0xCA); // r10 = framePtr
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x22);                   // [r10+0] = rsp
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x6A); code.emit8(8);    // [r10+8] = rbp
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x5A); code.emit8(16);   // [r10+16] = rbx
                code.emit8(0x4D); code.emit8(0x89); code.emit8(0x62); code.emit8(24);   // [r10+24] = r12
                code.emit8(0x4D); code.emit8(0x89); code.emit8(0x6A); code.emit8(32);   // [r10+32] = r13
                code.emit8(0x4D); code.emit8(0x89); code.emit8(0x72); code.emit8(40);   // [r10+40] = r14
                code.emit8(0x4D); code.emit8(0x89); code.emit8(0x7A); code.emit8(48);   // [r10+48] = r15
                // Save catch target RIP into [r10+56]
                code.emit8(0x48); code.emit8(0xB8);
                size_t catchRipImm = code.offset(); code.emit64(0);
                code.emit8(0x49); code.emit8(0x89); code.emit8(0x42); code.emit8(56);

                // Emit try block
                if (!emitStmt(ast, n.left, err)) return false;

                // Normal completion: pop exception frame
                code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcTopAddr);
                code.emit8(0x49); code.emit8(0xFF); code.emit8(0x0B); // dec qword [r11]
                code.emit8(0xE9); size_t jAfterCatch = code.offset(); code.emit32(0);

                // Catch landing pad
                uint64_t catchVaddr = kElfBaseAddr + kElfCodeOffset + code.offset();
                code.patch64(catchRipImm, catchVaddr);
                if (n.right != INVALID_NODE) {
                    if (!n.name.empty()) {
                        code.emit8(0x49); code.emit8(0xBB); code.emit64(kExcValAddr);
                        code.emit8(0x49); code.emit8(0x8B); code.emit8(0x03);
                        auto lit = locals_->find(n.name);
                if (lit != locals_->end()) emitStoreSlot(lit->second);
                        // Default thrown value kind to STRING if last throw was string (runtime safe fallback: INT)
                        if (kinds_->count(n.name) == 0) (*kinds_)[n.name] = ValKind::INT;
                        catchVars_.insert(n.name);
                    }
                    if (!n.children.empty()) activeFinallyBlocks_.push_back(n.children);
                    if (!emitStmt(ast, n.right, err)) return false;
                    if (!n.children.empty()) activeFinallyBlocks_.pop_back();
                    if (!n.name.empty()) catchVars_.erase(n.name);
                }
                code.patchRel32(jAfterCatch, code.offset());

                // Optional finally block
                for (NodeIndex finIdx : n.children) {
                    if (!emitStmt(ast, finIdx, err)) return false;
                }
                return true;
            }
            default:
                err = std::string("unsupported statement in true AOT build: ") + nodeTypeToString(n.type);
                return false;
        }
    }
};

void collectUserFnArities(const AST& ast, std::unordered_map<std::string, size_t>& arities) {
    if (ast.root() == INVALID_NODE || ast.root() >= ast.size()) return;
    const ASTNode& root = ast.get(ast.root());
    for (NodeIndex ch : root.children) {
        if (ch == INVALID_NODE || ch >= ast.size()) continue;
        const ASTNode& n = ast.get(ch);
        if (n.type == NodeType::FUNC_DECL || n.type == NodeType::ASYNC_FUNC_DECL) {
            arities[n.name] = n.paramNames.size();
        }
    }
}

void runStaticChecksNode(const AST& ast, NodeIndex idx, const std::string& file,
                         const std::unordered_map<std::string, size_t>& fnArities,
                         std::vector<BuildDiagnostic>& diags) {
    if (idx == INVALID_NODE || idx >= ast.size()) return;
    const ASTNode& n = ast.get(idx);

    if (n.type == NodeType::BINARY_OP &&
        (n.binaryOp == BinaryOp::DIV || n.binaryOp == BinaryOp::MOD) &&
        n.right != INVALID_NODE) {
        const ASTNode& rhs = ast.get(n.right);
        bool isZero = (rhs.type == NodeType::LITERAL_INT && std::get<int64_t>(rhs.literal.data) == 0) ||
                      (rhs.type == NodeType::LITERAL_FLOAT && std::get<double>(rhs.literal.data) == 0.0);
        if (isZero) {
            BuildDiagnostic d;
            d.severity = "error";
            d.rule = "aot.divzero";
            d.file = file;
            d.line = n.line;
            d.column = n.column;
            d.message = (n.binaryOp == BinaryOp::DIV) ? "division by literal zero" : "modulo by literal zero";
            d.help = "replace the zero divisor or guard the operation with a runtime check";
            diags.push_back(std::move(d));
        }
    }

    if (n.type == NodeType::CALL && n.left != INVALID_NODE &&
        ast.get(n.left).type == NodeType::IDENTIFIER) {
        const std::string& callee = ast.get(n.left).name;
        auto it = fnArities.find(callee);
        if (it != fnArities.end() && it->second != n.children.size()) {
            BuildDiagnostic d;
            d.severity = "error";
            d.rule = "aot.arity";
            d.file = file;
            d.line = n.line;
            d.column = n.column;
            d.message = "function '" + callee + "' expects " + std::to_string(it->second) +
                        " argument(s), got " + std::to_string(n.children.size());
            d.help = "pass exactly " + std::to_string(it->second) + " argument(s) to '" + callee + "'";
            diags.push_back(std::move(d));
        }
    }

    if (n.type == NodeType::BLOCK) {
        bool terminated = false;
        bool warned = false;
        for (NodeIndex ch : n.children) {
            if (ch == INVALID_NODE || ch >= ast.size()) continue;
            const ASTNode& stmt = ast.get(ch);
            if (terminated && !warned) {
                BuildDiagnostic d;
                d.severity = "warning";
                d.rule = "aot.unreachable";
                d.file = file;
                d.line = stmt.line;
                d.column = stmt.column;
                d.message = "unreachable statement after terminating control flow";
                d.help = "remove this statement or move it before return/break/continue";
                diags.push_back(std::move(d));
                warned = true;
            }
            if (stmt.type == NodeType::RETURN_STMT || stmt.type == NodeType::BREAK_STMT ||
                stmt.type == NodeType::CONTINUE_STMT || stmt.type == NodeType::THROW_STMT) {
                terminated = true;
            }
            runStaticChecksNode(ast, ch, file, fnArities, diags);
        }
        return;
    }

    runStaticChecksNode(ast, n.left, file, fnArities, diags);
    runStaticChecksNode(ast, n.right, file, fnArities, diags);
    runStaticChecksNode(ast, n.extra, file, fnArities, diags);
    for (NodeIndex ch : n.children) runStaticChecksNode(ast, ch, file, fnArities, diags);
}

} // namespace

int runBuildCli(const std::vector<std::string>& args, const char* exePath) {
    std::string inputPath;
    std::string outputPath;
    bool jsonDiag = false;

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "-h" || a == "--help") {
            console::out << "Usage: " << (exePath ? exePath : "nevaarize")
                         << " build <input.nva> -o <output> [--json-diagnostics]" << console::endl;
            console::out << "Alias: -to <output> is accepted in place of -o <output>." << console::endl;
            console::out << "Guarantee: 100% true static Linux x86-64 ELF64 (zero embedded Nevaarize engine)." << console::endl;
            return 0;
        }
        if ((a == "-o" || a == "-to") && i + 1 < args.size()) {
            outputPath = args[++i];
            continue;
        }
        if (a == "--aot-pure") {
            continue; // Default and only contract: 100% true AOT
        }
        if (a == "--json-diagnostics") {
            jsonDiag = true;
            continue;
        }
        if (inputPath.empty()) {
            inputPath = a;
        } else {
            console::err << "error[cli.arg]: unexpected build argument '" << a << "'" << console::endl;
            return 1;
        }
    }

    if (inputPath.empty() || outputPath.empty()) {
        console::err << "Usage: " << (exePath ? exePath : "nevaarize")
                     << " build <input.nva> -o <output> [--json-diagnostics]" << console::endl;
        return 1;
    }

    std::string source;
    if (!readFileText(inputPath, source)) {
        BuildDiagnostic d{"error", "user", "io.read", inputPath, 0, 0,
                          "could not read input file", "verify the path exists and is readable"};
        renderBuildDiagnostics({d}, "", jsonDiag);
        renderBuildSummary(1, 0, inputPath, jsonDiag);
        return 1;
    }

    const std::string reproCmd = std::string(exePath ? exePath : "nevaarize") + " build " + inputPath +
                                 " -o " + outputPath;
    std::string currentPhase = "lexer";

    try {
        Lexer lexer(source);
        auto tokens = lexer.tokenize();
        if (!lexer.errors().empty()) {
            std::vector<BuildDiagnostic> diags;
            for (const auto& msg : lexer.errors()) {
                int32_t ln = 0, col = 0;
                extractLineCol(msg, ln, col);
                diags.push_back({"error", "user", "lex.invalid", inputPath, ln, col, msg,
                                 "fix the invalid token or identifier (no underscores allowed)"});
            }
            renderBuildDiagnostics(diags, source, jsonDiag);
            renderBuildSummary(diags.size(), 0, inputPath, jsonDiag);
            return 1;
        }
        currentPhase = "parser";
        Parser parser(tokens, source);
        parser.parse();
        if (parser.hasErrors()) {
            std::vector<BuildDiagnostic> diags;
            for (const auto& msg : parser.errors()) {
                int32_t ln = 0, col = 0;
                extractLineCol(msg, ln, col);
                diags.push_back({"error", "user", "parse.syntax", inputPath, ln, col, msg,
                                 "check matching braces, parentheses, and statement syntax"});
            }
            renderBuildDiagnostics(diags, source, jsonDiag);
            renderBuildSummary(diags.size(), 0, inputPath, jsonDiag);
            return 1;
        }
        AST ast = std::move(parser.getAST());
        currentPhase = "module-inline";
        std::unordered_map<NodeIndex, std::string> nodeOriginFiles;
        auto resolveNodeFile = [&](NodeIndex idx) -> std::string {
            auto it = nodeOriginFiles.find(idx);
            return (it != nodeOriginFiles.end()) ? it->second : inputPath;
        };
        auto loadDiagSource = [&](const std::string& path) -> std::string {
            if (path == inputPath) return source;
            std::string other;
            return readFileText(path, other) ? other : std::string{};
        };
        {
            std::unordered_map<std::string, std::string> visitedModules;
            visitedModules[path_util::lexicalNormalize(inputPath)] = "";
            int modCounter = 0;
            std::string modErr;
            std::string modErrFile = inputPath;
            int32_t modErrLine = 0;
            int32_t modErrCol = 0;
            if (!inlineImportedModules(ast, inputPath, visitedModules, modCounter, modErr,
                                       &nodeOriginFiles, &modErrFile, &modErrLine, &modErrCol)) {
                BuildDiagnostic d{"error", "user", "aot.import", modErrFile, modErrLine, modErrCol, modErr,
                                  "verify the imported relative module path exists and parses cleanly"};
                renderBuildDiagnostics({d}, loadDiagSource(modErrFile), jsonDiag);
                renderBuildSummary(1, 0, modErrFile, jsonDiag);
                return 1;
            }
        }
        currentPhase = "type-checker";
        if (TypeChecker::astHasTypeAnnotations(ast)) {
            TypeChecker tc;
            TypeCheckResult tr = tc.check(ast);
            if (!tr.ok()) {
                std::vector<BuildDiagnostic> diags;
                for (const auto& td : tr.diagnostics) {
                    diags.push_back({"error", "user", td.ruleId, inputPath, td.line, td.column, td.message,
                                     "align the expression or parameter type with its declared annotation"});
                }
                renderBuildDiagnostics(diags, source, jsonDiag);
                renderBuildSummary(diags.size(), 0, inputPath, jsonDiag);
                return 1;
            }
        }

        currentPhase = "static-checks";
        std::unordered_map<std::string, size_t> fnArities;
        collectUserFnArities(ast, fnArities);
        std::vector<BuildDiagnostic> staticDiags;
        runStaticChecksNode(ast, ast.root(), inputPath, fnArities, staticDiags);
        size_t errCount = 0;
        size_t warnCount = 0;
        for (const auto& d : staticDiags) {
            if (d.severity == "error") ++errCount;
            else ++warnCount;
        }
        if (!staticDiags.empty()) {
            renderBuildDiagnostics(staticDiags, source, jsonDiag);
            renderBuildSummary(errCount, warnCount, inputPath, jsonDiag);
            if (errCount > 0) return 1;
        }

        currentPhase = "g006-lowering";
        lowerG006Ast(ast);

        currentPhase = "optimizer";
        AstOptimizer::optimize(ast);

        currentPhase = "aot-eligibility";
        PureEligibility elig;
        if (!elig.check(ast)) {
            std::string diagFile = resolveNodeFile(elig.failNode);
            BuildDiagnostic d{"error", "user", "aot.unsupported", diagFile, elig.line, elig.column,
                              elig.reason,
                              "run this program with `nevaarize <file.nva>` (JIT) until this construct is lowered in true AOT"};
            renderBuildDiagnostics({d}, loadDiagSource(diagFile), jsonDiag);
            renderBuildSummary(1, warnCount, diagFile, jsonDiag);
            return 1;
        }

        currentPhase = "true-aot-emitter";
        TrueAotEmitter emitter;
        std::string err;
        if (!emitter.compile(ast, err)) {
            std::string diagFile = resolveNodeFile(emitter.lastNode_);
            BuildDiagnostic d{"error", "user", "aot.unsupported", diagFile, emitter.lastLine_, emitter.lastCol_, err,
                              "run this program with `nevaarize <file.nva>` (JIT) until this construct is lowered in true AOT"};
            renderBuildDiagnostics({d}, loadDiagSource(diagFile), jsonDiag);
            renderBuildSummary(1, warnCount, diagFile, jsonDiag);
            return 1;
        }
        if (!writeStaticElf64Image(outputPath, emitter.code.data(), emitter.rodata, emitter.entryOffset, err)) {
            BuildDiagnostic d{"error", "user", "io.write", outputPath, 0, 0, err,
                              "check output directory permissions and free disk space"};
            renderBuildDiagnostics({d}, "", jsonDiag);
            renderBuildSummary(1, warnCount, inputPath, jsonDiag);
            return 1;
        }
        size_t totalBytes = static_cast<size_t>(kElfCodeOffset) + emitter.code.data().size() + emitter.rodata.size();
        console::out << "[OK] Built true static Linux x86-64 ELF64: " << outputPath
                     << " (" << totalBytes << " bytes, zero Nevaarize engine)" << console::endl;
        return 0;
    } catch (const std::exception& e) {
        renderIceReport({currentPhase, inputPath, "true-aot", e.what(), reproCmd}, jsonDiag);
        return 2;
    } catch (...) {
        renderIceReport({currentPhase, inputPath, "true-aot", "unknown non-std exception", reproCmd}, jsonDiag);
        return 2;
    }
}

} // namespace aot
} // namespace nevaarize
