/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen_presets.cpp - Safe atomic directory tree builder and 6 MVP project presets.
 */

#include "codegen.hpp"
#include "stdio_io.hpp"
#include "harness.hpp"

#include <filesystem>

namespace fs = std::filesystem;

namespace nevaarize {
namespace stdlib {

namespace {

bool isSafeRelativePath(const std::string& rel) {
    if (rel.empty()) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    if (rel.find('\0') != std::string::npos) return false;
    size_t pos = 0;
    while (pos <= rel.size()) {
        size_t next = rel.find('/', pos);
        std::string seg = (next == std::string::npos) ? rel.substr(pos) : rel.substr(pos, next - pos);
        if (seg == "..") return false;
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return true;
}

void putFile(std::map<std::string, CodegenValue>& m, const std::string& path, const std::string& content) {
    m[path] = CodegenValue::makeStr(content);
}

} // namespace

std::vector<std::string> codegenPresets() {
    return {"laravel-mvp", "nextjs-mvp", "go-api", "rust-cli", "cpp-app", "nva-cli"};
}

bool codegenProject(const std::string& preset,
                    const CodegenValue& spec,
                    CodegenValue& outManifest,
                    std::string& error) {
    error.clear();
    std::string app = spec.getStr("name", "app");
    std::string entity = spec.getStr("entity", "Item");
    std::map<std::string, CodegenValue> files;

    if (preset == "laravel-mvp") {
        putFile(files, "app/Models/" + entity + ".php",
                "<?php\n\ndeclare(strict_types=1);\n\nnamespace App\\Models;\n\nuse Illuminate\\Database\\Eloquent\\Model;\n\nclass " + entity + " extends Model\n{\n    protected $fillable = ['name'];\n}\n");
        putFile(files, "app/Http/Controllers/" + entity + "Controller.php",
                "<?php\n\ndeclare(strict_types=1);\n\nnamespace App\\Http\\Controllers;\n\nuse App\\Models\\" + entity + ";\nuse Illuminate\\Http\\JsonResponse;\n\nclass " + entity + "Controller extends Controller\n{\n    public function index(): JsonResponse\n    {\n        return response()->json(" + entity + "::all());\n    }\n}\n");
        putFile(files, "app/Services/" + entity + "Service.php",
                "<?php\n\ndeclare(strict_types=1);\n\nnamespace App\\Services;\n\nclass " + entity + "Service\n{\n    public function health(): string\n    {\n        return 'ok';\n    }\n}\n");
        putFile(files, "routes/api.php",
                "<?php\n\ndeclare(strict_types=1);\n\nuse App\\Http\\Controllers\\" + entity + "Controller;\nuse Illuminate\\Support\\Facades\\Route;\n\nRoute::get('/health', fn () => response()->json(['status' => 'ok']));\nRoute::get('/items', [" + entity + "Controller::class, 'index']);\n");
    } else if (preset == "nextjs-mvp") {
        putFile(files, "package.json",
                "{\n  \"name\": \"" + app + "\",\n  \"private\": true,\n  \"scripts\": {\n    \"dev\": \"next dev\",\n    \"build\": \"next build\"\n  }\n}\n");
        putFile(files, "src/app/layout.tsx",
                "import type { ReactNode } from 'react';\n\nexport default function RootLayout({ children }: { children: ReactNode }) {\n  return (\n    <html lang=\"en\">\n      <body>{children}</body>\n    </html>\n  );\n}\n");
        putFile(files, "src/app/page.tsx",
                "export default function HomePage() {\n  return (\n    <main>\n      <h1>" + app + "</h1>\n    </main>\n  );\n}\n");
        putFile(files, "src/app/api/health/route.ts",
                "export async function GET() {\n  return Response.json({ status: 'ok', app: '" + app + "' });\n}\n");
    } else if (preset == "go-api") {
        putFile(files, "go.mod", "module " + app + "\n\ngo 1.23\n");
        putFile(files, "cmd/server/main.go",
                "package main\n\nimport (\n\t\"fmt\"\n\t\"log\"\n\t\"net/http\"\n)\n\nfunc main() {\n\thttp.HandleFunc(\"/health\", func(w http.ResponseWriter, r *http.Request) {\n\t\tfmt.Fprintln(w, \"ok\")\n\t})\n\tlog.Fatal(http.ListenAndServe(\":8080\", nil))\n}\n");
        putFile(files, "internal/model/item.go",
                "package model\n\ntype " + entity + " struct {\n\tID   int64  `json:\"id\"`\n\tName string `json:\"name\"`\n}\n");
    } else if (preset == "rust-cli") {
        putFile(files, "Cargo.toml",
                "[package]\nname = \"" + app + "\"\nversion = \"0.1.0\"\nedition = \"2021\"\n");
        putFile(files, "src/lib.rs",
                "pub fn greeting() -> &'static str {\n    \"ok\"\n}\n");
        putFile(files, "src/main.rs",
                "fn main() {\n    println!(\"{}\", " + app + "::greeting());\n}\n");
    } else if (preset == "cpp-app") {
        putFile(files, "Makefile",
                "CXX ?= clang++\nCXXFLAGS := -std=c++26 -Wall -Wextra -Wpedantic -O2\n\napp: src/main.cpp\n\t$(CXX) $(CXXFLAGS) -Iinclude src/main.cpp -o app\n");
        putFile(files, "include/app.hpp",
                "#pragma once\n\ninline const char* appName() { return \"" + app + "\"; }\n");
        putFile(files, "src/main.cpp",
                "#include <iostream>\n#include \"app.hpp\"\n\nint main() {\n    std::cout << appName() << '\\n';\n    return 0;\n}\n");
    } else if (preset == "nva-cli") {
        putFile(files, "main.nva",
                "import \"lib/core.nva\" as core\n\nfunction main(): void {\n    print(core.banner())\n}\n\nmain()\n");
        putFile(files, "lib/core.nva",
                "function banner(): string {\n    return \"" + app + " ready\"\n}\n");
        putFile(files, "tests/smokeTest.nva",
                "function main(): void {\n    print(\"ok\")\n}\n\nmain()\n");
    } else {
        error = "Unknown codegen preset: " + preset;
        return false;
    }

    outManifest = CodegenValue::makeMap(std::move(files));
    return true;
}

CodegenTreeResult codegenTree(const std::string& rootDir,
                              const CodegenValue& manifest,
                              const CodegenValue& opts) {
    CodegenTreeResult res;
    res.dryRun = opts.getBool("dryRun", false);
    bool overwrite = opts.getBool("overwrite", false);

    if (rootDir.empty()) {
        res.error = "rootDir must not be empty";
        return res;
    }
    if (manifest.kind != CodegenValKind::MAP) {
        res.error = "manifest must be a map of relative path -> content";
        return res;
    }
    if (!res.dryRun && !HarnessRuntime::instance().hasCapability(CAP_FS_WRITE)) {
        res.error = "CAP_FS_WRITE capability required for codegen.tree";
        return res;
    }

    // Validate all paths before touching disk (atomic fail-closed validation)
    for (const auto& kv : manifest.mapVal) {
        if (!isSafeRelativePath(kv.first)) {
            res.error = "Unsafe path rejected in manifest: " + kv.first;
            return res;
        }
        if (kv.second.kind != CodegenValKind::STRING) {
            res.error = "Manifest content must be a string for path: " + kv.first;
            return res;
        }
    }

    fs::path rootPath(rootDir);
    for (const auto& kv : manifest.mapVal) {
        fs::path full = rootPath / fs::path(kv.first);
        fs::path parent = full.parent_path();
        if (!parent.empty()) {
            std::string parentStr = parent.string();
            bool seen = false;
            for (const auto& d : res.dirs) {
                if (d == parentStr) { seen = true; break; }
            }
            if (!seen) res.dirs.push_back(parentStr);
        }
        bool exists = fs::exists(full);
        if (exists && !overwrite) {
            res.skipped.push_back(kv.first);
            continue;
        }
        if (res.dryRun) {
            res.created.push_back(kv.first);
            continue;
        }
        std::error_code ec;
        if (!parent.empty()) {
            fs::create_directories(parent, ec);
            if (ec) {
                res.error = "Failed to create directory: " + parent.string() + " (" + ec.message() + ")";
                return res;
            }
        }
        if (!nevaarize::stdio_io::writeFileAtomic(full.string(), kv.second.strVal, 0644)) {
            res.error = "Failed to write file atomically: " + full.string();
            return res;
        }
        res.created.push_back(kv.first);
    }

    res.ok = true;
    return res;
}

} // namespace stdlib
} // namespace nevaarize
