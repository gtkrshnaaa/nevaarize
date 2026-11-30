/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * IRGenerator.cpp - AST to SSA-like IR Lowering
 *
 * Lowers Nevaarize AST programs, functions, loops, and expressions into IRModule/IRFunction.
 */

#include "irGenerator.hpp"

namespace nevaarize {

IRGenerator::IRGenerator() : tempCounter(0) {}

IRIndex IRGenerator::getOrCreateLocal(IRFunction& func, const std::string& name) {
    auto it = varLocals.find(name);
    if (it != varLocals.end()) {
        return it->second;
    }
    IRIndex slot = func.newLocal();
    varLocals.emplace(name, slot);
    return slot;
}

IRIndex IRGenerator::emitConst(IRFunction& func, IRIndex blockIdx, int64_t value) {
    IRInst inst(IROpcode::CONST_INT);
    inst.dest = tempCounter++;
    inst.intVal = value;
    func.addInst(blockIdx, std::move(inst));
    return inst.dest;
}

IRIndex IRGenerator::emitBinaryOp(IRFunction& func, IRIndex blockIdx,
                                  IROpcode op, IRIndex left, IRIndex right) {
    IRInst inst(op);
    inst.dest = tempCounter++;
    inst.src1 = left;
    inst.src2 = right;
    func.addInst(blockIdx, std::move(inst));
    return inst.dest;
}

IRIndex IRGenerator::emitLoad(IRFunction& func, IRIndex blockIdx, const std::string& var) {
    IRInst inst(IROpcode::LOAD_VAR);
    inst.dest = tempCounter++;
    inst.src1 = getOrCreateLocal(func, var);
    inst.stringVal = var;
    func.addInst(blockIdx, std::move(inst));
    return inst.dest;
}

void IRGenerator::emitStore(IRFunction& func, IRIndex blockIdx,
                            const std::string& var, IRIndex value) {
    IRInst inst(IROpcode::STORE_VAR);
    inst.dest = getOrCreateLocal(func, var);
    inst.src1 = value;
    inst.stringVal = var;
    func.addInst(blockIdx, std::move(inst));
}

static IROpcode mapBinaryOp(BinaryOp op) {
    switch (op) {
        case BinaryOp::ADD: return IROpcode::ADD;
        case BinaryOp::SUB: return IROpcode::SUB;
        case BinaryOp::MUL: return IROpcode::MUL;
        case BinaryOp::DIV: return IROpcode::DIV;
        case BinaryOp::MOD: return IROpcode::MOD;
        case BinaryOp::EQ:  return IROpcode::EQ;
        case BinaryOp::NEQ: return IROpcode::NEQ;
        case BinaryOp::LT:  return IROpcode::LT;
        case BinaryOp::LTE: return IROpcode::LTE;
        case BinaryOp::GT:  return IROpcode::GT;
        case BinaryOp::GTE: return IROpcode::GTE;
        case BinaryOp::AND: return IROpcode::AND;
        case BinaryOp::OR:  return IROpcode::OR;
        default:            return IROpcode::ADD;
    }
}

IRIndex IRGenerator::generateExpr(IRFunction& func, IRIndex blockIdx,
                                  const AST& ast, NodeIndex exprIdx) {
    if (exprIdx == INVALID_NODE) {
        return emitConst(func, blockIdx, 0);
    }

    const ASTNode& node = ast.get(exprIdx);
    switch (node.type) {
        case NodeType::LITERAL_INT:
            return emitConst(func, blockIdx, std::get<int64_t>(node.literal.data));

        case NodeType::LITERAL_FLOAT: {
            IRInst inst(IROpcode::CONST_FLOAT);
            inst.dest = tempCounter++;
            inst.floatVal = std::get<double>(node.literal.data);
            func.addInst(blockIdx, std::move(inst));
            return inst.dest;
        }

        case NodeType::LITERAL_BOOL: {
            IRInst inst(IROpcode::CONST_BOOL);
            inst.dest = tempCounter++;
            inst.intVal = std::get<bool>(node.literal.data) ? 1 : 0;
            func.addInst(blockIdx, std::move(inst));
            return inst.dest;
        }

        case NodeType::LITERAL_STRING: {
            IRInst inst(IROpcode::CONST_STRING);
            inst.dest = tempCounter++;
            inst.stringVal = std::get<std::string>(node.literal.data);
            func.addInst(blockIdx, std::move(inst));
            return inst.dest;
        }

        case NodeType::LITERAL_NIL: {
            IRInst inst(IROpcode::CONST_NIL);
            inst.dest = tempCounter++;
            func.addInst(blockIdx, std::move(inst));
            return inst.dest;
        }

        case NodeType::IDENTIFIER:
            return emitLoad(func, blockIdx, node.name);

        case NodeType::UNARY_OP: {
            IRIndex operand = generateExpr(func, blockIdx, ast, node.left);
            IROpcode op = (node.unaryOp == UnaryOp::NOT) ? IROpcode::NOT : IROpcode::NEG;
            IRInst inst(op);
            inst.dest = tempCounter++;
            inst.src1 = operand;
            func.addInst(blockIdx, std::move(inst));
            return inst.dest;
        }

        case NodeType::BINARY_OP: {
            IRIndex lhs = generateExpr(func, blockIdx, ast, node.left);
            IRIndex rhs = generateExpr(func, blockIdx, ast, node.right);
            return emitBinaryOp(func, blockIdx, mapBinaryOp(node.binaryOp), lhs, rhs);
        }

        case NodeType::CALL: {
            IRInst inst(IROpcode::CALL);
            inst.dest = tempCounter++;
            if (node.left != INVALID_NODE) {
                inst.stringVal = ast.get(node.left).name;
            }
            if (!node.children.empty()) {
                inst.src1 = generateExpr(func, blockIdx, ast, node.children[0]);
            }
            if (node.children.size() > 1) {
                inst.src2 = generateExpr(func, blockIdx, ast, node.children[1]);
            }
            func.addInst(blockIdx, std::move(inst));
            return inst.dest;
        }

        default: {
            IRInst inst(IROpcode::CONST_NIL);
            inst.dest = tempCounter++;
            func.addInst(blockIdx, std::move(inst));
            return inst.dest;
        }
    }
}

IRIndex IRGenerator::generateStmt(IRFunction& func, IRIndex& blockIdx,
                                  const AST& ast, NodeIndex stmtIdx) {
    if (stmtIdx == INVALID_NODE) return IR_INVALID;
    const ASTNode& node = ast.get(stmtIdx);

    switch (node.type) {
        case NodeType::BLOCK:
        case NodeType::PROGRAM: {
            IRIndex last = IR_INVALID;
            for (NodeIndex child : node.children) {
                last = generateStmt(func, blockIdx, ast, child);
            }
            return last;
        }

        case NodeType::VAR_ASSIGN: {
            IRIndex val = generateExpr(func, blockIdx, ast, node.left);
            emitStore(func, blockIdx, node.name, val);
            return val;
        }

        case NodeType::EXPR_STMT:
            return generateExpr(func, blockIdx, ast, node.left);

        case NodeType::RETURN_STMT: {
            IRIndex val = (node.left != INVALID_NODE)
                ? generateExpr(func, blockIdx, ast, node.left)
                : emitConst(func, blockIdx, 0);
            IRInst ret(IROpcode::RETURN);
            ret.src1 = val;
            func.addInst(blockIdx, std::move(ret));
            return val;
        }

        case NodeType::IF_STMT: {
            IRIndex cond = generateExpr(func, blockIdx, ast, node.left);
            IRIndex thenBlock = func.addBlock();
            IRIndex elseBlock = func.addBlock();
            IRIndex mergeBlock = func.addBlock();

            IRInst br(IROpcode::JUMP_IF_NOT);
            br.src1 = cond;
            br.intVal = static_cast<int64_t>(elseBlock);
            func.addInst(blockIdx, std::move(br));
            func.blocks[blockIdx].successor1 = thenBlock;
            func.blocks[blockIdx].successor2 = elseBlock;

            IRIndex curThen = thenBlock;
            generateStmt(func, curThen, ast, node.right);
            IRInst jmpEnd1(IROpcode::JUMP);
            jmpEnd1.intVal = static_cast<int64_t>(mergeBlock);
            func.addInst(curThen, std::move(jmpEnd1));

            IRIndex curElse = elseBlock;
            if (node.extra != INVALID_NODE) {
                generateStmt(func, curElse, ast, node.extra);
            }
            IRInst jmpEnd2(IROpcode::JUMP);
            jmpEnd2.intVal = static_cast<int64_t>(mergeBlock);
            func.addInst(curElse, std::move(jmpEnd2));

            blockIdx = mergeBlock;
            return IR_INVALID;
        }

        case NodeType::WHILE_STMT: {
            IRIndex headBlock = func.addBlock();
            IRIndex bodyBlock = func.addBlock();
            IRIndex exitBlock = func.addBlock();

            IRInst enter(IROpcode::JUMP);
            enter.intVal = static_cast<int64_t>(headBlock);
            func.addInst(blockIdx, std::move(enter));

            IRIndex cond = generateExpr(func, headBlock, ast, node.left);
            IRInst br(IROpcode::JUMP_IF_NOT);
            br.src1 = cond;
            br.intVal = static_cast<int64_t>(exitBlock);
            func.addInst(headBlock, std::move(br));

            IRIndex curBody = bodyBlock;
            generateStmt(func, curBody, ast, node.right);
            IRInst back(IROpcode::JUMP);
            back.intVal = static_cast<int64_t>(headBlock);
            func.addInst(curBody, std::move(back));

            blockIdx = exitBlock;
            return IR_INVALID;
        }

        case NodeType::CALL: {
            if (node.left != INVALID_NODE && ast.get(node.left).name == "print") {
                for (NodeIndex arg : node.children) {
                    IRIndex val = generateExpr(func, blockIdx, ast, arg);
                    IRInst pr(IROpcode::PRINT);
                    pr.src1 = val;
                    func.addInst(blockIdx, std::move(pr));
                }
                return IR_INVALID;
            }
            return generateExpr(func, blockIdx, ast, stmtIdx);
        }

        default:
            return IR_INVALID;
    }
}

IRFunction IRGenerator::generateLoop(const AST& ast, NodeIndex forStmt) {
    tempCounter = 0;
    varLocals.clear();
    IRFunction func("__loop__");
    IRIndex entry = func.addBlock("entry");
    if (forStmt == INVALID_NODE) return func;
    const ASTNode& node = ast.get(forStmt);
    generateStmt(func, entry, ast, node.right);
    IRInst ret(IROpcode::RETURN);
    ret.src1 = emitConst(func, entry, 0);
    func.addInst(entry, std::move(ret));
    return func;
}

IRModule IRGenerator::generateModule(const AST& ast) {
    IRModule module;
    tempCounter = 0;
    varLocals.clear();

    IRFunction mainFn("__main__");
    IRIndex mainBlock = mainFn.addBlock("entry");

    if (ast.root() == INVALID_NODE) return module;
    const ASTNode& root = ast.get(ast.root());
    for (NodeIndex childIdx : root.children) {
        const ASTNode& child = ast.get(childIdx);
        if (child.type == NodeType::FUNC_DECL || child.type == NodeType::ASYNC_FUNC_DECL) {
            tempCounter = 0;
            varLocals.clear();
            IRFunction fn(child.name);
            fn.isAsync = (child.type == NodeType::ASYNC_FUNC_DECL);
            fn.params = child.paramNames;
            for (const auto& p : fn.params) {
                getOrCreateLocal(fn, p);
            }
            IRIndex entry = fn.addBlock("entry");
            generateStmt(fn, entry, ast, child.left);
            IRInst ret(IROpcode::RETURN);
            ret.src1 = emitConst(fn, entry, 0);
            fn.addInst(entry, std::move(ret));
            module.addFunction(std::move(fn));
        } else {
            tempCounter = static_cast<uint32_t>(std::max<size_t>(tempCounter, mainFn.localCount + 1024));
            generateStmt(mainFn, mainBlock, ast, childIdx);
        }
    }

    IRInst mainRet(IROpcode::RETURN);
    mainRet.src1 = emitConst(mainFn, mainBlock, 0);
    mainFn.addInst(mainBlock, std::move(mainRet));
    module.addFunction(std::move(mainFn));
    return module;
}

bool IRGenerator::canCompile(const AST& ast, NodeIndex idx) {
    if (idx == INVALID_NODE) return false;
    const ASTNode& node = ast.get(idx);
    switch (node.type) {
        case NodeType::LITERAL_INT:
        case NodeType::LITERAL_FLOAT:
        case NodeType::LITERAL_BOOL:
        case NodeType::IDENTIFIER:
        case NodeType::BINARY_OP:
        case NodeType::UNARY_OP:
        case NodeType::VAR_ASSIGN:
        case NodeType::IF_STMT:
        case NodeType::WHILE_STMT:
        case NodeType::RETURN_STMT:
        case NodeType::BLOCK:
            return true;
        default:
            return false;
    }
}

} // namespace nevaarize
