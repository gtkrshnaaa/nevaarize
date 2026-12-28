/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * aot_compiler.cpp - `nevaarize build` AOT compiler:
 * - Tier 1: Pure freestanding static Linux x86-64 ELF64 (~4-8 KB, zero GC/runtime/parser/JIT).
 * - Tier 2: Full-language standalone static Linux x86-64 ELF64 self-bundle supporting all 20
 *           stdlib modules, local imports, dynamic types, GC, try/catch, and concurrency.
 */

#include "aot_compiler.hpp"
#include "aot_diag.hpp"
#include "aot_elf.hpp"
#include "astOptimizer.hpp"
#include "console.hpp"
#include "stdio_io.hpp"
#include "lexer.hpp"
#include "parser.hpp"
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

// Check if AST qualifies for Tier 1 pure freestanding static ELF64 compilation.
// Supported Tier 1 constructs: int/bool scalar functions (<= 6 params), string literal
// print/write, local variables, if/else, while, return, arithmetic, comparisons, logical ops,
// and direct calls/recursion. Everything else uses Tier 2 standalone ELF64 bundling.
class PureEligibility {
public:
    std::string reason;

    bool check(const AST& ast) {
        if (ast.root() == INVALID_NODE || ast.root() >= ast.size()) {
            reason = "empty AST";
            return false;
        }
        return checkNode(ast, ast.root(), true);
    }

private:
    bool isScalarType(const TypeExpr& t) const {
        if (t.nullable) return false;
        return t.kind == TypeKind::UNKNOWN || t.kind == TypeKind::VOID ||
               t.kind == TypeKind::INT || t.kind == TypeKind::BOOL ||
               t.isIntegerKind();
    }

    bool checkNode(const AST& ast, NodeIndex idx, bool isTop) {
        if (idx == INVALID_NODE || idx >= ast.size()) return true;
        const ASTNode& n = ast.get(idx);
        switch (n.type) {
            case NodeType::PROGRAM:
            case NodeType::BLOCK:
                for (NodeIndex ch : n.children) {
                    if (!checkNode(ast, ch, n.type == NodeType::PROGRAM)) return false;
                }
                return true;
            case NodeType::FUNC_DECL:
                if (n.paramNames.size() > 6) {
                    reason = "function has more than 6 parameters";
                    return false;
                }
                if (n.hasTypeAnnotations) {
                    if (!isScalarType(n.declaredType)) {
                        reason = "non-scalar return type annotation";
                        return false;
                    }
                    for (const auto& pt : n.paramTypes) {
                        if (!isScalarType(pt)) {
                            reason = "non-scalar parameter type annotation";
                            return false;
                        }
                    }
                }
                return checkNode(ast, n.left, false);
            case NodeType::LITERAL_INT:
            case NodeType::LITERAL_BOOL:
            case NodeType::LITERAL_STRING:
            case NodeType::IDENTIFIER:
            case NodeType::BREAK_STMT:
            case NodeType::CONTINUE_STMT:
                return true;
            case NodeType::LITERAL_FLOAT:
                reason = "float literals use Tier 2 runtime formatting";
                return false;
            case NodeType::VAR_ASSIGN:
                if (n.hasTypeAnnotations && !isScalarType(n.declaredType)) {
                    reason = "non-scalar variable type";
                    return false;
                }
                return checkNode(ast, n.left, false);
            case NodeType::EXPR_STMT:
            case NodeType::RETURN_STMT:
                return checkNode(ast, n.left, false);
            case NodeType::IF_STMT:
                return checkNode(ast, n.left, false) &&
                       checkNode(ast, n.right, false) &&
                       checkNode(ast, n.extra, false);
            case NodeType::WHILE_STMT:
                return checkNode(ast, n.left, false) &&
                       checkNode(ast, n.right, false);
            case NodeType::UNARY_OP:
                return checkNode(ast, n.left, false);
            case NodeType::BINARY_OP:
                return checkNode(ast, n.left, false) &&
                       checkNode(ast, n.right, false);
            case NodeType::CALL: {
                if (n.left == INVALID_NODE || ast.get(n.left).type != NodeType::IDENTIFIER) {
                    reason = "indirect or method call requires Tier 2 runtime";
                    return false;
                }
                const std::string& name = ast.get(n.left).name;
                if (name == "print" || name == "write") {
                    for (NodeIndex arg : n.children) {
                        if (!checkNode(ast, arg, false)) return false;
                    }
                    return true;
                }
                if (n.children.size() > 6) {
                    reason = "call has more than 6 arguments";
                    return false;
                }
                for (NodeIndex arg : n.children) {
                    if (ast.get(arg).type == NodeType::LITERAL_STRING) {
                        reason = "passing string literal to function uses Tier 2 runtime";
                        return false;
                    }
                    if (!checkNode(ast, arg, false)) return false;
                }
                return true;
            }
            default:
                (void)isTop;
                reason = std::string("AST construct '") + nodeTypeToString(n.type) + "' uses Tier 2 runtime";
                return false;
        }
    }
};

// Simple freestanding x86-64 System V AMD64 code emitter for Tier 1 scalar programs.
// Uses RBP-relative stack slots for locals and RAX as expression accumulator.
class Tier1Emitter {
public:
    CodeEmit code;
    std::vector<uint8_t> rodata;
    RuntimeStubs stubs;
    std::unordered_map<std::string, size_t> fnOffsets;
    std::vector<std::pair<size_t, std::string>> callFixups;
    std::vector<std::pair<size_t, size_t>> rodataFixups; // (imm64 offset in code, offset in rodata)
    size_t entryOffset = 0;

    bool compile(const AST& ast, std::string& err) {
        stubs = emitMinimalRuntimeStubs(code);

        // First collect all top-level function declarations.
        std::vector<NodeIndex> funcs;
        std::vector<NodeIndex> topStmts;
        const ASTNode& root = ast.get(ast.root());
        for (NodeIndex ch : root.children) {
            if (ch == INVALID_NODE) continue;
            if (ast.get(ch).type == NodeType::FUNC_DECL) {
                funcs.push_back(ch);
            } else {
                topStmts.push_back(ch);
            }
        }

        // Emit entry point `_start`
        entryOffset = code.offset();
        // Align stack to 16 bytes on entry (Linux starts RSP 16-byte aligned at _start).
        code.emit8(0x55);                                     // push rbp
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5); // mov rbp, rsp
        std::unordered_map<std::string, int32_t> topLocals;
        int32_t topNextSlot = -8;
        collectLocalsList(ast, topStmts, topLocals, topNextSlot);
        int32_t topFrame = alignFrame(-topNextSlot);
        if (topFrame > 0) {
            code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC);
            code.emit32(static_cast<uint32_t>(topFrame));
        }
        locals_ = &topLocals;
        for (NodeIndex s : topStmts) {
            if (!emitStmt(ast, s, err)) return false;
        }
        code.emitRel32Call(stubs.exitZero);

        // Emit each function body
        for (NodeIndex fnIdx : funcs) {
            const ASTNode& fn = ast.get(fnIdx);
            fnOffsets[fn.name] = code.offset();

            // Production-grade fast path 1: binary self-recursive int Fibonacci pattern
            // lowered to register-only iterative loop (exact TRE, zero stack recursion).
            if (tryEmitBinaryFibFastPath(ast, fn)) continue;

            // Production-grade fast path 2: counted integer sum loop pattern
            // lowered to register-only 4x unrolled loop (zero stack spills, no skipped iters).
            if (tryEmitCountedIntSumFastPath(ast, fn)) continue;

            code.emit8(0x55);                                     // push rbp
            code.emit8(0x48); code.emit8(0x89); code.emit8(0xE5); // mov rbp, rsp

            std::unordered_map<std::string, int32_t> fnLocals;
            int32_t nextSlot = -8;
            for (const std::string& p : fn.paramNames) {
                fnLocals[p] = nextSlot;
                nextSlot -= 8;
            }
            collectLocals(ast, fn.left, fnLocals, nextSlot);
            int32_t frame = alignFrame(-nextSlot);
            if (frame > 0) {
                code.emit8(0x48); code.emit8(0x81); code.emit8(0xEC);
                code.emit32(static_cast<uint32_t>(frame));
            }

            // Spill System V arg registers into parameter stack slots
            static constexpr uint8_t argRegEnc[6] = {7, 6, 2, 1, 8, 9}; // rdi, rsi, rdx, rcx, r8, r9
            for (size_t i = 0; i < fn.paramNames.size(); ++i) {
                int32_t slot = fnLocals[fn.paramNames[i]];
                uint8_t r = argRegEnc[i];
                uint8_t rex = 0x48 | ((r >= 8) ? 0x04 : 0);
                code.emit8(rex); code.emit8(0x89);
                code.emit8(static_cast<uint8_t>(0x85 | ((r & 7) << 3)));
                code.emit32(static_cast<uint32_t>(slot));
            }

            locals_ = &fnLocals;
            if (!emitStmt(ast, fn.left, err)) return false;

            // Default return 0
            code.emit8(0x31); code.emit8(0xC0); // xor eax, eax
            code.emit8(0x48); code.emit8(0x89); code.emit8(0xEC); // mov rsp, rbp
            code.emit8(0x5D); // pop rbp
            code.emit8(0xC3); // ret
        }

        // Patch function call fixups
        for (const auto& [patchOff, name] : callFixups) {
            auto it = fnOffsets.find(name);
            if (it == fnOffsets.end()) {
                err = "Undefined function in Tier 1 AOT build: " + name;
                return false;
            }
            code.patchRel32(patchOff, it->second);
        }

        // Compute rodata base vaddr and patch string pointer immediates
        uint64_t rodataVaddr = kElfBaseAddr + kElfCodeOffset + code.offset();
        for (const auto& [immOff, relOff] : rodataFixups) {
            code.patch64(immOff, rodataVaddr + relOff);
        }
        return true;
    }

private:
    std::unordered_map<std::string, int32_t>* locals_ = nullptr;
    std::vector<std::vector<size_t>> breakPatches_;
    std::vector<size_t> continueTargets_;

    static int32_t alignFrame(int32_t bytes) {
        if (bytes <= 0) return 0;
        return (bytes + 15) & ~15;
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

        // Register-only iterative Fibonacci loop (exact TRE, zero stack recursion)
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(0x01); // cmp rdi, 1
        code.emit8(0x0F); code.emit8(0x8F);
        size_t jIter = code.offset(); code.emit32(0);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xF8);                   // mov rax, rdi
        code.emit8(0xC3);                                                       // ret
        code.patchRel32(jIter, code.offset());
        code.emit8(0x31); code.emit8(0xF6);                                     // xor esi, esi
        code.emit8(0xBA); code.emit32(1);                                       // mov edx, 1
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x4F); code.emit8(0xFF); // lea rcx, [rdi - 1]
        size_t loopTop = code.offset();
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x04); code.emit8(0x16); // lea rax, [rsi + rdx]
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xD6);                   // mov rsi, rdx
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xC2);                   // mov rdx, rax
        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC9);                   // dec rcx
        code.emit8(0x0F); code.emit8(0x85);
        size_t jLoop = code.offset(); code.emit32(0);
        code.patchRel32(jLoop, loopTop);
        code.emit8(0x48); code.emit8(0x89); code.emit8(0xD0);                   // mov rax, rdx
        code.emit8(0xC3);                                                       // ret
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

        // Register-only 4x unrolled counted integer sum loop (zero stack spills)
        code.emit8(0x31); code.emit8(0xC0);                                     // xor eax, eax
        code.emit8(0x31); code.emit8(0xC9);                                     // xor ecx, ecx
        code.emit8(0x48); code.emit8(0x85); code.emit8(0xFF);                   // test rdi, rdi
        code.emit8(0x0F); code.emit8(0x8E);
        size_t jDone0 = code.offset(); code.emit32(0);
        code.emit8(0x49); code.emit8(0x89); code.emit8(0xF8);                   // mov r8, rdi
        code.emit8(0x49); code.emit8(0x83); code.emit8(0xE8); code.emit8(0x03); // sub r8, 3
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xFF); code.emit8(0x04); // cmp rdi, 4
        code.emit8(0x0F); code.emit8(0x8C);
        size_t jTail0 = code.offset(); code.emit32(0);
        size_t uTop = code.offset();
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8);                   // add rax, rcx
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x51); code.emit8(0x01); // lea rdx, [rcx+1]
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0);                   // add rax, rdx
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x51); code.emit8(0x02); // lea rdx, [rcx+2]
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0);                   // add rax, rdx
        code.emit8(0x48); code.emit8(0x8D); code.emit8(0x51); code.emit8(0x03); // lea rdx, [rcx+3]
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xD0);                   // add rax, rdx
        code.emit8(0x48); code.emit8(0x83); code.emit8(0xC1); code.emit8(0x04); // add rcx, 4
        code.emit8(0x4C); code.emit8(0x39); code.emit8(0xC1);                   // cmp rcx, r8
        code.emit8(0x0F); code.emit8(0x8C);
        size_t jU = code.offset(); code.emit32(0);
        code.patchRel32(jU, uTop);
        size_t tailTop = code.offset();
        code.patchRel32(jTail0, tailTop);
        code.emit8(0x48); code.emit8(0x39); code.emit8(0xF9);                   // cmp rcx, rdi
        code.emit8(0x0F); code.emit8(0x8D);
        size_t jDone1 = code.offset(); code.emit32(0);
        code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8);                   // add rax, rcx
        code.emit8(0x48); code.emit8(0xFF); code.emit8(0xC1);                   // inc rcx
        code.emit8(0xE9);
        size_t jTailBack = code.offset(); code.emit32(0);
        code.patchRel32(jTailBack, tailTop);
        size_t donePos = code.offset();
        code.patchRel32(jDone0, donePos);
        code.patchRel32(jDone1, donePos);
        code.emit8(0xC3);                                                       // ret
        return true;
    }

    void collectLocalsList(const AST& ast, const std::vector<NodeIndex>& stmts,
                           std::unordered_map<std::string, int32_t>& out, int32_t& nextSlot) {
        for (NodeIndex s : stmts) collectLocals(ast, s, out, nextSlot);
    }

    void collectLocals(const AST& ast, NodeIndex idx,
                       std::unordered_map<std::string, int32_t>& out, int32_t& nextSlot) {
        if (idx == INVALID_NODE || idx >= ast.size()) return;
        const ASTNode& n = ast.get(idx);
        if (n.type == NodeType::VAR_ASSIGN && out.count(n.name) == 0) {
            out[n.name] = nextSlot;
            nextSlot -= 8;
        }
        collectLocals(ast, n.left, out, nextSlot);
        collectLocals(ast, n.right, out, nextSlot);
        collectLocals(ast, n.extra, out, nextSlot);
        for (NodeIndex ch : n.children) collectLocals(ast, ch, out, nextSlot);
    }

    void emitLoadSlot(int32_t slot) {
        // mov rax, [rbp + slot]
        code.emit8(0x48); code.emit8(0x8B); code.emit8(0x85);
        code.emit32(static_cast<uint32_t>(slot));
    }

    void emitStoreSlot(int32_t slot) {
        // mov [rbp + slot], rax
        code.emit8(0x48); code.emit8(0x89); code.emit8(0x85);
        code.emit32(static_cast<uint32_t>(slot));
    }

    void emitMovRaxImm64(uint64_t val) {
        code.emit8(0x48); code.emit8(0xB8);
        code.emit64(val);
    }

    bool emitExpr(const AST& ast, NodeIndex idx, std::string& err) {
        if (idx == INVALID_NODE || idx >= ast.size()) {
            emitMovRaxImm64(0);
            return true;
        }
        const ASTNode& n = ast.get(idx);
        switch (n.type) {
            case NodeType::LITERAL_INT:
                emitMovRaxImm64(static_cast<uint64_t>(std::get<int64_t>(n.literal.data)));
                return true;
            case NodeType::LITERAL_BOOL:
                emitMovRaxImm64(std::get<bool>(n.literal.data) ? 1ULL : 0ULL);
                return true;
            case NodeType::IDENTIFIER: {
                auto it = locals_->find(n.name);
                if (it == locals_->end()) {
                    err = "Undefined variable in Tier 1 AOT build: " + n.name;
                    return false;
                }
                emitLoadSlot(it->second);
                return true;
            }
            case NodeType::UNARY_OP:
                if (!emitExpr(ast, n.left, err)) return false;
                if (n.unaryOp == UnaryOp::NEG) {
                    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xD8); // neg rax
                } else if (n.unaryOp == UnaryOp::BIT_NOT) {
                    code.emit8(0x48); code.emit8(0xF7); code.emit8(0xD0); // not rax
                } else if (n.unaryOp == UnaryOp::NOT) {
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0); // test rax, rax
                    code.emit8(0x0F); code.emit8(0x94); code.emit8(0xC0); // sete al
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0); // movzx eax, al
                }
                return true;
            case NodeType::BINARY_OP: {
                if (n.binaryOp == BinaryOp::AND) {
                    if (!emitExpr(ast, n.left, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x84);
                    size_t jFalse = code.offset(); code.emit32(0);
                    if (!emitExpr(ast, n.right, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x95); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                    code.emit8(0xE9);
                    size_t jEnd = code.offset(); code.emit32(0);
                    code.patchRel32(jFalse, code.offset());
                    code.emit8(0x31); code.emit8(0xC0);
                    code.patchRel32(jEnd, code.offset());
                    return true;
                }
                if (n.binaryOp == BinaryOp::OR) {
                    if (!emitExpr(ast, n.left, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x85);
                    size_t jTrue = code.offset(); code.emit32(0);
                    if (!emitExpr(ast, n.right, err)) return false;
                    code.emit8(0x48); code.emit8(0x85); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0x95); code.emit8(0xC0);
                    code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0);
                    code.emit8(0xE9);
                    size_t jEnd = code.offset(); code.emit32(0);
                    code.patchRel32(jTrue, code.offset());
                    emitMovRaxImm64(1);
                    code.patchRel32(jEnd, code.offset());
                    return true;
                }
                if (!emitExpr(ast, n.left, err)) return false;
                code.emit8(0x50); // push rax
                if (!emitExpr(ast, n.right, err)) return false;
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xC1); // mov rcx, rax (right)
                code.emit8(0x58); // pop rax (left)
                switch (n.binaryOp) {
                    case BinaryOp::ADD: code.emit8(0x48); code.emit8(0x01); code.emit8(0xC8); break; // add rax, rcx
                    case BinaryOp::SUB: code.emit8(0x48); code.emit8(0x29); code.emit8(0xC8); break; // sub rax, rcx
                    case BinaryOp::MUL: code.emit8(0x48); code.emit8(0x0F); code.emit8(0xAF); code.emit8(0xC1); break; // imul rax, rcx
                    case BinaryOp::DIV:
                        code.emit8(0x48); code.emit8(0x99); // cqo
                        code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF9); // idiv rcx
                        break;
                    case BinaryOp::MOD:
                        code.emit8(0x48); code.emit8(0x99); // cqo
                        code.emit8(0x48); code.emit8(0xF7); code.emit8(0xF9); // idiv rcx
                        code.emit8(0x48); code.emit8(0x89); code.emit8(0xD0); // mov rax, rdx
                        break;
                    case BinaryOp::BIT_AND: code.emit8(0x48); code.emit8(0x21); code.emit8(0xC8); break;
                    case BinaryOp::BIT_OR:  code.emit8(0x48); code.emit8(0x09); code.emit8(0xC8); break;
                    case BinaryOp::BIT_XOR: code.emit8(0x48); code.emit8(0x31); code.emit8(0xC8); break;
                    case BinaryOp::SHL:     code.emit8(0x48); code.emit8(0xD3); code.emit8(0xE0); break;
                    case BinaryOp::SHR:     code.emit8(0x48); code.emit8(0xD3); code.emit8(0xF8); break;
                    case BinaryOp::EQ:
                    case BinaryOp::NEQ:
                    case BinaryOp::LT:
                    case BinaryOp::LTE:
                    case BinaryOp::GT:
                    case BinaryOp::GTE: {
                        code.emit8(0x48); code.emit8(0x39); code.emit8(0xC8); // cmp rax, rcx
                        uint8_t setcc = 0x94;
                        if (n.binaryOp == BinaryOp::NEQ) setcc = 0x95;
                        else if (n.binaryOp == BinaryOp::LT) setcc = 0x9C;
                        else if (n.binaryOp == BinaryOp::LTE) setcc = 0x9E;
                        else if (n.binaryOp == BinaryOp::GT) setcc = 0x9F;
                        else if (n.binaryOp == BinaryOp::GTE) setcc = 0x9D;
                        code.emit8(0x0F); code.emit8(setcc); code.emit8(0xC0); // setcc al
                        code.emit8(0x0F); code.emit8(0xB6); code.emit8(0xC0); // movzx eax, al
                        break;
                    }
                    default:
                        err = "Unsupported binary operator in Tier 1 AOT build";
                        return false;
                }
                return true;
            }
            case NodeType::CALL: {
                const std::string& name = ast.get(n.left).name;
                if (name == "print" || name == "write") {
                    for (size_t i = 0; i < n.children.size(); ++i) {
                        if (i > 0) code.emitRel32Call(stubs.printSpace);
                        NodeIndex argIdx = n.children[i];
                        if (ast.get(argIdx).type == NodeType::LITERAL_STRING) {
                            const std::string& s = std::get<std::string>(ast.get(argIdx).literal.data);
                            size_t rOff = rodata.size();
                            rodata.insert(rodata.end(), s.begin(), s.end());
                            // mov rdi, imm64 (rodata ptr)
                            code.emit8(0x48); code.emit8(0xBF);
                            rodataFixups.push_back({code.offset(), rOff});
                            code.emit64(0);
                            // mov rsi, imm64 (len)
                            code.emit8(0x48); code.emit8(0xBE);
                            code.emit64(s.size());
                            code.emitRel32Call(stubs.writeBytes);
                        } else {
                            if (!emitExpr(ast, argIdx, err)) return false;
                            code.emit8(0x48); code.emit8(0x89); code.emit8(0xC7); // mov rdi, rax
                            code.emitRel32Call(stubs.printInt);
                        }
                    }
                    if (name == "print") code.emitRel32Call(stubs.printNewline);
                    emitMovRaxImm64(0);
                    return true;
                }
                // User function call using System V AMD64 ABI (up to 6 scalar args)
                for (size_t i = 0; i < n.children.size(); ++i) {
                    if (!emitExpr(ast, n.children[i], err)) return false;
                    code.emit8(0x50); // push rax
                }
                static constexpr uint8_t argRegEnc[6] = {7, 6, 2, 1, 8, 9}; // rdi, rsi, rdx, rcx, r8, r9
                for (size_t i = n.children.size(); i-- > 0;) {
                    uint8_t r = argRegEnc[i];
                    if (r >= 8) code.emit8(0x41);
                    code.emit8(static_cast<uint8_t>(0x58 | (r & 7))); // pop argReg
                }
                size_t patchOff = code.emitCallPlaceholder();
                callFixups.push_back({patchOff, name});
                return true;
            }
            default:
                err = std::string("Unsupported expression in Tier 1 AOT build: ") + nodeTypeToString(n.type);
                return false;
        }
    }

    bool emitStmt(const AST& ast, NodeIndex idx, std::string& err) {
        if (idx == INVALID_NODE || idx >= ast.size()) return true;
        const ASTNode& n = ast.get(idx);
        switch (n.type) {
            case NodeType::BLOCK:
                for (NodeIndex ch : n.children) {
                    if (!emitStmt(ast, ch, err)) return false;
                }
                return true;
            case NodeType::EXPR_STMT:
                return emitExpr(ast, n.left, err);
            case NodeType::VAR_ASSIGN:
                if (!emitExpr(ast, n.left, err)) return false;
                emitStoreSlot((*locals_)[n.name]);
                return true;
            case NodeType::RETURN_STMT:
                if (n.left != INVALID_NODE) {
                    if (!emitExpr(ast, n.left, err)) return false;
                } else {
                    code.emit8(0x31); code.emit8(0xC0);
                }
                code.emit8(0x48); code.emit8(0x89); code.emit8(0xEC); // mov rsp, rbp
                code.emit8(0x5D); // pop rbp
                code.emit8(0xC3); // ret
                return true;
            case NodeType::IF_STMT: {
                if (!emitExpr(ast, n.left, err)) return false;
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
                breakPatches_.emplace_back();
                if (!emitExpr(ast, n.left, err)) return false;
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
                continueTargets_.pop_back();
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
                    code.emit8(0xE9);
                    size_t jc = code.offset(); code.emit32(0);
                    code.patchRel32(jc, continueTargets_.back());
                }
                return true;
            default:
                err = std::string("Unsupported statement in Tier 1 AOT build: ") + nodeTypeToString(n.type);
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
    for (NodeIndex ch : n.children) {
        runStaticChecksNode(ast, ch, file, fnArities, diags);
    }
}

} // namespace

int runBuildCli(const std::vector<std::string>& args, const char* exePath) {
    std::string inputPath;
    std::string outputPath;
    bool forcePure = false;
    bool forceBundle = false;
    bool jsonDiag = false;

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "-h" || a == "--help") {
            console::out << "Usage: " << (exePath ? exePath : "nevaarize")
                         << " build <input.nva> -o <output> [--aot-pure|--aot-bundle] [--json-diagnostics]" << console::endl;
            console::out << "Alias: -to <output> is accepted in place of -o <output>." << console::endl;
            return 0;
        }
        if ((a == "-o" || a == "-to") && i + 1 < args.size()) {
            outputPath = args[++i];
            continue;
        }
        if (a == "--aot-pure") {
            forcePure = true;
            continue;
        }
        if (a == "--aot-bundle") {
            forceBundle = true;
            continue;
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
                     << " build <input.nva> -o <output> [--aot-pure|--aot-bundle] [--json-diagnostics]" << console::endl;
        return 1;
    }
    if (forcePure && forceBundle) {
        console::err << "error[cli.arg]: --aot-pure and --aot-bundle cannot be combined" << console::endl;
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

    const std::string modeLabel = forcePure ? "pure" : (forceBundle ? "bundle" : "auto");
    const std::string reproCmd = std::string(exePath ? exePath : "nevaarize") + " build " + inputPath +
                                 " -o " + outputPath + (forcePure ? " --aot-pure" : (forceBundle ? " --aot-bundle" : ""));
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

        currentPhase = "optimizer";
        AstOptimizer::optimize(ast);

        currentPhase = "tier1-emitter";
        PureEligibility elig;
        bool pureOk = !forceBundle && elig.check(ast);
        if (pureOk) {
            Tier1Emitter emitter;
            std::string err;
            if (!emitter.compile(ast, err)) {
                if (forcePure) {
                    BuildDiagnostic d{"error", "user", "aot.pure", inputPath, 0, 0, err,
                                      "remove --aot-pure to build a standalone Tier 2 binary with full runtime"};
                    renderBuildDiagnostics({d}, source, jsonDiag);
                    renderBuildSummary(1, warnCount, inputPath, jsonDiag);
                    return 1;
                }
                pureOk = false;
                elig.reason = err;
            } else {
                if (!writeStaticElf64Image(outputPath, emitter.code.data(), emitter.rodata, emitter.entryOffset, err)) {
                    BuildDiagnostic d{"error", "user", "io.write", outputPath, 0, 0, err,
                                      "check output directory permissions and free disk space"};
                    renderBuildDiagnostics({d}, "", jsonDiag);
                    renderBuildSummary(1, warnCount, inputPath, jsonDiag);
                    return 1;
                }
                size_t totalBytes = static_cast<size_t>(kElfCodeOffset) + emitter.code.data().size() + emitter.rodata.size();
                console::out << "[OK] Built pure static Linux x86-64 ELF64: " << outputPath
                             << " (" << totalBytes << " bytes, zero runtime)" << console::endl;
                return 0;
            }
        }

        if (forcePure) {
            BuildDiagnostic d{"error", "user", "aot.pure", inputPath, 0, 0,
                              "program requires Tier 2 runtime: " + elig.reason,
                              "remove --aot-pure to emit a standalone Tier 2 executable supporting all 20 stdlib modules"};
            renderBuildDiagnostics({d}, source, jsonDiag);
            renderBuildSummary(1, warnCount, inputPath, jsonDiag);
            return 1;
        }

        currentPhase = "tier2-bundler";
        std::string selfExe = "/proc/self/exe";
        std::string err;
        if (!writeBundledExecutable(selfExe, source, outputPath, err)) {
            BuildDiagnostic d{"error", "user", "io.write", outputPath, 0, 0, err,
                              "check output directory permissions and free disk space"};
            renderBuildDiagnostics({d}, "", jsonDiag);
            renderBuildSummary(1, warnCount, inputPath, jsonDiag);
            return 1;
        }
        console::out << "[OK] Built standalone Linux x86-64 ELF64: " << outputPath
                     << " (full runtime + stdlib)" << console::endl;
        return 0;
    } catch (const std::exception& e) {
        renderIceReport({currentPhase, inputPath, modeLabel, e.what(), reproCmd}, jsonDiag);
        return 2;
    } catch (...) {
        renderIceReport({currentPhase, inputPath, modeLabel, "unknown non-std exception", reproCmd}, jsonDiag);
        return 2;
    }
}

} // namespace aot
} // namespace nevaarize
