# Framework-Agnostic Core Policy (Mandatory)

This document is mandatory reading for all human developers and AI agents modifying the Nevaarize runtime (`core/`) or standard library (`core/stdlib/`).

## 1. Policy

The Nevaarize compiler, JIT/AOT runtimes, CLI (`core/src/main.cpp`), and standard library (`core/stdlib/`) must remain **100% framework-agnostic and project-layout-agnostic**.

Nevaarize provides general-purpose language semantics and low-level Linux x86-64 primitives. It must never assume the directory layout, command names, template syntax, ORM conventions, or architecture of any framework (including first-party frameworks under `products/` such as Supremacy or Harnaassy).

## 2. Forbidden Anti-Patterns (Do Not Do This)

The following examples are explicitly prohibited in `core/` and `core/stdlib/`:

1. **Baking framework directory layouts into CLI resolution (real reverted incident, commit `28b5b4c`)**:

```cpp
// FORBIDDEN: Leaks Supremacy/Harnaassy folder conventions into the core engine.
const std::string candidates[] = {
    scriptPath + ".nva",
    "engine/cli/" + scriptPath + ".nva",
    "cli/" + scriptPath + ".nva",
};
for (const std::string& candidate : candidates) {
    if (nevaarize::path_util::isRegularFile(candidate)) {
        scriptPath = candidate;
        break;
    }
}
```

   Why this is wrong: even without mentioning `"sovereign"` or `"supremacy"`, hardcoding `"engine/cli/"` or `"cli/"` couples the core binary to a specific framework's folder structure. Every framework would then be tempted to request its own special path in `main.cpp`.

2. **Hardcoding framework or product names in the engine**:
   - No `if (arg == "sovereign")`, `if (arg == "supremacy")`, `if (arg == "harnaassy")`, or product-specific subcommands in `nevaarize`.
3. **Embedding opinionated framework engines in C++**:
   - No `.bone.nva` / Blade-style template parser, ORM/query-builder rules, MVC conventions, or app scaffolding templates inside `core/` or `core/stdlib/`.
4. **Special-casing a framework's file extension in the core compiler**:
   - Do not add framework-specific template syntax or product-specific exceptions to the lexer/parser/grammar.

## 3. Approved Agnostic Patterns

When a framework needs a capability, build **generic primitives** instead:

1. **CLI tooling**: Extend or use generic stdlib helpers (`system.args()`, `system.parseArgs()`, `system.capture()`, subcommand/flag builders in pure `.nva` or agnostic stdlib APIs). Invoke scripts explicitly (`nevaarize path/to/tool.nva <args>`) or ship a project-local wrapper / compiled binary produced via `nevaarize build`.
2. **Templates (`.bone.nva`, etc.)**: Implement the compiler and HTML-escaping logic in userland `.nva` using `string`, `regex`, `io.writeAtomic`, and `crypto.SHA256Hex`.
3. **Database drivers & ORMs**: Write wire-protocol drivers in pure `.nva` under `products/driver/` on top of `net` and `baremetal`, and build ORM/migration layers inside the framework.
4. **App skeletons & generators**: Ship templates and scaffolding scripts inside `products/framework/<name>/`, never inside `core/`.

## 4. Decision Check Before Editing `core/`

Before adding any code to `core/` or `core/stdlib/`, verify:

- Does this concept still make complete sense if `products/` is deleted from the repository?
- Would two completely different frameworks use the exact same API without renaming anything?
- If the answer to either question is **no**, the code belongs in `products/` or userland `.nva`, not in Nevaarize core.
