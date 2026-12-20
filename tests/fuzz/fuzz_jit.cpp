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

    oss << "import stdlib string as s\n";
    oss << "import stdlib json as j\n";
    oss << "import stdlib buffer as b\n";
    oss << "import stdlib math as m\n";
    oss << "import stdlib crypto as c\n";
    oss << "struct Pair { left, right }\n";
    oss << "struct Box { tag, pair }\n";
    oss << "function step(a, b) {\n";
    oss << "    return ((a + b) ^ 3) - (a & 7)\n";
    oss << "}\n";
    oss << "function recSum(n, depth) {\n";
    oss << "    if (depth <= 0 || n <= 0) { return 0 }\n";
    oss << "    return n + recSum(n - 1, depth - 1)\n";
    oss << "}\n";
    oss << "function choose(v) {\n";
    oss << "    if (v >= 0) { return v }\n";
    oss << "    return 0 - v\n";
    oss << "}\n";
    oss << "async function asyncMix(x, y) {\n";
    oss << "    localArr = [x, y, x + y]\n";
    oss << "    return localArr[0] + localArr[2]\n";
    oss << "}\n";
    oss << "finCount = 0\n";
    oss << "try {\n";

    int numVars = static_cast<int>(cur.nextRange(5, 16));
    for (int i = 0; i < numVars; ++i) {
        int64_t initVal = cur.nextRange(-30, 30);
        uint8_t kind = cur.nextU8() % 6;
        if (kind == 0) {
            oss << "    v" << i << " = " << initVal << ".5\n";
        } else if (kind == 1) {
            oss << "    v" << i << " = " << ((initVal & 1) ? "true" : "false") << "\n";
        } else {
            oss << "    v" << i << " = " << initVal << "\n";
        }
    }

    oss << "    arr = [1, 2, 3, 4]\n";
    oss << "    mp = {\"a\": 10, \"b\": 20}\n";
    oss << "    pr = Pair(10, 20)\n";
    oss << "    bx = Box(\"root\", pr)\n";
    oss << "    sVal = \"fuzz\"\n";
    oss << "    jVal = \"{\\\"a\\\": [1, 2, 3], \\\"b\\\": true}\"\n";
    oss << "    cVal = \"abc\"\n";

    int numStmts = static_cast<int>(cur.nextRange(8, 24));
    const char* ops[] = {
        "+", "-", "*", "&", "|", "^", "<<", ">>", "<", "<=", ">", ">=", "==", "!="
    };

    for (int s = 0; s < numStmts; ++s) {
        uint8_t kind = cur.nextU8() % 16;
        int lhs = static_cast<int>(cur.nextRange(0, numVars - 1));
        int rhs1 = static_cast<int>(cur.nextRange(0, numVars - 1));
        int rhs2 = static_cast<int>(cur.nextRange(0, numVars - 1));
        int rhs3 = static_cast<int>(cur.nextRange(0, numVars - 1));
        const char* op = ops[cur.nextU8() % (sizeof(ops) / sizeof(ops[0]))];
        bool negate = (cur.nextU8() % 5) == 0;

        if (kind == 0) {
            oss << "    v" << lhs << " = " << (negate ? "-" : "")
                << "((v" << rhs1 << " " << op << " v" << rhs2
                << ") + (v" << rhs3 << " ^ 5))\n";
        } else if (kind == 1) {
            int64_t lim = cur.nextRange(0, 8);
            oss << "    for (li" << s << " in Range(0, " << lim << ")) {\n";
            oss << "        if (li" << s << " == 2) { continue }\n";
            oss << "        if (li" << s << " == 6) { break }\n";
            oss << "        v" << lhs << " = v" << lhs << " + li" << s << "\n";
            oss << "    }\n";
        } else if (kind == 2) {
            int64_t wlim = cur.nextRange(1, 6);
            oss << "    wi" << s << " = 0\n";
            oss << "    while (wi" << s << " < " << wlim << ") {\n";
            oss << "        wi" << s << " = wi" << s << " + 1\n";
            oss << "        if (wi" << s << " == 4) { break }\n";
            oss << "        v" << lhs << " = v" << lhs << " + wi" << s << "\n";
            oss << "    }\n";
        } else if (kind == 3) {
            oss << "    if (v" << rhs1 << " > 0) {\n";
            oss << "        v" << lhs << " = step(v" << rhs1 << ", v" << rhs2 << ")\n";
            oss << "    } else {\n";
            oss << "        v" << lhs << " = recSum(5, 6) + bx.pair.left + choose(v" << rhs3 << ")\n";
            oss << "    }\n";
        } else if (kind == 4) {
            oss << "    arr.push(v" << rhs1 << ")\n";
            oss << "    for (el" << s << " in arr) { v" << lhs << " = v" << lhs << " + el" << s << " }\n";
            oss << "    if (arr.size() > 5) { arr.pop() }\n";
        } else if (kind == 5) {
            oss << "    mp[\"k" << (s % 4) << "\"] = v" << rhs1 << "\n";
            oss << "    pr.left = v" << rhs2 << "\n";
            oss << "    if (mp.has(\"a\")) { v" << lhs << " = mp[\"a\"] + mp.size() }\n";
        } else if (kind == 6) {
            oss << "    h" << s << " = asyncMix(v" << rhs1 << ", v" << rhs2 << ")\n";
            oss << "    v" << lhs << " = await h" << s << "\n";
        } else if (kind == 7) {
            oss << "    sVal = sVal + v" << rhs1 << "\n";
            oss << "    v" << lhs << " = -v" << rhs2 << " + (!v" << rhs3 << ")\n";
        } else if (kind == 8) {
            oss << "    try {\n";
            oss << "        if (v" << rhs1 << " == 0) { throw \"fuzzThrow\" }\n";
            oss << "        v" << lhs << " = 100 / v" << rhs1 << "\n";
            oss << "    } catch (innerErr" << s << ") {\n";
            oss << "        v" << lhs << " = -1\n";
            oss << "    } finally {\n";
            oss << "        finCount = finCount + 1\n";
            oss << "    }\n";
        } else if (kind == 9) {
            oss << "    arr[0] = v" << rhs1 << "\n";
            oss << "    dyn" << s << " = [v" << rhs1 << ", v" << rhs2 << ", v" << rhs3 << "]\n";
            oss << "    v" << lhs << " = arr[0] + dyn" << s << "[1]\n";
        } else if (kind == 10) {
            oss << "    pr.right = v" << rhs1 << "\n";
            oss << "    bx.tag = \"tag" << (s % 3) << "\"\n";
            oss << "    v" << lhs << " = bx.pair.left + pr.right + bx.pair.right\n";
        } else if (kind == 11) {
            oss << "    sVal = s.replace(sVal, \"u\", \"U\")\n";
            oss << "    joined" << s << " = s.join([\"a\", \"b\", \"c\"], \"-\")\n";
            oss << "    sp" << s << " = s.split(joined" << s << ", \"-\")\n";
            oss << "    v" << lhs << " = s.byteLength(joined" << s << ") + s.indexOf(joined" << s << ", \"b\")\n";
            oss << "    if (s.contains(joined" << s << ", \"c\") == 1) { v" << lhs << " = v" << lhs << " + len(sp" << s << ") }\n";
        } else if (kind == 12) {
            oss << "    jParsed" << s << " = j.ParseJSONString(jVal)\n";
            oss << "    if (j.IsValid(jVal) == 1) { v" << lhs << " = v" << lhs << " + s.byteLength(j.Stringify(jParsed" << s << ")) }\n";
            oss << "    jTok" << s << " = j.Tokenize(jVal)\n";
            oss << "    v" << lhs << " = v" << lhs << " + jTok" << s << ".size()\n";
        } else if (kind == 13) {
            oss << "    buf" << s << " = b.create(8)\n";
            oss << "    b.append(buf" << s << ", \"ab\")\n";
            oss << "    b.appendInt(buf" << s << ", v" << rhs1 << ")\n";
            oss << "    b.appendChar(buf" << s << ", 65 + (v" << rhs2 << " & 7))\n";
            oss << "    bufText" << s << " = b.toString(buf" << s << ")\n";
            oss << "    v" << lhs << " = s.byteLength(bufText" << s << ")\n";
            oss << "    b.free(buf" << s << ")\n";
        } else if (kind == 14) {
            oss << "    if (m.Sqrt(16.0) == 4.0) { v" << lhs << " = v" << lhs << " + 1 }\n";
            oss << "    digest" << s << " = c.SHA256Hex(cVal)\n";
            oss << "    if (len(digest" << s << ") != 64) { v" << lhs << " = v" << lhs << " - 1 }\n";
            oss << "    if (c.ConstantTimeEqual(\"abc\", cVal) != 1) { v" << lhs << " = v" << lhs << " - 1 }\n";
        } else {
            oss << "    nested" << s << " = [1, 2, 3]\n";
            oss << "    for (ni" << s << " in nested" << s << ") {\n";
            oss << "        if (ni" << s << " == 2) { continue }\n";
            oss << "        v" << lhs << " = v" << lhs << " + ni" << s << "\n";
            oss << "    }\n";
            oss << "    if (finCount >= 0) { finCount = finCount + 0 }\n";
        }
    }

    oss << "} catch (fuzzErr) {\n";
    oss << "    caught = 1\n";
    oss << "} finally {\n";
    oss << "    finCount = finCount + 1\n";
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
