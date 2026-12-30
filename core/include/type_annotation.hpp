/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * type_annotation.hpp - Nevaarize Optional Static Type AST (G005 + G006)
 *
 * Represents contextual lowercase type annotations introduced by G005 and
 * expanded in G006 (void, nil, nullable T?, result<T, E>, sized primitives,
 * tuples, and tagged enums). Untyped dynamic nodes leave TypeKind::UNKNOWN.
 */

#ifndef NEVAARIZE_TYPE_ANNOTATION_HPP
#define NEVAARIZE_TYPE_ANNOTATION_HPP

#include <cstdint>
#include <string>
#include <vector>

namespace nevaarize {

enum class TypeKind : uint8_t {
    UNKNOWN,
    INT,
    FLOAT,
    BOOL,
    STRING,
    ANY,
    ARRAY,
    MAP,
    TASK,
    FUNC,
    STRUCT,
    VOID,
    NIL,
    I32,
    U32,
    U64,
    F32,
    BYTE,
    RESULT,
    TUPLE,
    ENUM,
    PTR,
    REF
};

struct TypeExpr {
    TypeKind kind = TypeKind::UNKNOWN;
    std::string name;
    std::vector<TypeExpr> args;
    bool nullable = false;

    bool isSpecified() const {
        return kind != TypeKind::UNKNOWN;
    }

    bool isIntegerKind() const {
        return kind == TypeKind::INT || kind == TypeKind::I32 ||
               kind == TypeKind::U32 || kind == TypeKind::U64 ||
               kind == TypeKind::BYTE;
    }

    bool isFloatKind() const {
        return kind == TypeKind::FLOAT || kind == TypeKind::F32;
    }

    bool isNumericKind() const {
        return isIntegerKind() || isFloatKind();
    }

    bool isPointerKind() const {
        return kind == TypeKind::PTR;
    }

    bool isBorrowKind() const {
        return kind == TypeKind::REF;
    }

    bool operator==(const TypeExpr& other) const = default;

    std::string toString() const {
        std::string base;
        switch (kind) {
            case TypeKind::UNKNOWN: base = "unknown"; break;
            case TypeKind::INT: base = "int"; break;
            case TypeKind::FLOAT: base = "float"; break;
            case TypeKind::BOOL: base = "bool"; break;
            case TypeKind::STRING: base = "string"; break;
            case TypeKind::ANY: base = "any"; break;
            case TypeKind::VOID: base = "void"; break;
            case TypeKind::NIL: base = "nil"; break;
            case TypeKind::I32: base = "i32"; break;
            case TypeKind::U32: base = "u32"; break;
            case TypeKind::U64: base = "u64"; break;
            case TypeKind::F32: base = "f32"; break;
            case TypeKind::BYTE: base = "byte"; break;
            case TypeKind::ARRAY:
                base = (args.size() == 1) ? ("array<" + args[0].toString() + ">") : "array<?>";
                break;
            case TypeKind::MAP:
                base = (args.size() == 2)
                           ? ("map<" + args[0].toString() + ", " + args[1].toString() + ">")
                           : "map<?, ?>";
                break;
            case TypeKind::TASK:
                base = (args.size() == 1) ? ("task<" + args[0].toString() + ">") : "task<?>";
                break;
            case TypeKind::RESULT:
                base = (args.size() == 2)
                           ? ("result<" + args[0].toString() + ", " + args[1].toString() + ">")
                           : "result<?, ?>";
                break;
            case TypeKind::TUPLE: {
                base = "(";
                for (size_t i = 0; i < args.size(); ++i) {
                    if (i > 0) base += ", ";
                    base += args[i].toString();
                }
                base += ")";
                break;
            }
            case TypeKind::PTR:
                base = (args.size() == 1) ? ("*" + args[0].toString()) : "*?";
                break;
            case TypeKind::REF:
                base = (args.size() == 1) ? ("&" + args[0].toString()) : "&?";
                break;
            case TypeKind::FUNC: {
                base = "(";
                if (!args.empty()) {
                    size_t paramCount = args.size() - 1;
                    for (size_t i = 0; i < paramCount; ++i) {
                        if (i > 0) base += ", ";
                        base += args[i].toString();
                    }
                    base += ") -> ";
                    base += args.back().toString();
                } else {
                    base += ") -> unknown";
                }
                break;
            }
            case TypeKind::STRUCT:
            case TypeKind::ENUM:
                base = name;
                break;
        }
        if (nullable) base += "?";
        return base;
    }
};

} // namespace nevaarize

#endif // NEVAARIZE_TYPE_ANNOTATION_HPP
