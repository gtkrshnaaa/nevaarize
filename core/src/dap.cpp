#include "dap.hpp"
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

struct DebugState {
    std::mutex mutex;
    std::condition_variable cv;
    std::string scriptPath;
    std::map<std::string, std::set<int>> breakpoints;
    bool paused = false;
    bool resumeRequested = false;
    bool stepMode = false;
    bool terminate = false;
    bool started = false;
    Evaluator* evaluator = nullptr;
    std::vector<Evaluator::DebugFrame> frames;
    std::vector<std::pair<std::string, std::string>> variables;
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

std::string truncateValue(const std::string& value) {
    if (value.size() <= 200) return value;
    return value.substr(0, 197) + "...";
}

void debugHook(const std::string& file, const std::string& function, int32_t line,
               int32_t column, const std::shared_ptr<Environment>& env) {
    if (!g_state) return;
    DebugState& state = *g_state;
    std::unique_lock<std::mutex> lock(state.mutex);
    if (state.terminate) return;
    bool breakpointHit = false;
    auto fileIt = state.breakpoints.find(file);
    if (fileIt != state.breakpoints.end() && fileIt->second.count(line) > 0) breakpointHit = true;
    bool stepHit = state.stepMode;
    if (!breakpointHit && !stepHit) return;

    state.paused = true;
    state.resumeRequested = false;
    state.stepMode = false;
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
    state.variables.clear();
    if (env) {
        auto snapshot = env->snapshot();
        std::vector<std::string> names;
        for (const auto& entry : snapshot) names.push_back(entry.first);
        std::sort(names.begin(), names.end());
        for (const std::string& name : names) {
            if (state.variables.size() >= 64) break;
            auto found = snapshot.find(name);
            if (found == snapshot.end()) continue;
            state.variables.emplace_back(name, truncateValue(Evaluator::formatValue(found->second)));
        }
    }
    const char* reason = breakpointHit ? "breakpoint" : "step";
    lock.unlock();
    sendEvent("stopped", std::string("{\"reason\":\"") + reason +
              "\",\"threadId\":1,\"allThreadsStopped\":true}");
    lock.lock();
    while (!state.resumeRequested && !state.terminate) state.cv.wait(lock);
    bool finish = state.terminate;
    state.paused = false;
    state.resumeRequested = false;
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
        if (!state.terminate) {
            sendEvent("output", "{\"category\":\"stderr\",\"output\":" + quote(error.what()) + "}");
        }
    }
    sendEvent("terminated", "{}");
    sendEvent("exited", "{\"exitCode\":0}");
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
                "{\"supportsConfigurationDoneRequest\":true,\"supportsEvaluateForHovers\":false,"
                "\"supportsStepBack\":false,\"supportsSetVariable\":false,"
                "\"supportsConditionalBreakpoints\":false}";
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
            std::vector<int64_t> lines;
            if (arguments) {
                const Value* sourceValue = mapLookup(*arguments, "source");
                const Value* breakpointsValue = mapLookup(*arguments, "breakpoints");
                std::string path;
                if (sourceValue) {
                    const Value* pathValue = mapLookup(*sourceValue, "path");
                    if (pathValue) path = valueString(*pathValue);
                }
                if (breakpointsValue && breakpointsValue->isArray() && breakpointsValue->arrayVal) {
                    for (const Value& breakpoint : *breakpointsValue->arrayVal) {
                        const Value* lineValue = mapLookup(breakpoint, "line");
                        if (!lineValue) continue;
                        int64_t line = valueInt(*lineValue, 0);
                        if (line > 0) lines.push_back(line);
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    state.breakpoints[path].clear();
                    for (int64_t line : lines) state.breakpoints[path].insert(static_cast<int>(line));
                }
            }
            std::string response = "{\"breakpoints\":[";
            for (size_t i = 0; i < lines.size(); ++i) {
                if (i > 0) response += ",";
                response += "{\"verified\":true,\"line\":" + nevaarize::formatDecimal(lines[i]) + "}";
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
                if (!path.empty()) {
                    state.worker = std::thread(workerMain);
                }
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
            sendResponse(seq, command, true,
                         "{\"scopes\":[{\"name\":\"Locals\",\"variablesReference\":1,\"expensive\":false}]}");
        } else if (command == "variables") {
            std::string response = "{\"variables\":[";
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                for (size_t i = 0; i < state.variables.size(); ++i) {
                    if (i > 0) response += ",";
                    response += "{\"name\":" + quote(state.variables[i].first) +
                        ",\"value\":" + quote(state.variables[i].second) +
                        ",\"variablesReference\":0}";
                }
            }
            response += "]}";
            sendResponse(seq, command, true, response);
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
        } else if (command == "disconnect") {
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.terminate = true;
                state.resumeRequested = true;
            }
            state.cv.notify_all();
            sendResponse(seq, command, true);
            break;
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
