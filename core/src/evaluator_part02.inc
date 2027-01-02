Value Evaluator::evalMemberCall(const AST& ast, const ASTNode& node, const ASTNode& callee,
                                const std::shared_ptr<Environment>& env, bool& handled) {
    handled = true;
    if (callee.left == INVALID_NODE) {
        handled = false;
        return Value::nil();
    }
    Value target = evaluateExpression(ast, callee.left, env);
    std::vector<Value> args = evaluateArgs(ast, node, env);
    return evalCoreMemberCall(callee.name, target, args);
}

static uint64_t& evaluatorRngState() {
    static thread_local uint64_t state = 0x9E3779B97F4A7C15ULL;
    return state;
}

static uint64_t evaluatorRngNext() {
    uint64_t& state = evaluatorRngState();
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    return state * 2685821657736338717ULL;
}

static int evaluatorDecodeUtf8(const unsigned char* data, size_t len, size_t pos, uint32_t& cp) {
    if (pos >= len) return 0;
    unsigned char c = data[pos];
    if (c <= 0x7F) { cp = c; return 1; }
    if (c >= 0xC2 && c <= 0xDF) {
        if (pos + 1 >= len || (data[pos + 1] & 0xC0) != 0x80) return -1;
        cp = ((c & 0x1F) << 6) | (data[pos + 1] & 0x3F);
        return 2;
    }
    if (c >= 0xE0 && c <= 0xEF) {
        if (pos + 2 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80) return -1;
        if (c == 0xE0 && c1 < 0xA0) return -1;
        if (c == 0xED && c1 >= 0xA0) return -1;
        cp = ((c & 0x0F) << 12) | ((c1 & 0x3F) << 6) | (c2 & 0x3F);
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (pos + 3 >= len) return -1;
        unsigned char c1 = data[pos + 1], c2 = data[pos + 2], c3 = data[pos + 3];
        if ((c1 & 0xC0) != 0x80 || (c2 & 0xC0) != 0x80 || (c3 & 0xC0) != 0x80) return -1;
        if (c == 0xF0 && c1 < 0x90) return -1;
        if (c == 0xF4 && c1 >= 0x90) return -1;
        cp = ((c & 0x07) << 18) | ((c1 & 0x3F) << 12) | ((c2 & 0x3F) << 6) | (c3 & 0x3F);
        return 4;
    }
    return -1;
}

static std::string evaluatorLower(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
                   [](unsigned char c) { return static_cast<char>(nevaarize::ascii::toLower(c)); });
    return name;
}

static std::string evaluatorJsonEscape(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(hex[(c >> 4) & 0xF]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

static void evaluatorAppendJson(std::string& out, const Value& val, int depth, bool compact = false) {
    size_t limit = maxJsonDepthLimit();
    if (limit != 0 && static_cast<size_t>(depth) > limit) { out += "null"; return; }
    if (val.isNil()) { out += "null"; return; }
    if (val.isBool()) { out += val.boolVal ? "true" : "false"; return; }
    if (val.isInt()) { out += nevaarize::formatDecimal(val.intVal); return; }
    if (val.isFloat()) {
        if (!std::isfinite(val.floatVal)) { out += "null"; return; }
        std::string number = nevaarize::stdio_io::formatDoublePrecision(val.floatVal, 17);
        if (number.find('.') == std::string::npos && number.find('e') == std::string::npos &&
            number.find('E') == std::string::npos) {
            number += ".0";
        }
        out += number;
        return;
    }
    if (val.isString()) { out += evaluatorJsonEscape(val.stringVal ? *val.stringVal : ""); return; }
    if (val.isArray()) {
        out.push_back('[');
        if (val.arrayVal) {
            for (size_t i = 0; i < val.arrayVal->size(); ++i) {
                if (i > 0) out += compact ? "," : ", ";
                evaluatorAppendJson(out, (*val.arrayVal)[i], depth + 1, compact);
            }
        }
        out.push_back(']');
        return;
    }
    if (val.isMap()) {
        out.push_back('{');
        if (val.mapVal) {
            std::vector<std::pair<std::string, const Value*>> fields;
            fields.reserve(val.mapVal->entries.size());
            for (const auto& [k, v] : val.mapVal->entries) {
                std::string key = (k.isString() && k.stringVal) ? *k.stringVal : evaluatorStringifyScalar(k);
                fields.emplace_back(std::move(key), &v);
            }
            std::sort(fields.begin(), fields.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (size_t i = 0; i < fields.size(); ++i) {
                if (i > 0) out += compact ? "," : ", ";
                out += evaluatorJsonEscape(fields[i].first);
                out += compact ? ":" : ": ";
                evaluatorAppendJson(out, *fields[i].second, depth + 1, compact);
            }
        }
        out.push_back('}');
        return;
    }
    out += "null";
}

static std::string evaluatorJsonStringify(const Value& value, bool compact = false) {
    std::string out;
    evaluatorAppendJson(out, value, 0, compact);
    return out;
}

static std::shared_ptr<MapInstance> makeValueMap() {
    return std::make_shared<MapInstance>();
}

static Value valueStringArray(const std::vector<std::string>& items) {
    std::vector<Value> values;
    values.reserve(items.size());
    for (const auto& item : items) values.push_back(Value::fromString(item));
    return Value::fromArray(std::move(values));
}

Value Evaluator::evalStdlibCall(const AST& ast, const ASTNode& node, const std::string& moduleName,
                                const std::string& method, const std::shared_ptr<Environment>& env) {
    std::vector<Value> args = evaluateArgs(ast, node, env);
    auto argString = [&](size_t index) -> std::string {
        if (index >= args.size() || args[index].isNil()) return "";
        if (args[index].isString() && args[index].stringVal) return *args[index].stringVal;
        return evaluatorStringifyScalar(args[index]);
    };
    auto argInt = [&](size_t index, int64_t fallback = 0) -> int64_t {
        if (index >= args.size()) return fallback;
        return args[index].intVal;
    };
    std::string lowerMethod = evaluatorLower(method);

    if (moduleName == "edit") {
        auto editToValue = [](const nevaarize::stdlib::EditResult& r) -> Value {
            auto map = makeValueMap();
            map->entries[Value::fromString("ok")] = Value::fromBool(r.ok);
            map->entries[Value::fromString("changed")] = Value::fromBool(r.changed);
            map->entries[Value::fromString("count")] = Value::fromInt(r.count);
            map->entries[Value::fromString("diff")] = Value::fromString(r.diff);
            map->entries[Value::fromString("error")] = Value::fromString(r.error);
            return Value::fromMap(std::move(map));
        };
        auto matchesToValue = [](const std::vector<nevaarize::stdlib::EditLineMatch>& matches) -> Value {
            std::vector<Value> arr;
            arr.reserve(matches.size());
            for (const auto& m : matches) {
                auto map = makeValueMap();
                map->entries[Value::fromString("line")] = Value::fromInt(m.line);
                map->entries[Value::fromString("text")] = Value::fromString(m.text);
                arr.push_back(Value::fromMap(std::move(map)));
            }
            return Value::fromArray(std::move(arr));
        };
        auto arrayToStrings = [&](size_t idx) -> std::vector<std::string> {
            std::vector<std::string> out;
            if (idx >= args.size() || !args[idx].isArray() || !args[idx].arrayVal) return out;
            const auto& arr = *args[idx].arrayVal;
            out.reserve(arr.size());
            for (const auto& v : arr) out.push_back(v.isString() && v.stringVal ? *v.stringVal : "");
            return out;
        };
        if (lowerMethod == "replaceexact") return editToValue(nevaarize::stdlib::editReplaceExact(argString(0), argString(1), argString(2)));
        if (lowerMethod == "replaceunique") return editToValue(nevaarize::stdlib::editReplaceUnique(argString(0), argString(1), argString(2)));
        if (lowerMethod == "replacefirst") return editToValue(nevaarize::stdlib::editReplaceFirst(argString(0), argString(1), argString(2)));
        if (lowerMethod == "replacelast") return editToValue(nevaarize::stdlib::editReplaceLast(argString(0), argString(1), argString(2)));
        if (lowerMethod == "replacenth") return editToValue(nevaarize::stdlib::editReplaceNth(argString(0), argString(1), argString(2), argInt(3)));
        if (lowerMethod == "replaceinrange") return editToValue(nevaarize::stdlib::editReplaceInRange(argString(0), argInt(1), argInt(2), argString(3), argString(4)));
        if (lowerMethod == "replacebatch") return editToValue(nevaarize::stdlib::editReplaceBatch(argString(0), arrayToStrings(1), arrayToStrings(2)));
        if (lowerMethod == "previewreplace") return editToValue(nevaarize::stdlib::editPreviewReplace(argString(0), argString(1), argString(2)));
        if (lowerMethod == "replaceregex") return editToValue(nevaarize::stdlib::editReplaceRegex(argString(0), argString(1), argString(2)));
        if (lowerMethod == "replacerange") return editToValue(nevaarize::stdlib::editReplaceRange(argString(0), argInt(1), argInt(2), argString(3)));
        if (lowerMethod == "insertlines") return editToValue(nevaarize::stdlib::editInsertLines(argString(0), argInt(1), argString(2)));
        if (lowerMethod == "deleterange") return editToValue(nevaarize::stdlib::editDeleteRange(argString(0), argInt(1), argInt(2)));
        if (lowerMethod == "countlines") return Value::fromInt(nevaarize::stdlib::editCountLines(argString(0)));
        if (lowerMethod == "findlines") return matchesToValue(nevaarize::stdlib::editFindLines(argString(0), argString(1)));
        if (lowerMethod == "findregexlines") return matchesToValue(nevaarize::stdlib::editFindRegexLines(argString(0), argString(1)));
        if (lowerMethod == "readlines") return Value::fromString(nevaarize::stdlib::editReadLines(argString(0), argInt(1), argInt(2)));
        if (lowerMethod == "difftext") return Value::fromString(nevaarize::stdlib::editDiffText(argString(0), argString(1), argString(2)));
        if (lowerMethod == "difffile") return Value::fromString(nevaarize::stdlib::editDiffFile(argString(0), argString(1)));
        throw RuntimeError("Unknown edit method: " + method);
    }

    if (moduleName == "codegen") {
        using nevaarize::stdlib::CodegenTreeResult;
        using nevaarize::stdlib::CodegenValKind;
        using nevaarize::stdlib::CodegenValue;
        std::function<CodegenValue(const Value&, int)> valToCg = [&](const Value& v, int depth) -> CodegenValue {
            if (depth > 512) return CodegenValue::makeNil();
            if (v.type == ValueType::BOOL) return CodegenValue::makeBool(v.boolVal);
            if (v.type == ValueType::INT) return CodegenValue::makeInt(v.intVal);
            if (v.type == ValueType::STRING && v.stringVal) return CodegenValue::makeStr(*v.stringVal);
            if (v.type == ValueType::ARRAY && v.arrayVal) {
                std::vector<CodegenValue> arr;
                arr.reserve(v.arrayVal->size());
                for (const auto& item : *v.arrayVal) arr.push_back(valToCg(item, depth + 1));
                return CodegenValue::makeArr(std::move(arr));
            }
            if (v.type == ValueType::MAP && v.mapVal) {
                std::map<std::string, CodegenValue> mp;
                for (const auto& kv : v.mapVal->entries) {
                    std::string key;
                    if (kv.first.type == ValueType::STRING && kv.first.stringVal) key = *kv.first.stringVal;
                    else if (kv.first.type == ValueType::INT) key = std::to_string(kv.first.intVal);
                    else continue;
                    mp[std::move(key)] = valToCg(kv.second, depth + 1);
                }
                return CodegenValue::makeMap(std::move(mp));
            }
            return CodegenValue::makeNil();
        };
        auto vecToArr = [](const std::vector<std::string>& items) -> Value {
            std::vector<Value> arr;
            arr.reserve(items.size());
            for (const auto& s : items) arr.push_back(Value::fromString(s));
            return Value::fromArray(std::move(arr));
        };
        auto emitOrThrow = [](const std::string& out, const std::string& err) -> Value {
            if (!err.empty()) throw RuntimeError(err);
            return Value::fromString(out);
        };
        auto cgArg = [&](size_t idx) -> CodegenValue {
            return (idx < args.size()) ? valToCg(args[idx], 0) : CodegenValue::makeMap({});
        };
        if (lowerMethod == "languages") return vecToArr(nevaarize::stdlib::codegenLanguages());
        if (lowerMethod == "haslanguage") return Value::fromInt(nevaarize::stdlib::codegenHasLanguage(argString(0)));
        if (lowerMethod == "presets") return vecToArr(nevaarize::stdlib::codegenPresets());
        if (lowerMethod == "module") { std::string e; auto s = nevaarize::stdlib::codegenModule(argString(0), cgArg(1), e); return emitOrThrow(s, e); }
        if (lowerMethod == "class") { std::string e; auto s = nevaarize::stdlib::codegenClass(argString(0), cgArg(1), e); return emitOrThrow(s, e); }
        if (lowerMethod == "fn") { std::string e; auto s = nevaarize::stdlib::codegenFn(argString(0), cgArg(1), e); return emitOrThrow(s, e); }
        if (lowerMethod == "ifelse") { std::string e; auto s = nevaarize::stdlib::codegenIfElse(argString(0), cgArg(1), e); return emitOrThrow(s, e); }
        if (lowerMethod == "match") { std::string e; auto s = nevaarize::stdlib::codegenMatch(argString(0), cgArg(1), e); return emitOrThrow(s, e); }
        if (lowerMethod == "loop") { std::string e; auto s = nevaarize::stdlib::codegenLoop(argString(0), cgArg(1), e); return emitOrThrow(s, e); }
        if (lowerMethod == "trycatch") { std::string e; auto s = nevaarize::stdlib::codegenTryCatch(argString(0), cgArg(1), e); return emitOrThrow(s, e); }
        if (lowerMethod == "html") { std::string e; auto s = nevaarize::stdlib::codegenHtml(cgArg(0), e); return emitOrThrow(s, e); }
        if (lowerMethod == "css") { std::string e; auto s = nevaarize::stdlib::codegenCss(cgArg(0), e); return emitOrThrow(s, e); }
        if (lowerMethod == "project") {
            std::string e;
            CodegenValue manifest;
            if (!nevaarize::stdlib::codegenProject(argString(0), cgArg(1), manifest, e)) throw RuntimeError(e);
            auto map = makeValueMap();
            for (const auto& kv : manifest.mapVal) {
                if (kv.second.kind == CodegenValKind::STRING) {
                    map->entries[Value::fromString(kv.first)] = Value::fromString(kv.second.strVal);
                }
            }
            return Value::fromMap(std::move(map));
        }
        if (lowerMethod == "tree") {
            CodegenTreeResult r = nevaarize::stdlib::codegenTree(argString(0), cgArg(1), cgArg(2));
            auto map = makeValueMap();
            map->entries[Value::fromString("ok")] = Value::fromBool(r.ok);
            map->entries[Value::fromString("dryRun")] = Value::fromBool(r.dryRun);
            map->entries[Value::fromString("dirs")] = vecToArr(r.dirs);
            map->entries[Value::fromString("created")] = vecToArr(r.created);
            map->entries[Value::fromString("skipped")] = vecToArr(r.skipped);
            map->entries[Value::fromString("error")] = Value::fromString(r.error);
            return Value::fromMap(std::move(map));
        }
        auto lcToValue = [&](const nevaarize::stdlib::CodegenLifecycleResult& r) -> Value {
            auto map = makeValueMap();
            map->entries[Value::fromString("ok")] = Value::fromBool(r.ok);
            map->entries[Value::fromString("dryRun")] = Value::fromBool(r.dryRun);
            map->entries[Value::fromString("expiresAtMs")] = Value::fromInt(r.expiresAtMs);
            map->entries[Value::fromString("ttlMs")] = Value::fromInt(r.ttlMs);
            map->entries[Value::fromString("created")] = vecToArr(r.created);
            map->entries[Value::fromString("removed")] = vecToArr(r.removed);
            map->entries[Value::fromString("skipped")] = vecToArr(r.skipped);
            map->entries[Value::fromString("kept")] = vecToArr(r.kept);
            map->entries[Value::fromString("error")] = Value::fromString(r.error);
            return Value::fromMap(std::move(map));
        };
        if (lowerMethod == "remove") return lcToValue(nevaarize::stdlib::codegenRemove(argString(0), cgArg(1), cgArg(2)));
        if (lowerMethod == "ephemeral") return lcToValue(nevaarize::stdlib::codegenEphemeral(argString(0), cgArg(1), argInt(2), cgArg(3)));
        if (lowerMethod == "sweep") return lcToValue(nevaarize::stdlib::codegenSweep(argString(0), cgArg(1), cgArg(2)));
        if (lowerMethod == "plan") {
            nevaarize::stdlib::CodegenPlanResult r = nevaarize::stdlib::codegenPlan(argString(0), cgArg(1), cgArg(2));
            auto map = makeValueMap();
            map->entries[Value::fromString("ok")] = Value::fromBool(r.ok);
            map->entries[Value::fromString("creates")] = vecToArr(r.creates);
            map->entries[Value::fromString("updates")] = vecToArr(r.updates);
            map->entries[Value::fromString("skips")] = vecToArr(r.skips);
            map->entries[Value::fromString("unchanged")] = vecToArr(r.unchanged);
            auto dmap = makeValueMap();
            for (const auto& kv : r.diffs) dmap->entries[Value::fromString(kv.first)] = Value::fromString(kv.second);
            map->entries[Value::fromString("diffs")] = Value::fromMap(std::move(dmap));
            map->entries[Value::fromString("error")] = Value::fromString(r.error);
            return Value::fromMap(std::move(map));
        }
        if (lowerMethod == "rollback") return lcToValue(nevaarize::stdlib::codegenRollback(argString(0), cgArg(1), cgArg(2)));
        if (lowerMethod == "inject") {
            nevaarize::stdlib::CodegenInjectResult r = nevaarize::stdlib::codegenInject(argString(0), cgArg(1), cgArg(2));
            auto map = makeValueMap();
            map->entries[Value::fromString("ok")] = Value::fromBool(r.ok);
            map->entries[Value::fromString("changed")] = Value::fromBool(r.changed);
            map->entries[Value::fromString("dryRun")] = Value::fromBool(r.dryRun);
            map->entries[Value::fromString("diff")] = Value::fromString(r.diff);
            map->entries[Value::fromString("error")] = Value::fromString(r.error);
            return Value::fromMap(std::move(map));
        }
        if (lowerMethod == "crud") {
            std::string e;
            CodegenValue manifest;
            if (!nevaarize::stdlib::codegenCrud(argString(0), argString(1), argString(2), cgArg(3), manifest, e)) {
                throw RuntimeError(e);
            }
            auto map = makeValueMap();
            for (const auto& kv : manifest.mapVal) {
                if (kv.second.kind == CodegenValKind::STRING) {
                    map->entries[Value::fromString(kv.first)] = Value::fromString(kv.second.strVal);
                }
            }
            return Value::fromMap(std::move(map));
        }
        throw RuntimeError("Unknown codegen method: " + method);
    }

    if (moduleName == "regex") {
        std::string pattern = argString(0);
        std::string subject = argString(1);
        auto result = nevaarize::stdlib::regexFullMatch(pattern, subject);
        if (lowerMethod == "isvalid") {
            std::string error;
            return Value::fromInt(nevaarize::stdlib::regexValidatePattern(pattern, error) ? 1 : 0);
        }
        if (lowerMethod == "ismatch") {
            auto search = nevaarize::stdlib::regexSearch(pattern, subject);
            if (!search.ok) throw RuntimeError(search.error);
            return Value::fromInt(search.matched ? 1 : 0);
        }
        if (lowerMethod == "fullmatch") {
            if (!result.ok) throw RuntimeError(result.error);
            return Value::fromInt(result.matched ? 1 : 0);
        }
        if (lowerMethod == "find") {
            auto search = nevaarize::stdlib::regexSearch(pattern, subject);
            if (!search.ok) throw RuntimeError(search.error);
            if (!search.matched) return Value::fromString("");
            return Value::fromString(subject.substr(search.start, search.end - search.start));
        }
        if (lowerMethod == "replaceall") {
            std::string output;
            std::string error;
            if (!nevaarize::stdlib::regexReplaceAll(pattern, subject, argString(2), output, error)) {
                throw RuntimeError(error);
            }
            return Value::fromString(std::move(output));
        }
        throw RuntimeError("Unknown regex method: " + method);
    }

    if (moduleName == "string") {
        if (lowerMethod == "format") {
            std::vector<std::string> items;
            if (args.size() > 1 && args[1].isArray() && args[1].arrayVal) {
                for (const auto& item : *args[1].arrayVal) {
                    if (item.isString() && item.stringVal) items.push_back(*item.stringVal);
                    else if (item.isInt()) items.push_back(std::to_string(item.intVal));
                    else if (item.isFloat()) items.push_back(std::to_string(item.floatVal));
                    else if (item.isBool()) items.push_back(item.boolVal ? "true" : "false");
                    else if (item.isNil()) items.push_back("nil");
                    else items.push_back("");
                }
            }
            return Value::fromString(nevaarize::stdlib::formatString(argString(0), items));
        }
        if (lowerMethod == "template") {
            std::unordered_map<std::string, std::string> values;
            if (args.size() > 1 && args[1].isMap() && args[1].mapVal) {
                for (const auto& [k, v] : args[1].mapVal->entries) {
                    if (!k.isString() || !k.stringVal) continue;
                    if (v.isString() && v.stringVal) values[*k.stringVal] = *v.stringVal;
                    else if (v.isInt()) values[*k.stringVal] = std::to_string(v.intVal);
                    else if (v.isFloat()) values[*k.stringVal] = std::to_string(v.floatVal);
                    else if (v.isBool()) values[*k.stringVal] = v.boolVal ? "true" : "false";
                    else if (v.isNil()) values[*k.stringVal] = "nil";
                }
            }
            return Value::fromString(nevaarize::stdlib::renderTemplateString(argString(0), values));
        }
        if (lowerMethod == "codepointcount") {
            std::string text = argString(0);
            const unsigned char* bytes = reinterpret_cast<const unsigned char*>(text.data());
            int64_t count = 0;
            size_t pos = 0;
            while (pos < text.size()) {
                uint32_t cp = 0;
                int step = evaluatorDecodeUtf8(bytes, text.size(), pos, cp);
                pos += step > 0 ? static_cast<size_t>(step) : 1;
                ++count;
            }
            return Value::fromInt(count);
        }
        if (lowerMethod == "codepointat") {
            std::string text = argString(0);
            int64_t offset = argInt(1);
            if (offset < 0 || static_cast<size_t>(offset) >= text.size()) return Value::fromInt(-1);
            uint32_t cp = 0;
            int step = evaluatorDecodeUtf8(reinterpret_cast<const unsigned char*>(text.data()),
                                           text.size(), static_cast<size_t>(offset), cp);
            return Value::fromInt(step > 0 ? static_cast<int64_t>(cp) : -1);
        }
        if (lowerMethod == "fromcodepoint") {
            int64_t codepoint = argInt(0);
            if (codepoint < 0 || codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF)) {
                throw RuntimeError("Invalid Unicode code point");
            }
            uint32_t cp = static_cast<uint32_t>(codepoint);
            std::string out;
            if (cp <= 0x7F) {
                out.push_back(static_cast<char>(cp));
            } else if (cp <= 0x7FF) {
                out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else if (cp <= 0xFFFF) {
                out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
            }
            return Value::fromString(std::move(out));
        }
        if (lowerMethod == "viewroot") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().root(argString(0)));
        if (lowerMethod == "viewslice") {
            return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().slice(argInt(0), argInt(1), argInt(2)));
        }
        if (lowerMethod == "viewlength") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().length(argInt(0)));
        if (lowerMethod == "viewbyteat") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().byteAt(argInt(0), argInt(1)));
        if (lowerMethod == "viewtostring") {
            std::string out;
            if (!nevaarize::stdlib::TextViewManager::instance().materialize(argInt(0), out)) return Value::fromString("");
            return Value::fromString(std::move(out));
        }
        if (lowerMethod == "viewfree") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().release(argInt(0)));
        if (lowerMethod == "viewactivecount") return Value::fromInt(nevaarize::stdlib::TextViewManager::instance().activeCount());
        if (lowerMethod == "join") {
            if (args.empty()) return Value::fromString("");
            std::vector<Value> joinArgs;
            if (args.size() > 1) joinArgs.push_back(args[1]);
            return evalCoreMemberCall("join", args[0], joinArgs);
        }
        if (args.empty()) throw RuntimeError("Missing string argument for std.string." + method);
        std::vector<Value> rest(args.begin() + 1, args.end());
        return evalCoreMemberCall(method, args[0], rest);
    }

    if (moduleName == "math") {
        if (lowerMethod == "seed") {
            uint64_t state = static_cast<uint64_t>(argInt(0));
            evaluatorRngState() = state == 0 ? 0x9E3779B97F4A7C15ULL : state;
            return Value::fromInt(0);
        }
        if (lowerMethod == "random") {
            double value = static_cast<double>(evaluatorRngNext() >> 11) * (1.0 / 9007199254740992.0);
            return Value::fromFloat(value);
        }
        if (lowerMethod == "randomint") {
            int64_t minVal = 0;
            int64_t maxVal = 100;
            if (args.size() >= 2) {
                if (!args[0].isNumericLike() || !args[1].isNumericLike()) {
                    throw RuntimeError("Math function RandomInt requires numeric arguments");
                }
                minVal = args[0].intVal;
                maxVal = args[1].intVal;
            } else if (args.size() == 1) {
                if (!args[0].isNumericLike()) {
                    throw RuntimeError("Math function RandomInt requires numeric arguments");
                }
                maxVal = args[0].intVal;
            }
            if (minVal > maxVal) std::swap(minVal, maxVal);
            uint64_t span = static_cast<uint64_t>(maxVal) - static_cast<uint64_t>(minVal) + 1ULL;
            uint64_t r = evaluatorRngNext();
            if (span == 0) return Value::fromInt(static_cast<int64_t>(r));
            return Value::fromInt(static_cast<int64_t>(static_cast<uint64_t>(minVal) + (r % span)));
        }
    }

    if (moduleName == "json") {
        if (lowerMethod == "parsejson") return nevaarize::stdlib::parseJSONFile(argString(0), "");
        if (lowerMethod == "parsejsonstring") return nevaarize::stdlib::parseJSONString(argString(0));
        if (lowerMethod == "isvalid") {
            nevaarize::stdlib::parseJSONString(argString(0));
            return Value::fromInt(nevaarize::stdlib::lastJSONError().empty() ? 1 : 0);
        }
        if (lowerMethod == "lasterror") return Value::fromString(nevaarize::stdlib::lastJSONError());
        if (lowerMethod == "pointerget") {
            if (args.size() < 2 || !args[1].isString() || !args[1].stringVal) {
                nevaarize::stdlib::clearJSONError();
                nevaarize::stdlib::setJSONError(0, "JSON pointer must be a string");
                return Value::nil();
            }
            try {
                return nevaarize::stdlib::jsonPointerGet(
                    args.size() > 0 ? args[0] : Value::nil(), *args[1].stringVal);
            } catch (const std::exception& e) {
                throw RuntimeError(e.what());
            }
        }
        if (lowerMethod == "mergepatch") {
            try {
                return nevaarize::stdlib::jsonMergePatch(
                    args.size() > 0 ? args[0] : Value::nil(),
                    args.size() > 1 ? args[1] : Value::nil());
            } catch (const std::exception& e) {
                throw RuntimeError(e.what());
            }
        }
        if (lowerMethod == "stringify") {
            if (args.empty() || args[0].isNil()) return Value::fromString("null");
            return Value::fromString(evaluatorJsonStringify(args[0], false));
        }
        if (lowerMethod == "stringifycompact") {
            if (args.empty() || args[0].isNil()) return Value::fromString("null");
            return Value::fromString(evaluatorJsonStringify(args[0], true));
        }
        if (lowerMethod == "streamcreate") return Value::fromInt(nevaarize::stdlib::jsonStreamCreate());
        if (lowerMethod == "streamfree") return Value::fromInt(nevaarize::stdlib::jsonStreamFree(argInt(0)));
        if (lowerMethod == "streamreset") return Value::fromInt(nevaarize::stdlib::jsonStreamReset(argInt(0)));
        if (lowerMethod == "streamfeed") return Value::fromInt(nevaarize::stdlib::jsonStreamFeed(argInt(0), argString(1)));
        if (lowerMethod == "streamfinish") return Value::fromInt(nevaarize::stdlib::jsonStreamFinish(argInt(0)));
        if (lowerMethod == "streamstatus") return Value::fromInt(nevaarize::stdlib::jsonStreamStatus(argInt(0)));
        if (lowerMethod == "streamtokencount") return Value::fromInt(nevaarize::stdlib::jsonStreamTokenCount(argInt(0)));
        if (lowerMethod == "streamerror") return Value::fromString(nevaarize::stdlib::jsonStreamError(argInt(0)));
        if (lowerMethod == "streamvalue") return nevaarize::stdlib::jsonStreamValue(argInt(0));
        if (lowerMethod == "scantoken") return nevaarize::stdlib::scanJSONToken(argString(0), static_cast<size_t>(std::max<int64_t>(0, argInt(1))));
        if (lowerMethod == "tokenize") return nevaarize::stdlib::tokenizeJSON(argString(0));
    }

    if (moduleName == "ai") {
        auto tensorTotal = [](int64_t r, int64_t c) -> int64_t {
            if (r < 0 || c < 0) throw RuntimeError("Tensor dimensions cannot be negative");
            if (r == 0) return 0;
            if (c == 0) return r;
            if (r > (1LL << 40) / c) throw RuntimeError("Tensor shape overflows addressable memory");
            return r * c;
        };
        auto toNumbers = [](const Value& v) -> std::vector<double> {
            std::vector<double> out;
            if (v.isArray() && v.arrayVal) {
                out.reserve(v.arrayVal->size());
                for (const auto& item : *v.arrayVal) out.push_back(item.asDouble());
            }
            return out;
        };
        auto toFloatArray = [](const std::vector<double>& values) -> Value {
            std::vector<Value> out;
            out.reserve(values.size());
            for (double value : values) out.push_back(Value::fromFloat(static_cast<float>(value)));
            return Value::fromArray(std::move(out));
        };
        if (lowerMethod == "zeros" || lowerMethod == "ones" || lowerMethod == "full" ||
            lowerMethod == "randn" || lowerMethod == "randu") {
            int64_t r = args.size() > 0 ? args[0].intVal : 0;
            int64_t c = args.size() > 1 ? args[1].intVal : 0;
            if (lowerMethod == "full" && args.size() == 2) {
                r = args[0].intVal;
                c = 0;
            }
            int64_t total = tensorTotal(r, c);
            if (total > (1LL << 40)) throw RuntimeError("Tensor shape overflows addressable memory");
            double fill = 0.0;
            if (lowerMethod == "ones") fill = 1.0;
            else if (lowerMethod == "full") {
                if (args.size() >= 3) fill = args[2].asDouble();
                else if (args.size() == 2) fill = args[1].asDouble();
            }
            std::vector<Value> out;
            out.reserve(static_cast<size_t>(total));
            for (int64_t i = 0; i < total; ++i) {
                double value = fill;
                if (lowerMethod == "randn" || lowerMethod == "randu") {
                    value = static_cast<double>(evaluatorRngNext() >> 11) * (1.0 / 9007199254740992.0);
                    if (lowerMethod == "randn") value = value * 2.0 - 1.0;
                }
                out.push_back(Value::fromFloat(static_cast<float>(value)));
            }
            return Value::fromArray(std::move(out));
        }
        if (lowerMethod == "add" || lowerMethod == "sub" || lowerMethod == "mul" || lowerMethod == "div") {
            if (args.size() < 2) throw RuntimeError("Tensor operation requires two arrays");
            auto a = toNumbers(args[0]);
            auto b = toNumbers(args[1]);
            size_t total = 0;
            if (a.empty() || b.empty()) {
                if (a.size() != b.size()) throw RuntimeError("Tensor shape mismatch in nn." + method);
                total = 0;
            } else if (a.size() == b.size()) {
                total = a.size();
            } else if (a.size() > b.size() && a.size() % b.size() == 0) {
                total = a.size();
            } else if (b.size() > a.size() && b.size() % a.size() == 0) {
                total = b.size();
            } else {
                throw RuntimeError("Tensor shape mismatch in nn." + method);
            }
            std::vector<double> out(total);
            for (size_t i = 0; i < total; ++i) {
                double av = a.size() == total ? a[i] : a[i % a.size()];
                double bv = b.size() == total ? b[i] : b[i % b.size()];
                if (lowerMethod == "add") out[i] = av + bv;
                else if (lowerMethod == "sub") out[i] = av - bv;
                else if (lowerMethod == "mul") out[i] = av * bv;
                else out[i] = (bv != 0.0) ? (av / bv) : 0.0;
            }
            return toFloatArray(out);
        }
        if (lowerMethod == "scale") {
            auto a = toNumbers(args.size() > 0 ? args[0] : Value::nil());
            double scalar = args.size() > 1 ? args[1].asDouble() : 1.0;
            for (auto& value : a) value *= scalar;
            return toFloatArray(a);
        }
        if (lowerMethod == "sum" || lowerMethod == "mean" || lowerMethod == "max" || lowerMethod == "min" ||
            lowerMethod == "argmax" || lowerMethod == "argmin") {
            auto a = toNumbers(args.size() > 0 ? args[0] : Value::nil());
            if (lowerMethod == "sum") {
                double sum = 0.0;
                for (double v : a) sum += v;
                return Value::fromFloat(sum);
            }
            if (lowerMethod == "mean") {
                if (a.empty()) return Value::fromFloat(0.0);
                double sum = 0.0;
                for (double v : a) sum += v;
                return Value::fromFloat(sum / static_cast<double>(a.size()));
            }
            if (a.empty()) {
                if (lowerMethod == "argmax" || lowerMethod == "argmin") return Value::fromInt(-1);
                return Value::fromFloat(0.0);
            }
            if (lowerMethod == "max") return Value::fromFloat(*std::max_element(a.begin(), a.end()));
            if (lowerMethod == "min") return Value::fromFloat(*std::min_element(a.begin(), a.end()));
            if (lowerMethod == "argmax") {
                return Value::fromInt(static_cast<int64_t>(std::max_element(a.begin(), a.end()) - a.begin()));
            }
            return Value::fromInt(static_cast<int64_t>(std::min_element(a.begin(), a.end()) - a.begin()));
        }
        if (lowerMethod == "dot") {
            auto a = toNumbers(args.size() > 0 ? args[0] : Value::nil());
            auto b = toNumbers(args.size() > 1 ? args[1] : Value::nil());
            if (a.size() != b.size()) return Value::fromFloat(0.0);
            double sum = 0.0;
            for (size_t i = 0; i < a.size(); ++i) sum += a[i] * b[i];
            return Value::fromFloat(sum);
        }
        if (lowerMethod == "matmul") {
            if (args.size() < 2) throw RuntimeError("Tensor matmul requires two arrays");
            auto a = toNumbers(args[0]);
            auto b = toNumbers(args[1]);
            int64_t m = args.size() >= 5 ? args[2].intVal : 0;
            int64_t k = args.size() >= 5 ? args[3].intVal : 0;
            int64_t n = args.size() >= 5 ? args[4].intVal : 0;
            if (m <= 0 || k <= 0 || n <= 0) {
                int64_t sz = static_cast<int64_t>(std::min(a.size(), b.size()));
                int64_t dim = static_cast<int64_t>(std::sqrt(static_cast<double>(sz)));
                if (dim > 0 && dim * dim == sz) { m = dim; k = dim; n = dim; }
                else { m = 1; k = sz; n = 1; }
            }
            if (m <= 0 || k <= 0 || n <= 0) throw RuntimeError("Tensor matmul requires positive dimensions");
            if (static_cast<size_t>(k) > 0 && static_cast<size_t>(m) > std::numeric_limits<size_t>::max() / static_cast<size_t>(k)) {
                throw RuntimeError("Tensor matmul dimensions exceed addressable memory");
            }
            if (static_cast<size_t>(n) > 0 && static_cast<size_t>(m) > std::numeric_limits<size_t>::max() / static_cast<size_t>(n)) {
                throw RuntimeError("Tensor matmul dimensions exceed addressable memory");
            }
            if (a.size() < static_cast<size_t>(m * k) || b.size() < static_cast<size_t>(k * n)) {
                throw RuntimeError("Tensor matmul input shape mismatch");
            }
            std::vector<double> c(static_cast<size_t>(m * n), 0.0);
            for (int64_t r = 0; r < m; ++r) {
                for (int64_t col = 0; col < n; ++col) {
                    double sum = 0.0;
                    for (int64_t p = 0; p < k; ++p) {
                        sum += a[static_cast<size_t>(r * k + p)] * b[static_cast<size_t>(p * n + col)];
                    }
                    c[static_cast<size_t>(r * n + col)] = sum;
                }
            }
            return toFloatArray(c);
        }
    }

    if (moduleName == "simd") {
        auto numericArrays = [&](const std::vector<Value>& values) -> std::vector<double> {
            std::vector<double> out;
            if (values.empty() || !values[0].isArray() || !values[0].arrayVal) return out;
            for (const auto& item : *values[0].arrayVal) out.push_back(item.asDouble());
            return out;
        };
        auto hasFloat = [](const Value& v) -> bool {
            if (!v.isArray() || !v.arrayVal) return false;
            for (const auto& item : *v.arrayVal) if (item.isFloat()) return true;
            return false;
        };
        if (lowerMethod == "detect") return Value::fromString(nevaarize::simdLevelToString(nevaarize::detectSIMD()));
        if (lowerMethod == "level") return Value::fromInt(static_cast<int64_t>(nevaarize::detectSIMD()));
        if (lowerMethod == "sumloop") {
            uint64_t n = static_cast<uint64_t>(args.size() > 0 ? args[0].intVal : 0);
            return Value::fromInt(static_cast<int64_t>(n * (n + 1) / 2));
        }
        if (lowerMethod == "add" || lowerMethod == "sub" || lowerMethod == "mul") {
            if (args.size() < 2 || !args[0].isArray() || !args[1].isArray() ||
                !args[0].arrayVal || !args[1].arrayVal) {
                throw RuntimeError("simd arithmetic requires two arrays");
            }
            size_t n = std::min(args[0].arrayVal->size(), args[1].arrayVal->size());
            bool useFloat = hasFloat(args[0]) || hasFloat(args[1]);
            std::vector<Value> out;
            out.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                if (useFloat) {
                    double a = (*args[0].arrayVal)[i].asDouble();
                    double b = (*args[1].arrayVal)[i].asDouble();
                    double r = lowerMethod == "add" ? a + b : (lowerMethod == "sub" ? a - b : a * b);
                    out.push_back(Value::fromFloat(r));
                } else {
                    uint64_t a = static_cast<uint64_t>((*args[0].arrayVal)[i].intVal);
                    uint64_t b = static_cast<uint64_t>((*args[1].arrayVal)[i].intVal);
                    uint64_t r = lowerMethod == "add" ? a + b : (lowerMethod == "sub" ? a - b : a * b);
                    out.push_back(Value::fromInt(static_cast<int64_t>(r)));
                }
            }
            return Value::fromArray(std::move(out));
        }
        if (lowerMethod == "scale") {
            if (args.size() < 2 || !args[0].isArray() || !args[0].arrayVal) {
                throw RuntimeError("simd.scale requires an array and scalar");
            }
            bool useFloat = hasFloat(args[0]) || args[1].isFloat();
            std::vector<Value> out;
            out.reserve(args[0].arrayVal->size());
            for (const auto& item : *args[0].arrayVal) {
                if (useFloat) out.push_back(Value::fromFloat(item.asDouble() * args[1].asDouble()));
                else out.push_back(Value::fromInt(item.intVal * args[1].intVal));
            }
            return Value::fromArray(std::move(out));
        }
        if (lowerMethod == "sum" || lowerMethod == "dot" || lowerMethod == "min" || lowerMethod == "max") {
            auto a = numericArrays(args);
            if (lowerMethod == "sum") {
                double sum = 0.0;
                for (double v : a) sum += v;
                return Value::fromFloat(sum);
            }
            if (lowerMethod == "min" || lowerMethod == "max") {
                if (a.empty()) return Value::fromFloat(0.0);
                double best = a[0];
                for (double v : a) best = lowerMethod == "min" ? std::min(best, v) : std::max(best, v);
                return Value::fromFloat(best);
            }
            auto b = numericArrays({args.size() > 1 ? args[1] : Value::nil()});
            size_t n = std::min(a.size(), b.size());
            double sum = 0.0;
            for (size_t i = 0; i < n; ++i) sum += a[i] * b[i];
            return Value::fromFloat(sum);
        }
    }

    if (moduleName == "crypto") {
        auto argBytes = [&](size_t index) -> std::string {
            if (index < args.size() && args[index].isString() && args[index].stringVal) {
                return *args[index].stringVal;
            }
            return argString(index);
        };
        try {
            if (lowerMethod == "randombytes") {
                return Value::fromString(nevaarize::stdlib::cryptoRandomBytes(argInt(0)));
            }
            if (lowerMethod == "sha256") {
                return Value::fromString(nevaarize::stdlib::sha256Raw(argBytes(0)));
            }
            if (lowerMethod == "sha256hex") {
                return Value::fromString(nevaarize::stdlib::sha256Hex(argBytes(0)));
            }
            if (lowerMethod == "sha512") {
                return Value::fromString(nevaarize::stdlib::sha512Raw(argBytes(0)));
            }
            if (lowerMethod == "sha512hex") {
                return Value::fromString(nevaarize::stdlib::sha512Hex(argBytes(0)));
            }
            if (lowerMethod == "hmacsha256") {
                return Value::fromString(nevaarize::stdlib::hmacSha256Raw(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "hmacsha256hex") {
                return Value::fromString(nevaarize::stdlib::hmacSha256Hex(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "hmacsha512") {
                return Value::fromString(nevaarize::stdlib::hmacSha512Raw(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "hmacsha512hex") {
                return Value::fromString(nevaarize::stdlib::hmacSha512Hex(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "pbkdf2hmacsha256") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha256Raw(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "pbkdf2hmacsha256hex") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha256Hex(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "pbkdf2hmacsha512") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha512Raw(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "pbkdf2hmacsha512hex") {
                return Value::fromString(nevaarize::stdlib::pbkdf2HmacSha512Hex(
                    argBytes(0), argBytes(1), argInt(2), argInt(3)));
            }
            if (lowerMethod == "hkdfsha256") {
                return Value::fromString(nevaarize::stdlib::hkdfSha256(
                    argBytes(0), argBytes(1), argBytes(2), argInt(3)));
            }
            if (lowerMethod == "constanttimeequal") {
                return Value::fromInt(nevaarize::stdlib::constantTimeEqual(
                    argBytes(0), argBytes(1)) ? 1 : 0);
            }
            if (lowerMethod == "hexencode") {
                return Value::fromString(nevaarize::stdlib::hexEncode(argBytes(0)));
            }
            if (lowerMethod == "chacha20poly1305encrypt") {
                return Value::fromString(nevaarize::stdlib::chacha20Poly1305Encrypt(
                    argBytes(0), argBytes(1), argBytes(2), argBytes(3)));
            }
            if (lowerMethod == "chacha20poly1305decrypt") {
                return Value::fromString(nevaarize::stdlib::chacha20Poly1305Decrypt(
                    argBytes(0), argBytes(1), argBytes(2), argBytes(3)));
            }
            if (lowerMethod == "hexdecode") {
                std::string out;
                if (!nevaarize::stdlib::hexDecode(argBytes(0), out)) {
                    throw RuntimeError("Invalid hexadecimal input");
                }
                return Value::fromString(std::move(out));
            }
            if (lowerMethod == "base64encode") {
                return Value::fromString(nevaarize::stdlib::base64Encode(argBytes(0)));
            }
            if (lowerMethod == "base64decode") {
                std::string out;
                if (!nevaarize::stdlib::base64Decode(argBytes(0), out)) {
                    throw RuntimeError("Invalid base64 input");
                }
                return Value::fromString(std::move(out));
            }
            if (lowerMethod == "base64urlencode") {
                return Value::fromString(nevaarize::stdlib::base64UrlEncode(argBytes(0)));
            }
            if (lowerMethod == "base64urldecode") {
                std::string out;
                if (!nevaarize::stdlib::base64UrlDecode(argBytes(0), out)) {
                    throw RuntimeError("Invalid base64url input");
                }
                return Value::fromString(std::move(out));
            }
            if (lowerMethod == "x25519public") {
                return Value::fromString(nevaarize::stdlib::x25519PublicKey(argBytes(0)));
            }
            if (lowerMethod == "x25519shared") {
                std::string shared = nevaarize::stdlib::x25519SharedSecret(argBytes(0), argBytes(1));
                bool allZero = true;
                for (unsigned char c : shared) if (c != 0) { allZero = false; break; }
                if (allZero) throw RuntimeError("X25519 shared secret is all zero");
                return Value::fromString(std::move(shared));
            }
            if (lowerMethod == "p256public") {
                return Value::fromString(nevaarize::stdlib::p256PublicKey(argBytes(0)));
            }
            if (lowerMethod == "p256sign") {
                return Value::fromString(nevaarize::stdlib::p256Sign(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "p256verify") {
                return Value::fromInt(nevaarize::stdlib::p256Verify(argBytes(0), argBytes(1), argBytes(2)) ? 1 : 0);
            }
            if (lowerMethod == "ed25519public") {
                return Value::fromString(nevaarize::stdlib::ed25519PublicKey(argBytes(0)));
            }
            if (lowerMethod == "ed25519sign") {
                return Value::fromString(nevaarize::stdlib::ed25519Sign(argBytes(0), argBytes(1)));
            }
            if (lowerMethod == "ed25519verify") {
                return Value::fromInt(nevaarize::stdlib::ed25519Verify(argBytes(0), argBytes(1), argBytes(2)) ? 1 : 0);
            }
            if (lowerMethod == "x509verify") {
                std::vector<std::string> chain{argBytes(0)};
                std::vector<std::string> roots{argBytes(1)};
                std::string error;
                int64_t now = argInt(3) > 0 ? argInt(3) : static_cast<int64_t>(std::time(nullptr));
                return Value::fromInt(nevaarize::stdlib::x509VerifyChain(
                    chain, roots, argString(2), now, error) ? 1 : 0);
            }
        } catch (const std::exception& e) {
            throw RuntimeError(e.what());
        }
        throw RuntimeError("Unknown crypto method: " + method);
    }

    if (moduleName == "system") {
        auto& runtime = nevaarize::stdlib::SystemRuntime::instance();
        if (lowerMethod == "fileopen") return Value::fromInt(runtime.fileOpen(argString(0), argInt(1)));
        if (lowerMethod == "fileread") return Value::fromString(runtime.fileRead(argInt(0), argInt(1)));
        if (lowerMethod == "filewrite") return Value::fromInt(runtime.fileWrite(argInt(0), argString(1)));
        if (lowerMethod == "fileseek") return Value::fromInt(runtime.fileSeek(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "fileclose") return Value::fromInt(runtime.fileClose(argInt(0)));
        if (lowerMethod == "fileflush") return Value::fromInt(runtime.fileFlush(argInt(0)));
        if (lowerMethod == "filesize") return Value::fromInt(runtime.fileSize(argString(0)));
        if (lowerMethod == "fileexists" || lowerMethod == "exists") return Value::fromInt(runtime.fileExists(argString(0)));
        if (lowerMethod == "isdir") return Value::fromInt(runtime.isDir(argString(0)));
        if (lowerMethod == "isfile") return Value::fromInt(runtime.isFile(argString(0)));
        if (lowerMethod == "listdir") return valueStringArray(runtime.listDir(argString(0)));
        if (lowerMethod == "mkdir") return Value::fromInt(runtime.mkdir(argString(0)));
        if (lowerMethod == "mkdirall") return Value::fromInt(runtime.mkdirAll(argString(0)));
        if (lowerMethod == "remove") return Value::fromInt(runtime.remove(argString(0)));
        if (lowerMethod == "removeall") return Value::fromInt(runtime.removeAll(argString(0)));
        if (lowerMethod == "rename") return Value::fromInt(runtime.rename(argString(0), argString(1)));
        if (lowerMethod == "cwd") return Value::fromString(runtime.cwd());
        if (lowerMethod == "chdir") return Value::fromInt(runtime.chdir(argString(0)));
        if (lowerMethod == "join") return Value::fromString(runtime.pathJoin(argString(0), argString(1)));
        if (lowerMethod == "dirname") return Value::fromString(runtime.pathDirname(argString(0)));
        if (lowerMethod == "basename") return Value::fromString(runtime.pathBasename(argString(0)));
        if (lowerMethod == "ext") return Value::fromString(runtime.pathExt(argString(0)));
        if (lowerMethod == "normalize") return Value::fromString(runtime.pathNormalize(argString(0)));
        if (lowerMethod == "abs") return Value::fromString(runtime.pathAbs(argString(0)));
        if (lowerMethod == "copy") return Value::fromInt(runtime.copyFile(argString(0), argString(1)));
        if (lowerMethod == "move") return Value::fromInt(runtime.moveFile(argString(0), argString(1)));
        if (lowerMethod == "tempdir") return Value::fromString(runtime.tempDir());
        if (lowerMethod == "tempfile") return Value::fromString(runtime.tempFile(argString(0)));
        if (lowerMethod == "readlines") return valueStringArray(runtime.readLines(argString(0)));
        if (lowerMethod == "writeatomic") return Value::fromInt(runtime.writeAtomic(argString(0), argString(1)));
        if (lowerMethod == "walk") return valueStringArray(runtime.walkDir(argString(0)));
        if (lowerMethod == "glob") return valueStringArray(runtime.globPaths(argString(0)));
        if (lowerMethod == "parseargs") {
            std::vector<std::string> raw;
            if (!args.empty() && args[0].isArray() && args[0].arrayVal) {
                for (const auto& item : *args[0].arrayVal) {
                    if (item.isString() && item.stringVal) raw.push_back(*item.stringVal);
                }
            }
            auto parsed = nevaarize::stdlib::parseCliArgs(raw);
            auto flags = makeValueMap();
            for (const auto& [k, v] : parsed.booleans) {
                flags->entries[Value::fromString(k)] = Value::fromBool(v);
            }
            for (const auto& [k, v] : parsed.values) {
                flags->entries[Value::fromString(k)] = Value::fromString(v);
            }
            auto map = makeValueMap();
            map->entries[Value::fromString("positionals")] = valueStringArray(parsed.positionals);
            map->entries[Value::fromString("flags")] = Value::fromMap(std::move(flags));
            map->entries[Value::fromString("help")] = Value::fromBool(parsed.help);
            map->entries[Value::fromString("error")] = Value::fromString(parsed.error);
            return Value::fromMap(std::move(map));
        }
        if (lowerMethod == "parsecommand") {
            std::vector<std::string> raw;
            if (!args.empty() && args[0].isArray() && args[0].arrayVal) {
                for (const auto& item : *args[0].arrayVal) {
                    if (item.isString() && item.stringVal) raw.push_back(*item.stringVal);
                }
            }
            std::unordered_map<std::string, std::string> specs;
            if (args.size() > 1 && args[1].isMap() && args[1].mapVal) {
                for (const auto& [k, v] : args[1].mapVal->entries) {
                    if (k.isString() && k.stringVal) {
                        specs[*k.stringVal] = (v.isString() && v.stringVal) ? *v.stringVal : "";
                    }
                }
            }
            auto parsed = nevaarize::stdlib::parseCliCommand(raw, specs);
            auto flags = makeValueMap();
            for (const auto& [k, v] : parsed.booleans) {
                flags->entries[Value::fromString(k)] = Value::fromBool(v);
            }
            for (const auto& [k, v] : parsed.values) {
                flags->entries[Value::fromString(k)] = Value::fromString(v);
            }
            auto map = makeValueMap();
            map->entries[Value::fromString("command")] = Value::fromString(parsed.command);
            map->entries[Value::fromString("args")] = valueStringArray(parsed.args);
            map->entries[Value::fromString("flags")] = Value::fromMap(std::move(flags));
            map->entries[Value::fromString("help")] = Value::fromBool(parsed.help);
            map->entries[Value::fromString("known")] = Value::fromBool(parsed.known);
            map->entries[Value::fromString("error")] = Value::fromString(parsed.error);
            return Value::fromMap(std::move(map));
        }
        if (lowerMethod == "formathelp") {
            std::unordered_map<std::string, std::string> specs;
            if (args.size() > 2 && args[2].isMap() && args[2].mapVal) {
                for (const auto& [k, v] : args[2].mapVal->entries) {
                    if (k.isString() && k.stringVal) {
                        specs[*k.stringVal] = (v.isString() && v.stringVal) ? *v.stringVal : "";
                    }
                }
            }
            return Value::fromString(nevaarize::stdlib::formatCliHelp(argString(0), argString(1), specs));
        }
        if (lowerMethod == "args" || lowerMethod == "argv") return valueStringArray(runtime.programArgs());
        if (lowerMethod == "env" || lowerMethod == "getenv") return Value::fromString(runtime.envGet(argString(0)));
        if (lowerMethod == "setenv") return Value::fromInt(runtime.envSet(argString(0), argString(1)));
        if (lowerMethod == "pid") return Value::fromInt(runtime.processId());
        if (lowerMethod == "waitsignal") return Value::fromInt(runtime.waitSignal(argInt(0)));
        if (lowerMethod == "exit") { std::exit(static_cast<int>(argInt(0) & 0xFF)); }
        if (lowerMethod == "runprocess" || lowerMethod == "capture") {
            bool isCapture = (lowerMethod == "capture");
            std::vector<std::string> processArgs;
            if (args.size() > 1 && args[1].isArray() && args[1].arrayVal) {
                for (const auto& item : *args[1].arrayVal) {
                    if (item.isString() && item.stringVal) processArgs.push_back(*item.stringVal);
                }
            }
            std::string stdinData = isCapture ? "" : argString(2);
            int64_t timeoutMs = isCapture ? argInt(2, 30000) : argInt(3, 30000);
            auto result = runtime.runProcess(argString(0), processArgs, stdinData, timeoutMs);
            auto map = makeValueMap();
            map->entries[Value::fromString("exitCode")] = Value::fromInt(result.exitCode);
            map->entries[Value::fromString("timedOut")] = Value::fromBool(result.timedOut);
            map->entries[Value::fromString("stdout")] = Value::fromString(result.stdoutText);
            map->entries[Value::fromString("stderr")] = Value::fromString(result.stderrText);
            return Value::fromMap(std::move(map));
        }
        throw RuntimeError("Unknown system method: " + method);
    }

    if (moduleName == "baremetal") {
        auto& bm = nevaarize::stdlib::BaremetalRuntime::instance();
        auto argFloat = [&](size_t idx, double fallback = 0.0) -> double {
            if (idx >= args.size()) return fallback;
            if (args[idx].isFloat()) return args[idx].floatVal;
            if (args[idx].isInt()) return static_cast<double>(args[idx].intVal);
            return fallback;
        };
        auto valueIntArray = [&](const std::vector<int64_t>& vals) -> Value {
            std::vector<Value> out;
            out.reserve(vals.size());
            for (int64_t v : vals) out.push_back(Value::fromInt(v));
            return Value::fromArray(std::move(out));
        };
        if (lowerMethod == "mmap") return Value::fromInt(bm.mmapRegion(argInt(0), argInt(1)));
        if (lowerMethod == "munmap") return Value::fromInt(bm.munmapRegion(argInt(0)));
        if (lowerMethod == "mprotect") return Value::fromInt(bm.mprotectRegion(argInt(0), argInt(1)));
        if (lowerMethod == "mmapexec") return Value::fromInt(bm.mmapExec(argInt(0)));
        if (lowerMethod == "protectrx") return Value::fromInt(bm.protectRx(argInt(0)));
        if (lowerMethod == "protectrw") return Value::fromInt(bm.protectRw(argInt(0)));
        if (lowerMethod == "munmapexec") return Value::fromInt(bm.munmapExec(argInt(0)));
        if (lowerMethod == "callfn0") return Value::fromInt(bm.callFn0(argInt(0)));
        if (lowerMethod == "callfn1") return Value::fromInt(bm.callFn1(argInt(0), argInt(1)));
        if (lowerMethod == "callfn2") return Value::fromInt(bm.callFn2(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "callfn3") return Value::fromInt(bm.callFn3(argInt(0), argInt(1), argInt(2), argInt(3)));
        if (lowerMethod == "callfn4") return Value::fromInt(bm.callFn4(argInt(0), argInt(1), argInt(2), argInt(3), argInt(4)));
        if (lowerMethod == "madvise") return Value::fromInt(bm.madviseRegion(argInt(0), argInt(1)));
        if (lowerMethod == "memfdcreate") return Value::fromInt(bm.memfdCreate(argString(0)));
        if (lowerMethod == "regionsize") return Value::fromInt(bm.regionSize(argInt(0)));
        if (lowerMethod == "readbyte") return Value::fromInt(bm.readByte(argInt(0), argInt(1)));
        if (lowerMethod == "writebyte") return Value::fromInt(bm.writeByte(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "readi32") return Value::fromInt(bm.readI32(argInt(0), argInt(1)));
        if (lowerMethod == "writei32") return Value::fromInt(bm.writeI32(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "readu32") return Value::fromInt(bm.readU32(argInt(0), argInt(1)));
        if (lowerMethod == "writeu32") return Value::fromInt(bm.writeU32(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "readu64") return Value::fromInt(bm.readU64(argInt(0), argInt(1)));
        if (lowerMethod == "writeu64") return Value::fromInt(bm.writeU64(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "readf32") return Value::fromFloat(bm.readF32(argInt(0), argInt(1)));
        if (lowerMethod == "writef32") return Value::fromInt(bm.writeF32(argInt(0), argInt(1), argFloat(2)));
        if (lowerMethod == "pagesize") return Value::fromInt(bm.pageSize());
        if (lowerMethod == "cpucount") return Value::fromInt(bm.cpuCount());
        if (lowerMethod == "numanodes") return Value::fromInt(bm.numaNodes());
        if (lowerMethod == "getaffinity") return valueIntArray(bm.getAffinity());
        if (lowerMethod == "setaffinity") {
            std::vector<int64_t> cpus;
            if (!args.empty() && args[0].isArray() && args[0].arrayVal) {
                for (const auto& item : *args[0].arrayVal) {
                    if (item.isInt()) cpus.push_back(item.intVal);
                }
            }
            return Value::fromInt(bm.setAffinity(cpus));
        }
        if (lowerMethod == "monotonicns") return Value::fromInt(bm.monotonicNs());
        if (lowerMethod == "monotonicrawns") return Value::fromInt(bm.monotonicRawNs());
        if (lowerMethod == "getrlimit") {
            auto info = bm.getRlimit(argInt(0));
            auto map = makeValueMap();
            map->entries[Value::fromString("ok")] = Value::fromBool(info.ok);
            map->entries[Value::fromString("soft")] = Value::fromInt(info.soft);
            map->entries[Value::fromString("hard")] = Value::fromInt(info.hard);
            return Value::fromMap(std::move(map));
        }
        if (lowerMethod == "setrlimit") return Value::fromInt(bm.setRlimit(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "eventfd") return Value::fromInt(bm.eventfdCreate(argInt(0), argInt(1)));
        if (lowerMethod == "eventfdwrite") return Value::fromInt(bm.eventfdWrite(argInt(0), argInt(1)));
        if (lowerMethod == "eventfdread") return Value::fromInt(bm.eventfdRead(argInt(0)));
        if (lowerMethod == "timerfd") return Value::fromInt(bm.timerfdCreate(argInt(0)));
        if (lowerMethod == "timerfddrain") return Value::fromInt(bm.timerfdDrain(argInt(0)));
        if (lowerMethod == "signalfd") return Value::fromInt(bm.signalfdCreate(argInt(0)));
        if (lowerMethod == "epollcreate") return Value::fromInt(bm.epollCreate());
        if (lowerMethod == "epollctl") return Value::fromInt(bm.epollCtl(argInt(0), argInt(1), argInt(2), argInt(3)));
        if (lowerMethod == "epollwait") return valueIntArray(bm.epollWait(argInt(0), argInt(1)));
        if (lowerMethod == "pipepair") return valueIntArray(bm.pipePair());
        if (lowerMethod == "writefd") return Value::fromInt(bm.writeFd(argInt(0), argString(1)));
        if (lowerMethod == "readfd") return Value::fromString(bm.readFd(argInt(0), argInt(1)));
        if (lowerMethod == "sendfile") return Value::fromInt(bm.sendfileZeroCopy(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "splice") return Value::fromInt(bm.spliceZeroCopy(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "closefd") return Value::fromInt(bm.closeFd(argInt(0)));
        if (lowerMethod == "activeregions") return Value::fromInt(bm.activeRegionCount());
        if (lowerMethod == "activefds") return Value::fromInt(bm.activeFdCount());
        if (lowerMethod == "readi64") return Value::fromInt(bm.readI64(argInt(0), argInt(1)));
        if (lowerMethod == "writei64") return Value::fromInt(bm.writeI64(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "readf64") return Value::fromFloat(bm.readF64(argInt(0), argInt(1)));
        if (lowerMethod == "writef64") return Value::fromInt(bm.writeF64(argInt(0), argInt(1), argFloat(2)));
        if (lowerMethod == "zeroregion") return Value::fromInt(bm.zeroRegion(argInt(0)));
        if (lowerMethod == "fillregion") return Value::fromInt(bm.fillRegion(argInt(0), argInt(1), argInt(2), argInt(3)));
        if (lowerMethod == "copyregion") return Value::fromInt(bm.copyRegion(argInt(0), argInt(1), argInt(2), argInt(3), argInt(4)));
        if (lowerMethod == "writebytes") return Value::fromInt(bm.writeBytes(argInt(0), argInt(1), argString(2)));
        if (lowerMethod == "readbytes") return Value::fromString(bm.readBytes(argInt(0), argInt(1), argInt(2)));
        if (lowerMethod == "cpucacheline") return Value::fromInt(bm.cpuCacheLine());
        if (lowerMethod == "yieldcpu") return Value::fromInt(bm.yieldCpu());
        if (lowerMethod == "realtimens") return Value::fromInt(bm.realtimeNs());
        if (lowerMethod == "sleepns") return Value::fromInt(bm.sleepNs(argInt(0)));
        if (lowerMethod == "lasterrno") return Value::fromInt(bm.lastErrno());
        if (lowerMethod == "errnoname") return Value::fromString(bm.errnoName(argInt(0)));
        if (lowerMethod == "ftruncatefd") return Value::fromInt(bm.ftruncateFd(argInt(0), argInt(1)));
        if (lowerMethod == "lseekfd") return Value::fromInt(bm.lseekFd(argInt(0), argInt(1), argInt(2)));
        throw RuntimeError("Unknown baremetal method: " + method);
    }

