/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen_frontend.cpp - Frontend & template emitters: css, blade, jsx, tsx, vue, svelte.
 */

#include "codegen.hpp"

#include <algorithm>
#include <cctype>

namespace nevaarize {
namespace stdlib {

namespace {

constexpr int kMaxFrontendDepth = 64;

std::string trimSingleNewline(std::string s) {
    while (!s.empty() && s.back() == '\n') s.pop_back();
    if (!s.empty()) s.push_back('\n');
    return s;
}

std::string padSpaces(int depth, int width = 2) {
    return std::string(static_cast<size_t>(depth * width), ' ');
}

std::string escHtmlText(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

bool isVoidElement(const std::string& tag) {
    return tag == "meta" || tag == "link" || tag == "input" ||
           tag == "img" || tag == "br" || tag == "hr" || tag == "source";
}

void emitCssProps(const CodegenValue* props, int depth, std::string& out) {
    if (!props || props->kind != CodegenValKind::MAP) return;
    std::string pad = padSpaces(depth);
    for (const auto& kv : props->mapVal) {
        std::string val;
        if (kv.second.kind == CodegenValKind::STRING) val = kv.second.strVal;
        else if (kv.second.kind == CodegenValKind::INT) val = std::to_string(kv.second.intVal);
        else if (kv.second.kind == CodegenValKind::BOOL) val = kv.second.boolVal ? "true" : "false";
        out += pad + kv.first + ": " + val + ";\n";
    }
}

void emitCssRules(const std::vector<CodegenValue>* rules, int depth, std::string& out) {
    if (!rules) return;
    std::string pad = padSpaces(depth);
    for (size_t i = 0; i < rules->size(); ++i) {
        const auto& r = (*rules)[i];
        if (r.kind != CodegenValKind::MAP) continue;
        std::string sel = r.getStr("selector", "");
        if (sel.empty()) continue;
        if (i > 0) out += "\n";
        out += pad + sel + " {\n";
        emitCssProps(r.get("props"), depth + 1, out);
        out += pad + "}\n";
    }
}

void emitCssInternal(const CodegenValue& spec, int baseDepth, std::string& out, std::string& err) {
    if (baseDepth > kMaxFrontendDepth) {
        err = "CSS nesting depth exceeds limit (64)";
        return;
    }
    bool wroteBlock = false;
    std::string pad = padSpaces(baseDepth);

    if (const CodegenValue* tokens = spec.get("tokens")) {
        if (tokens->kind == CodegenValKind::MAP && !tokens->mapVal.empty()) {
            out += pad + ":root {\n";
            for (const auto& kv : tokens->mapVal) {
                std::string k = (!kv.first.empty() && kv.first[0] == '-') ? kv.first : ("--" + kv.first);
                std::string v = (kv.second.kind == CodegenValKind::STRING) ? kv.second.strVal :
                                (kv.second.kind == CodegenValKind::INT ? std::to_string(kv.second.intVal) : "");
                out += padSpaces(baseDepth + 1) + k + ": " + v + ";\n";
            }
            out += pad + "}\n";
            wroteBlock = true;
        }
    }

    if (const auto* layers = spec.getArr("layers")) {
        for (const auto& layer : *layers) {
            std::string lname = layer.getStr("name", "base");
            if (wroteBlock) out += "\n";
            out += pad + "@layer " + lname + " {\n";
            emitCssRules(layer.getArr("rules"), baseDepth + 1, out);
            out += pad + "}\n";
            wroteBlock = true;
        }
    }

    if (const auto* rules = spec.getArr("rules")) {
        if (!rules->empty()) {
            if (wroteBlock) out += "\n";
            emitCssRules(rules, baseDepth, out);
            wroteBlock = true;
        }
    }

    if (const auto* medias = spec.getArr("media")) {
        for (const auto& m : *medias) {
            std::string query = m.getStr("query", "(min-width: 768px)");
            if (wroteBlock) out += "\n";
            out += pad + "@media " + query + " {\n";
            emitCssRules(m.getArr("rules"), baseDepth + 1, out);
            out += pad + "}\n";
            wroteBlock = true;
        }
    }

    if (const auto* kfs = spec.getArr("keyframes")) {
        for (const auto& kf : *kfs) {
            std::string kname = kf.getStr("name", "fadeIn");
            if (wroteBlock) out += "\n";
            out += pad + "@keyframes " + kname + " {\n";
            if (const auto* frames = kf.getArr("frames")) {
                for (size_t i = 0; i < frames->size(); ++i) {
                    const auto& f = (*frames)[i];
                    if (i > 0) out += "\n";
                    out += padSpaces(baseDepth + 1) + f.getStr("at", "0%") + " {\n";
                    emitCssProps(f.get("props"), baseDepth + 2, out);
                    out += padSpaces(baseDepth + 1) + "}\n";
                }
            }
            out += pad + "}\n";
            wroteBlock = true;
        }
    }
}

void emitJsxNode(const CodegenValue& node, int depth, std::string& out, std::string& err) {
    if (depth > kMaxFrontendDepth) {
        err = "JSX nesting depth exceeds limit (64)";
        return;
    }
    std::string pad = padSpaces(depth);
    if (node.kind == CodegenValKind::STRING) {
        out += pad + node.strVal + "\n";
        return;
    }
    if (node.kind != CodegenValKind::MAP) {
        err = "JSX node must be a map or string";
        return;
    }
    std::string kind = node.getStr("kind", "");
    if (kind == "expr") {
        out += pad + "{" + node.getStr("value", "") + "}\n";
        return;
    }
    std::string tag = node.getStr("tag", "div");
    out += pad + "<" + tag;
    if (const CodegenValue* attrs = node.get("attrs")) {
        if (attrs->kind == CodegenValKind::MAP) {
            for (const auto& kv : attrs->mapVal) {
                std::string k = kv.first;
                if (k == "class") k = "className";
                else if (k == "for") k = "htmlFor";
                if (kv.second.kind == CodegenValKind::STRING) {
                    const std::string& v = kv.second.strVal;
                    if (v.size() >= 2 && v.front() == '{' && v.back() == '}') {
                        out += " " + k + "=" + v;
                    } else {
                        out += " " + k + "=\"" + escHtmlText(v) + "\"";
                    }
                } else if (kv.second.kind == CodegenValKind::BOOL) {
                    out += " " + k + "={" + (kv.second.boolVal ? "true" : "false") + "}";
                } else if (kv.second.kind == CodegenValKind::INT) {
                    out += " " + k + "={" + std::to_string(kv.second.intVal) + "}";
                }
            }
        }
    }
    std::string text = node.getStr("text", "");
    const auto* children = node.getArr("children");
    if (isVoidElement(tag) || (text.empty() && (!children || children->empty()))) {
        out += " />\n";
        return;
    }
    out += ">";
    if (!children || children->empty()) {
        out += text + "</" + tag + ">\n";
        return;
    }
    out += "\n";
    if (!text.empty()) out += padSpaces(depth + 1) + text + "\n";
    for (const auto& ch : *children) {
        emitJsxNode(ch, depth + 1, out, err);
        if (!err.empty()) return;
    }
    out += pad + "</" + tag + ">\n";
}

void emitBladeNode(const CodegenValue& node, int depth, std::string& out, std::string& err) {
    if (depth > kMaxFrontendDepth) {
        err = "Blade nesting depth exceeds limit (64)";
        return;
    }
    std::string pad = padSpaces(depth);
    if (node.kind == CodegenValKind::STRING) {
        out += pad + node.strVal + "\n";
        return;
    }
    if (node.kind != CodegenValKind::MAP) {
        err = "Blade node must be a map or string";
        return;
    }
    std::string kind = node.getStr("kind", "");
    if (kind == "csrf") {
        out += pad + "@csrf\n";
        return;
    }
    if (kind == "method") {
        out += pad + "@method('" + node.getStr("value", "PUT") + "')\n";
        return;
    }
    if (kind == "echo") {
        out += pad + "{{ " + node.getStr("expr", "") + " }}\n";
        return;
    }
    if (kind == "raw") {
        out += pad + node.getStr("code", "") + "\n";
        return;
    }
    if (kind == "if") {
        out += pad + "@if (" + node.getStr("cond", "true") + ")\n";
        if (const auto* th = node.getArr("then")) {
            for (const auto& c : *th) { emitBladeNode(c, depth + 1, out, err); if (!err.empty()) return; }
        }
        if (const auto* elifs = node.getArr("elif")) {
            for (const auto& br : *elifs) {
                out += pad + "@elseif (" + br.getStr("cond", "false") + ")\n";
                if (const auto* bt = br.getArr("then")) {
                    for (const auto& c : *bt) { emitBladeNode(c, depth + 1, out, err); if (!err.empty()) return; }
                }
            }
        }
        if (const auto* el = node.getArr("else")) {
            if (!el->empty()) {
                out += pad + "@else\n";
                for (const auto& c : *el) { emitBladeNode(c, depth + 1, out, err); if (!err.empty()) return; }
            }
        }
        out += pad + "@endif\n";
        return;
    }
    if (kind == "foreach") {
        std::string iter = node.getStr("iter", "$items");
        std::string item = node.getStr("item", "$item");
        if (!iter.empty() && iter[0] != '$') iter = "$" + iter;
        if (!item.empty() && item[0] != '$') item = "$" + item;
        out += pad + "@foreach (" + iter + " as " + item + ")\n";
        if (const auto* body = node.getArr("body")) {
            for (const auto& c : *body) { emitBladeNode(c, depth + 1, out, err); if (!err.empty()) return; }
        }
        out += pad + "@endforeach\n";
        return;
    }
    // HTML / Blade component tag
    std::string tag = node.getStr("tag", "div");
    out += pad + "<" + tag;
    if (const CodegenValue* attrs = node.get("attrs")) {
        if (attrs->kind == CodegenValKind::MAP) {
            for (const auto& kv : attrs->mapVal) {
                std::string v = (kv.second.kind == CodegenValKind::STRING) ? kv.second.strVal : "";
                out += " " + kv.first + "=\"" + escHtmlText(v) + "\"";
            }
        }
    }
    if (isVoidElement(tag)) {
        out += ">\n";
        return;
    }
    std::string text = node.getStr("text", "");
    const auto* children = node.getArr("children");
    out += ">";
    if (!children || children->empty()) {
        out += text + "</" + tag + ">\n";
        return;
    }
    out += "\n";
    if (!text.empty()) out += padSpaces(depth + 1) + text + "\n";
    for (const auto& ch : *children) {
        emitBladeNode(ch, depth + 1, out, err);
        if (!err.empty()) return;
    }
    out += pad + "</" + tag + ">\n";
}

void emitMarkupNode(const std::string& dialect, const CodegenValue& node, int depth, std::string& out, std::string& err) {
    if (depth > kMaxFrontendDepth) {
        err = "Template nesting depth exceeds limit (64)";
        return;
    }
    std::string pad = padSpaces(depth);
    if (node.kind == CodegenValKind::STRING) {
        out += pad + node.strVal + "\n";
        return;
    }
    if (node.kind != CodegenValKind::MAP) {
        err = "Template node must be a map or string";
        return;
    }
    std::string kind = node.getStr("kind", "");
    if (kind == "if" && dialect == "svelte") {
        out += pad + "{#if " + node.getStr("cond", "true") + "}\n";
        if (const auto* th = node.getArr("then")) {
            for (const auto& c : *th) { emitMarkupNode(dialect, c, depth + 1, out, err); if (!err.empty()) return; }
        }
        if (const auto* el = node.getArr("else")) {
            if (!el->empty()) {
                out += pad + "{:else}\n";
                for (const auto& c : *el) { emitMarkupNode(dialect, c, depth + 1, out, err); if (!err.empty()) return; }
            }
        }
        out += pad + "{/if}\n";
        return;
    }
    if (kind == "each" && dialect == "svelte") {
        out += pad + "{#each " + node.getStr("iter", "items") + " as " + node.getStr("item", "item") + "}\n";
        if (const auto* body = node.getArr("body")) {
            for (const auto& c : *body) { emitMarkupNode(dialect, c, depth + 1, out, err); if (!err.empty()) return; }
        }
        out += pad + "{/each}\n";
        return;
    }
    std::string tag = node.getStr("tag", "div");
    out += pad + "<" + tag;
    if (const CodegenValue* attrs = node.get("attrs")) {
        if (attrs->kind == CodegenValKind::MAP) {
            for (const auto& kv : attrs->mapVal) {
                std::string v = (kv.second.kind == CodegenValKind::STRING) ? kv.second.strVal : "";
                out += " " + kv.first + "=\"" + escHtmlText(v) + "\"";
            }
        }
    }
    if (isVoidElement(tag)) {
        out += ">\n";
        return;
    }
    std::string text = node.getStr("text", "");
    const auto* children = node.getArr("children");
    out += ">";
    if (!children || children->empty()) {
        out += text + "</" + tag + ">\n";
        return;
    }
    out += "\n";
    if (!text.empty()) out += padSpaces(depth + 1) + text + "\n";
    for (const auto& ch : *children) {
        emitMarkupNode(dialect, ch, depth + 1, out, err);
        if (!err.empty()) return;
    }
    out += pad + "</" + tag + ">\n";
}

} // namespace

std::string codegenCss(const CodegenValue& spec, std::string& error) {
    error.clear();
    if (spec.kind != CodegenValKind::MAP) {
        error = "CSS spec must be a map";
        return "";
    }
    std::string out;
    emitCssInternal(spec, 0, out, error);
    return error.empty() ? trimSingleNewline(out) : "";
}

std::string codegenBladeModule(const CodegenValue& spec, std::string& error) {
    error.clear();
    std::string out;
    std::string ext = spec.getStr("extends", "");
    if (!ext.empty()) out += "@extends('" + ext + "')\n\n";
    if (const auto* sections = spec.getArr("sections")) {
        for (size_t i = 0; i < sections->size(); ++i) {
            const auto& sec = (*sections)[i];
            if (i > 0) out += "\n";
            out += "@section('" + sec.getStr("name", "content") + "')\n";
            if (const auto* body = sec.getArr("body")) {
                for (const auto& n : *body) {
                    emitBladeNode(n, 1, out, error);
                    if (!error.empty()) return "";
                }
            }
            out += "@endsection\n";
        }
    } else if (const auto* body = spec.getArr("body")) {
        for (const auto& n : *body) {
            emitBladeNode(n, 0, out, error);
            if (!error.empty()) return "";
        }
    }
    return trimSingleNewline(out);
}

std::string codegenReactModule(bool typed, const CodegenValue& spec, std::string& error) {
    error.clear();
    std::string out;
    std::string comp = spec.getStr("name", "Component");
    bool isExport = spec.getBool("export", true);
    bool isDefault = spec.getBool("default", true);
    const auto* props = spec.getArr("props");
    const LanguageDialect* tsD = findCodegenDialect("ts");

    if (typed) {
        out += "import type { ReactElement } from 'react';\n\n";
        if (props && !props->empty() && tsD) {
            out += "export interface " + comp + "Props {\n";
            for (const auto& p : *props) {
                std::string pt = mapCodegenType(*tsD, p.getStr("type", "any"));
                std::string opt = p.getBool("optional", false) ? "?" : "";
                out += "  " + p.getStr("name", "prop") + opt + ": " + pt + ";\n";
            }
            out += "}\n\n";
        }
    }
    std::string sigProps;
    if (props && !props->empty()) {
        sigProps = "{ ";
        for (size_t i = 0; i < props->size(); ++i) {
            if (i > 0) sigProps += ", ";
            sigProps += (*props)[i].getStr("name", "prop");
        }
        sigProps += " }";
        if (typed) sigProps += ": " + comp + "Props";
    }
    std::string exp = isExport ? (isDefault ? "export default " : "export ") : "";
    std::string ret = typed ? ": ReactElement" : "";
    out += exp + "function " + comp + "(" + sigProps + ")" + ret + " {\n";
    out += "  return (\n";
    if (const CodegenValue* view = spec.get("view")) {
        emitJsxNode(*view, 2, out, error);
        if (!error.empty()) return "";
    } else {
        out += "    <div />\n";
    }
    out += "  );\n}\n";
    return trimSingleNewline(out);
}

std::string codegenVueModule(const CodegenValue& spec, std::string& error) {
    error.clear();
    std::string out;
    const LanguageDialect* tsD = findCodegenDialect("ts");
    const auto* props = spec.getArr("props");
    const auto* state = spec.getArr("state");

    out += "<script setup lang=\"ts\">\n";
    if (state && !state->empty()) out += "import { ref } from 'vue';\n\n";
    if (props && !props->empty() && tsD) {
        out += "defineProps<{\n";
        for (const auto& p : *props) {
            std::string pt = mapCodegenType(*tsD, p.getStr("type", "any"));
            out += "  " + p.getStr("name", "prop") + ": " + pt + ";\n";
        }
        out += "}>();\n";
    }
    if (state && !state->empty()) {
        for (const auto& s : *state) {
            out += "const " + s.getStr("name", "count") + " = ref(" + s.getStr("value", "0") + ");\n";
        }
    }
    out += "</script>\n\n<template>\n";
    if (const CodegenValue* view = spec.get("view")) {
        emitMarkupNode("vue", *view, 1, out, error);
        if (!error.empty()) return "";
    } else if (const auto* body = spec.getArr("body")) {
        for (const auto& n : *body) {
            emitMarkupNode("vue", n, 1, out, error);
            if (!error.empty()) return "";
        }
    }
    out += "</template>\n";
    if (const CodegenValue* style = spec.get("style")) {
        out += "\n<style scoped>\n";
        emitCssInternal(*style, 0, out, error);
        if (!error.empty()) return "";
        out += "</style>\n";
    }
    return trimSingleNewline(out);
}

std::string codegenSvelteModule(const CodegenValue& spec, std::string& error) {
    error.clear();
    std::string out;
    const LanguageDialect* tsD = findCodegenDialect("ts");
    const auto* props = spec.getArr("props");
    const auto* state = spec.getArr("state");

    out += "<script lang=\"ts\">\n";
    if (props && !props->empty() && tsD) {
        std::string names;
        std::string types;
        for (size_t i = 0; i < props->size(); ++i) {
            if (i > 0) { names += ", "; types += "; "; }
            std::string pn = (*props)[i].getStr("name", "prop");
            std::string pt = mapCodegenType(*tsD, (*props)[i].getStr("type", "any"));
            names += pn;
            types += pn + ": " + pt;
        }
        out += "  let { " + names + " }: { " + types + " } = $props();\n";
    }
    if (state && !state->empty()) {
        for (const auto& s : *state) {
            out += "  let " + s.getStr("name", "count") + " = $state(" + s.getStr("value", "0") + ");\n";
        }
    }
    out += "</script>\n\n";
    if (const CodegenValue* view = spec.get("view")) {
        emitMarkupNode("svelte", *view, 0, out, error);
        if (!error.empty()) return "";
    } else if (const auto* body = spec.getArr("body")) {
        for (const auto& n : *body) {
            emitMarkupNode("svelte", n, 0, out, error);
            if (!error.empty()) return "";
        }
    }
    if (const CodegenValue* style = spec.get("style")) {
        out += "\n<style>\n";
        emitCssInternal(*style, 0, out, error);
        if (!error.empty()) return "";
        out += "</style>\n";
    }
    return trimSingleNewline(out);
}

} // namespace stdlib
} // namespace nevaarize
