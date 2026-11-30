#include "lexer.hpp"
#include "parser.hpp"
#include "grammar.hpp"
#include <cstdint>
#include <cstddef>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data || size > 16384) {
        return 0;
    }

    std::string source(reinterpret_cast<const char*>(data), size);

    nevaarize::Lexer lexer(source);
    auto tokens = lexer.tokenize();

    if (lexer.errors().empty()) {
        nevaarize::Parser parser(tokens, source);
        parser.parse();
    }

    nevaarize::GrammarChecker checker;
    checker.analyzeSource(source, "<fuzz>");
    return 0;
}
