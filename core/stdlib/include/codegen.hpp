/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen.hpp - Universal polyglot code generation and atomic project scaffolding.
 */

#ifndef NEVAARIZE_STDLIB_CODEGEN_HPP
#define NEVAARIZE_STDLIB_CODEGEN_HPP

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

enum class CodegenValKind : uint8_t {
    NIL = 0,
    BOOL = 1,
    INT = 2,
    STRING = 3,
    ARRAY = 4,
    MAP = 5
};

struct CodegenValue {
    CodegenValKind kind = CodegenValKind::NIL;
    bool boolVal = false;
    int64_t intVal = 0;
    std::string strVal;
    std::vector<CodegenValue> arrVal;
    std::map<std::string, CodegenValue> mapVal;

    static CodegenValue makeNil() { return CodegenValue{}; }
    static CodegenValue makeBool(bool v) { CodegenValue c; c.kind = CodegenValKind::BOOL; c.boolVal = v; return c; }
    static CodegenValue makeInt(int64_t v) { CodegenValue c; c.kind = CodegenValKind::INT; c.intVal = v; return c; }
    static CodegenValue makeStr(std::string v) { CodegenValue c; c.kind = CodegenValKind::STRING; c.strVal = std::move(v); return c; }
    static CodegenValue makeArr(std::vector<CodegenValue> v) { CodegenValue c; c.kind = CodegenValKind::ARRAY; c.arrVal = std::move(v); return c; }
    static CodegenValue makeMap(std::map<std::string, CodegenValue> v) { CodegenValue c; c.kind = CodegenValKind::MAP; c.mapVal = std::move(v); return c; }

    bool hasKey(const std::string& key) const {
        return kind == CodegenValKind::MAP && mapVal.find(key) != mapVal.end();
    }

    const CodegenValue* get(const std::string& key) const {
        if (kind != CodegenValKind::MAP) return nullptr;
        auto it = mapVal.find(key);
        return (it != mapVal.end()) ? &it->second : nullptr;
    }

    std::string getStr(const std::string& key, const std::string& fallback = "") const {
        const CodegenValue* v = get(key);
        if (!v) return fallback;
        if (v->kind == CodegenValKind::STRING) return v->strVal;
        if (v->kind == CodegenValKind::INT) return std::to_string(v->intVal);
        if (v->kind == CodegenValKind::BOOL) return v->boolVal ? "true" : "false";
        return fallback;
    }

    bool getBool(const std::string& key, bool fallback = false) const {
        const CodegenValue* v = get(key);
        if (!v) return fallback;
        if (v->kind == CodegenValKind::BOOL) return v->boolVal;
        if (v->kind == CodegenValKind::INT) return v->intVal != 0;
        return fallback;
    }

    int64_t getInt(const std::string& key, int64_t fallback = 0) const {
        const CodegenValue* v = get(key);
        if (!v) return fallback;
        if (v->kind == CodegenValKind::INT) return v->intVal;
        if (v->kind == CodegenValKind::BOOL) return v->boolVal ? 1 : 0;
        return fallback;
    }

    const std::vector<CodegenValue>* getArr(const std::string& key) const {
        const CodegenValue* v = get(key);
        if (!v || v->kind != CodegenValKind::ARRAY) return nullptr;
        return &v->arrVal;
    }
};

struct LanguageDialect {
    const char* id;
    const char* displayName;
    const char* lineComment;
    const char* indent;
    const char* semi;
    const char* fileExt;
    bool braceBlocks;
    bool headerSemicolon;
};

struct CodegenTreeResult {
    bool ok = false;
    bool dryRun = false;
    std::vector<std::string> dirs;
    std::vector<std::string> created;
    std::vector<std::string> skipped;
    std::string error;
};

constexpr int kCodegenMaxDepth = 64;

const LanguageDialect* findCodegenDialect(const std::string& lang);
std::string mapCodegenType(const LanguageDialect& d, const std::string& abstractType);
std::string codegenPluralize(const std::string& entity);
bool codegenIsValidIdent(const std::string& name);
std::string codegenHtmlEscape(const std::string& input);
std::string codegenSingleNewline(std::string input);
bool codegenIsVoidTag(const std::string& tag);
std::string codegenToSnakeCase(const std::string& input);

std::vector<std::string> codegenLanguages();
int64_t codegenHasLanguage(const std::string& lang);
std::vector<std::string> codegenPresets();

std::string codegenModule(const std::string& lang, const CodegenValue& spec, std::string& error);
std::string codegenClass(const std::string& lang, const CodegenValue& spec, std::string& error);
std::string codegenFn(const std::string& lang, const CodegenValue& spec, std::string& error);
std::string codegenIfElse(const std::string& lang, const CodegenValue& spec, std::string& error);
std::string codegenMatch(const std::string& lang, const CodegenValue& spec, std::string& error);
std::string codegenLoop(const std::string& lang, const CodegenValue& spec, std::string& error);
std::string codegenTryCatch(const std::string& lang, const CodegenValue& spec, std::string& error);
std::string codegenHtml(const CodegenValue& node, std::string& error);
std::string codegenCss(const CodegenValue& spec, std::string& error);
std::string codegenBladeModule(const CodegenValue& spec, std::string& error);
std::string codegenReactModule(bool typed, const CodegenValue& spec, std::string& error);
std::string codegenVueModule(const CodegenValue& spec, std::string& error);
std::string codegenSvelteModule(const CodegenValue& spec, std::string& error);

bool codegenProject(const std::string& preset,
                    const CodegenValue& spec,
                    CodegenValue& outManifest,
                    std::string& error);

CodegenTreeResult codegenTree(const std::string& rootDir,
                              const CodegenValue& manifest,
                              const CodegenValue& opts);

struct CodegenLifecycleResult {
    bool ok = false;
    bool dryRun = false;
    int64_t expiresAtMs = 0;
    int64_t ttlMs = 0;
    std::vector<std::string> created;
    std::vector<std::string> removed;
    std::vector<std::string> skipped;
    std::vector<std::string> kept;
    std::string error;
};

struct CodegenPlanResult {
    bool ok = false;
    std::vector<std::string> creates;
    std::vector<std::string> updates;
    std::vector<std::string> skips;
    std::vector<std::string> unchanged;
    std::map<std::string, std::string> diffs;
    std::string error;
};

struct CodegenInjectResult {
    bool ok = false;
    bool changed = false;
    bool dryRun = false;
    std::string diff;
    std::string error;
};

bool codegenIsPathSafe(const std::string& rootDir,
                       const std::string& relPath,
                       std::string& error);

CodegenPlanResult codegenPlan(const std::string& rootDir,
                              const CodegenValue& manifest,
                              const CodegenValue& opts);

CodegenLifecycleResult codegenRollback(const std::string& rootDir,
                                       const CodegenValue& ledger,
                                       const CodegenValue& opts);

CodegenInjectResult codegenInject(const std::string& path,
                                  const CodegenValue& spec,
                                  const CodegenValue& opts);

bool codegenCrud(const std::string& stack,
                 const std::string& entity,
                 const std::string& fieldsSpec,
                 const CodegenValue& opts,
                 CodegenValue& outManifest,
                 std::string& error);

CodegenLifecycleResult codegenRemove(const std::string& rootDir,
                                     const CodegenValue& targets,
                                     const CodegenValue& opts);

CodegenLifecycleResult codegenEphemeral(const std::string& rootDir,
                                        const CodegenValue& manifest,
                                        int64_t ttlMs,
                                        const CodegenValue& opts);

CodegenLifecycleResult codegenSweep(const std::string& rootDir,
                                    const CodegenValue& ledger,
                                    const CodegenValue& opts);

} // namespace stdlib
} // namespace nevaarize

#endif // NEVAARIZE_STDLIB_CODEGEN_HPP
