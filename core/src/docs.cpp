#include "docs.hpp"
#include "docs_internal.hpp"
#include "console.hpp"
#include "path_util.hpp"
#include "stdio_io.hpp"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace nevaarize::docs {

namespace {

using detail::ModuleDoc;

struct TopicDoc {
    std::string_view name;
    std::string_view aliases;
    std::string_view summary;
    std::string_view (*content)();
};

const TopicDoc kTopics[] = {
    {"overview", "intro introduction about", "What Nevaarize is, design principles, pipeline, and documentation map", &detail::overview},
    {"getting-started", "gettingstarted start quickstart quick-start", "Build, run, validate, and test Nevaarize programs", &detail::gettingStarted},
    {"cli", "commands usage options flags", "Complete command-line interface reference and docs command usage", &detail::cli},
    {"language", "syntax grammar spec", "Lexical rules, literals, operators, statements, functions, structs, exceptions, and imports", &detail::language},
    {"types", "type values memory runtime", "Value model, type tags, conversions, IEEE-754 rules, containers, GC, and async handles", &detail::types},
    {"stdlib", "standard-library libraries", "Built-in functions, standard library module directory, capabilities, and resource policy", &detail::stdlib},
    {"security", "capabilities sandbox safety", "Capability gating, resource limits, dependency policy, backend boundary, and process supervision", &detail::security},
    {"environment", "env limits resource-policy policy", "Complete NEVAARIZE_* environment variable and resource limit reference", &detail::environment},
    {"testing", "tests verify verification validation", "Sandbox test runner, gate matrix, and contribution workflow for tests", &detail::testing},
    {"internals", "architecture jit compiler gc", "Compiler, JIT, IR optimizer, evaluator oracle, GC, bridges, and invariants", &detail::internals},
    {"development", "dev workflow contributing contributor", "Repository workflow, task tracking, coding standards, and stdlib module checklist", &detail::development},
    {"examples", "samples sample", "Example corpus layout, counts, notable programs, and execution commands", &detail::examples},
    {"troubleshooting", "errors diagnostics faq", "Diagnostics, common failures, mode parity issues, and sandbox recovery", &detail::troubleshooting},
};

std::string asciiLower(std::string_view value) {
    std::string out(value);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    });
    return out;
}

std::vector<std::string_view> splitAliases(std::string_view aliases) {
    std::vector<std::string_view> out;
    size_t pos = 0;
    while (pos < aliases.size()) {
        while (pos < aliases.size() && aliases[pos] == ' ') ++pos;
        size_t start = pos;
        while (pos < aliases.size() && aliases[pos] != ' ') ++pos;
        if (pos > start) out.push_back(aliases.substr(start, pos - start));
    }
    return out;
}

const TopicDoc* findTopic(std::string_view name) {
    std::string lowered = asciiLower(name);
    for (const TopicDoc& topic : kTopics) {
        if (asciiLower(topic.name) == lowered) return &topic;
        for (std::string_view alias : splitAliases(topic.aliases)) {
            if (asciiLower(alias) == lowered) return &topic;
        }
    }
    return nullptr;
}

const ModuleDoc* findModule(std::string_view name) {
    std::string lowered = asciiLower(name);
    for (const ModuleDoc& module : detail::modules()) {
        if (asciiLower(module.name) == lowered) return &module;
    }
    return nullptr;
}

void printDivider() {
    nevaarize::console::out << "\n================================================================================\n";
}

void printTopicList() {
    nevaarize::console::out << "Nevaarize documentation topics:\n\n";
    for (const TopicDoc& topic : kTopics) {
        nevaarize::console::out << "  " << topic.name;
        size_t width = topic.name.size();
        for (; width < 18; ++width) nevaarize::console::out << ' ';
        nevaarize::console::out << topic.summary << "\n";
        if (!topic.aliases.empty()) {
            nevaarize::console::out << "      aliases: " << topic.aliases << "\n";
        }
    }
    nevaarize::console::out << "\nStandard library module topics (19):\n  ";
    bool first = true;
    for (const ModuleDoc& module : detail::modules()) {
        if (!first) nevaarize::console::out << ", ";
        first = false;
        nevaarize::console::out << module.name;
    }
    nevaarize::console::out << "\n\nCommands:\n";
    nevaarize::console::out << "  nevaarize docs                    Show the documentation index\n";
    nevaarize::console::out << "  nevaarize docs list               List topics, aliases, and modules\n";
    nevaarize::console::out << "  nevaarize docs <topic>            Print a topic or module guide\n";
    nevaarize::console::out << "  nevaarize docs module <name>      Print a standard library module reference\n";
    nevaarize::console::out << "  nevaarize docs stdlib <name>      Alias for docs module <name>\n";
    nevaarize::console::out << "  nevaarize docs search <query>     Search embedded topics and module summaries\n";
    nevaarize::console::out << "  nevaarize docs all                Print the complete embedded manual\n";
    nevaarize::console::out << "  nevaarize guide [topic]           Alias for nevaarize docs [topic]\n";
}

void printDocsUsage(const char* program) {
    const char* exe = program ? program : "nevaarize";
    nevaarize::console::out << "Nevaarize terminal documentation\n\n";
    nevaarize::console::out << "Usage:\n";
    nevaarize::console::out << "  " << exe << " docs [topic]\n";
    nevaarize::console::out << "  " << exe << " guide [topic]\n";
    nevaarize::console::out << "  " << exe << " docs list\n";
    nevaarize::console::out << "  " << exe << " docs all\n";
    nevaarize::console::out << "  " << exe << " docs search <query terms>\n";
    nevaarize::console::out << "  " << exe << " docs module <module-name>\n";
    nevaarize::console::out << "  " << exe << " docs stdlib <module-name>\n\n";
    nevaarize::console::out << "Environment:\n";
    nevaarize::console::out << "  NEVAARIZE_DOCS_DIR   Override the docs root used for canonical stdlib module pages.\n";
    nevaarize::console::out << "                       When unset, docs/stdlib is discovered relative to the binary or CWD.\n";
    nevaarize::console::out << "                       When set to a missing directory, embedded module summaries are used.\n";
}

void printModulesList() {
    const auto& mods = detail::modules();
    nevaarize::console::out << "Standard library modules (" << mods.size() << "):\n\n";
    for (const ModuleDoc& module : mods) {
        nevaarize::console::out << "  " << module.name;
        size_t width = module.name.size();
        for (; width < 14; ++width) nevaarize::console::out << ' ';
        nevaarize::console::out << module.summary << "\n";
    }
    nevaarize::console::out << "\nUse 'nevaarize docs module <name>' or 'nevaarize docs <name>' for a module reference.\n";
}

std::string executableDir(const char* program) {
    char buffer[4096];
    ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length > 0) {
        buffer[length] = '\0';
        std::string path(buffer);
        size_t slash = path.rfind('/');
        return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
    }
    if (program) {
        std::string path(program);
        size_t slash = path.rfind('/');
        return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
    }
    return ".";
}

std::string findDocsRoot(const char* program) {
    if (const char* overrideDir = std::getenv("NEVAARIZE_DOCS_DIR")) {
        if (*overrideDir != '\0') return std::string(overrideDir);
    }
    std::vector<std::string> candidates;
    std::string binDir = executableDir(program);
    std::string repoRoot = nevaarize::path_util::parentPath(binDir);
    if (!repoRoot.empty()) {
        candidates.push_back(nevaarize::path_util::joinPath(repoRoot, "docs"));
    }
    candidates.push_back(nevaarize::path_util::joinPath(binDir, "../share/nevaarize/docs"));
    candidates.push_back(nevaarize::path_util::joinPath(binDir, "docs"));
    std::string cwd = nevaarize::path_util::currentPath();
    if (!cwd.empty()) {
        candidates.push_back(nevaarize::path_util::joinPath(cwd, "docs"));
    }
    for (const std::string& candidate : candidates) {
        std::string stdlibDir = nevaarize::path_util::joinPath(candidate, "stdlib");
        if (nevaarize::path_util::exists(stdlibDir)) return candidate;
    }
    return "";
}

void printModuleDoc(const ModuleDoc& module, const char* program) {
    std::string docsRoot = findDocsRoot(program);
    if (!docsRoot.empty()) {
        std::string path = nevaarize::path_util::joinPath(
            nevaarize::path_util::joinPath(docsRoot, "stdlib"),
            std::string(module.name) + ".md");
        std::string content;
        if (nevaarize::stdio_io::readFile(path, content) && !content.empty()) {
            nevaarize::console::out << content;
            if (content.back() != '\n') nevaarize::console::out << "\n";
            return;
        }
    }
    nevaarize::console::out << module.content;
    if (module.content.empty() || module.content.back() != '\n') {
        nevaarize::console::out << "\n";
    }
}

void printAll() {
    bool first = true;
    for (const TopicDoc& topic : kTopics) {
        if (!first) printDivider();
        first = false;
        nevaarize::console::out << topic.content();
        if (topic.content().empty() || topic.content().back() != '\n') {
            nevaarize::console::out << "\n";
        }
    }
    for (const ModuleDoc& module : detail::modules()) {
        printDivider();
        nevaarize::console::out << module.content;
        if (module.content.empty() || module.content.back() != '\n') {
            nevaarize::console::out << "\n";
        }
    }
}

void printSearch(const std::string& query) {
    std::string needle = asciiLower(query);
    size_t matches = 0;
    auto searchContent = [&](std::string_view label, std::string_view content) {
        if (content.empty()) return;
        std::vector<std::string> hits;
        size_t pos = 0;
        while (pos < content.size()) {
            size_t end = content.find('\n', pos);
            if (end == std::string_view::npos) end = content.size();
            std::string_view line = content.substr(pos, end - pos);
            if (asciiLower(line).find(needle) != std::string::npos) {
                std::string text(line);
                if (text.size() > 180) text = text.substr(0, 177) + "...";
                hits.push_back(std::move(text));
                if (hits.size() >= 8) break;
            }
            pos = end + 1;
        }
        if (!hits.empty()) {
            ++matches;
            nevaarize::console::out << "\n[" << label << "]\n";
            for (const std::string& hit : hits) nevaarize::console::out << "  " << hit << "\n";
        }
    };
    for (const TopicDoc& topic : kTopics) {
        bool metaMatch = asciiLower(topic.name).find(needle) != std::string::npos ||
                         asciiLower(topic.summary).find(needle) != std::string::npos ||
                         asciiLower(topic.aliases).find(needle) != std::string::npos;
        if (metaMatch) {
            ++matches;
            nevaarize::console::out << "\n[" << topic.name << "]\n  " << topic.summary << "\n";
        }
        searchContent(topic.name, topic.content());
    }
    for (const ModuleDoc& module : detail::modules()) {
        bool metaMatch = asciiLower(module.name).find(needle) != std::string::npos ||
                         asciiLower(module.summary).find(needle) != std::string::npos;
        if (metaMatch) {
            ++matches;
            nevaarize::console::out << "\n[module " << module.name << "]\n  " << module.summary << "\n";
        }
        searchContent(std::string("module ") + std::string(module.name), module.content);
    }
    if (matches == 0) {
        nevaarize::console::out << "No documentation matches '" << query << "'.\n";
    } else {
        nevaarize::console::out << "\nFound " << matches << " matching section(s) for '" << query << "'.\n";
    }
}

int unknownTopic(const std::string& token, const char* program) {
    nevaarize::console::err << "Unknown documentation topic: " << token << "\n";
    nevaarize::console::err << "Run '" << (program ? program : "nevaarize") << " docs list' to see topics and modules.\n";
    return 1;
}

} // namespace

int runDocs(const std::vector<std::string>& args, const char* program) {
    if (args.empty()) {
        printTopicList();
        return 0;
    }
    std::string command = asciiLower(args[0]);
    if (command == "-h" || command == "--help" || command == "help") {
        printDocsUsage(program);
        return 0;
    }
    if (command == "list" || command == "topics" || command == "index") {
        printTopicList();
        return 0;
    }
    if (command == "all") {
        printAll();
        return 0;
    }
    if (command == "search") {
        if (args.size() < 2) {
            nevaarize::console::err << "Usage: " << (program ? program : "nevaarize") << " docs search <query terms>\n";
            return 1;
        }
        std::string query = args[1];
        for (size_t i = 2; i < args.size(); ++i) {
            query += " ";
            query += args[i];
        }
        printSearch(query);
        return 0;
    }
    if (command == "module" || command == "modules") {
        if (command == "modules") {
            printModulesList();
            return 0;
        }
        if (args.size() < 2) {
            printModulesList();
            return 1;
        }
        const ModuleDoc* module = findModule(args[1]);
        if (!module) return unknownTopic(args[1], program);
        printModuleDoc(*module, program);
        return 0;
    }
    if (command == "stdlib" && args.size() > 1) {
        const ModuleDoc* module = findModule(args[1]);
        if (!module) return unknownTopic(args[1], program);
        printModuleDoc(*module, program);
        return 0;
    }
    if (const ModuleDoc* module = findModule(args[0])) {
        printModuleDoc(*module, program);
        return 0;
    }
    if (const TopicDoc* topic = findTopic(args[0])) {
        nevaarize::console::out << topic->content();
        if (topic->content().empty() || topic->content().back() != '\n') {
            nevaarize::console::out << "\n";
        }
        return 0;
    }
    return unknownTopic(args[0], program);
}

} // namespace nevaarize::docs
