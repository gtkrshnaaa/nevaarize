/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * IO.cpp - Nevaarize IO Standard Library Implementation
 *
 * Input/Output functions.
 */

#include "io.hpp"
#include "harness.hpp"
#include <iostream>
#include <fstream>
#include <sstream>

namespace nevaarize {
namespace stdlib {

std::unordered_map<std::string, NativeFunction> getIOLibrary() {
    std::unordered_map<std::string, NativeFunction> funcs;

    funcs["Println"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        for (size_t i = 0; i < args.size(); ++i) {
            if (i > 0) std::cout << " ";
            std::cout << args[i].toString();
        }
        std::cout << std::endl;
        return Value::nil();
    };

    funcs["Write"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        for (size_t i = 0; i < args.size(); ++i) {
            if (i > 0) std::cout << " ";
            std::cout << args[i].toString();
        }
        std::cout.flush();
        return Value::nil();
    };

    funcs["Input"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!args.empty()) {
            std::cout << args[0].toString();
            std::cout.flush();
        }
        std::string line;
        std::getline(std::cin, line);
        return Value::fromString(line);
    };

    funcs["ReadLine"] = [](Evaluator&, const std::vector<Value>&) -> Value {
        std::string line;
        if (std::getline(std::cin, line)) {
            return Value::fromString(line);
        }
        return Value::nil();
    };

    funcs["ReadFile"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) return Value::fromString("");
        if (args.empty() || !args[0].isString() || !args[0].stringVal) {
            return Value::fromString("");
        }
        
        std::ifstream file(*args[0].stringVal, std::ios::binary);
        if (!file) {
            return Value::fromString("");
        }
        
        std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        return Value::fromString(std::move(content));
    };

    funcs["WriteFile"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE)) return Value::fromInt(0);
        if (args.size() < 2 || !args[0].isString() || !args[1].isString() ||
            !args[0].stringVal || !args[1].stringVal) {
            return Value::fromInt(0);
        }
        
        std::ofstream file(*args[0].stringVal, std::ios::binary);
        if (!file) {
            return Value::fromInt(0);
        }
        
        file.write(args[1].stringVal->data(), static_cast<std::streamsize>(args[1].stringVal->size()));
        return Value::fromInt(file.good() ? 1 : 0);
    };

    funcs["AppendFile"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE)) return Value::fromInt(0);
        if (args.size() < 2 || !args[0].isString() || !args[1].isString() ||
            !args[0].stringVal || !args[1].stringVal) {
            return Value::fromInt(0);
        }
        
        std::ofstream file(*args[0].stringVal, std::ios::binary | std::ios::app);
        if (!file) {
            return Value::fromInt(0);
        }
        
        file.write(args[1].stringVal->data(), static_cast<std::streamsize>(args[1].stringVal->size()));
        return Value::fromInt(file.good() ? 1 : 0);
    };

    funcs["FileExists"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) return Value::fromInt(0);
        if (args.empty() || !args[0].isString() || !args[0].stringVal) {
            return Value::fromInt(0);
        }
        
        std::ifstream file(*args[0].stringVal, std::ios::binary);
        return Value::fromInt(file.good() ? 1 : 0);
    };

    return funcs;
}

} // namespace stdlib
} // namespace nevaarize
