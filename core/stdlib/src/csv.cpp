/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * CSV.cpp - Nevaarize CSV Standard Library Implementation
 *
 * RFC 4180 compliant CSV parser with relative path resolution.
 * All file paths are resolved relative to the source file directory.
 */

#include "csv.hpp"
#include "console.hpp"
#include "stdio_io.hpp"
#include "path_util.hpp"
#include "harness.hpp"

namespace nevaarize {
namespace stdlib {

namespace csv_internal {

/**
 * Parse a single CSV line into fields, handling quoted values.
 * Supports embedded commas, quotes, and newlines within quoted fields.
 */
std::vector<std::string> parseLine(const std::string& line, char delimiter = ',') {
    std::vector<std::string> fields;
    std::string field;
    bool inQuotes = false;

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];

        if (inQuotes) {
            if (c == '"') {
                // Check for escaped quote (double-quote)
                if (i + 1 < line.size() && line[i + 1] == '"') {
                    field += '"';
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                field += c;
            }
        } else {
            if (c == '"') {
                inQuotes = true;
            } else if (c == delimiter) {
                fields.push_back(field);
                field.clear();
            } else if (c == '\r') {
                // Skip carriage return (handle CRLF)
                continue;
            } else {
                field += c;
            }
        }
    }

    // Push the last field
    fields.push_back(field);
    return fields;
}

/**
 * Parse full CSV content string into a 2D vector of strings.
 */
std::vector<std::vector<std::string>> parseContent(const std::string& content) {
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool inQuotes = false;
    bool fieldQuoted = false;
    bool sawAny = false;

    auto finishRow = [&]() {
        row.push_back(field);
        bool emptyLine = row.size() == 1 && row[0].empty() && !fieldQuoted;
        field.clear();
        fieldQuoted = false;
        if (!emptyLine) rows.push_back(std::move(row));
        row.clear();
    };

    for (size_t i = 0; i < content.size(); ++i) {
        char c = content[i];
        sawAny = true;
        if (inQuotes) {
            if (c == '"') {
                if (i + 1 < content.size() && content[i + 1] == '"') {
                    field += '"';
                    ++i;
                } else {
                    inQuotes = false;
                }
            } else {
                field += c;
            }
            continue;
        }
        if (c == '"' && field.empty()) {
            inQuotes = true;
            fieldQuoted = true;
        } else if (c == ',') {
            row.push_back(field);
            field.clear();
            fieldQuoted = false;
        } else if (c == '\r') {
            if (i + 1 < content.size() && content[i + 1] == '\n') ++i;
            finishRow();
        } else if (c == '\n') {
            finishRow();
        } else {
            field += c;
        }
    }
    if (sawAny && (!field.empty() || !row.empty() || fieldQuoted)) {
        finishRow();
    }
    return rows;
}

/**
 * Convert parsed CSV data to Nevaarize Value (array of arrays of strings).
 */
Value toValue(const std::vector<std::vector<std::string>>& data) {
    std::vector<Value> rows;
    rows.reserve(data.size());

    for (const auto& row : data) {
        std::vector<Value> fields;
        fields.reserve(row.size());
        for (const auto& field : row) {
            fields.push_back(Value::fromString(field));
        }
        rows.push_back(Value::fromArray(std::move(fields)));
    }

    return Value::fromArray(std::move(rows));
}

} // namespace csv_internal


Value parseCSVFile(const std::string& filePath, const std::string& sourceDir) {
    if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) {
        return Value::fromArray({});
    }
    std::string resolvedPath;

    if (nevaarize::path_util::isAbsolute(filePath)) {
        resolvedPath = filePath;
    } else if (!sourceDir.empty()) {
        resolvedPath = nevaarize::path_util::joinPath(sourceDir, filePath);
    } else {
        resolvedPath = nevaarize::path_util::joinPath(nevaarize::path_util::currentPath(), filePath);
    }

    // Normalize the path (resolve .., . etc.)
    resolvedPath = nevaarize::path_util::weaklyCanonical(resolvedPath);

    if (!nevaarize::path_util::exists(resolvedPath)) {
        nevaarize::console::err << "CSV Error: File not found: " << resolvedPath << nevaarize::console::endl;
        return Value::fromArray({});
    }

    std::string content;
    if (!nevaarize::stdio_io::readFile(resolvedPath, content)) {
        nevaarize::console::err << "CSV Error: Cannot open file: " << resolvedPath << nevaarize::console::endl;
        return Value::fromArray({});
    }

    auto data = csv_internal::parseContent(content);
    return csv_internal::toValue(data);
}

Value parseCSVString(const std::string& csvContent) {
    auto data = csv_internal::parseContent(csvContent);
    return csv_internal::toValue(data);
}

std::unordered_map<std::string, NativeFunction> getCSVLibrary() {
    std::unordered_map<std::string, NativeFunction> funcs;

    funcs["ParseCSV"] = []([[maybe_unused]] Evaluator& eval,
                           const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].isString() || !args[0].stringVal) {
            return Value::fromArray({});
        }
        // Resolve path relative to current working directory (fallback)
        return parseCSVFile(*args[0].stringVal, "");
    };

    funcs["ParseCSVString"] = []([[maybe_unused]] Evaluator& eval,
                                 const std::vector<Value>& args) -> Value {
        if (args.empty() || !args[0].isString() || !args[0].stringVal) {
            return Value::fromArray({});
        }
        return parseCSVString(*args[0].stringVal);
    };

    return funcs;
}

} // namespace stdlib
} // namespace nevaarize
