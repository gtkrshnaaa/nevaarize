/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen_emit.cpp - Universal structured IR emitters for 14 languages.
 */

#include "codegen.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace nevaarize {
namespace stdlib {

namespace {

constexpr int kMaxEmitDepth = 64;

std::string ensureSingleTrailingNewline(std::string s) {
    while (!s.empty() && s.back() == '\n') s.pop_back();
    if (!s.empty()) s.push_back('\n');
    return s;
}

std::string toSnakeCase(const std::string& input) {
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

std::string formatIdent(const LanguageDialect& d, const std::string& raw) {
    std::string id = d.id;
    if (id == "py" || id == "rust") return toSnakeCase(raw);
    return raw;
}

std::string goReceiverName(const std::string& typeName) {
    for (char c : typeName) {
        if (std::isalpha(static_cast<unsigned char>(c))) {
            return std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return "s";
}

std::string ind(const LanguageDialect& d, int depth) {
    std::string out;
    for (int i = 0; i < depth; ++i) out += d.indent;
    return out;
}

std::string htmlEscape(const std::string& s) {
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

bool isVoidHtmlTag(const std::string& tag) {
    return tag == "meta" || tag == "link" || tag == "input" ||
           tag == "img" || tag == "br" || tag == "hr" || tag == "source";
}

void emitHtmlNode(const CodegenValue& node, int depth, std::string& out, std::string& err) {
    if (depth > kMaxEmitDepth) {
        err = "HTML nesting depth exceeds limit (64)";
        return;
    }
    if (node.kind == CodegenValKind::STRING) {
        out += ind(*findCodegenDialect("html"), depth) + htmlEscape(node.strVal) + "\n";
        return;
    }
    if (node.kind != CodegenValKind::MAP) {
        err = "HTML node must be a map or string";
        return;
    }
    std::string tag = node.getStr("tag", "div");
    std::string pad = ind(*findCodegenDialect("html"), depth);
    out += pad + "<" + tag;
    const CodegenValue* attrs = node.get("attrs");
    if (attrs && attrs->kind == CodegenValKind::MAP) {
        for (const auto& kv : attrs->mapVal) {
            out += " " + kv.first + "=\"" + htmlEscape(kv.second.kind == CodegenValKind::STRING ? kv.second.strVal : "") + "\"";
        }
    }
    if (isVoidHtmlTag(tag)) {
        out += ">\n";
        return;
    }
    out += ">";
    std::string text = node.getStr("text", "");
    const auto* children = node.getArr("children");
    if (!children || children->empty()) {
        out += htmlEscape(text) + "</" + tag + ">\n";
        return;
    }
    out += "\n";
    if (!text.empty()) {
        out += ind(*findCodegenDialect("html"), depth + 1) + htmlEscape(text) + "\n";
    }
    for (const auto& ch : *children) {
        emitHtmlNode(ch, depth + 1, out, err);
        if (!err.empty()) return;
    }
    out += pad + "</" + tag + ">\n";
}

std::string formatParams(const LanguageDialect& d, const std::vector<CodegenValue>* params,
                         const std::string& leadingSelf = "") {
    std::string id = d.id;
    std::string out;
    if (!leadingSelf.empty()) out += leadingSelf;
    if (!params || params->empty()) return out;
    for (size_t i = 0; i < params->size(); ++i) {
        const auto& p = (*params)[i];
        std::string rawName = p.getStr("name", "arg" + std::to_string(i));
        if (i == 0 && !leadingSelf.empty() &&
            (rawName == "self" || rawName == "cls" || rawName == "&self" || rawName == "&mut self")) {
            out.clear();
        }
        if (!out.empty()) out += ", ";
        std::string name = formatIdent(d, rawName);
        std::string rawType = p.getStr("type", "");
        std::string ty = mapCodegenType(d, rawType);
        if (id == "js" || id == "bash" || id == "lua") {
            out += name;
        } else if (id == "php") {
            std::string pname = (!name.empty() && name[0] == '$') ? name : "$" + name;
            out += ty.empty() ? pname : (ty + " " + pname);
        } else if (id == "go") {
            out += ty.empty() ? name : (name + " " + ty);
        } else if (id == "cpp") {
            std::string fty = ty.empty() ? "auto" : ty;
            if (fty == "std::string") fty = "const std::string&";
            out += fty + " " + name;
        } else if (id == "c" || id == "java") {
            std::string fty = ty.empty() ? (id == "java" ? "Object" : "int") : ty;
            out += fty + " " + name;
        } else {
            // ts, py, rust, zig, nva
            out += ty.empty() ? name : (name + ": " + ty);
        }
    }
    return out;
}

void emitStmt(const LanguageDialect& d, const CodegenValue& st, int depth, std::string& out, std::string& err);

void emitBody(const LanguageDialect& d, const std::vector<CodegenValue>* body, int depth, std::string& out, std::string& err) {
    if (!body || body->empty()) {
        if (std::string(d.id) == "py") {
            out += ind(d, depth) + "pass\n";
        } else if (std::string(d.id) == "bash") {
            out += ind(d, depth) + ":\n";
        }
        return;
    }
    for (const auto& s : *body) {
        emitStmt(d, s, depth, out, err);
        if (!err.empty()) return;
    }
}

void emitIfNode(const LanguageDialect& d, const CodegenValue& spec, int depth, std::string& out, std::string& err) {
    std::string id = d.id;
    std::string pad = ind(d, depth);
    std::string cond = spec.getStr("cond", "true");
    const auto* thenBody = spec.getArr("then");
    const auto* elifArr = spec.getArr("elif");
    const auto* elseBody = spec.getArr("else");

    if (id == "py") {
        out += pad + "if " + cond + ":\n";
        emitBody(d, thenBody, depth + 1, out, err);
        if (elifArr) {
            for (const auto& br : *elifArr) {
                out += pad + "elif " + br.getStr("cond", "false") + ":\n";
                emitBody(d, br.getArr("then"), depth + 1, out, err);
            }
        }
        if (elseBody && !elseBody->empty()) {
            out += pad + "else:\n";
            emitBody(d, elseBody, depth + 1, out, err);
        }
        return;
    }
    if (id == "bash") {
        out += pad + "if [ " + cond + " ]; then\n";
        emitBody(d, thenBody, depth + 1, out, err);
        if (elifArr) {
            for (const auto& br : *elifArr) {
                out += pad + "elif [ " + br.getStr("cond", "false") + " ]; then\n";
                emitBody(d, br.getArr("then"), depth + 1, out, err);
            }
        }
        if (elseBody && !elseBody->empty()) {
            out += pad + "else\n";
            emitBody(d, elseBody, depth + 1, out, err);
        }
        out += pad + "fi\n";
        return;
    }
    if (id == "lua") {
        out += pad + "if " + cond + " then\n";
        emitBody(d, thenBody, depth + 1, out, err);
        if (elifArr) {
            for (const auto& br : *elifArr) {
                out += pad + "elseif " + br.getStr("cond", "false") + " then\n";
                emitBody(d, br.getArr("then"), depth + 1, out, err);
            }
        }
        if (elseBody && !elseBody->empty()) {
            out += pad + "else\n";
            emitBody(d, elseBody, depth + 1, out, err);
        }
        out += pad + "end\n";
        return;
    }
    bool noParens = (id == "go" || id == "rust");
    std::string kwElif = (id == "nva") ? "elif" : (id == "php" ? "elseif" : "else if");
    out += pad + "if " + (noParens ? cond : "(" + cond + ")") + " {\n";
    emitBody(d, thenBody, depth + 1, out, err);
    if (elifArr) {
        for (const auto& br : *elifArr) {
            std::string bc = br.getStr("cond", "false");
            out += pad + "} " + kwElif + " " + (noParens ? bc : "(" + bc + ")") + " {\n";
            emitBody(d, br.getArr("then"), depth + 1, out, err);
        }
    }
    if (elseBody && !elseBody->empty()) {
        out += pad + "} else {\n";
        emitBody(d, elseBody, depth + 1, out, err);
    }
    out += pad + "}\n";
}

void emitLoopNode(const LanguageDialect& d, const CodegenValue& spec, int depth, std::string& out, std::string& err) {
    std::string id = d.id;
    std::string pad = ind(d, depth);
    std::string mode = spec.getStr("mode", "foreach");
    std::string item = spec.getStr("item", "item");
    std::string iter = spec.getStr("iter", "items");
    std::string cond = spec.getStr("cond", "true");
    const auto* body = spec.getArr("body");

    if (mode == "cfor") {
        std::string init = spec.getStr("init", "i = 0");
        std::string step = spec.getStr("step", "i++");
        if (id == "go") {
            out += pad + "for " + init + "; " + cond + "; " + step + " {\n";
        } else if (id == "py") {
            out += pad + init + "\n" + pad + "while " + cond + ":\n";
            emitBody(d, body, depth + 1, out, err);
            out += pad + d.indent + step + "\n";
            return;
        } else {
            out += pad + "for (" + init + "; " + cond + "; " + step + ") {\n";
        }
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }

    if (mode == "while") {
        if (id == "py") {
            out += pad + "while " + cond + ":\n";
            emitBody(d, body, depth + 1, out, err);
        } else if (id == "bash") {
            out += pad + "while [ " + cond + " ]; do\n";
            emitBody(d, body, depth + 1, out, err);
            out += pad + "done\n";
        } else if (id == "lua") {
            out += pad + "while " + cond + " do\n";
            emitBody(d, body, depth + 1, out, err);
            out += pad + "end\n";
        } else if (id == "go") {
            out += pad + "for " + cond + " {\n";
            emitBody(d, body, depth + 1, out, err);
            out += pad + "}\n";
        } else if (id == "rust") {
            out += pad + "while " + cond + " {\n";
            emitBody(d, body, depth + 1, out, err);
            out += pad + "}\n";
        } else {
            out += pad + "while (" + cond + ") {\n";
            emitBody(d, body, depth + 1, out, err);
            out += pad + "}\n";
        }
        return;
    }

    // foreach
    if (id == "py") {
        out += pad + "for " + item + " in " + iter + ":\n";
        emitBody(d, body, depth + 1, out, err);
    } else if (id == "bash") {
        out += pad + "for " + item + " in " + iter + "; do\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "done\n";
    } else if (id == "lua") {
        out += pad + "for _, " + item + " in ipairs(" + iter + ") do\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "end\n";
    } else if (id == "js" || id == "ts") {
        out += pad + "for (const " + item + " of " + iter + ") {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else if (id == "php") {
        out += pad + "foreach (" + iter + " as $" + item + ") {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else if (id == "go") {
        out += pad + "for _, " + item + " := range " + iter + " {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else if (id == "rust") {
        out += pad + "for " + item + " in " + iter + " {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else if (id == "zig") {
        out += pad + "for (" + iter + ") |" + item + "| {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else if (id == "cpp") {
        out += pad + "for (const auto& " + item + " : " + iter + ") {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else if (id == "java") {
        std::string et = mapCodegenType(d, spec.getStr("itemType", "any"));
        out += pad + "for (" + et + " " + item + " : " + iter + ") {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else if (id == "c") {
        out += pad + "for (size_t i = 0; i < " + iter + "_len; ++i) {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    } else {
        // nva
        out += pad + "for (" + item + " in " + iter + ") {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
    }
}

void emitMatchNode(const LanguageDialect& d, const CodegenValue& spec, int depth, std::string& out, std::string& err) {
    std::string id = d.id;
    std::string pad = ind(d, depth);
    std::string expr = spec.getStr("expr", "value");
    const auto* cases = spec.getArr("cases");
    const auto* defBody = spec.getArr("default");

    if (id == "py") {
        out += pad + "match " + expr + ":\n";
        if (cases) {
            for (const auto& c : *cases) {
                out += pad + d.indent + "case " + c.getStr("when", "_") + ":\n";
                emitBody(d, c.getArr("body"), depth + 2, out, err);
            }
        }
        if (defBody && !defBody->empty()) {
            out += pad + d.indent + "case _:\n";
            emitBody(d, defBody, depth + 2, out, err);
        }
        return;
    }
    if (id == "rust") {
        out += pad + "match " + expr + " {\n";
        if (cases) {
            for (const auto& c : *cases) {
                out += pad + d.indent + c.getStr("when", "_") + " => {\n";
                emitBody(d, c.getArr("body"), depth + 2, out, err);
                out += pad + d.indent + "}\n";
            }
        }
        if (defBody && !defBody->empty()) {
            out += pad + d.indent + "_ => {\n";
            emitBody(d, defBody, depth + 2, out, err);
            out += pad + d.indent + "}\n";
        }
        out += pad + "}\n";
        return;
    }
    if (id == "zig") {
        out += pad + "switch (" + expr + ") {\n";
        if (cases) {
            for (const auto& c : *cases) {
                out += pad + d.indent + c.getStr("when", "0") + " => {\n";
                emitBody(d, c.getArr("body"), depth + 2, out, err);
                out += pad + d.indent + "},\n";
            }
        }
        if (defBody && !defBody->empty()) {
            out += pad + d.indent + "else => {\n";
            emitBody(d, defBody, depth + 2, out, err);
            out += pad + d.indent + "},\n";
        }
        out += pad + "}\n";
        return;
    }
    if (id == "bash") {
        out += pad + "case " + expr + " in\n";
        if (cases) {
            for (const auto& c : *cases) {
                out += pad + d.indent + c.getStr("when", "*") + ")\n";
                emitBody(d, c.getArr("body"), depth + 2, out, err);
                out += pad + d.indent + ";;\n";
            }
        }
        if (defBody && !defBody->empty()) {
            out += pad + d.indent + "*)\n";
            emitBody(d, defBody, depth + 2, out, err);
            out += pad + d.indent + ";;\n";
        }
        out += pad + "esac\n";
        return;
    }
    if (id == "lua" || id == "nva") {
        // Lower cleanly to if/elif/else chain
        std::vector<CodegenValue> elifs;
        std::string firstCond = "false";
        std::vector<CodegenValue> firstBody;
        if (cases && !cases->empty()) {
            firstCond = expr + " == " + (*cases)[0].getStr("when", "0");
            if (const auto* fb = (*cases)[0].getArr("body")) firstBody = *fb;
            for (size_t i = 1; i < cases->size(); ++i) {
                std::map<std::string, CodegenValue> br;
                br["cond"] = CodegenValue::makeStr(expr + " == " + (*cases)[i].getStr("when", "0"));
                if (const auto* bb = (*cases)[i].getArr("body")) br["then"] = CodegenValue::makeArr(*bb);
                elifs.push_back(CodegenValue::makeMap(br));
            }
        }
        std::map<std::string, CodegenValue> ifSpec;
        ifSpec["cond"] = CodegenValue::makeStr(firstCond);
        ifSpec["then"] = CodegenValue::makeArr(firstBody);
        if (!elifs.empty()) ifSpec["elif"] = CodegenValue::makeArr(elifs);
        if (defBody) ifSpec["else"] = CodegenValue::makeArr(*defBody);
        emitIfNode(d, CodegenValue::makeMap(ifSpec), depth, out, err);
        return;
    }
    // js, ts, php, go, c, cpp, java
    out += pad + "switch (" + expr + ") {\n";
    if (cases) {
        for (const auto& c : *cases) {
            out += pad + d.indent + "case " + c.getStr("when", "0") + ":\n";
            emitBody(d, c.getArr("body"), depth + 2, out, err);
            if (id != "go") out += pad + d.indent + d.indent + "break;\n";
        }
    }
    if (defBody && !defBody->empty()) {
        out += pad + d.indent + "default:\n";
        emitBody(d, defBody, depth + 2, out, err);
        if (id != "go") out += pad + d.indent + d.indent + "break;\n";
    }
    out += pad + "}\n";
}

void emitTryNode(const LanguageDialect& d, const CodegenValue& spec, int depth, std::string& out, std::string& err) {
    std::string id = d.id;
    std::string pad = ind(d, depth);
    std::string cv = spec.getStr("catchVar", "err");
    const auto* tryBody = spec.getArr("body");
    const auto* catchBody = spec.getArr("catch");
    const auto* finBody = spec.getArr("finally");

    if (id == "py") {
        out += pad + "try:\n";
        emitBody(d, tryBody, depth + 1, out, err);
        out += pad + "except Exception as " + cv + ":\n";
        emitBody(d, catchBody, depth + 1, out, err);
        if (finBody && !finBody->empty()) {
            out += pad + "finally:\n";
            emitBody(d, finBody, depth + 1, out, err);
        }
        return;
    }
    if (id == "go") {
        emitBody(d, tryBody, depth, out, err);
        if (catchBody && !catchBody->empty()) {
            out += pad + "if " + cv + " != nil {\n";
            emitBody(d, catchBody, depth + 1, out, err);
            out += pad + "}\n";
        }
        if (finBody && !finBody->empty()) {
            out += pad + "defer func() {\n";
            emitBody(d, finBody, depth + 1, out, err);
            out += pad + "}()\n";
        }
        return;
    }
    if (id == "rust") {
        out += pad + "let _res: Result<(), String> = (|| {\n";
        emitBody(d, tryBody, depth + 1, out, err);
        out += pad + d.indent + "Ok(())\n";
        out += pad + "})();\n";
        if (catchBody && !catchBody->empty()) {
            out += pad + "if let Err(" + cv + ") = _res {\n";
            emitBody(d, catchBody, depth + 1, out, err);
            out += pad + "}\n";
        }
        return;
    }
    if (id == "zig") {
        out += pad + "const _res = blk: {\n";
        emitBody(d, tryBody, depth + 1, out, err);
        out += pad + d.indent + "break :blk {};\n";
        out += pad + "} catch |" + cv + "| {\n";
        emitBody(d, catchBody, depth + 1, out, err);
        out += pad + "};\n";
        out += pad + "_ = _res;\n";
        return;
    }
    if (id == "c" || id == "bash" || id == "lua") {
        out += pad + d.lineComment + " try\n";
        emitBody(d, tryBody, depth, out, err);
        if (catchBody && !catchBody->empty()) {
            out += pad + d.lineComment + " catch (" + cv + ")\n";
            emitBody(d, catchBody, depth, out, err);
        }
        if (finBody && !finBody->empty()) {
            out += pad + d.lineComment + " finally\n";
            emitBody(d, finBody, depth, out, err);
        }
        return;
    }
    std::string catchHead = "catch (" + cv + ")";
    if (id == "php") catchHead = "catch (\\Throwable $" + cv + ")";
    else if (id == "cpp") catchHead = "catch (const std::exception& " + cv + ")";
    else if (id == "java") catchHead = "catch (Exception " + cv + ")";

    out += pad + "try {\n";
    emitBody(d, tryBody, depth + 1, out, err);
    out += pad + "} " + catchHead + " {\n";
    emitBody(d, catchBody, depth + 1, out, err);
    if (finBody && !finBody->empty()) {
        out += pad + "} finally {\n";
        emitBody(d, finBody, depth + 1, out, err);
    }
    out += pad + "}\n";
}

void emitStmt(const LanguageDialect& d, const CodegenValue& st, int depth, std::string& out, std::string& err) {
    if (depth > kMaxEmitDepth) {
        err = "Codegen nesting depth exceeds limit (64)";
        return;
    }
    std::string id = d.id;
    std::string pad = ind(d, depth);
    if (st.kind == CodegenValKind::STRING) {
        out += pad + st.strVal + "\n";
        return;
    }
    if (st.kind != CodegenValKind::MAP) {
        err = "Statement node must be a map or string";
        return;
    }
    std::string kind = st.getStr("kind", "raw");
    if (kind == "raw") {
        out += pad + st.getStr("code", "") + "\n";
        return;
    }
    if (kind == "return") {
        std::string val = st.getStr("value", "");
        out += pad + "return" + (val.empty() ? "" : " " + val) + d.semi + "\n";
        return;
    }
    if (kind == "call") {
        out += pad + st.getStr("expr", "") + d.semi + "\n";
        return;
    }
    if (kind == "assign") {
        std::string name = st.getStr("name", "x");
        std::string val = st.getStr("value", "0");
        if (id == "php" && !name.empty() && name[0] != '$') name = "$" + name;
        out += pad + name + " = " + val + d.semi + "\n";
        return;
    }
    if (kind == "let") {
        std::string name = formatIdent(d, st.getStr("name", "x"));
        std::string val = st.getStr("value", "0");
        std::string ty = mapCodegenType(d, st.getStr("type", ""));
        bool isMut = st.getBool("mut", false);
        if (id == "js") out += pad + (isMut ? "let " : "const ") + name + " = " + val + ";\n";
        else if (id == "ts") out += pad + (isMut ? "let " : "const ") + name + (ty.empty() ? "" : ": " + ty) + " = " + val + ";\n";
        else if (id == "php") {
            std::string pname = (!name.empty() && name[0] == '$') ? name : ("$" + name);
            out += pad + pname + " = " + val + ";\n";
        } else if (id == "py") out += pad + name + (ty.empty() ? "" : ": " + ty) + " = " + val + "\n";
        else if (id == "go") out += pad + name + " := " + val + "\n";
        else if (id == "rust") out += pad + (isMut ? "let mut " : "let ") + name + (ty.empty() ? "" : ": " + ty) + " = " + val + ";\n";
        else if (id == "zig") out += pad + (isMut ? "var " : "const ") + name + (ty.empty() ? "" : ": " + ty) + " = " + val + ";\n";
        else if (id == "c" || id == "cpp" || id == "java") {
            std::string fty = ty.empty() ? (id == "java" ? "var" : (id == "cpp" ? "const auto" : "int")) : ty;
            if (id == "cpp" && !isMut && fty.rfind("const ", 0) != 0) fty = "const " + fty;
            out += pad + fty + " " + name + " = " + val + ";\n";
        } else if (id == "bash") out += pad + name + "=" + val + "\n";
        else if (id == "lua") out += pad + "local " + name + " = " + val + "\n";
        else out += pad + name + (ty.empty() ? "" : ": " + ty) + " = " + val + "\n";
        return;
    }
    if (kind == "if") { emitIfNode(d, st, depth, out, err); return; }
    if (kind == "loop") { emitLoopNode(d, st, depth, out, err); return; }
    if (kind == "match") { emitMatchNode(d, st, depth, out, err); return; }
    if (kind == "try") { emitTryNode(d, st, depth, out, err); return; }
    err = "Unknown codegen statement kind: " + kind;
}

void emitFnImpl(const LanguageDialect& d, const CodegenValue& spec, int depth, std::string& out, std::string& err,
                bool isMethod, const std::string& ownerType = "") {
    std::string id = d.id;
    std::string pad = ind(d, depth);
    std::string name = formatIdent(d, spec.getStr("name", "run"));
    bool isStatic = spec.getBool("static", false);
    bool mutSelf = spec.getBool("mutSelf", false);
    std::string leadingSelf;
    if (isMethod && !isStatic) {
        if (id == "py") leadingSelf = "self";
        else if (id == "rust") leadingSelf = mutSelf ? "&mut self" : "&self";
    }
    std::string params = formatParams(d, spec.getArr("params"), leadingSelf);
    std::string ret = mapCodegenType(d, spec.getStr("ret", ""));
    bool isAsync = spec.getBool("async", false);
    bool isExport = spec.getBool("export", false);
    bool isArrow = spec.getBool("arrow", false);
    const auto* body = spec.getArr("body");

    if (const auto* anns = spec.getArr("annotations")) {
        for (const auto& a : *anns) {
            if (a.kind == CodegenValKind::STRING && !a.strVal.empty()) {
                out += pad + a.strVal + "\n";
            }
        }
    }
    std::string generics = spec.getStr("generics", "");
    if (!generics.empty() && id == "cpp") {
        out += pad + "template <" + generics + ">\n";
    }
    std::string fnGen = (!generics.empty() && (id == "ts" || id == "rust" || id == "java")) ? ("<" + generics + ">") :
                        (!generics.empty() && id == "go") ? ("[" + generics + "]") : "";

    if (id == "js" || id == "ts") {
        std::string exp = (!isMethod && isExport) ? "export " : "";
        std::string asy = isAsync ? "async " : "";
        std::string stKw = (isMethod && isStatic) ? "static " : "";
        std::string retAnn = (id == "ts" && !ret.empty()) ? (": " + ret) : "";
        if (isArrow) {
            out += pad + exp + "const " + name + " = " + asy + fnGen + "(" + params + ")" + retAnn + " => {\n";
        } else if (isMethod) {
            out += pad + stKw + asy + name + fnGen + "(" + params + ")" + retAnn + " {\n";
        } else {
            out += pad + exp + asy + "function " + name + fnGen + "(" + params + ")" + retAnn + " {\n";
        }
        emitBody(d, body, depth + 1, out, err);
        out += pad + (isArrow ? "};\n" : "}\n");
        return;
    }
    if (id == "php") {
        std::string vis = isMethod ? (spec.getStr("visibility", "public") + (isStatic ? " static " : " ")) : "";
        std::string retAnn = ret.empty() ? "" : (": " + ret);
        std::string openBrace = (isMethod || depth == 0) ? ("\n" + pad + "{\n") : " {\n";
        out += pad + vis + "function " + name + "(" + params + ")" + retAnn + openBrace;
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }
    if (id == "py") {
        if (isMethod && isStatic) out += pad + "@staticmethod\n";
        std::string asy = isAsync ? "async " : "";
        std::string retAnn = ret.empty() ? "" : (" -> " + ret);
        out += pad + asy + "def " + name + "(" + params + ")" + retAnn + ":\n";
        emitBody(d, body, depth + 1, out, err);
        return;
    }
    if (id == "go") {
        std::string retAnn = ret.empty() ? "" : (" " + ret);
        std::string recv;
        if (isMethod && !isStatic && !ownerType.empty()) {
            std::string rn = goReceiverName(ownerType);
            recv = "(" + rn + " *" + ownerType + ") ";
        }
        out += pad + "func " + recv + name + "(" + params + ")" + retAnn + " {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }
    if (id == "rust") {
        std::string pub = isExport ? "pub " : "";
        std::string asy = isAsync ? "async " : "";
        std::string retAnn = ret.empty() ? "" : (" -> " + ret);
        out += pad + pub + asy + "fn " + name + "(" + params + ")" + retAnn + " {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }
    if (id == "zig") {
        std::string pub = isExport ? "pub " : "";
        std::string r = ret.empty() ? "void" : ret;
        out += pad + pub + "fn " + name + "(" + params + ") " + r + " {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }
    if (id == "c" || id == "cpp") {
        std::string r = ret.empty() ? "void" : ret;
        out += pad + r + " " + name + "(" + params + ") {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }
    if (id == "java") {
        std::string vis = spec.getStr("visibility", "public");
        std::string r = ret.empty() ? "void" : ret;
        out += pad + vis + " " + r + " " + name + "(" + params + ") {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }
    if (id == "bash") {
        out += pad + name + "() {\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "}\n";
        return;
    }
    if (id == "lua") {
        std::string loc = isExport ? "" : "local ";
        out += pad + loc + "function " + name + "(" + params + ")\n";
        emitBody(d, body, depth + 1, out, err);
        out += pad + "end\n";
        return;
    }
    // nva
    std::string asy = isAsync ? "async " : "";
    std::string retAnn = ret.empty() ? "" : (": " + ret);
    out += pad + asy + "function " + name + "(" + params + ")" + retAnn + " {\n";
    emitBody(d, body, depth + 1, out, err);
    out += pad + "}\n";
}

void emitClassImpl(const LanguageDialect& d, const CodegenValue& spec, int depth, std::string& out, std::string& err) {
    std::string id = d.id;
    std::string pad = ind(d, depth);
    std::string name = spec.getStr("name", "Model");
    bool isExport = spec.getBool("export", true);
    const auto* fields = spec.getArr("fields");
    const auto* methods = spec.getArr("methods");

    if (const auto* anns = spec.getArr("annotations")) {
        for (const auto& a : *anns) {
            if (a.kind == CodegenValKind::STRING && !a.strVal.empty()) {
                out += pad + a.strVal + "\n";
            }
        }
    }
    std::string generics = spec.getStr("generics", "");
    std::string ext = spec.getStr("extends", "");
    std::string impls = spec.getStr("implements", "");
    if (!generics.empty() && id == "cpp") {
        out += pad + "template <" + generics + ">\n";
    }
    std::string clsGen = (!generics.empty() && (id == "ts" || id == "rust" || id == "java")) ? ("<" + generics + ">") :
                         (!generics.empty() && id == "go") ? ("[" + generics + "]") : "";

    if (id == "py") {
        std::string pyBase = ext.empty() ? "" : ("(" + ext + ")");
        out += pad + "class " + name + pyBase + ":\n";
        if (fields && !fields->empty()) {
            for (const auto& f : *fields) {
                std::string ft = mapCodegenType(d, f.getStr("type", "any"));
                out += pad + d.indent + formatIdent(d, f.getStr("name", "field")) + ": " + ft + "\n";
            }
            if (methods && !methods->empty()) out += "\n";
        }
        if (methods && !methods->empty()) {
            for (size_t i = 0; i < methods->size(); ++i) {
                if (i > 0) out += "\n";
                emitFnImpl(d, (*methods)[i], depth + 1, out, err, true, name);
                if (!err.empty()) return;
            }
        } else if (!fields || fields->empty()) {
            out += pad + d.indent + "pass\n";
        }
        return;
    }
    if (id == "go") {
        out += pad + "type " + name + " struct {\n";
        if (fields) {
            size_t maxLen = 0;
            for (const auto& f : *fields) {
                maxLen = std::max(maxLen, f.getStr("name", "Field").size());
            }
            for (const auto& f : *fields) {
                std::string fn = f.getStr("name", "Field");
                std::string align(maxLen > fn.size() ? (maxLen - fn.size()) : 0, ' ');
                out += pad + d.indent + fn + align + " " + mapCodegenType(d, f.getStr("type", "any")) + "\n";
            }
        }
        out += pad + "}\n";
        if (methods) {
            for (const auto& m : *methods) {
                out += "\n";
                emitFnImpl(d, m, depth, out, err, true, name);
                if (!err.empty()) return;
            }
        }
        return;
    }
    if (id == "rust") {
        out += pad + (isExport ? "pub " : "") + "struct " + name + " {\n";
        if (fields) {
            for (const auto& f : *fields) {
                out += pad + d.indent + "pub " + formatIdent(d, f.getStr("name", "field")) + ": " + mapCodegenType(d, f.getStr("type", "int")) + ",\n";
            }
        }
        out += pad + "}\n";
        if (methods && !methods->empty()) {
            out += "\n" + pad + "impl " + name + " {\n";
            for (size_t i = 0; i < methods->size(); ++i) {
                if (i > 0) out += "\n";
                emitFnImpl(d, (*methods)[i], depth + 1, out, err, true, name);
                if (!err.empty()) return;
            }
            out += pad + "}\n";
        }
        return;
    }
    if (id == "nva") {
        out += pad + "struct " + name + " {\n";
        if (fields) {
            for (size_t i = 0; i < fields->size(); ++i) {
                const auto& f = (*fields)[i];
                std::string comma = (i + 1 < fields->size()) ? "," : "";
                std::string ft = mapCodegenType(d, f.getStr("type", ""));
                out += pad + d.indent + f.getStr("name", "field") + (ft.empty() ? "" : ": " + ft) + comma + "\n";
            }
        }
        out += pad + "}\n";
        if (methods) {
            for (const auto& m : *methods) {
                out += "\n";
                emitFnImpl(d, m, depth, out, err, false);
                if (!err.empty()) return;
            }
        }
        return;
    }
    if (id == "c") {
        out += pad + "typedef struct {\n";
        if (fields) {
            for (const auto& f : *fields) {
                out += pad + d.indent + mapCodegenType(d, f.getStr("type", "int")) + " " + f.getStr("name", "field") + ";\n";
            }
        }
        out += pad + "} " + name + ";\n";
        return;
    }
    if (id == "zig") {
        out += pad + "pub const " + name + " = struct {\n";
        if (fields) {
            for (const auto& f : *fields) {
                out += pad + d.indent + f.getStr("name", "field") + ": " + mapCodegenType(d, f.getStr("type", "int")) + ",\n";
            }
        }
        if (methods) {
            for (const auto& m : *methods) {
                out += "\n";
                emitFnImpl(d, m, depth + 1, out, err, true);
                if (!err.empty()) return;
            }
        }
        out += pad + "};\n";
        return;
    }
    if (id == "lua") {
        out += pad + "local " + name + " = {}\n" + pad + name + ".__index = " + name + "\n";
        if (methods) {
            for (const auto& m : *methods) {
                out += "\n";
                emitFnImpl(d, m, depth, out, err, false);
                if (!err.empty()) return;
            }
        }
        return;
    }
    if (id == "bash") {
        out += pad + "# section: " + name + "\n";
        if (methods) {
            for (const auto& m : *methods) {
                emitFnImpl(d, m, depth, out, err, false);
                if (!err.empty()) return;
            }
        }
        return;
    }
    // js, ts, php, cpp, java
    std::string prefix;
    if ((id == "js" || id == "ts") && isExport) prefix = "export ";
    else if (id == "java") prefix = "public ";
    std::string inherit;
    if (id == "cpp") {
        if (!ext.empty()) inherit = " : public " + ext;
    } else {
        if (!ext.empty()) inherit += " extends " + ext;
        if (!impls.empty()) inherit += " implements " + impls;
    }
    std::string classOpen = (id == "php") ? ("\n" + pad + "{\n") : " {\n";
    out += pad + prefix + "class " + name + clsGen + inherit + classOpen;
    if (id == "cpp") out += pad + "public:\n";
    if (fields) {
        for (const auto& f : *fields) {
            std::string fn = f.getStr("name", "field");
            std::string ft = mapCodegenType(d, f.getStr("type", "any"));
            std::string vis = f.getStr("visibility", "public");
            bool isReadonly = f.getBool("readonly", false);
            std::string ro = isReadonly ? "readonly " : "";
            if (id == "php") out += pad + d.indent + vis + " " + ro + (ft.empty() ? "" : (ft + " ")) + "$" + fn + ";\n";
            else if (id == "ts") out += pad + d.indent + (vis != "public" ? (vis + " ") : "") + ro + fn + ": " + ft + ";\n";
            else if (id == "js") out += pad + d.indent + (vis == "private" ? "#" : "") + fn + ";\n";
            else if (id == "cpp") out += pad + d.indent + (isReadonly ? "const " : "") + ft + " " + fn + ";\n";
            else if (id == "java") out += pad + d.indent + vis + (isReadonly ? " final " : " ") + ft + " " + fn + ";\n";
        }
    }
    if (methods && !methods->empty()) {
        out += "\n";
        for (size_t i = 0; i < methods->size(); ++i) {
            if (i > 0) out += "\n";
            emitFnImpl(d, (*methods)[i], depth + 1, out, err, true);
            if (!err.empty()) return;
        }
    }
    out += pad + "}" + ((id == "cpp") ? ";" : "") + "\n";
}

} // namespace

std::string codegenHtml(const CodegenValue& node, std::string& error) {
    error.clear();
    std::string out;
    emitHtmlNode(node, 0, out, error);
    return error.empty() ? out : "";
}

std::string codegenFn(const std::string& lang, const CodegenValue& spec, std::string& error) {
    error.clear();
    const LanguageDialect* d = findCodegenDialect(lang);
    if (!d) { error = "Unknown codegen language: " + lang; return ""; }
    if (std::string(d->id) == "html") { return codegenHtml(spec, error); }
    std::string out;
    emitFnImpl(*d, spec, 0, out, error, false);
    return error.empty() ? out : "";
}

std::string codegenClass(const std::string& lang, const CodegenValue& spec, std::string& error) {
    error.clear();
    const LanguageDialect* d = findCodegenDialect(lang);
    if (!d) { error = "Unknown codegen language: " + lang; return ""; }
    if (std::string(d->id) == "html") { return codegenHtml(spec, error); }
    std::string out;
    emitClassImpl(*d, spec, 0, out, error);
    return error.empty() ? out : "";
}

std::string codegenIfElse(const std::string& lang, const CodegenValue& spec, std::string& error) {
    error.clear();
    const LanguageDialect* d = findCodegenDialect(lang);
    if (!d) { error = "Unknown codegen language: " + lang; return ""; }
    std::string out;
    emitIfNode(*d, spec, 0, out, error);
    return error.empty() ? out : "";
}

std::string codegenMatch(const std::string& lang, const CodegenValue& spec, std::string& error) {
    error.clear();
    const LanguageDialect* d = findCodegenDialect(lang);
    if (!d) { error = "Unknown codegen language: " + lang; return ""; }
    std::string out;
    emitMatchNode(*d, spec, 0, out, error);
    return error.empty() ? out : "";
}

std::string codegenLoop(const std::string& lang, const CodegenValue& spec, std::string& error) {
    error.clear();
    const LanguageDialect* d = findCodegenDialect(lang);
    if (!d) { error = "Unknown codegen language: " + lang; return ""; }
    std::string out;
    emitLoopNode(*d, spec, 0, out, error);
    return error.empty() ? out : "";
}

std::string codegenTryCatch(const std::string& lang, const CodegenValue& spec, std::string& error) {
    error.clear();
    const LanguageDialect* d = findCodegenDialect(lang);
    if (!d) { error = "Unknown codegen language: " + lang; return ""; }
    std::string out;
    emitTryNode(*d, spec, 0, out, error);
    return error.empty() ? out : "";
}

std::string codegenModule(const std::string& lang, const CodegenValue& spec, std::string& error) {
    error.clear();
    const LanguageDialect* d = findCodegenDialect(lang);
    if (!d) { error = "Unknown codegen language: " + lang; return ""; }
    std::string id = d->id;
    if (id == "html") {
        std::string out = "<!DOCTYPE html>\n";
        out += codegenHtml(spec, error);
        return error.empty() ? out : "";
    }
    if (id == "css") return codegenCss(spec, error);
    if (id == "blade") return codegenBladeModule(spec, error);
    if (id == "jsx") return codegenReactModule(false, spec, error);
    if (id == "tsx") return codegenReactModule(true, spec, error);
    if (id == "vue") return codegenVueModule(spec, error);
    if (id == "svelte") return codegenSvelteModule(spec, error);
    std::string out;
    if (id == "php") {
        out += "<?php\n\ndeclare(strict_types=1);\n\n";
        std::string ns = spec.getStr("namespace", "");
        if (!ns.empty()) out += "namespace " + ns + ";\n\n";
    } else if (id == "bash") {
        out += "#!/usr/bin/env bash\nset -euo pipefail\n\n";
    } else if (id == "go") {
        out += "package " + spec.getStr("package", "main") + "\n\n";
    }

    if (const auto* imps = spec.getArr("imports")) {
        for (const auto& im : *imps) {
            std::string s = (im.kind == CodegenValKind::STRING) ? im.strVal : im.getStr("from", "");
            if (!s.empty()) out += s + "\n";
        }
        if (!imps->empty()) out += "\n";
    }
    std::string bodyOut;
    std::string topSep = (id == "py") ? "\n\n" : "\n";
    if (const auto* classes = spec.getArr("classes")) {
        for (const auto& c : *classes) {
            emitClassImpl(*d, c, 0, bodyOut, error);
            if (!error.empty()) return "";
            bodyOut += topSep;
        }
    }
    if (const auto* fns = spec.getArr("functions")) {
        for (const auto& f : *fns) {
            emitFnImpl(*d, f, 0, bodyOut, error, false);
            if (!error.empty()) return "";
            bodyOut += topSep;
        }
    }
    if (const auto* body = spec.getArr("body")) {
        emitBody(*d, body, 0, bodyOut, error);
        if (!error.empty()) return "";
    }

    // Auto-inject minimal standard headers for C and C++26 when referenced
    if (id == "cpp" || id == "c") {
        std::vector<std::string> autoIncs;
        auto addInc = [&](const char* inc) {
            if (out.find(inc) == std::string::npos) autoIncs.emplace_back(inc);
        };
        if (bodyOut.find("int64_t") != std::string::npos) {
            addInc(id == "cpp" ? "#include <cstdint>" : "#include <stdint.h>");
        }
        if (bodyOut.find("size_t") != std::string::npos) {
            addInc(id == "cpp" ? "#include <cstddef>" : "#include <stddef.h>");
        }
        if (id == "cpp" && bodyOut.find("std::string") != std::string::npos) {
            addInc("#include <string>");
        }
        if (id == "cpp" && bodyOut.find("std::exception") != std::string::npos) {
            addInc("#include <exception>");
        }
        if (id == "cpp" && bodyOut.find("std::vector") != std::string::npos) {
            addInc("#include <vector>");
        }
        if (!autoIncs.empty()) {
            std::sort(autoIncs.begin(), autoIncs.end());
            for (const auto& inc : autoIncs) out += inc + "\n";
            out += "\n";
        }
    }

    out += bodyOut;
    return ensureSingleTrailingNewline(out);
}

} // namespace stdlib
} // namespace nevaarize
