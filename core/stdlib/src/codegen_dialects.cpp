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

bool codegenIsValidIdent(const std::string& name) {
    if (name.empty()) return false;
    unsigned char first = static_cast<unsigned char>(name[0]);
    if (!std::isalpha(first) && first != '_') return false;
    for (size_t i = 1; i < name.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(name[i]);
        if (!std::isalnum(c) && c != '_') return false;
    }
    return true;
}

std::string codegenHtmlEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (char c : input) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else if (c == '\'') out += "&#39;";
        else out += c;
    }
    return out;
}

std::string codegenSingleNewline(std::string input) {
    while (!input.empty() && input.back() == '\n') input.pop_back();
    if (!input.empty()) input.push_back('\n');
    return input;
}

bool codegenIsVoidTag(const std::string& tag) {
    std::string low = toLowerAscii(tag);
    return low == "area" || low == "base" || low == "br" || low == "col" ||
           low == "embed" || low == "hr" || low == "img" || low == "input" ||
           low == "link" || low == "meta" || low == "param" || low == "source" ||
           low == "track" || low == "wbr";
}

std::string codegenToSnakeCase(const std::string& input) {
    if (input.empty()) return input;
    std::string out;
    out.reserve(input.size() + 4);
    for (size_t i = 0; i < input.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(input[i]);
        if (std::isupper(c)) {
            if (i > 0 && input[i - 1] != '_' &&
                (std::islower(static_cast<unsigned char>(input[i - 1])) ||
                 std::isdigit(static_cast<unsigned char>(input[i - 1])) ||
                 (i + 1 < input.size() && std::islower(static_cast<unsigned char>(input[i + 1]))))) {
                out.push_back('_');
            }
            out.push_back(static_cast<char>(std::tolower(c)));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

std::string codegenPluralize(const std::string& entity) {
    std::string low = toLowerAscii(entity);
    if (low.empty()) return "items";
    if (low == "person") return "people";
    if (low == "child") return "children";
    if (low == "man") return "men";
    if (low == "woman") return "women";
    if (low == "mouse") return "mice";
    if (low == "goose") return "geese";
    if (low == "tooth") return "teeth";
    if (low == "foot") return "feet";
    if (low == "datum") return "data";
    if (low == "index") return "indices";
    auto isVowel = [](char c) {
        return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u';
    };
    if (low.size() >= 2 && low.back() == 'y' && !isVowel(low[low.size() - 2])) {
        return low.substr(0, low.size() - 1) + "ies";
    }
    if (low.back() == 's' || low.back() == 'x' || low.back() == 'z' ||
        (low.size() >= 2 && (low.substr(low.size() - 2) == "ch" || low.substr(low.size() - 2) == "sh"))) {
        if (low.size() >= 2 && low.substr(low.size() - 2) == "es") return low;
        return low + "es";
    }
    return low + "s";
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
