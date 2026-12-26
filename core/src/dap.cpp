#include "dap.hpp"
#include "dap_expr.hpp"
#include "evaluator.hpp"
#include "json.hpp"
#include "lexer.hpp"
#include "lsp_transport.hpp"
#include "parser.hpp"
#include "stdio_io.hpp"

#include <algorithm>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace nevaarize {
namespace dap {
namespace {

using nevaarize::lsp::readFramedMessage;
using nevaarize::lsp::writeFramedMessage;
using nevaarize::lsp::ReadStatus;

const Value* mapLookup(const Value& container, const std::string& key) {
    if (!container.isMap() || !container.mapVal) return nullptr;
    auto found = container.mapVal->entries.find(Value::fromString(key));
    return found == container.mapVal->entries.end() ? nullptr : &found->second;
}

std::string valueString(const Value& value) {
    return value.isString() && value.stringVal ? *value.stringVal : "";
}

int64_t valueInt(const Value& value, int64_t fallback = 0) {
    if (value.isInt()) return value.intVal;
    if (value.isFloat()) return static_cast<int64_t>(value.floatVal);
    return fallback;
}

std::string quote(const std::string& value) {
    std::string out = "\"";
    for (unsigned char ch : value) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[ch >> 4];
                    out += hex[ch & 0xF];
                } else {
                    out.push_back(static_cast<char>(ch));
                }
        }
    }
    out += "\"";
    return out;
}

struct BreakSpec {
    bool enabled = true;
    std::string condition;
    std::string logMessage;
};

struct Expansion {
    Value value;
    int depth = 1;
};

struct DebugState {
    std::mutex mutex;
    std::condition_variable cv;
    std::string scriptPath;
    std::map<std::string, std::map<int, BreakSpec>> breakpoints;
    std::map<std::string, BreakSpec> functionBreakpoints;
    std::set<std::string> exceptionFilters;
    std::map<std::string, std::string> watches;
    bool paused = false;
    bool resumeRequested = false;
    bool stepMode = false;
    bool pauseRequested = false;
    bool terminate = false;
    bool started = false;
    Evaluator* evaluator = nullptr;
    std::shared_ptr<Environment> pausedEnv;
    std::vector<Evaluator::DebugFrame> frames;
    std::vector<std::pair<std::string, Value>> topValues;
    std::unordered_map<int64_t, Expansion> expansions;
    int64_t nextVarRef = 3;
    std::string exceptionText;
    std::string exceptionDescription;
    std::string lastFunctionSeen;
    bool functionBreakHit = false;
    std::thread worker;
};

DebugState* g_state = nullptr;

void sendEvent(const std::string& event, const std::string& body) {
    writeFramedMessage("{\"type\":\"event\",\"event\":" + quote(event) +
                       ",\"body\":" + body + "}");
}

void sendResponse(int64_t seq, const std::string& command, bool success,
                  const std::string& body = "{}", const std::string& message = "") {
    std::string payload = "{\"type\":\"response\",\"request_seq\":" +
        nevaarize::formatDecimal(seq) + ",\"command\":" + quote(command) +
        ",\"success\":" + (success ? "true" : "false") + ",\"body\":" + body;
    if (!success && !message.empty()) payload += ",\"message\":" + quote(message);
    payload += "}";
    writeFramedMessage(payload);
}

std::string truncateValue(const std::string& value, size_t limit = 200) {
    if (value.size() <= limit) return value;
    return value.substr(0, limit - 3) + "...";
}

std::string typeName(const Value& value) {
    switch (value.type) {
        case ValueType::NIL: return "nil";
        case ValueType::BOOL: return "bool";
        case ValueType::INT: return "int";
        case ValueType::FLOAT: return "float";
        case ValueType::STRING: return "string";
        case ValueType::ARRAY: return "array";
        case ValueType::MAP: return "map";
        case ValueType::STRUCT_INSTANCE: return "struct";
        case ValueType::FUNCTION: return "function";
        case ValueType::NATIVE_FUNCTION: return "native";
        case ValueType::ASYNC_HANDLE: return "async";
    }
    return "unknown";
}

bool isContainer(const Value& value) {
    if (value.isArray()) return value.arrayVal && !value.arrayVal->empty();
    if (value.isMap()) return value.mapVal && !value.mapVal->entries.empty();
    if (value.isStruct()) return value.structVal && !value.structVal->fields.empty();
    return false;
}

int64_t makeReferenceLocked(DebugState& state, const Value& value, int depth) {
    if (depth > 4 || state.expansions.size() >= 256 || !isContainer(value)) return 0;
    int64_t ref = state.nextVarRef++;
    state.expansions.emplace(ref, Expansion{value, depth});
    return ref;
}

void refreshTopValuesLocked(DebugState& state,
                            const std::unordered_map<std::string, Value>& snapshot) {
    state.topValues.clear();
    state.expansions.clear();
    state.nextVarRef = 3;
    std::vector<std::string> names;
    names.reserve(snapshot.size());
    for (const auto& entry : snapshot) names.push_back(entry.first);
    std::sort(names.begin(), names.end());
    for (const std::string& name : names) {
        if (state.topValues.size() >= 64) break;
        auto found = snapshot.find(name);
        if (found == snapshot.end()) continue;
        state.topValues.emplace_back(name, found->second);
    }
}

bool conditionPasses(const BreakSpec& spec,
                     const std::unordered_map<std::string, Value>& snapshot) {
    if (spec.condition.empty()) return true;
    Value value;
    std::string error;
    if (!evaluateExpression(spec.condition, snapshot, value, error)) return false;
    return value.isTruthy();
}

std::string expandLogMessage(const std::string& message,
                             const std::unordered_map<std::string, Value>& snapshot) {
    std::string out;
    out.reserve(std::min<size_t>(message.size() + 32, 1024));
    size_t pos = 0;
    while (pos < message.size() && out.size() < 1024) {
        if (message[pos] == '{') {
            size_t close = message.find('}', pos + 1);
            if (close != std::string::npos && close - pos <= 257) {
                std::string expr = message.substr(pos + 1, close - pos - 1);
                Value value;
                std::string error;
                if (evaluateExpression(expr, snapshot, value, error)) {
                    out += truncateValue(Evaluator::formatValue(value), 256);
                } else {
                    out += "<error>";
                }
                pos = close + 1;
                continue;
            }
        }
        out.push_back(message[pos++]);
    }
    if (message.size() > pos && out.size() >= 1024) out += "...";
    return out;
}

void debugHook(const std::string& file, const std::string& function, int32_t line,
               int32_t column, const std::shared_ptr<Environment>& env) {
    if (!g_state) return;
    DebugState& state = *g_state;
    std::unique_lock<std::mutex> lock(state.mutex);
    if (state.terminate) return;
    bool breakpointHit = false;
    bool functionHit = false;
    bool pauseHit = false;
    std::string stopReason = "breakpoint";

    std::map<int, BreakSpec> fileBreakpoints;
    auto fileIt = state.breakpoints.find(file);
    if (fileIt != state.breakpoints.end()) {
        auto lineIt = fileIt->second.find(line);
        if (lineIt != fileIt->second.end() && lineIt->second.enabled) {
            breakpointHit = true;
            fileBreakpoints.emplace(line, lineIt->second);
        }
    }
    if (state.lastFunctionSeen != function) {
        state.lastFunctionSeen = function;
        state.functionBreakHit = false;
    }
    auto functionIt = state.functionBreakpoints.find(function);
    if (functionIt != state.functionBreakpoints.end() && functionIt->second.enabled &&
        !state.functionBreakHit) {
        functionHit = true;
    }
    bool stepHit = state.stepMode;
    bool pauseRequested = state.pauseRequested;

    if (!breakpointHit && !functionHit && !stepHit && !pauseRequested) return;

    std::unordered_map<std::string, Value> snapshot;
    bool haveSnapshot = false;
    auto ensureSnapshot = [&]() -> const std::unordered_map<std::string, Value>& {
        if (!haveSnapshot) {
            if (env) snapshot = env->snapshot();
            haveSnapshot = true;
        }
        return snapshot;
    };

    if (breakpointHit) {
        const BreakSpec& spec = fileBreakpoints.begin()->second;
        if (!conditionPasses(spec, ensureSnapshot())) {
            breakpointHit = false;
        } else if (!spec.logMessage.empty()) {
            std::string text = expandLogMessage(spec.logMessage, ensureSnapshot());
            sendEvent("output", "{\"category\":\"console\",\"output\":" +
                      quote(text + "\n") + "}");
            breakpointHit = false;
        }
    }
    if (functionHit) {
        const BreakSpec& spec = functionIt->second;
        if (!conditionPasses(spec, ensureSnapshot())) {
            functionHit = false;
        } else if (!spec.logMessage.empty()) {
            std::string text = expandLogMessage(spec.logMessage, ensureSnapshot());
            sendEvent("output", "{\"category\":\"console\",\"output\":" +
                      quote(text + "\n") + "}");
            functionHit = false;
        }
    }
    if (pauseRequested) pauseHit = true;

    bool shouldStop = breakpointHit || functionHit || pauseHit || stepHit;
    if (!shouldStop) return;

    state.paused = true;
    state.resumeRequested = false;
    state.stepMode = false;
    state.pauseRequested = false;
    if (functionHit) state.functionBreakHit = true;
    state.pausedEnv = env;
    state.frames.clear();
    if (state.evaluator) state.frames = state.evaluator->stackSnapshot();
    if (state.frames.empty()) {
        Evaluator::DebugFrame frame;
        frame.function = function;
        frame.file = file;
        frame.line = line;
        frame.column = column;
        state.frames.push_back(frame);
    }
    refreshTopValuesLocked(state, ensureSnapshot());
    if (breakpointHit || functionHit) {
        stopReason = "breakpoint";
    } else if (pauseHit) {
        stopReason = "pause";
    } else {
        stopReason = "step";
    }
    lock.unlock();
    sendEvent("stopped", std::string("{\"reason\":\"") + stopReason +
              "\",\"threadId\":1,\"allThreadsStopped\":true}");
    lock.lock();
    while (!state.resumeRequested && !state.terminate) state.cv.wait(lock);
    bool finish = state.terminate;
    state.paused = false;
    state.resumeRequested = false;
    state.pausedEnv.reset();
    lock.unlock();
    if (finish) throw RuntimeError("Debug session terminated");
}

void workerMain() {
    DebugState& state = *g_state;
    std::string source;
    if (!nevaarize::stdio_io::readFile(state.scriptPath, source)) {
        sendEvent("output", "{\"category\":\"stderr\",\"output\":\"Cannot read debug script\"}");
        sendEvent("terminated", "{}");
        return;
    }
    Lexer lexer(source);
    auto tokens = lexer.tokenize();
    if (!lexer.errors().empty()) {
        sendEvent("output", "{\"category\":\"stderr\",\"output\":" + quote(lexer.errors().front()) + "}");
        sendEvent("terminated", "{}");
        return;
    }
    Parser parser(tokens, source);
    parser.parse();
    if (parser.hasErrors()) {
        sendEvent("output", "{\"category\":\"stderr\",\"output\":" + quote(parser.errors().front()) + "}");
        sendEvent("terminated", "{}");
        return;
    }
    std::string exceptionMessage;
    try {
        AST ast = std::move(parser.getAST());
        Evaluator evaluator;
        evaluator.setSourcePath(state.scriptPath);
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.evaluator = &evaluator;
        }
        evaluator.setDebugHook(debugHook);
        evaluator.execute(ast);
        std::lock_guard<std::mutex> lock(state.mutex);
        state.evaluator = nullptr;
    } catch (const std::exception& error) {
        exceptionMessage = error.what();
        bool pauseOnException = false;
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.evaluator = nullptr;
            pauseOnException = !state.terminate && !state.exceptionFilters.empty();
            if (pauseOnException) {
                state.paused = true;
                state.resumeRequested = false;
                state.pausedEnv.reset();
                state.exceptionText = truncateValue(exceptionMessage, 512);
                state.exceptionDescription = "Uncaught Nevaarize exception";
                state.frames.clear();
                Evaluator::DebugFrame frame;
                frame.function = "<top-level>";
                frame.file = state.scriptPath;
                frame.line = 1;
                frame.column = 0;
                state.frames.push_back(frame);
            }
        }
        if (pauseOnException) {
            sendEvent("stopped", "{\"reason\":\"exception\",\"threadId\":1,"
                      "\"text\":" + quote(truncateValue(exceptionMessage, 256)) +
                      ",\"allThreadsStopped\":true}");
            std::unique_lock<std::mutex> lock(state.mutex);
            while (!state.resumeRequested && !state.terminate) state.cv.wait(lock);
            state.paused = false;
            state.resumeRequested = false;
        }
        if (!state.terminate) {
            sendEvent("output", "{\"category\":\"stderr\",\"output\":" + quote(exceptionMessage) + "}");
        }
    }
    sendEvent("terminated", "{}");
    sendEvent("exited", "{\"exitCode\":0}");
}

std::string variablesJsonLocked(DebugState& state, int64_t reference) {
    struct Item {
        std::string name;
        Value value;
        int depth;
    };
    std::vector<Item> items;
    int childDepth = 1;
    if (reference == 1) {
        for (const auto& entry : state.topValues) {
            items.push_back({entry.first, entry.second, 1});
        }
        childDepth = 1;
    } else if (reference == 2) {
        if (state.pausedEnv) {
            auto snapshot = state.pausedEnv->snapshot();
            for (const auto& [name, expression] : state.watches) {
                Value value;
                std::string error;
                if (!evaluateExpression(expression, snapshot, value, error)) {
                    value = Value::fromString("<error: " + truncateValue(error, 80) + ">");
                }
                items.push_back({name, value, 1});
            }
        }
        childDepth = 1;
    } else {
        auto found = state.expansions.find(reference);
        if (found == state.expansions.end()) return "{\"variables\":[]}";
        const Expansion& expansion = found->second;
        if (expansion.depth >= 4) return "{\"variables\":[]}";
        childDepth = expansion.depth + 1;
        const Value& value = expansion.value;
        if (value.isArray() && value.arrayVal) {
            size_t count = std::min<size_t>(value.arrayVal->size(), 64);
            for (size_t i = 0; i < count; ++i) {
                items.push_back({"[" + std::to_string(i) + "]", (*value.arrayVal)[i], childDepth});
            }
        } else if (value.isMap() && value.mapVal) {
            std::vector<std::pair<std::string, const Value*>> entries;
            entries.reserve(value.mapVal->entries.size());
            for (const auto& entry : value.mapVal->entries) {
                entries.emplace_back(Evaluator::formatValue(entry.first), &entry.second);
            }
            std::sort(entries.begin(), entries.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
            size_t count = std::min<size_t>(entries.size(), 64);
            for (size_t i = 0; i < count; ++i) {
                items.push_back({entries[i].first, *entries[i].second, childDepth});
            }
        } else if (value.isStruct() && value.structVal) {
            std::vector<std::pair<std::string, const Value*>> fields;
            for (const auto& entry : value.structVal->fields) {
                fields.emplace_back(entry.first, &entry.second);
            }
            std::sort(fields.begin(), fields.end(),
                      [](const auto& a, const auto& b) { return a.first < b.first; });
            size_t count = std::min<size_t>(fields.size(), 64);
            for (size_t i = 0; i < count; ++i) {
                items.push_back({fields[i].first, *fields[i].second, childDepth});
            }
        }
    }
    std::string response = "{\"variables\":[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) response += ",";
        int64_t ref = makeReferenceLocked(state, items[i].value, items[i].depth);
        response += "{\"name\":" + quote(items[i].name) +
            ",\"value\":" + quote(truncateValue(Evaluator::formatValue(items[i].value))) +
            ",\"type\":" + quote(typeName(items[i].value)) +
            ",\"variablesReference\":" + nevaarize::formatDecimal(ref) + "}";
    }
    response += "]}";
    return response;
}

bool isSimpleIdentifier(const std::string& value) {
    if (value.empty() || value.size() > 200) return false;
    unsigned char first = static_cast<unsigned char>(value[0]);
    if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) {
        return false;
    }
    for (unsigned char ch : value) {
        if (!((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') || ch == '_')) return false;
    }
    return true;
}

} // namespace

int runServer() {
    DebugState* statePtr = new DebugState();
    DebugState& state = *statePtr;
    g_state = &state;
    bool configured = false;
    while (true) {
        std::string body;
        std::string transportError;
        ReadStatus status = readFramedMessage(body, transportError);
        if (status == ReadStatus::EndOfFile) break;
        if (status == ReadStatus::Error) {
            g_state = nullptr;
            return 1;
        }

        Value message = nevaarize::stdlib::parseJSONString(body);
        if (!message.isMap() || !message.mapVal) continue;
        const Value* seqValue = mapLookup(message, "seq");
        const Value* commandValue = mapLookup(message, "command");
        const Value* arguments = mapLookup(message, "arguments");
        int64_t seq = seqValue ? valueInt(*seqValue, 0) : 0;
        std::string command = commandValue ? valueString(*commandValue) : "";

        if (command == "initialize") {
            std::string capabilities =
                "{\"supportsConfigurationDoneRequest\":true,\"supportsEvaluateForHovers\":true,"
                "\"supportsStepBack\":false,\"supportsSetVariable\":false,"
                "\"supportsSetExpression\":true,\"supportsConditionalBreakpoints\":true,"
                "\"supportsLogPoints\":true,\"supportsHitConditionalBreakpoints\":false,"
                "\"supportsFunctionBreakpoints\":true,\"supportsExceptionInfoRequest\":true,"
                "\"supportsPauseRequest\":true}";
            sendResponse(seq, command, true, capabilities);
            sendEvent("initialized", "{}");
        } else if (command == "launch") {
            std::string program;
            if (arguments) {
                const Value* programValue = mapLookup(*arguments, "program");
                const Value* scriptValue = mapLookup(*arguments, "script");
                if (programValue) program = valueString(*programValue);
                if (program.empty() && scriptValue) program = valueString(*scriptValue);
            }
            if (program.empty()) {
                sendResponse(seq, command, false, "{}", "launch requires program");
            } else {
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    state.scriptPath = program;
                }
                sendResponse(seq, command, true);
            }
        } else if (command == "setBreakpoints") {
            std::vector<std::pair<int64_t, BreakSpec>> specs;
            std::string path;
            if (arguments) {
                const Value* sourceValue = mapLookup(*arguments, "source");
                const Value* breakpointsValue = mapLookup(*arguments, "breakpoints");
                if (sourceValue) {
                    const Value* pathValue = mapLookup(*sourceValue, "path");
                    if (pathValue) path = valueString(*pathValue);
                }
                if (breakpointsValue && breakpointsValue->isArray() && breakpointsValue->arrayVal) {
                    for (const Value& breakpoint : *breakpointsValue->arrayVal) {
                        const Value* lineValue = mapLookup(breakpoint, "line");
                        if (!lineValue) continue;
                        int64_t line = valueInt(*lineValue, 0);
                        if (line <= 0) continue;
                        BreakSpec spec;
                        if (const Value* cond = mapLookup(breakpoint, "condition")) {
                            if (cond->isString() && cond->stringVal &&
                                cond->stringVal->size() <= 1024) spec.condition = *cond->stringVal;
                        }
                        if (const Value* log = mapLookup(breakpoint, "logMessage")) {
                            if (log->isString() && log->stringVal &&
                                log->stringVal->size() <= 1024) spec.logMessage = *log->stringVal;
                        }
                        specs.emplace_back(line, std::move(spec));
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    state.breakpoints[path].clear();
                    for (const auto& item : specs) {
                        state.breakpoints[path][static_cast<int>(item.first)] = item.second;
                    }
                }
            }
            std::string response = "{\"breakpoints\":[";
            for (size_t i = 0; i < specs.size(); ++i) {
                if (i > 0) response += ",";
                response += "{\"verified\":true,\"line\":" +
                    nevaarize::formatDecimal(specs[i].first) + "}";
            }
            response += "]}";
            sendResponse(seq, command, true, response);
        } else if (command == "setFunctionBreakpoints") {
            std::vector<std::string> names;
            std::vector<BreakSpec> specs;
            if (arguments) {
                const Value* breakpointsValue = mapLookup(*arguments, "breakpoints");
                if (breakpointsValue && breakpointsValue->isArray() && breakpointsValue->arrayVal) {
                    for (const Value& breakpoint : *breakpointsValue->arrayVal) {
                        const Value* nameValue = mapLookup(breakpoint, "name");
                        if (!nameValue) continue;
                        std::string name = valueString(*nameValue);
                        if (name.empty() || name.size() > 128) continue;
                        BreakSpec spec;
                        if (const Value* cond = mapLookup(breakpoint, "condition")) {
                            if (cond->isString() && cond->stringVal &&
                                cond->stringVal->size() <= 1024) spec.condition = *cond->stringVal;
                        }
                        if (const Value* log = mapLookup(breakpoint, "logMessage")) {
                            if (log->isString() && log->stringVal &&
                                log->stringVal->size() <= 1024) spec.logMessage = *log->stringVal;
                        }
                        names.push_back(name);
                        specs.push_back(std::move(spec));
                    }
                }
            }
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.functionBreakpoints.clear();
                for (size_t i = 0; i < names.size(); ++i) {
                    state.functionBreakpoints[names[i]] = specs[i];
                }
            }
            std::string response = "{\"breakpoints\":[";
            for (size_t i = 0; i < names.size(); ++i) {
                if (i > 0) response += ",";
                response += "{\"verified\":true}";
            }
            response += "]}";
            sendResponse(seq, command, true, response);
        } else if (command == "setExceptionBreakpoints") {
            std::vector<std::string> filters;
            if (arguments) {
                const Value* filtersValue = mapLookup(*arguments, "filters");
                if (filtersValue && filtersValue->isArray() && filtersValue->arrayVal) {
                    for (const Value& filter : *filtersValue->arrayVal) {
                        std::string name = valueString(filter);
                        if (!name.empty() && name.size() <= 64) filters.push_back(name);
                    }
                }
            }
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.exceptionFilters.clear();
                for (const std::string& filter : filters) state.exceptionFilters.insert(filter);
            }
            std::string response = "{\"breakpoints\":[";
            for (size_t i = 0; i < filters.size(); ++i) {
                if (i > 0) response += ",";
                response += "{\"verified\":true}";
            }
            response += "]}";
            sendResponse(seq, command, true, response);
        } else if (command == "configurationDone") {
            sendResponse(seq, command, true);
            if (!configured) {
                configured = true;
                std::string path;
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    path = state.scriptPath;
                }
                if (!path.empty()) state.worker = std::thread(workerMain);
            }
        } else if (command == "threads") {
            sendResponse(seq, command, true, "{\"threads\":[{\"id\":1,\"name\":\"main\"}]}");
        } else if (command == "stackTrace") {
            std::string response = "{\"stackFrames\":[";
            size_t count = 0;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                for (size_t i = 0; i < state.frames.size() && i < 32; ++i) {
                    const auto& frame = state.frames[i];
                    if (count > 0) response += ",";
                    response += "{\"id\":" + nevaarize::formatDecimal(static_cast<int64_t>(i + 1)) +
                        ",\"name\":" + quote(frame.function.empty() ? "<top-level>" : frame.function) +
                        ",\"source\":{\"path\":" + quote(frame.file) + "},\"line\":" +
                        nevaarize::formatDecimal(frame.line > 0 ? frame.line : 1) +
                        ",\"column\":" + nevaarize::formatDecimal(frame.column > 0 ? frame.column - 1 : 0) + "}";
                    ++count;
                }
            }
            response += "],\"totalFrames\":" + nevaarize::formatDecimal(static_cast<int64_t>(count)) + "}";
            sendResponse(seq, command, true, response);
        } else if (command == "scopes") {
            std::string response = "{\"scopes\":[{\"name\":\"Locals\",\"variablesReference\":1,\"expensive\":false}";
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (!state.watches.empty()) {
                    response += ",{\"name\":\"Watch\",\"variablesReference\":2,\"expensive\":false}";
                }
            }
            response += "]}";
            sendResponse(seq, command, true, response);
        } else if (command == "variables") {
            int64_t ref = 0;
            if (arguments) {
                const Value* refValue = mapLookup(*arguments, "variablesReference");
                if (refValue) ref = valueInt(*refValue, 0);
            }
            std::string response;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                response = variablesJsonLocked(state, ref);
            }
            sendResponse(seq, command, true, response);
        } else if (command == "setExpression") {
            std::string expression;
            std::string valueExpression;
            if (arguments) {
                const Value* expressionValue = mapLookup(*arguments, "expression");
                const Value* valueValue = mapLookup(*arguments, "value");
                if (expressionValue) expression = valueString(*expressionValue);
                if (valueValue) valueExpression = valueString(*valueValue);
            }
            if (!isSimpleIdentifier(expression)) {
                sendResponse(seq, command, false, "{}", "Unsupported setExpression target");
            } else {
                std::shared_ptr<Environment> pausedEnv;
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    pausedEnv = state.pausedEnv;
                }
                if (!pausedEnv) {
                    sendResponse(seq, command, false, "{}", "Debugger is not paused");
                } else {
                    auto snapshot = pausedEnv->snapshot();
                    Value result;
                    std::string error;
                    if (!evaluateExpression(valueExpression, snapshot, result, error)) {
                        sendResponse(seq, command, false, "{}", error);
                    } else {
                        pausedEnv->set(expression, result);
                        {
                            std::lock_guard<std::mutex> lock(state.mutex);
                            refreshTopValuesLocked(state, pausedEnv->snapshot());
                        }
                        sendResponse(seq, command, true,
                                     "{\"value\":" + quote(truncateValue(Evaluator::formatValue(result))) +
                                     ",\"variablesReference\":0}");
                    }
                }
            }
        } else if (command == "evaluate") {
            std::string expression;
            std::string context;
            if (arguments) {
                const Value* expressionValue = mapLookup(*arguments, "expression");
                const Value* contextValue = mapLookup(*arguments, "context");
                if (expressionValue) expression = valueString(*expressionValue);
                if (contextValue) context = valueString(*contextValue);
            }
            std::shared_ptr<Environment> pausedEnv;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                pausedEnv = state.pausedEnv;
            }
            if (!pausedEnv) {
                sendResponse(seq, command, false, "{}", "Debugger is not paused");
            } else {
                auto snapshot = pausedEnv->snapshot();
                Value result;
                std::string error;
                if (!evaluateExpression(expression, snapshot, result, error)) {
                    sendResponse(seq, command, false, "{}", error);
                } else {
                    int64_t ref = 0;
                    {
                        std::lock_guard<std::mutex> lock(state.mutex);
                        if (context == "watch" && expression.size() <= 512) {
                            state.watches[expression] = expression;
                        }
                        ref = makeReferenceLocked(state, result, 1);
                    }
                    sendResponse(seq, command, true,
                                 "{\"result\":" + quote(truncateValue(Evaluator::formatValue(result), 512)) +
                                 ",\"type\":" + quote(typeName(result)) +
                                 ",\"variablesReference\":" + nevaarize::formatDecimal(ref) + "}");
                }
            }
        } else if (command == "exceptionInfo") {
            std::string text;
            std::string description;
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                text = state.exceptionText;
                description = state.exceptionDescription;
            }
            if (text.empty()) {
                sendResponse(seq, command, false, "{}", "No exception recorded");
            } else {
                sendResponse(seq, command, true,
                             "{\"exceptionId\":\"NevaarizeException\",\"description\":" +
                             quote(description) + ",\"breakMode\":\"unhandled\",\"details\":{\"message\":" +
                             quote(text) + "}}");
            }
        } else if (command == "pause") {
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                if (!state.paused) state.pauseRequested = true;
            }
            sendResponse(seq, command, true);
        } else if (command == "continue" || command == "next" || command == "stepIn" || command == "stepOut") {
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.stepMode = command != "continue";
                state.resumeRequested = true;
                state.paused = false;
            }
            state.cv.notify_all();
            if (command == "continue") {
                sendResponse(seq, command, true, "{\"allThreadsContinued\":true}");
            } else {
                sendResponse(seq, command, true);
            }
        } else if (command == "disconnect" || command == "terminate") {
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.terminate = true;
                state.resumeRequested = true;
            }
            state.cv.notify_all();
            sendResponse(seq, command, true);
            if (command == "disconnect") break;
        } else {
            sendResponse(seq, command, false, "{}", "Unsupported DAP command");
        }
    }
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.terminate = true;
    }
    state.cv.notify_all();
    if (state.worker.joinable()) state.worker.detach();
    g_state = nullptr;
    return 0;
}

} // namespace dap
} // namespace nevaarize
