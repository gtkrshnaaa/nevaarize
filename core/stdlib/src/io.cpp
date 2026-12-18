/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * IO.cpp - Nevaarize IO Standard Library Implementation
 *
 * Input/Output functions.
 */

#include "io.hpp"
#include "console.hpp"
#include "harness.hpp"
#include "stdio_io.hpp"

namespace nevaarize {
namespace stdlib {

std::unordered_map<std::string, NativeFunction> getIOLibrary() {
    std::unordered_map<std::string, NativeFunction> funcs;

    funcs["Println"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        for (size_t i = 0; i < args.size(); ++i) {
            if (i > 0) nevaarize::console::out << " ";
            nevaarize::console::out << args[i].toString();
        }
        nevaarize::console::out << nevaarize::console::endl;
        return Value::nil();
    };

    funcs["Write"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        for (size_t i = 0; i < args.size(); ++i) {
            if (i > 0) nevaarize::console::out << " ";
            nevaarize::console::out << args[i].toString();
        }
        nevaarize::console::out.flush();
        return Value::nil();
    };

    funcs["Input"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!args.empty()) {
            nevaarize::console::out << args[0].toString();
            nevaarize::console::out.flush();
        }
        std::string line;
        nevaarize::console::readLine(line);
        return Value::fromString(line);
    };

    funcs["ReadLine"] = [](Evaluator&, const std::vector<Value>&) -> Value {
        std::string line;
        if (nevaarize::console::readLine(line)) {
            return Value::fromString(line);
        }
        return Value::nil();
    };

    funcs["ReadFile"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) return Value::fromString("");
        if (args.empty() || !args[0].isString() || !args[0].stringVal) {
            return Value::fromString("");
        }
        
        std::string content;
        if (!nevaarize::stdio_io::readFile(*args[0].stringVal, content)) {
            return Value::fromString("");
        }
        return Value::fromString(std::move(content));
    };

    funcs["WriteFile"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE)) return Value::fromInt(0);
        if (args.size() < 2 || !args[0].isString() || !args[1].isString() ||
            !args[0].stringVal || !args[1].stringVal) {
            return Value::fromInt(0);
        }
        
        return Value::fromInt(nevaarize::stdio_io::writeFile(
            *args[0].stringVal, *args[1].stringVal, false) ? 1 : 0);
    };

    funcs["AppendFile"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE)) return Value::fromInt(0);
        if (args.size() < 2 || !args[0].isString() || !args[1].isString() ||
            !args[0].stringVal || !args[1].stringVal) {
            return Value::fromInt(0);
        }
        
        return Value::fromInt(nevaarize::stdio_io::writeFile(
            *args[0].stringVal, *args[1].stringVal, true) ? 1 : 0);
    };

    funcs["WriteFileAtomic"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_WRITE)) return Value::fromInt(0);
        if (args.size() < 2 || !args[0].isString() || !args[1].isString() ||
            !args[0].stringVal || !args[1].stringVal || args[0].stringVal->empty()) {
            return Value::fromInt(0);
        }
        return Value::fromInt(nevaarize::stdio_io::writeFileAtomic(
            *args[0].stringVal, *args[1].stringVal, 0600) ? 1 : 0);
    };

    funcs["FileExists"] = [](Evaluator&, const std::vector<Value>& args) -> Value {
        if (!nevaarize::stdlib::HarnessRuntime::instance().hasCapability(nevaarize::stdlib::CAP_FS_READ)) return Value::fromInt(0);
        if (args.empty() || !args[0].isString() || !args[0].stringVal) {
            return Value::fromInt(0);
        }
        
        return Value::fromInt(nevaarize::stdio_io::fileExists(*args[0].stringVal) ? 1 : 0);
    };

    return funcs;
}

} // namespace stdlib
} // namespace nevaarize
