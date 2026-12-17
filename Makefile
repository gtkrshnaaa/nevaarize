# Nevaarize Makefile
# Native JIT Compiler Build System

# Compiler settings
CXX := clang++
BASELINE_ARCH ?= x86-64-v2
CXXFLAGS := -std=c++26 -Wall -Wextra -Wpedantic -Oz -flto -march=$(BASELINE_ARCH) -mtune=generic -fno-rtti -fstack-protector-strong -D_FORTIFY_SOURCE=2 -MMD -MP
CXXFLAGS_HOT := -std=c++26 -Wall -Wextra -Wpedantic -Os -flto -march=$(BASELINE_ARCH) -mtune=generic -fno-rtti -fstack-protector-strong -D_FORTIFY_SOURCE=2 -MMD -MP
CXXFLAGS_DEBUG := -std=c++26 -Wall -Wextra -Wpedantic -g -O0 -DDEBUG -fstack-protector-strong -MMD -MP
RELEASE_LDFLAGS := -static

# Directories
SRC_DIR := core/src
STDLIB_SRC := core/stdlib/src
INC_DIR := core/include
STDLIB_INC := core/stdlib/include
BUILD_DIR = build
BIN_DIR := bin

# Source files
SOURCES_CORE := $(wildcard $(SRC_DIR)/*.cpp)
SOURCES_JIT := $(wildcard $(SRC_DIR)/jit/*.cpp)
SOURCES_CORE_LIB := $(filter-out $(SRC_DIR)/main.cpp,$(SOURCES_CORE)) $(SOURCES_JIT)
SOURCES_STDLIB := $(wildcard $(STDLIB_SRC)/*.cpp)
OBJECTS_CORE := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/%.o,$(SOURCES_CORE)) $(patsubst $(SRC_DIR)/jit/%.cpp,$(BUILD_DIR)/jit/%.o,$(SOURCES_JIT))
OBJECTS_STDLIB := $(patsubst $(STDLIB_SRC)/%.cpp,$(BUILD_DIR)/stdlib/%.o,$(SOURCES_STDLIB))
OBJECTS := $(OBJECTS_CORE) $(OBJECTS_STDLIB)
HOT_OBJECTS := $(BUILD_DIR)/main.o $(BUILD_DIR)/lexer.o $(BUILD_DIR)/parser.o $(BUILD_DIR)/value.o \
	$(BUILD_DIR)/jit/jit_compiler.o $(BUILD_DIR)/jit/jit_expr.o $(BUILD_DIR)/jit/jit_stmt.o \
	$(BUILD_DIR)/jit/jit_runtime.o $(BUILD_DIR)/jit/jit_stdlib_bridge.o \
	$(BUILD_DIR)/jit/jit_json_parser.o $(BUILD_DIR)/jit/jit_crypto_bridge.o \
	$(BUILD_DIR)/jit/jit_system_bridge.o $(BUILD_DIR)/stdlib/http.o $(BUILD_DIR)/stdlib/io.o \
	$(BUILD_DIR)/stdlib/json.o $(BUILD_DIR)/stdlib/harness.o $(BUILD_DIR)/stdlib/buffer.o \
	$(BUILD_DIR)/stdlib/string.o $(BUILD_DIR)/stdlib/time.o $(BUILD_DIR)/stdlib/system.o \
	$(BUILD_DIR)/stdlib/math.o
OBJECTS := $(HOT_OBJECTS) $(filter-out $(HOT_OBJECTS),$(OBJECTS))
OBJECTS_DEBUG_CORE := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/debug/%.o,$(SOURCES_CORE)) $(patsubst $(SRC_DIR)/jit/%.cpp,$(BUILD_DIR)/debug/jit/%.o,$(SOURCES_JIT))
OBJECTS_DEBUG_STDLIB := $(patsubst $(STDLIB_SRC)/%.cpp,$(BUILD_DIR)/debug/stdlib/%.o,$(SOURCES_STDLIB))
OBJECTS_DEBUG := $(OBJECTS_DEBUG_CORE) $(OBJECTS_DEBUG_STDLIB)
OBJECTS_STRESS_CORE := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/stress/%.o,$(SOURCES_CORE)) $(patsubst $(SRC_DIR)/jit/%.cpp,$(BUILD_DIR)/stress/jit/%.o,$(SOURCES_JIT))
OBJECTS_STRESS_STDLIB := $(patsubst $(STDLIB_SRC)/%.cpp,$(BUILD_DIR)/stress/stdlib/%.o,$(SOURCES_STDLIB))
OBJECTS_STRESS := $(OBJECTS_STRESS_CORE) $(OBJECTS_STRESS_STDLIB)
OBJECTS_ASAN_CORE := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/asan/%.o,$(SOURCES_CORE)) $(patsubst $(SRC_DIR)/jit/%.cpp,$(BUILD_DIR)/asan/jit/%.o,$(SOURCES_JIT))
OBJECTS_ASAN_STDLIB := $(patsubst $(STDLIB_SRC)/%.cpp,$(BUILD_DIR)/asan/stdlib/%.o,$(SOURCES_STDLIB))
OBJECTS_ASAN := $(OBJECTS_ASAN_CORE) $(OBJECTS_ASAN_STDLIB)
OBJECTS_UBSAN_CORE := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/ubsan/%.o,$(SOURCES_CORE)) $(patsubst $(SRC_DIR)/jit/%.cpp,$(BUILD_DIR)/ubsan/jit/%.o,$(SOURCES_JIT))
OBJECTS_UBSAN_STDLIB := $(patsubst $(STDLIB_SRC)/%.cpp,$(BUILD_DIR)/ubsan/stdlib/%.o,$(SOURCES_STDLIB))
OBJECTS_UBSAN := $(OBJECTS_UBSAN_CORE) $(OBJECTS_UBSAN_STDLIB)
OBJECTS_TSAN_CORE := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/tsan/%.o,$(SOURCES_CORE)) $(patsubst $(SRC_DIR)/jit/%.cpp,$(BUILD_DIR)/tsan/jit/%.o,$(SOURCES_JIT))
OBJECTS_TSAN_STDLIB := $(patsubst $(STDLIB_SRC)/%.cpp,$(BUILD_DIR)/tsan/stdlib/%.o,$(SOURCES_STDLIB))
OBJECTS_TSAN := $(OBJECTS_TSAN_CORE) $(OBJECTS_TSAN_STDLIB)

# Target
TARGET := $(BIN_DIR)/nevaarize
TARGET_DEBUG := $(BIN_DIR)/nevaarize-debug
TARGET_STRESS_GC := $(BIN_DIR)/nevaarize-stress-gc
TARGET_ASAN := $(BIN_DIR)/nevaarize-asan
TARGET_UBSAN := $(BIN_DIR)/nevaarize-ubsan
TARGET_TSAN := $(BIN_DIR)/nevaarize-tsan
TARGET_FUZZ_FRONTEND := $(BIN_DIR)/nevaarize-fuzz-frontend
TARGET_FUZZ_JIT := $(BIN_DIR)/nevaarize-fuzz-jit
TARGET_FUZZ_JSON := $(BIN_DIR)/nevaarize-fuzz-json
TARGET_INVARIANTS := $(BIN_DIR)/nevaarize-gc-invariants
TARGET_CODEGEN_INVARIANTS := $(BIN_DIR)/nevaarize-codegen-invariants
TARGET_RELEASE_DYNAMIC := $(BIN_DIR)/nevaarize-dynamic

CXXFLAGS_STRESS := -std=c++26 -Wall -Wextra -Wpedantic -g -O1 -DDEBUG -DNEVAARIZE_STRESS_GC -MMD -MP
CXXFLAGS_ASAN := -std=c++26 -Wall -Wextra -Wpedantic -g -O1 -fsanitize=address,leak -fno-omit-frame-pointer -DDEBUG -MMD -MP
CXXFLAGS_UBSAN := -std=c++26 -Wall -Wextra -Wpedantic -g -O1 -fsanitize=undefined -fno-sanitize-recover=all -fno-omit-frame-pointer -DDEBUG -MMD -MP
CXXFLAGS_TSAN := -std=c++26 -Wall -Wextra -Wpedantic -g -O1 -fsanitize=thread -fno-pie -fno-omit-frame-pointer -DDEBUG -MMD -MP
CXXFLAGS_FUZZ := -std=c++26 -Wall -Wextra -g -O1 -fsanitize=fuzzer,address -fno-omit-frame-pointer -DDEBUG
CLANG_FUZZ_OK := $(shell if command -v clang++ >/dev/null 2>&1; then f=$$(clang++ -print-file-name=libclang_rt.fuzzer-x86_64.a 2>/dev/null); if [ -f "$$f" ]; then echo yes; else echo no; fi; else echo no; fi)

# Include path
INCLUDES := -I$(INC_DIR) -I$(STDLIB_INC)

# Strict zero-external-dependency policy: fail before any compilation if source,
# manifests, build flags, or command-line overrides violate the policy.
POLICY_CXX_WORDS := $(words $(CXX))
ifneq ($(POLICY_CXX_WORDS),1)
$(error CXX must be a single compiler executable without injected flags)
endif
ifeq ($(filter g++% clang++% c++%,$(notdir $(CXX))),)
$(error CXX must be g++, clang++, or a versioned C++ compiler executable)
endif
POLICY_CXX26_STATUS := $(shell printf 'int main() { return 0; }\n' | $(CXX) -std=c++26 -x c++ -fsyntax-only - >/dev/null 2>&1; echo $$?)
ifneq ($(POLICY_CXX26_STATUS),0)
$(error C++26 mode is unavailable in $(CXX); install Clang 18+ or GCC 14+)
endif
UBSAN_FUNCTION_FLAG := $(shell printf 'int main() { return 0; }\n' | $(CXX) -std=c++26 -fsanitize=undefined -fno-sanitize=function -x c++ -fsyntax-only - >/dev/null 2>&1 && echo -fno-sanitize=function)
CXXFLAGS_UBSAN += $(UBSAN_FUNCTION_FLAG)
POLICY_FORBIDDEN_FLAGS := $(filter -march=native -mtune=native -isystem% -idirafter% -iquote% -include% -imacros% --sysroot% -l% -Wl% -Xlinker% -nostdinc% -I -I/% -I..%,$(CXXFLAGS) $(CXXFLAGS_DEBUG) $(CXXFLAGS_STRESS) $(CXXFLAGS_ASAN) $(CXXFLAGS_UBSAN) $(CXXFLAGS_TSAN) $(CXXFLAGS_FUZZ) $(INCLUDES))
ifneq ($(POLICY_FORBIDDEN_FLAGS),)
$(error Forbidden dependency policy compiler flags: $(POLICY_FORBIDDEN_FLAGS))
endif
POLICY_STATUS := $(shell out=$$(python3 scripts/check_dependencies.py --source-only 2>&1); rc=$$?; if [ $$rc -ne 0 ]; then printf '%s\n' "$$out" >&2; fi; echo $$rc)
ifneq ($(POLICY_STATUS),0)
$(error Strict C++ stdlib-only dependency policy failed; run: python3 scripts/check_dependencies.py --source-only)
endif

# Default target
.PHONY: all
all: release

# Release build
.PHONY: release
release: $(TARGET)

$(TARGET): $(OBJECTS) | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(RELEASE_LDFLAGS) $(OBJECTS) -o $@.tmp
	@python3 scripts/check_dependencies.py --binary $@.tmp --binary-only || (rm -f $@.tmp; exit 1)
	@mv $@.tmp $@
	@echo "Build complete: $@"

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/jit/%.o: $(SRC_DIR)/jit/%.cpp | $(BUILD_DIR)/jit
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/jit/jit_runtime.o: $(SRC_DIR)/jit/jit_runtime.cpp | $(BUILD_DIR)/jit
	$(CXX) $(CXXFLAGS_HOT) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/jit/jit_stdlib_bridge.o: $(SRC_DIR)/jit/jit_stdlib_bridge.cpp | $(BUILD_DIR)/jit
	$(CXX) $(CXXFLAGS_HOT) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/jit/jit_json_parser.o: $(SRC_DIR)/jit/jit_json_parser.cpp | $(BUILD_DIR)/jit
	$(CXX) $(CXXFLAGS_HOT) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/stdlib/%.o: $(STDLIB_SRC)/%.cpp | $(BUILD_DIR)/stdlib
	$(CXX) $(CXXFLAGS) $(INCLUDES) -c $< -o $@

STDLIB_HOT_NAMES := buffer harness http io json math string time
$(patsubst %,$(BUILD_DIR)/stdlib/%.o,$(STDLIB_HOT_NAMES)): $(BUILD_DIR)/stdlib/%.o: $(STDLIB_SRC)/%.cpp | $(BUILD_DIR)/stdlib
	$(CXX) $(CXXFLAGS_HOT) $(INCLUDES) -c $< -o $@

# Debug build
.PHONY: debug
debug: $(TARGET_DEBUG)

$(TARGET_DEBUG): $(OBJECTS_DEBUG) | $(BIN_DIR)
	$(CXX) $(CXXFLAGS_DEBUG) $(OBJECTS_DEBUG) -o $@
	@echo "Debug build complete: $@"

$(BUILD_DIR)/debug/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)/debug
	$(CXX) $(CXXFLAGS_DEBUG) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/debug/jit/%.o: $(SRC_DIR)/jit/%.cpp | $(BUILD_DIR)/debug/jit
	$(CXX) $(CXXFLAGS_DEBUG) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/debug/stdlib/%.o: $(STDLIB_SRC)/%.cpp | $(BUILD_DIR)/debug/stdlib
	$(CXX) $(CXXFLAGS_DEBUG) $(INCLUDES) -c $< -o $@

# Stress-GC build
.PHONY: stress-gc
stress-gc: $(TARGET_STRESS_GC)

$(TARGET_STRESS_GC): $(OBJECTS_STRESS) | $(BIN_DIR)
	$(CXX) $(CXXFLAGS_STRESS) $(OBJECTS_STRESS) -o $@
	@echo "Stress-GC build complete: $@"

$(BUILD_DIR)/stress/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)/stress
	$(CXX) $(CXXFLAGS_STRESS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/stress/jit/%.o: $(SRC_DIR)/jit/%.cpp | $(BUILD_DIR)/stress/jit
	$(CXX) $(CXXFLAGS_STRESS) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/stress/stdlib/%.o: $(STDLIB_SRC)/%.cpp | $(BUILD_DIR)/stress/stdlib
	$(CXX) $(CXXFLAGS_STRESS) $(INCLUDES) -c $< -o $@

# ASan/LSan build
.PHONY: asan
asan: $(TARGET_ASAN)

$(TARGET_ASAN): $(OBJECTS_ASAN) | $(BIN_DIR)
	$(CXX) -no-pie $(CXXFLAGS_ASAN) $(OBJECTS_ASAN) -o $@
	@echo "ASan build complete: $@"

$(BUILD_DIR)/asan/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)/asan
	$(CXX) $(CXXFLAGS_ASAN) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/asan/jit/%.o: $(SRC_DIR)/jit/%.cpp | $(BUILD_DIR)/asan/jit
	$(CXX) $(CXXFLAGS_ASAN) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/asan/stdlib/%.o: $(STDLIB_SRC)/%.cpp | $(BUILD_DIR)/asan/stdlib
	$(CXX) $(CXXFLAGS_ASAN) $(INCLUDES) -c $< -o $@

# UBSan build
.PHONY: ubsan
ubsan: $(TARGET_UBSAN)

$(TARGET_UBSAN): $(OBJECTS_UBSAN) | $(BIN_DIR)
	$(CXX) -no-pie $(CXXFLAGS_UBSAN) $(OBJECTS_UBSAN) -o $@
	@echo "UBSan build complete: $@"

$(BUILD_DIR)/ubsan/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)/ubsan
	$(CXX) $(CXXFLAGS_UBSAN) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/ubsan/jit/%.o: $(SRC_DIR)/jit/%.cpp | $(BUILD_DIR)/ubsan/jit
	$(CXX) $(CXXFLAGS_UBSAN) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/ubsan/stdlib/%.o: $(STDLIB_SRC)/%.cpp | $(BUILD_DIR)/ubsan/stdlib
	$(CXX) $(CXXFLAGS_UBSAN) $(INCLUDES) -c $< -o $@

# ThreadSanitizer build
.PHONY: tsan
tsan: $(TARGET_TSAN)

$(TARGET_TSAN): $(OBJECTS_TSAN) | $(BIN_DIR)
	$(CXX) -no-pie $(CXXFLAGS_TSAN) $(OBJECTS_TSAN) -o $@
	@echo "TSan build complete: $@"

$(BUILD_DIR)/tsan/%.o: $(SRC_DIR)/%.cpp | $(BUILD_DIR)/tsan
	$(CXX) $(CXXFLAGS_TSAN) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/tsan/jit/%.o: $(SRC_DIR)/jit/%.cpp | $(BUILD_DIR)/tsan/jit
	$(CXX) $(CXXFLAGS_TSAN) $(INCLUDES) -c $< -o $@

$(BUILD_DIR)/tsan/stdlib/%.o: $(STDLIB_SRC)/%.cpp | $(BUILD_DIR)/tsan/stdlib
	$(CXX) $(CXXFLAGS_TSAN) $(INCLUDES) -c $< -o $@

# Fuzz targets (uses clang++ libFuzzer when available, otherwise portable g++ ASan driver)
.PHONY: fuzz
fuzz: $(TARGET_FUZZ_FRONTEND) $(TARGET_FUZZ_JIT) $(TARGET_FUZZ_JSON)

$(TARGET_FUZZ_FRONTEND): tests/fuzz/fuzz_frontend.cpp tests/fuzz/fuzz_driver.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) | $(BIN_DIR)
	@if [ "$(CLANG_FUZZ_OK)" = "yes" ]; then \
		clang++ $(CXXFLAGS_FUZZ) $(INCLUDES) tests/fuzz/fuzz_frontend.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) -o $@; \
	else \
		$(CXX) -no-pie $(CXXFLAGS_ASAN) $(INCLUDES) tests/fuzz/fuzz_frontend.cpp tests/fuzz/fuzz_driver.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) -o $@; \
	fi
	@echo "Fuzzer build complete: $@"

$(TARGET_FUZZ_JIT): tests/fuzz/fuzz_jit.cpp tests/fuzz/fuzz_driver.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) | $(BIN_DIR)
	@if [ "$(CLANG_FUZZ_OK)" = "yes" ]; then \
		clang++ $(CXXFLAGS_FUZZ) $(INCLUDES) tests/fuzz/fuzz_jit.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) -o $@; \
	else \
		$(CXX) -no-pie $(CXXFLAGS_ASAN) $(INCLUDES) tests/fuzz/fuzz_jit.cpp tests/fuzz/fuzz_driver.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) -o $@; \
	fi
	@echo "Fuzzer build complete: $@"

$(TARGET_FUZZ_JSON): tests/fuzz/fuzz_json.cpp tests/fuzz/fuzz_driver.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) | $(BIN_DIR)
	@if [ "$(CLANG_FUZZ_OK)" = "yes" ]; then \
		clang++ $(CXXFLAGS_FUZZ) $(INCLUDES) tests/fuzz/fuzz_json.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) -o $@; \
	else \
		$(CXX) -no-pie $(CXXFLAGS_ASAN) $(INCLUDES) tests/fuzz/fuzz_json.cpp tests/fuzz/fuzz_driver.cpp $(SOURCES_CORE_LIB) $(SOURCES_STDLIB) -o $@; \
	fi
	@echo "Fuzzer build complete: $@"

# Dynamically linked optimized build for Valgrind full-corpus verification.
.PHONY: release-dynamic
release-dynamic: $(TARGET_RELEASE_DYNAMIC)

$(TARGET_RELEASE_DYNAMIC): $(OBJECTS) | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(OBJECTS) -o $@
	@echo "Dynamic release build complete: $@"

# Mechanically checked GC and codegen invariant harnesses
.PHONY: invariants
invariants: $(TARGET_INVARIANTS) $(TARGET_CODEGEN_INVARIANTS)
	$(TARGET_INVARIANTS)
	NEVAARIZE_GC_VERIFY=1 $(TARGET_INVARIANTS)
	$(TARGET_CODEGEN_INVARIANTS)

$(TARGET_INVARIANTS): tests/invariants/gc_invariants.cpp core/include/gc.hpp core/include/runtime_policy.hpp | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(INCLUDES) tests/invariants/gc_invariants.cpp -o $@
	@echo "GC invariant harness built: $@"

$(TARGET_CODEGEN_INVARIANTS): tests/invariants/codegen_invariants.cpp core/src/codeGen.cpp core/include/codeGen.hpp core/include/ir.hpp | $(BIN_DIR)
	$(CXX) $(CXXFLAGS) $(INCLUDES) tests/invariants/codegen_invariants.cpp core/src/codeGen.cpp -o $@
	@echo "Codegen invariant harness built: $@"

# Create directories
$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/jit:
	mkdir -p $(BUILD_DIR)/jit

$(BUILD_DIR)/stdlib:
	mkdir -p $(BUILD_DIR)/stdlib

$(BUILD_DIR)/debug:
	mkdir -p $(BUILD_DIR)/debug

$(BUILD_DIR)/debug/jit:
	mkdir -p $(BUILD_DIR)/debug/jit

$(BUILD_DIR)/debug/stdlib:
	mkdir -p $(BUILD_DIR)/debug/stdlib

$(BUILD_DIR)/stress:
	mkdir -p $(BUILD_DIR)/stress

$(BUILD_DIR)/stress/jit:
	mkdir -p $(BUILD_DIR)/stress/jit

$(BUILD_DIR)/stress/stdlib:
	mkdir -p $(BUILD_DIR)/stress/stdlib

$(BUILD_DIR)/asan:
	mkdir -p $(BUILD_DIR)/asan

$(BUILD_DIR)/asan/jit:
	mkdir -p $(BUILD_DIR)/asan/jit

$(BUILD_DIR)/asan/stdlib:
	mkdir -p $(BUILD_DIR)/asan/stdlib

$(BUILD_DIR)/ubsan:
	mkdir -p $(BUILD_DIR)/ubsan

$(BUILD_DIR)/ubsan/jit:
	mkdir -p $(BUILD_DIR)/ubsan/jit

$(BUILD_DIR)/ubsan/stdlib:
	mkdir -p $(BUILD_DIR)/ubsan/stdlib

$(BUILD_DIR)/tsan:
	mkdir -p $(BUILD_DIR)/tsan

$(BUILD_DIR)/tsan/jit:
	mkdir -p $(BUILD_DIR)/tsan/jit

$(BUILD_DIR)/tsan/stdlib:
	mkdir -p $(BUILD_DIR)/tsan/stdlib

$(BIN_DIR):
	mkdir -p $(BIN_DIR)

# Clean build artifacts
.PHONY: clean
clean:
	rm -rf $(BUILD_DIR) $(BIN_DIR)
	@echo "Clean complete"

# Rebuild
.PHONY: rebuild
rebuild: clean all

# Run interpreter
.PHONY: run
run: $(TARGET)
	./$(TARGET)

# Run with script
.PHONY: run-script
run-script: $(TARGET)
	@if [ -z "$(SCRIPT)" ]; then \
		echo "Usage: make run-script SCRIPT=path/to/script.nva"; \
	else \
		./$(TARGET) $(SCRIPT); \
	fi

# Run examples
.PHONY: run-examples
run-examples: $(TARGET)
	@echo "Running examples..."
	@bash examples/runExamples.sh

# Run benchmarks
.PHONY: benchmark
benchmark: $(TARGET)
	@echo "Running benchmarks..."
	@bash languagebench/runComparison.sh

# Install to /usr/local/bin
.PHONY: install
install: clean release
	install -m 755 $(TARGET) /usr/local/bin/nevaarize
	@echo "Installed to /usr/local/bin/nevaarize"

# Uninstall
.PHONY: uninstall
uninstall:
	rm -f /usr/local/bin/nevaarize
	@echo "Uninstalled nevaarize"

# Listing Target
list:
	@mkdir -p z_listing
	@echo "================================================================================" > z_listing/listing.txt
	@echo "NEVAARIZE PROJECT CODEBASE LISTING" >> z_listing/listing.txt
	@echo "Generated on: $$(date)" >> z_listing/listing.txt
	@echo "================================================================================" >> z_listing/listing.txt
	@echo "" >> z_listing/listing.txt
	@echo "This document contains a comprehensive listing of all source code files within" >> z_listing/listing.txt
	@echo "the Nevaarize project, including core, examples, and languagebench." >> z_listing/listing.txt
	@echo "Nevaarize is a high-performance, native JIT compiler language built with C++26." >> z_listing/listing.txt
	@echo "" >> z_listing/listing.txt
	@echo "Directory Structure Overview:" >> z_listing/listing.txt
	@echo "1. core/include: Header files for the JIT compiler, Lexer, Parser, and IR." >> z_listing/listing.txt
	@echo "2. core/src: Implementation of the native JIT engine and Linux x86-64 code generator." >> z_listing/listing.txt
	@echo "3. core/stdlib: Standard library implementations (Math, IO, Time)." >> z_listing/listing.txt
	@echo "4. examples: Collection of example scripts demonstrating language features." >> z_listing/listing.txt
	@echo "5. languagebench: Performance benchmarks across various languages." >> z_listing/listing.txt
	@echo "" >> z_listing/listing.txt
	@echo "================================================================================" >> z_listing/listing.txt
	@echo "" >> z_listing/listing.txt
	@for f in $$(find core examples languagebench -type f | sort) Makefile; do \
		echo "FILE: $$f" >> z_listing/listing.txt; \
		echo "--------------------------------------------------------------------------------" >> z_listing/listing.txt; \
		cat "$$f" >> z_listing/listing.txt; \
		echo -e "\n\n" >> z_listing/listing.txt; \
	done
	@echo "Codebase listing generated at z_listing/listing.txt"

# Core Listing Target
core-list:
	@mkdir -p z_listing
	@echo "================================================================================" > z_listing/core_listing.txt
	@echo "NEVAARIZE CORE CODEBASE LISTING" >> z_listing/core_listing.txt
	@echo "Generated on: $$(date)" >> z_listing/core_listing.txt
	@echo "================================================================================" >> z_listing/core_listing.txt
	@echo "" >> z_listing/core_listing.txt
	@echo "This document contains a listing of all source code files within the core/ directory." >> z_listing/core_listing.txt
	@echo "Nevaarize is a high-performance, native JIT compiler language built with C++26." >> z_listing/core_listing.txt
	@echo "" >> z_listing/core_listing.txt
	@echo "================================================================================" >> z_listing/core_listing.txt
	@echo "" >> z_listing/core_listing.txt
	@for f in $$(find core -type f | sort); do \
		echo "FILE: $$f" >> z_listing/core_listing.txt; \
		echo "--------------------------------------------------------------------------------" >> z_listing/core_listing.txt; \
		cat "$$f" >> z_listing/core_listing.txt; \
		echo -e "\n\n" >> z_listing/core_listing.txt; \
	done
	@echo "Core codebase listing generated at z_listing/core_listing.txt"

# Strict dependency policy guard
.PHONY: policy-check
policy-check: release
	python3 scripts/check_dependencies.py --source-only
	python3 tests/policy/test_dependency_guard.py
	python3 scripts/check_dependencies.py --binary $(TARGET) --binary-only

# Help
.PHONY: all release debug clean rebuild run run-script run-examples benchmark install uninstall help list core-list policy-check
help:
	@echo "Nevaarize Build System"
	@echo ""
	@echo "Targets:"
	@echo "  all          Build release version (default)"
	@echo "  release      Build optimized JIT compiler"
	@echo "  debug        Build debug version with symbols"
	@echo "  clean        Remove build artifacts"
	@echo "  rebuild      Clean and rebuild"
	@echo "  run          Run REPL"
	@echo "  run-script   Run script: make run-script SCRIPT=file.nva"
	@echo "  run-examples Run all example scripts"
	@echo "  benchmark    Run performance benchmarks"
	@echo "  list         Generate codebase listing"
	@echo "  install      Install to /usr/local/bin"
	@echo "  policy-check Run strict C++ stdlib-only dependency policy guard"
	@echo "  help         Show this help"

# Include generated dependencies
-include $(OBJECTS:.o=.d)
-include $(OBJECTS_DEBUG:.o=.d)
-include $(OBJECTS_STRESS:.o=.d)
-include $(OBJECTS_ASAN:.o=.d)
-include $(OBJECTS_UBSAN:.o=.d)
-include $(OBJECTS_TSAN:.o=.d)
