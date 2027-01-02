/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen_dialects.cpp - Data-driven dialect table for 14 target languages.
 */

#include "codegen.hpp"

#include <algorithm>
#include <cctype>

namespace nevaarize {
namespace stdlib {

namespace {

std::string toLowerAscii(const std::string& in) {
    std::string out = in;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

const LanguageDialect kDialects[] = {
    {"js",   "JavaScript", "//",   "  ",   ";", ".js",   true,  true},
    {"ts",   "TypeScript", "//",   "  ",   ";", ".ts",   true,  true},
    {"php",  "PHP",        "//",   "    ", ";", ".php",  true,  true},
    {"html", "HTML5",      "<!--", "  ",   "",  ".html", false, false},
    {"py",   "Python",     "#",    "    ", "",  ".py",   false, false},
    {"go",   "Go",         "//",   "\t",   "",  ".go",   true,  false},
    {"rust", "Rust",       "//",   "    ", ";", ".rs",   true,  true},
    {"c",    "C",          "//",   "    ", ";", ".c",    true,  true},
    {"cpp",  "C++26",      "//",   "    ", ";", ".cpp",  true,  true},
    {"zig",  "Zig",        "//",   "    ", ";", ".zig",  true,  true},
    {"bash", "Bash",       "#",    "  ",   "",  ".sh",   false, false},
    {"java", "Java",       "//",   "    ", ";", ".java", true,  true},
    {"lua",    "Lua",        "--",   "  ",   "",  ".lua",       false, false},
    {"nva",    "Nevaarize",  "//",   "    ", "",  ".nva",       true,  false},
    {"blade",  "Blade",      "{{--", "  ",   "",  ".blade.php", false, false},
    {"jsx",    "JSX",        "//",   "  ",   ";", ".jsx",       true,  true},
    {"tsx",    "TSX",        "//",   "  ",   ";", ".tsx",       true,  true},
    {"vue",    "Vue SFC",    "<!--", "  ",   "",  ".vue",       false, false},
    {"svelte", "Svelte 5",   "<!--", "  ",   "",  ".svelte",    false, false},
    {"css",    "CSS",        "/*",   "  ",   ";", ".css",       true,  true}
};

} // namespace

const LanguageDialect* findCodegenDialect(const std::string& lang) {
    std::string key = toLowerAscii(lang);
    for (const auto& d : kDialects) {
        if (key == d.id) return &d;
    }
    return nullptr;
}

std::vector<std::string> codegenLanguages() {
    std::vector<std::string> out;
    out.reserve(sizeof(kDialects) / sizeof(kDialects[0]));
    for (const auto& d : kDialects) {
        out.emplace_back(d.id);
    }
    return out;
}

int64_t codegenHasLanguage(const std::string& lang) {
    return findCodegenDialect(lang) != nullptr ? 1 : 0;
}

std::string mapCodegenType(const LanguageDialect& d, const std::string& abstractType) {
    if (abstractType.empty()) return "";
    std::string id = d.id;
    std::string low = toLowerAscii(abstractType);
    if (low == "int") {
        if (id == "ts" || id == "js") return "number";
        if (id == "rust") return "i64";
        if (id == "c" || id == "cpp") return "int64_t";
        if (id == "zig") return "i64";
        if (id == "java") return "long";
        return "int";
    }
    if (low == "float") {
        if (id == "ts" || id == "js") return "number";
        if (id == "rust" || id == "zig") return "f64";
        if (id == "go") return "float64";
        if (id == "c" || id == "cpp" || id == "java") return "double";
        return "float";
    }
    if (low == "bool") {
        if (id == "ts" || id == "js") return "boolean";
        if (id == "java") return "boolean";
        return "bool";
    }
    if (low == "string") {
        if (id == "py") return "str";
        if (id == "rust") return "String";
        if (id == "c") return "const char*";
        if (id == "cpp") return "std::string";
        if (id == "zig") return "[]const u8";
        if (id == "java") return "String";
        return "string";
    }
    if (low == "void") {
        if (id == "py") return "None";
        if (id == "rust") return "()";
        return "void";
    }
    if (low == "any") {
        if (id == "py") return "Any";
        if (id == "go") return "any";
        if (id == "php") return "mixed";
        if (id == "java") return "Object";
        return "any";
    }
    return abstractType;
}

} // namespace stdlib
} // namespace nevaarize
