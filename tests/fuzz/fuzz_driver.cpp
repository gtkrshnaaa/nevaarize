#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

int main(int argc, char* argv[]) {
    std::string corpusDir = (argc > 1) ? argv[1] : "";
    int maxTimeSec = 10;
    size_t maxLen = 4096;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("-max_total_time=", 0) == 0) {
            maxTimeSec = std::max(1, std::atoi(arg.substr(16).c_str()));
        } else if (arg.rfind("-max_len=", 0) == 0) {
            maxLen = static_cast<size_t>(std::max(16, std::atoi(arg.substr(9).c_str())));
        }
    }

    std::vector<std::vector<uint8_t>> seeds;
    if (!corpusDir.empty() && fs::exists(corpusDir) && fs::is_directory(corpusDir)) {
        for (const auto& entry : fs::directory_iterator(corpusDir)) {
            if (entry.is_regular_file()) {
                std::ifstream in(entry.path(), std::ios::binary);
                std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)),
                                         std::istreambuf_iterator<char>());
                if (!buf.empty()) seeds.push_back(std::move(buf));
            }
        }
    }

    if (seeds.empty()) {
        std::string s1 = "x = 1 + 2; print(x)\n";
        std::string s2 = "function f(a) { return a * 2 }; print(f(5))\n";
        seeds.emplace_back(s1.begin(), s1.end());
        seeds.emplace_back(s2.begin(), s2.end());
    }

    std::mt19937_64 rng(0x4E45564146555A5AULL);
    auto start = std::chrono::steady_clock::now();
    size_t runs = 0;

    while (true) {
        auto now = std::chrono::steady_clock::now();
        double elapsed = std::chrono::duration<double>(now - start).count();
        if (elapsed >= static_cast<double>(maxTimeSec)) break;

        std::vector<uint8_t> input = seeds[rng() % seeds.size()];
        size_t mutations = 1 + (rng() % 8);
        for (size_t m = 0; m < mutations; ++m) {
            uint64_t kind = rng() % 3;
            if (kind == 0 && !input.empty()) {
                input[rng() % input.size()] = static_cast<uint8_t>(rng() & 0xFF);
            } else if (kind == 1 && input.size() < maxLen) {
                input.insert(input.begin() + static_cast<ptrdiff_t>(rng() % (input.size() + 1)),
                             static_cast<uint8_t>(rng() & 0xFF));
            } else if (kind == 2 && input.size() > 1) {
                input.erase(input.begin() + static_cast<ptrdiff_t>(rng() % input.size()));
            }
        }
        if (input.size() > maxLen) input.resize(maxLen);

        LLVMFuzzerTestOneInput(input.data(), input.size());
        runs++;
    }

    std::cout << "[OK] Portable fuzzer completed " << runs << " mutations in "
              << maxTimeSec << "s with 0 crashes." << std::endl;
    return 0;
}
