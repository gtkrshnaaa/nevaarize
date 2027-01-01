#include "lsp.hpp"
#include "lsp_protocol.hpp"
#include "numeric_text.hpp"
#include "lsp_transport.hpp"
#include "json.hpp"
#include "formatter.hpp"
#include "path_util.hpp"
#include "stdio_io.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace nevaarize {
namespace lsp {
namespace {

const Value* mapLookup(const Value& container, const std::string& key) {
    if (!container.isMap() || !container.mapVal) return nullptr;
    auto found = container.mapVal->entries.find(Value::fromString(key));
    if (found == container.mapVal->entries.end()) return nullptr;
    return &found->second;
}

std::string valueString(const Value& value) {
    if (!value.isString() || !value.stringVal) return "";
    return *value.stringVal;
}

int64_t valueInt(const Value& value, int64_t fallback = -1) {
    if (value.isInt()) return value.intVal;
    if (value.isFloat()) return static_cast<int64_t>(value.floatVal);
    if (value.isBool()) return value.boolVal ? 1 : 0;
    return fallback;
}

std::string idToJson(const Value& message, bool& hasId) {
    const Value* id = mapLookup(message, "id");
    if (!id) {
        hasId = false;
        return "null";
    }
    hasId = true;
    if (id->isNil()) return "null";
    if (id->isBool()) return id->boolVal ? "true" : "false";
    if (id->isInt()) return nevaarize::formatDecimal(id->intVal);
    if (id->isFloat()) return nevaarize::formatDecimal(id->floatVal);
    if (id->isString() && id->stringVal) return jsonQuote(*id->stringVal);
    return "null";
}

bool sendResult(const std::string& id, const std::string& result) {
    return writeFramedMessage(
        "{\"jsonrpc\":\"2.0\",\"id\":" + id + ",\"result\":" + result + "}");
}

bool sendError(const std::string& id, int64_t code, const std::string& message) {
    return writeFramedMessage(
        "{\"jsonrpc\":\"2.0\",\"id\":" + id +
        ",\"error\":{\"code\":" + nevaarize::formatDecimal(code) +
        ",\"message\":" + jsonQuote(message) + "}}");
}

bool extractUri(const Value* params, std::string& uri) {
    if (!params) return false;
    const Value* document = mapLookup(*params, "textDocument");
    if (!document) return false;
    const Value* uriValue = mapLookup(*document, "uri");
    if (!uriValue || !uriValue->isString() || !uriValue->stringVal) return false;
    uri = *uriValue->stringVal;
    return true;
}

bool extractTextDocumentText(const Value* params, std::string& uri, std::string& text) {
    if (!params) return false;
    const Value* document = mapLookup(*params, "textDocument");
    if (!document) return false;
    const Value* uriValue = mapLookup(*document, "uri");
    const Value* textValue = mapLookup(*document, "text");
    if (!uriValue || !uriValue->isString() || !uriValue->stringVal) return false;
    if (!textValue || !textValue->isString() || !textValue->stringVal) return false;
    uri = *uriValue->stringVal;
    text = *textValue->stringVal;
    return true;
}

bool extractChangedText(const Value* params, std::string& uri, const std::string& baseText,
                        std::string& text) {
    if (!params) return false;
    if (!extractUri(params, uri)) return false;
    const Value* changes = mapLookup(*params, "contentChanges");
    if (!changes || !changes->isArray() || !changes->arrayVal) return false;
    std::string current = baseText;
    bool found = false;
    for (const Value& change : *changes->arrayVal) {
        const Value* textValue = mapLookup(change, "text");
        if (!textValue || !textValue->isString() || !textValue->stringVal) continue;
        const Value* range = mapLookup(change, "range");
        if (range && range->isMap()) {
            const Value* start = mapLookup(*range, "start");
            const Value* end = mapLookup(*range, "end");
            if (!start || !end) continue;
            const Value* sl = mapLookup(*start, "line");
            const Value* sc = mapLookup(*start, "character");
            const Value* el = mapLookup(*end, "line");
            const Value* ec = mapLookup(*end, "character");
            if (!sl || !sc || !el || !ec) continue;
            current = applyDocumentChange(current, valueInt(*sl), valueInt(*sc),
                                          valueInt(*el), valueInt(*ec), *textValue->stringVal);
        } else {
            current = *textValue->stringVal;
        }
        found = true;
    }
    text = std::move(current);
    return found;
}

bool extractPosition(const Value* params, int64_t& line, int64_t& character) {
    if (!params) return false;
    const Value* position = mapLookup(*params, "position");
    if (!position) return false;
    const Value* lineValue = mapLookup(*position, "line");
    const Value* characterValue = mapLookup(*position, "character");
    if (!lineValue || !characterValue) return false;
    line = valueInt(*lineValue, -1);
    character = valueInt(*characterValue, -1);
    return line >= 0 && character >= 0;
}

constexpr size_t kMaxWorkspaceFiles = 256;
constexpr size_t kMaxWorkspaceBytes = 4 * 1024 * 1024;
constexpr size_t kMaxDocumentBytes = 4 * 1024 * 1024;
constexpr size_t kMaxOpenDocuments = 256;
constexpr int kMaxWorkspaceDepth = 8;

void scanWorkspaceDirectory(const std::string& directory, int depth,
                            std::unordered_map<std::string, std::string>& workspace,
                            size_t& files, size_t& bytes) {
    if (depth > kMaxWorkspaceDepth || files >= kMaxWorkspaceFiles || bytes >= kMaxWorkspaceBytes) return;
    for (const std::string& name : nevaarize::path_util::listDirectoryNames(directory)) {
        if (files >= kMaxWorkspaceFiles || bytes >= kMaxWorkspaceBytes) return;
        if (name.empty() || name[0] == '.') continue;
        if (name == "build" || name == "bin" || name == "dist" || name == "node_modules") continue;
        std::string path = nevaarize::path_util::joinPath(directory, name);
        if (nevaarize::path_util::isDirectoryLink(path)) continue;
        if (nevaarize::path_util::isDirectory(path)) {
            scanWorkspaceDirectory(path, depth + 1, workspace, files, bytes);
            continue;
        }
        if (!nevaarize::path_util::isRegularFile(path) ||
            nevaarize::path_util::extension(path) != ".nva") continue;
        int64_t size = nevaarize::path_util::fileSize(path);
        if (size <= 0 || static_cast<size_t>(size) > kMaxDocumentBytes ||
            bytes + static_cast<size_t>(size) > kMaxWorkspaceBytes) continue;
        std::string source;
        if (!nevaarize::stdio_io::readFile(path, source)) continue;
        std::string normalized = nevaarize::path_util::weaklyCanonical(path);
        workspace.emplace("file://" + normalized, std::move(source));
        ++files;
        bytes += static_cast<size_t>(size);
    }
}

std::string fullDocumentRangeJson(const std::string& source) {
    int64_t line = 0;
    size_t lastStart = 0;
    for (size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\n') {
            ++line;
            lastStart = i + 1;
        }
    }
    return "{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":" +
        nevaarize::formatDecimal(line) + ",\"character\":" +
        nevaarize::formatDecimal(static_cast<int64_t>(source.size() - lastStart)) + "}}";
}

bool validTextRange(const std::string& source, const Value* range) {
    if (!range || !range->isMap()) return false;
    const Value* start = mapLookup(*range, "start");
    const Value* end = mapLookup(*range, "end");
    if (!start || !end) return false;
    const Value* sl = mapLookup(*start, "line");
    const Value* sc = mapLookup(*start, "character");
    const Value* el = mapLookup(*end, "line");
    const Value* ec = mapLookup(*end, "character");
    if (!sl || !sc || !el || !ec) return false;
    int64_t startLine = valueInt(*sl, -1);
    int64_t startChar = valueInt(*sc, -1);
    int64_t endLine = valueInt(*el, -1);
    int64_t endChar = valueInt(*ec, -1);
    if (startLine < 0 || startChar < 0 || endLine < 0 || endChar < 0 || endLine < startLine ||
        startLine > 10000000 || endLine > 10000000) return false;
    int64_t lines = 0;
    for (char ch : source) if (ch == '\n') ++lines;
    return endLine <= lines;
}

std::string formatDocumentEdit(const std::string& source, std::string& error) {
    std::string formatted;
    if (!formatter::formatSource(source, formatted, error)) return "";
    if (formatted == source) return "[]";
    return "[{\"range\":" + fullDocumentRangeJson(source) +
        ",\"newText\":" + jsonQuote(formatted) + "}]";
}

std::unordered_map<std::string, std::string> mergedDocuments(
    const std::unordered_map<std::string, std::string>& open,
    const std::unordered_map<std::string, std::string>& workspace) {
    if (workspace.empty()) return open;
    auto merged = workspace;
    for (const auto& entry : open) merged[entry.first] = entry.second;
    return merged;
}

} // namespace

int runServer() {
    std::unordered_map<std::string, std::string> documents;
    std::unordered_map<std::string, std::string> workspaceDocuments;
    bool shutdownRequested = false;

    while (true) {
        std::string body;
        std::string transportError;
        ReadStatus status = readFramedMessage(body, transportError);
        if (status == ReadStatus::EndOfFile) return 0;
        if (status == ReadStatus::Error) return 1;

        Value message = nevaarize::stdlib::parseJSONString(body);
        if (!message.isMap() || !message.mapVal) {
            if (!writeFramedMessage(
                    "{\"jsonrpc\":\"2.0\",\"id\":null,\"error\":{\"code\":-32700,\"message\":" +
                    jsonQuote("Parse error") + "}}")) {
                return 1;
            }
            continue;
        }

        const Value* methodValue = mapLookup(message, "method");
        const Value* params = mapLookup(message, "params");
        std::string method = methodValue ? valueString(*methodValue) : "";
        bool hasId = false;
        std::string id = idToJson(message, hasId);
        bool isRequest = hasId;

        if (method == "exit") {
            return shutdownRequested ? 0 : 1;
        }
        if (method == "initialize") {
            if (isRequest) {
                if (params) {
                    const Value* rootUri = mapLookup(*params, "rootUri");
                    std::string rootPath = rootUri && rootUri->isString() && rootUri->stringVal
                        ? localPathFromUri(*rootUri->stringVal) : "";
                    if (!rootPath.empty() && rootPath[0] == '/' &&
                        nevaarize::path_util::isDirectory(rootPath)) {
                        size_t files = 0;
                        size_t bytes = 0;
                        scanWorkspaceDirectory(rootPath, 0, workspaceDocuments, files, bytes);
                    }
                }
                const std::string capabilities =
                    "{\"capabilities\":{\"textDocumentSync\":{\"openClose\":true,\"change\":2},"
                    "\"hoverProvider\":true,\"completionProvider\":{\"triggerCharacters\":[\".\"]},"
                    "\"definitionProvider\":true,\"referencesProvider\":true,"
                    "\"renameProvider\":true,\"documentSymbolProvider\":true,"
                    "\"workspaceSymbolProvider\":true,"
                    "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
                    "\"semanticTokensProvider\":{\"legend\":{\"tokenTypes\":[\"keyword\",\"function\",\"struct\",\"variable\"],\"tokenModifiers\":[]},\"full\":true},"
                    "\"codeActionProvider\":true,\"documentLinkProvider\":{\"resolveProvider\":false},"
                    "\"documentFormattingProvider\":true,\"documentRangeFormattingProvider\":true,"
                    "\"workspace\":{\"workspaceFolders\":{\"supported\":true,\"changeNotifications\":false}}},"
                    "\"serverInfo\":{\"name\":\"nevaarize\",\"version\":\"v0.11.1\"}}";
                if (!sendResult(id, capabilities)) return 1;
            }
            continue;
        }
        if (method == "initialized") continue;
        if (method == "shutdown") {
            shutdownRequested = true;
            if (isRequest && !sendResult(id, "null")) return 1;
            continue;
        }
        if (method == "textDocument/didOpen") {
            std::string uri;
            std::string text;
            if (!extractTextDocumentText(params, uri, text)) continue;
            if (text.size() > kMaxDocumentBytes ||
                (documents.count(uri) == 0 && documents.size() >= kMaxOpenDocuments)) {
                if (!writeFramedMessage(buildPublishDiagnostics(uri, text))) return 1;
                continue;
            }
            documents[uri] = text;
            if (!writeFramedMessage(buildPublishDiagnostics(uri, text))) return 1;
            continue;
        }
        if (method == "textDocument/didChange") {
            std::string uri;
            std::string text;
            std::string base;
            // Resolve the URI first so incremental ranges apply to the stored document.
            if (!extractUri(params, uri)) continue;
            auto existing = documents.find(uri);
            if (existing != documents.end()) base = existing->second;
            if (!extractChangedText(params, uri, base, text)) continue;
            if (text.size() > kMaxDocumentBytes) continue;
            documents[uri] = text;
            if (!writeFramedMessage(buildPublishDiagnostics(uri, text))) return 1;
            continue;
        }
        if (method == "textDocument/didClose") {
            std::string uri;
            if (!extractUri(params, uri)) continue;
            documents.erase(uri);
            if (!writeFramedMessage(buildPublishDiagnostics(uri, ""))) return 1;
            continue;
        }
        if (method == "textDocument/hover" || method == "textDocument/completion") {
            if (!isRequest) continue;
            std::string uri;
            if (!extractUri(params, uri)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            int64_t line = -1;
            int64_t character = -1;
            if (!extractPosition(params, line, character)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            auto found = documents.find(uri);
            if (found == documents.end()) {
                if (!sendResult(id, "null")) return 1;
                continue;
            }
            std::string result = method == "textDocument/hover"
                ? buildHoverResult(found->second, line, character)
                : buildCompletionResult(found->second, line, character);
            if (!sendResult(id, result)) return 1;
            continue;
        }
        if (method == "textDocument/documentSymbol") {
            if (!isRequest) continue;
            std::string uri;
            if (!extractUri(params, uri)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            auto found = documents.find(uri);
            std::string result = found == documents.end() ? "[]" : buildDocumentSymbolsResult(found->second);
            if (!sendResult(id, result)) return 1;
            continue;
        }
        if (method == "workspace/symbol") {
            if (!isRequest) continue;
            std::string query;
            if (params) {
                const Value* queryValue = mapLookup(*params, "query");
                if (queryValue) query = valueString(*queryValue);
            }
            if (!sendResult(id, buildWorkspaceSymbolsResult(
                    mergedDocuments(documents, workspaceDocuments), query))) return 1;
            continue;
        }
        if (method == "textDocument/semanticTokens/full") {
            if (!isRequest) continue;
            std::string uri;
            if (!extractUri(params, uri)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            auto found = documents.find(uri);
            if (!sendResult(id, found == documents.end() ? "{\"data\":[]}" : buildSemanticTokensResult(found->second))) return 1;
            continue;
        }
        if (method == "textDocument/documentLink") {
            if (!isRequest) continue;
            std::string uri;
            if (!extractUri(params, uri)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            auto found = documents.find(uri);
            if (found == documents.end()) found = workspaceDocuments.find(uri);
            std::string result = found == documents.end() ? "[]" : buildDocumentLinksResult(found->second, uri);
            if (!sendResult(id, result)) return 1;
            continue;
        }
        if (method == "textDocument/formatting" || method == "textDocument/rangeFormatting") {
            if (!isRequest) continue;
            std::string uri;
            if (!extractUri(params, uri)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            auto found = documents.find(uri);
            if (found == documents.end()) found = workspaceDocuments.find(uri);
            if (found == documents.end()) {
                if (!sendResult(id, "[]")) return 1;
                continue;
            }
            if (method == "textDocument/rangeFormatting") {
                const Value* range = params ? mapLookup(*params, "range") : nullptr;
                if (!validTextRange(found->second, range)) {
                    if (!sendError(id, -32602, "Invalid formatting range")) return 1;
                    continue;
                }
            }
            std::string error;
            std::string result = formatDocumentEdit(found->second, error);
            if (result.empty() && !error.empty()) {
                if (!sendError(id, -32603, error)) return 1;
                continue;
            }
            if (!sendResult(id, result)) return 1;
            continue;
        }
        if (method == "textDocument/codeAction") {
            if (!isRequest) continue;
            std::string uri;
            if (!extractUri(params, uri)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            auto found = documents.find(uri);
            if (found == documents.end()) found = workspaceDocuments.find(uri);
            std::string result = found == documents.end() ? "[]" : buildCodeActionsResult(found->second, uri, 0, 0);
            if (!sendResult(id, result)) return 1;
            continue;
        }
        if (method == "textDocument/definition" || method == "textDocument/references" ||
            method == "textDocument/rename" || method == "textDocument/signatureHelp") {
            if (!isRequest) continue;
            std::string uri;
            if (!extractUri(params, uri)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            int64_t line = -1;
            int64_t character = -1;
            if (!extractPosition(params, line, character)) {
                if (!sendError(id, -32602, "Invalid params")) return 1;
                continue;
            }
            auto found = documents.find(uri);
            if (found == documents.end()) {
                if (!sendResult(id, "null")) return 1;
                continue;
            }
            std::string result;
            auto allDocs = mergedDocuments(documents, workspaceDocuments);
            if (method == "textDocument/definition") {
                result = workspaceDocuments.empty()
                    ? buildDefinitionResult(found->second, uri, line, character)
                    : buildWorkspaceDefinitionResult(allDocs, uri, line, character);
            } else if (method == "textDocument/references") {
                result = workspaceDocuments.empty()
                    ? buildReferencesResult(found->second, uri, line, character)
                    : buildWorkspaceReferencesResult(allDocs, uri, line, character);
            } else if (method == "textDocument/signatureHelp") {
                result = buildSignatureHelpResult(found->second, line, character);
            } else {
                std::string newName;
                if (params) {
                    const Value* nameValue = mapLookup(*params, "newName");
                    if (nameValue) newName = valueString(*nameValue);
                }
                result = workspaceDocuments.empty()
                    ? buildRenameResult(found->second, uri, line, character, newName)
                    : buildWorkspaceRenameResult(allDocs, uri, line, character, newName);
            }
            if (!sendResult(id, result)) return 1;
            continue;
        }
        if (isRequest) {
            if (!sendError(id, -32601, "Method not found: " + method)) return 1;
        }
    }
}

} // namespace lsp
} // namespace nevaarize
