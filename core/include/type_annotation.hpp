/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * type_annotation.hpp - Nevaarize Optional Static Type AST
 *
 * Represents contextual lowercase type annotations introduced by G005.
 * Untyped dynamic nodes leave TypeExpr at TypeKind::UNKNOWN.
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
    STRUCT
};

struct TypeExpr {
    TypeKind kind = TypeKind::UNKNOWN;
    std::string name;
    std::vector<TypeExpr> args;

    bool isSpecified() const {
        return kind != TypeKind::UNKNOWN;
    }

    bool operator==(const TypeExpr& other) const = default;

    std::string toString() const {
        switch (kind) {
            case TypeKind::UNKNOWN: return "unknown";
            case TypeKind::INT: return "int";
            case TypeKind::FLOAT: return "float";
            case TypeKind::BOOL: return "bool";
            case TypeKind::STRING: return "string";
            case TypeKind::ANY: return "any";
            case TypeKind::ARRAY:
                if (args.size() == 1) {
                    return "array<" + args[0].toString() + ">";
                }
                return "array<?>";
            case TypeKind::MAP:
                if (args.size() == 2) {
                    return "map<" + args[0].toString() + ", " + args[1].toString() + ">";
                }
                return "map<?, ?>";
            case TypeKind::TASK:
                if (args.size() == 1) {
                    return "task<" + args[0].toString() + ">";
                }
                return "task<?>";
            case TypeKind::FUNC: {
                std::string out = "(";
                if (!args.empty()) {
                    size_t paramCount = args.size() - 1;
                    for (size_t i = 0; i < paramCount; ++i) {
                        if (i > 0) out += ", ";
                        out += args[i].toString();
                    }
                    out += ") -> ";
                    out += args.back().toString();
                } else {
                    out += ") -> unknown";
                }
                return out;
            }
            case TypeKind::STRUCT:
                return name;
        }
        return "unknown";
    }
};

} // namespace nevaarize

#endif // NEVAARIZE_TYPE_ANNOTATION_HPP
