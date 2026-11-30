#include "lexer.hpp"
#include "parser.hpp"
#include "jit.hpp"
#include <cstdint>
#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

namespace {

struct ByteCursor {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;

    uint8_t nextU8() {
        if (size == 0) return 0;
        uint8_t v = data[pos % size];
        pos++;
        return v;
    }

    int64_t nextRange(int64_t lo, int64_t hi) {
        if (hi <= lo) return lo;
        uint64_t span = static_cast<uint64_t>(hi - lo + 1);
        uint64_t v = (static_cast<uint64_t>(nextU8()) << 8) | nextU8();
        return lo + static_cast<int64_t>(v % span);
    }
};

std::string buildStructuredProgram(const uint8_t* data, size_t size) {
    ByteCursor cur{data, size, 0};
    std::ostringstream oss;

    oss << "struct Pair { left, right }\n";
    oss << "func step(a, b) {\n";
    oss << "    return (a + b) ^ 3\n";
    oss << "}\n";
    oss << "try {\n";

    int numVars = static_cast<int>(cur.nextRange(4, 16));
    for (int i = 0; i < numVars; ++i) {
        int64_t initVal = cur.nextRange(-25, 25);
        if (cur.nextU8() % 4 == 0) {
            oss << "    v" << i << " = " << initVal << ".5\n";
        } else {
            oss << "    v" << i << " = " << initVal << "\n";
        }
    }

    oss << "    arr = [1, 2, 3]\n";
    oss << "    mp = {\"a\": 10, \"b\": 20}\n";
    oss << "    pr = Pair(10, 20)\n";

    int numStmts = static_cast<int>(cur.nextRange(4, 16));
    const char* ops[] = {"+", "-", "*", "&", "|", "^", "<", "==", "!="};

    for (int s = 0; s < numStmts; ++s) {
        uint8_t kind = cur.nextU8() % 6;
        int lhs = static_cast<int>(cur.nextRange(0, numVars - 1));
        int rhs1 = static_cast<int>(cur.nextRange(0, numVars - 1));
        int rhs2 = static_cast<int>(cur.nextRange(0, numVars - 1));
        const char* op = ops[cur.nextU8() % (sizeof(ops) / sizeof(ops[0]))];

        if (kind == 0) {
            oss << "    v" << lhs << " = v" << rhs1 << " " << op << " v" << rhs2 << "\n";
        } else if (kind == 1) {
            int64_t lim = cur.nextRange(0, 9);
            oss << "    for (li" << s << " in Range(0, " << lim << ")) {\n";
            oss << "        v" << lhs << " = v" << lhs << " + 1\n";
            oss << "    }\n";
        } else if (kind == 2) {
            oss << "    if (v" << rhs1 << " > 0) {\n";
            oss << "        v" << lhs << " = step(v" << rhs1 << ", v" << rhs2 << ")\n";
            oss << "    } else {\n";
            oss << "        v" << lhs << " = pr.left + pr.right\n";
            oss << "    }\n";
        } else if (kind == 3) {
            oss << "    arr.push(v" << rhs1 << ")\n";
            oss << "    if (arr.size() > 1) { v" << lhs << " = arr[0] }\n";
        } else if (kind == 4) {
            oss << "    mp[\"k\"] = v" << rhs1 << "\n";
            oss << "    pr.left = v" << rhs2 << "\n";
        } else {
            oss << "    if (v" << rhs1 << " == 0) { throw \"fuzzThrow\" }\n";
            oss << "    v" << lhs << " = 100 / v" << rhs1 << "\n";
        }
    }

    oss << "} catch (fuzzErr) {\n";
    oss << "    caught = 1\n";
    oss << "}\n";
    return oss.str();
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data || size == 0 || size > 4096) {
        return 0;
    }

    std::string source = buildStructuredProgram(data, size);

    nevaarize::Lexer lexer(source);
    auto tokens = lexer.tokenize();
    if (!lexer.errors().empty()) {
        return 0;
    }

    nevaarize::Parser parser(tokens, source);
    parser.parse();
    if (parser.hasErrors()) {
        return 0;
    }

    try {
        auto ast = std::make_shared<nevaarize::AST>(std::move(parser.getAST()));
        nevaarize::JIT jit;
        auto fn = jit.compile(*ast);
        if (fn) {
            jit.execute(fn);
        }
    } catch (...) {
    }
    return 0;
}
