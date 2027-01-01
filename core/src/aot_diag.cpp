/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * aot_diag.cpp - Structured compile-time diagnostic rendering for `nevaarize build`.
 */

#include "aot_diag.hpp"
#include "console.hpp"

#include <cctype>
#include <string>
#include <vector>

namespace nevaarize {
namespace aot {

namespace {

std::string getSourceLine(const std::string& source, int32_t lineNo) {
    if (lineNo <= 0 || source.empty()) return "";
    int32_t cur = 1;
    size_t start = 0;
    while (start <= source.size()) {
        size_t nl = source.find('\n', start);
        size_t end = (nl == std::string::npos) ? source.size() : nl;
        if (cur == lineNo) {
            if (end > start && source[end - 1] == '\r') --end;
            return source.substr(start, end - start);
        }
        if (nl == std::string::npos) break;
        start = nl + 1;
        ++cur;
    }
    return "";
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static constexpr char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(hex[(c >> 4) & 0xF]);
                    out.push_back(hex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

int32_t parseDigits(const std::string& s, size_t pos) {
    int32_t val = 0;
    bool any = false;
    while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) {
        val = val * 10 + (s[pos] - '0');
        any = true;
        ++pos;
    }
    return any ? val : 0;
}

} // namespace

void extractLineCol(const std::string& raw, int32_t& line, int32_t& col) {
    size_t lp = raw.find("Line ");
    if (lp != std::string::npos) {
        line = parseDigits(raw, lp + 5);
    }
    size_t cp = raw.find("Col ");
    if (cp != std::string::npos) {
        col = parseDigits(raw, cp + 4);
    }
}

void renderBuildDiagnostics(const std::vector<BuildDiagnostic>& diags,
                            const std::string& source,
                            bool jsonMode) {
    if (jsonMode) {
        console::err << "[";
        for (size_t i = 0; i < diags.size(); ++i) {
            const BuildDiagnostic& d = diags[i];
            if (i > 0) console::err << ",";
            console::err << "{\"severity\":\"" << jsonEscape(d.severity)
                         << "\",\"kind\":\"" << jsonEscape(d.kind)
                         << "\",\"rule\":\"" << jsonEscape(d.rule)
                         << "\",\"file\":\"" << jsonEscape(d.file)
                         << "\",\"line\":" << d.line
                         << ",\"column\":" << d.column
                         << ",\"message\":\"" << jsonEscape(d.message)
                         << "\",\"help\":\"" << jsonEscape(d.help) << "\"}";
        }
        console::err << "]" << console::endl;
        return;
    }

    for (const BuildDiagnostic& d : diags) {
        console::err << d.severity << "[" << d.rule << "]: " << d.message << console::endl;
        if (!d.file.empty()) {
            console::err << "  --> " << d.file;
            if (d.line > 0) {
                console::err << ":" << d.line;
                if (d.column > 0) console::err << ":" << d.column;
            }
            console::err << console::endl;
        }
        if (d.line > 0) {
            std::string srcLine = getSourceLine(source, d.line);
            if (!srcLine.empty()) {
                std::string numStr = std::to_string(d.line);
                std::string pad(numStr.size(), ' ');
                console::err << "  " << pad << " |" << console::endl;
                console::err << "  " << numStr << " | " << srcLine << console::endl;
                console::err << "  " << pad << " | ";
                int32_t col = d.column > 1 ? d.column - 1 : 0;
                if (static_cast<size_t>(col) > srcLine.size()) col = static_cast<int32_t>(srcLine.size());
                console::err << std::string(static_cast<size_t>(col), ' ') << "^" << console::endl;
            }
        }
        if (!d.help.empty()) {
            console::err << "  help: " << d.help << console::endl;
        }
        console::err << console::endl;
    }
}

void renderIceReport(const IceReport& report, bool jsonMode) {
    if (jsonMode) {
        console::err << "[{\"severity\":\"error\",\"kind\":\"ice\",\"rule\":\"ice.engine\""
                     << ",\"version\":\"v0.11.1\",\"target\":\"linux-x86_64\""
                     << ",\"phase\":\"" << jsonEscape(report.phase)
                     << "\",\"file\":\"" << jsonEscape(report.file)
                     << "\",\"mode\":\"" << jsonEscape(report.mode)
                     << "\",\"message\":\"" << jsonEscape(report.reason)
                     << "\",\"repro\":\"" << jsonEscape(report.reproCommand)
                     << "\",\"help\":\"this is a Nevaarize engine bug; save a minimal reproduction under tests/regressions/\"}]"
                     << console::endl;
        return;
    }
    console::err << "internal compiler error[ice.engine]: unexpected failure in Nevaarize engine" << console::endl;
    console::err << "  version : v0.11.1 (linux-x86_64)" << console::endl;
    console::err << "  phase   : " << report.phase << console::endl;
    console::err << "  file    : " << report.file << console::endl;
    console::err << "  mode    : " << report.mode << console::endl;
    console::err << "  reason  : " << report.reason << console::endl;
    if (!report.reproCommand.empty()) {
        console::err << "  repro   : " << report.reproCommand << console::endl;
    }
    console::err << "  note    : this is NOT a syntax error in your .nva file" << console::endl;
    console::err << "  help    : report this summary and add a minimal case under tests/regressions/" << console::endl;
}

void renderBuildSummary(size_t errorCount, size_t warningCount,
                        const std::string& file, bool jsonMode) {
    if (jsonMode) return;
    if (errorCount > 0) {
        console::err << "error: aborting build of " << file << " due to "
                     << errorCount << (errorCount == 1 ? " error" : " errors");
        if (warningCount > 0) {
            console::err << " (" << warningCount
                         << (warningCount == 1 ? " warning" : " warnings") << ")";
        }
        console::err << console::endl;
    } else if (warningCount > 0) {
        console::err << "warning: " << file << " emitted " << warningCount
                     << (warningCount == 1 ? " warning" : " warnings") << console::endl;
    }
}

} // namespace aot
} // namespace nevaarize
