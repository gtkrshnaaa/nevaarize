/**
 * Copyright (c) 2026 Gilang Teja Krishna
 * github.com/gtkrshnaaa
 *
 * codegen_crud.cpp - Compact full-stack CRUD domain builder across 6 stacks.
 */

#include "codegen.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

namespace nevaarize {
namespace stdlib {

namespace {

struct CrudField {
    std::string name;
    std::string type;
};

std::string lowerAscii(const std::string& in) {
    std::string out = in;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string pascalCase(const std::string& in) {
    if (in.empty()) return "Item";
    std::string out = in;
    out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

std::string utcMigrationTimestamp() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm utc{};
    gmtime_r(&tt, &utc);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d_%02d_%02d_%02d%02d%02d",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return std::string(buf);
}

std::string trimStr(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<CrudField> parseFields(const std::string& spec) {
    std::vector<CrudField> out;
    auto alreadySeen = [&](const std::string& name) -> bool {
        std::string low = lowerAscii(name);
        if (low == "id") return true; // all CRUD stacks declare id automatically
        for (const auto& f : out) {
            if (lowerAscii(f.name) == low) return true;
        }
        return false;
    };
    size_t pos = 0;
    while (pos < spec.size()) {
        size_t comma = spec.find(',', pos);
        std::string part = trimStr((comma == std::string::npos) ? spec.substr(pos) : spec.substr(pos, comma - pos));
        if (!part.empty()) {
            size_t colon = part.find(':');
            std::string fname = (colon != std::string::npos) ? trimStr(part.substr(0, colon)) : part;
            std::string ftype = (colon != std::string::npos) ? lowerAscii(trimStr(part.substr(colon + 1))) : "string";
            if (!fname.empty() && !alreadySeen(fname)) {
                out.push_back({fname, ftype});
            }
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    if (out.empty()) out.push_back({"name", "string"});
    return out;
}

void putF(std::map<std::string, CodegenValue>& m, const std::string& k, const std::string& v) {
    m[k] = CodegenValue::makeStr(v);
}

std::string phpMigCol(const CrudField& f) {
    if (f.type == "int") return "$table->integer('" + f.name + "');";
    if (f.type == "float") return "$table->double('" + f.name + "');";
    if (f.type == "bool") return "$table->boolean('" + f.name + "')->default(false);";
    return "$table->string('" + f.name + "');";
}

std::string phpRule(const CrudField& f) {
    if (f.type == "int") return "'" + f.name + "' => ['required', 'integer'],";
    if (f.type == "float") return "'" + f.name + "' => ['required', 'numeric'],";
    if (f.type == "bool") return "'" + f.name + "' => ['required', 'boolean'],";
    return "'" + f.name + "' => ['required', 'string', 'max:255'],";
}

std::string tsType(const std::string& t) {
    if (t == "int" || t == "float") return "number";
    if (t == "bool") return "boolean";
    return "string";
}

std::string goType(const std::string& t) {
    if (t == "int") return "int64";
    if (t == "float") return "float64";
    if (t == "bool") return "bool";
    return "string";
}

std::string rustType(const std::string& t) {
    if (t == "int") return "i64";
    if (t == "float") return "f64";
    if (t == "bool") return "bool";
    return "String";
}

} // namespace

bool codegenCrud(const std::string& stackRaw,
                 const std::string& entityRaw,
                 const std::string& fieldsSpec,
                 const CodegenValue& opts,
                 CodegenValue& outManifest,
                 std::string& error) {
    error.clear();
    std::string stack = lowerAscii(stackRaw);
    std::string entity = pascalCase(entityRaw);
    if (!codegenIsValidIdent(entity)) {
        error = "Invalid entity identifier: " + entityRaw;
        return false;
    }
    std::string entLow = lowerAscii(entity);
    std::string table = codegenPluralize(entity);
    std::string tablePascal = codegenPluralize(entity);
    if (!entity.empty() && !tablePascal.empty()) {
        std::string entLower = lowerAscii(entity);
        std::string suffix = (table.size() >= entLower.size() && table.compare(0, entLower.size(), entLower) == 0)
            ? table.substr(entLower.size()) : "";
        tablePascal = suffix.empty() ? pascalCase(table) : (entity + suffix);
    }
    auto fields = parseFields(fieldsSpec);
    for (const auto& f : fields) {
        if (!codegenIsValidIdent(f.name)) {
            error = "Invalid field identifier: " + f.name;
            return false;
        }
    }
    std::string migTs = opts.getStr("timestamp", utcMigrationTimestamp());
    std::map<std::string, CodegenValue> files;

    if (stack == "laravel") {
        std::string fillable;
        std::string casts;
        std::string migCols;
        std::string rules;
        std::string bladeTh;
        std::string bladeTd;
        std::string bladeInputs;
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto& f = fields[i];
            if (i > 0) fillable += ", ";
            fillable += "'" + f.name + "'";
            if (f.type == "bool") casts += "            '" + f.name + "' => 'boolean',\n";
            else if (f.type == "int") casts += "            '" + f.name + "' => 'integer',\n";
            else if (f.type == "float") casts += "            '" + f.name + "' => 'float',\n";
            migCols += "            " + phpMigCol(f) + "\n";
            rules += "            " + phpRule(f) + "\n";
            bladeTh += "      <th>" + pascalCase(f.name) + "</th>\n";
            bladeTd += "      <td>{{ $" + entLow + "->" + f.name + " }}</td>\n";
            std::string itype = (f.type == "int" || f.type == "float") ? "number" : (f.type == "bool" ? "checkbox" : "text");
            std::string stepAttr = (f.type == "float") ? " step=\"any\"" : "";
            bladeInputs += "    <label for=\"" + f.name + "\">" + pascalCase(f.name) + "</label>\n"
                           "    <input id=\"" + f.name + "\" name=\"" + f.name + "\" type=\"" + itype + "\"" + stepAttr + ">\n";
        }
        std::string castsMethod = casts.empty() ? "" :
            ("\n    protected function casts(): array\n    {\n        return [\n" + casts + "        ];\n    }\n");
        putF(files, "app/Models/" + entity + ".php",
             "<?php\n\ndeclare(strict_types=1);\n\nnamespace App\\Models;\n\nuse Illuminate\\Database\\Eloquent\\Model;\n\nclass " + entity + " extends Model\n{\n    protected $fillable = [" + fillable + "];\n" + castsMethod + "}\n");
        putF(files, "database/migrations/" + migTs + "_create_" + table + "_table.php",
             "<?php\n\ndeclare(strict_types=1);\n\nuse Illuminate\\Database\\Migrations\\Migration;\nuse Illuminate\\Database\\Schema\\Blueprint;\nuse Illuminate\\Support\\Facades\\Schema;\n\nreturn new class extends Migration\n{\n    public function up(): void\n    {\n        Schema::create('" + table + "', function (Blueprint $table): void {\n            $table->id();\n" + migCols + "            $table->timestamps();\n        });\n    }\n\n    public function down(): void\n    {\n        Schema::dropIfExists('" + table + "');\n    }\n};\n");
        putF(files, "app/Http/Requests/Store" + entity + "Request.php",
             "<?php\n\ndeclare(strict_types=1);\n\nnamespace App\\Http\\Requests;\n\nuse Illuminate\\Foundation\\Http\\FormRequest;\n\nclass Store" + entity + "Request extends FormRequest\n{\n    public function authorize(): bool\n    {\n        return true;\n    }\n\n    public function rules(): array\n    {\n        return [\n" + rules + "        ];\n    }\n}\n");
        putF(files, "app/Services/" + entity + "Service.php",
             "<?php\n\ndeclare(strict_types=1);\n\nnamespace App\\Services;\n\nuse App\\Models\\" + entity + ";\nuse Illuminate\\Database\\Eloquent\\Collection;\n\nclass " + entity + "Service\n{\n    public function listAll(): Collection\n    {\n        return " + entity + "::query()->latest()->get();\n    }\n\n    public function create(array $data): " + entity + "\n    {\n        return " + entity + "::query()->create($data);\n    }\n}\n");
        putF(files, "app/Http/Controllers/" + entity + "Controller.php",
             "<?php\n\ndeclare(strict_types=1);\n\nnamespace App\\Http\\Controllers;\n\nuse App\\Http\\Requests\\Store" + entity + "Request;\nuse App\\Services\\" + entity + "Service;\nuse Illuminate\\Http\\JsonResponse;\n\nclass " + entity + "Controller extends Controller\n{\n    public function __construct(private readonly " + entity + "Service $service)\n    {\n    }\n\n    public function index(): JsonResponse\n    {\n        return response()->json($this->service->listAll());\n    }\n\n    public function store(Store" + entity + "Request $request): JsonResponse\n    {\n        return response()->json($this->service->create($request->validated()), 201);\n    }\n}\n");
        putF(files, "routes/" + table + ".php",
             "<?php\n\ndeclare(strict_types=1);\n\nuse App\\Http\\Controllers\\" + entity + "Controller;\nuse Illuminate\\Support\\Facades\\Route;\n\nRoute::get('/" + table + "', [" + entity + "Controller::class, 'index']);\nRoute::post('/" + table + "', [" + entity + "Controller::class, 'store']);\n");
        putF(files, "resources/views/" + table + "/index.blade.php",
             "@extends('layouts.app')\n\n@section('content')\n  <section class=\"crud-panel\">\n    <h1>" + entity + " List</h1>\n    <table>\n      <thead>\n        <tr>\n" + bladeTh + "        </tr>\n      </thead>\n      <tbody>\n        @foreach ($" + table + " as $" + entLow + ")\n          <tr>\n" + bladeTd + "          </tr>\n        @endforeach\n      </tbody>\n    </table>\n  </section>\n@endsection\n");
        putF(files, "resources/views/" + table + "/form.blade.php",
             "@extends('layouts.app')\n\n@section('content')\n  <form method=\"POST\" action=\"/" + table + "\" class=\"crud-form\">\n    @csrf\n" + bladeInputs + "    <button type=\"submit\">Save " + entity + "</button>\n  </form>\n@endsection\n");
        putF(files, "resources/css/" + table + ".css",
             ":root {\n  --crud-border: #e5e7eb;\n  --crud-gap: 12px;\n}\n\n.crud-panel {\n  display: grid;\n  gap: var(--crud-gap);\n}\n\n.crud-form {\n  display: grid;\n  gap: var(--crud-gap);\n  max-width: 480px;\n}\n");
        putF(files, "tests/Feature/" + entity + "CrudTest.php",
             "<?php\n\ndeclare(strict_types=1);\n\nnamespace Tests\\Feature;\n\nuse Illuminate\\Foundation\\Testing\\RefreshDatabase;\nuse Tests\\TestCase;\n\nclass " + entity + "CrudTest extends TestCase\n{\n    use RefreshDatabase;\n\n    public function test_index_returns_ok(): void\n    {\n        $this->getJson('/api/" + table + "')->assertOk();\n    }\n}\n");
    } else if (stack == "nextjs") {
        std::string iface;
        std::string formState;
        for (const auto& f : fields) {
            iface += "  " + f.name + ": " + tsType(f.type) + ";\n";
            std::string def = (f.type == "int" || f.type == "float") ? "0" : (f.type == "bool" ? "false" : "''");
            formState += "    " + f.name + ": " + def + ",\n";
        }
        putF(files, "src/types/" + entLow + ".ts",
             "export interface " + entity + " {\n  id: number;\n" + iface + "}\n\nexport type Create" + entity + "Input = Omit<" + entity + ", 'id'>;\n");
        putF(files, "src/app/api/" + table + "/route.ts",
             "import { NextResponse } from 'next/server';\nimport type { Create" + entity + "Input, " + entity + " } from '@/types/" + entLow + "';\n\nconst store: " + entity + "[] = [];\n\nexport async function GET(): Promise<NextResponse> {\n  return NextResponse.json(store);\n}\n\nexport async function POST(req: Request): Promise<NextResponse> {\n  const body = (await req.json()) as Create" + entity + "Input;\n  const created: " + entity + " = { id: store.length + 1, ...body };\n  store.push(created);\n  return NextResponse.json(created, { status: 201 });\n}\n");
        putF(files, "src/app/" + table + "/page.tsx",
             "import type { ReactElement } from 'react';\nimport { " + entity + "Form } from '@/components/" + entity + "Form';\n\nexport default function " + entity + "Page(): ReactElement {\n  return (\n    <main className=\"crud-page\">\n      <h1>" + entity + "</h1>\n      <" + entity + "Form />\n    </main>\n  );\n}\n");
        putF(files, "src/components/" + entity + "Form.tsx",
             "'use client';\n\nimport type { ReactElement } from 'react';\nimport { useState } from 'react';\nimport type { Create" + entity + "Input } from '@/types/" + entLow + "';\n\nexport function " + entity + "Form(): ReactElement {\n  const [form] = useState<Create" + entity + "Input>({\n" + formState + "  });\n\n  return (\n    <form className=\"crud-form\" data-entity=\"" + entLow + "\">\n      <pre>{JSON.stringify(form)}</pre>\n      <button type=\"submit\">Save</button>\n    </form>\n  );\n}\n");
        putF(files, "src/app/" + table + "/" + table + ".css",
             ".crud-page {\n  display: grid;\n  gap: 16px;\n}\n\n.crud-form {\n  display: grid;\n  gap: 12px;\n}\n");
        putF(files, "tests/" + entLow + "Crud.test.ts",
             "import { describe, expect, it } from 'vitest';\n\ndescribe('" + entity + " CRUD', () => {\n  it('exposes contract', () => {\n    expect('" + table + "').toBeTruthy();\n  });\n});\n");
    } else if (stack == "go") {
        size_t maxName = 2; // "ID"
        size_t maxType = 5; // "int64"
        for (const auto& f : fields) {
            maxName = std::max(maxName, f.name.size());
            maxType = std::max(maxType, goType(f.type).size());
        }
        auto padCol = [](const std::string& s, size_t w) {
            return s + std::string(w > s.size() ? (w - s.size()) : 0, ' ');
        };
        std::string gFields = "\t" + padCol("ID", maxName) + " " + padCol("int64", maxType) + " `json:\"id\"`\n";
        for (const auto& f : fields) {
            gFields += "\t" + padCol(pascalCase(f.name), maxName) + " " + padCol(goType(f.type), maxType) + " `json:\"" + f.name + "\"`\n";
        }
        putF(files, "internal/model/" + entLow + ".go",
             "package model\n\ntype " + entity + " struct {\n" + gFields + "}\n");
        putF(files, "internal/repo/" + entLow + "_repo.go",
             "package repo\n\nimport \"sync\"\n\ntype " + entity + "Repo struct {\n\tmu sync.RWMutex\n}\n\nfunc New" + entity + "Repo() *" + entity + "Repo {\n\treturn &" + entity + "Repo{}\n}\n");
        putF(files, "internal/handler/" + entLow + "_handler.go",
             "package handler\n\nimport (\n\t\"log\"\n\t\"net/http\"\n)\n\nfunc List" + tablePascal + "(w http.ResponseWriter, r *http.Request) {\n\tw.Header().Set(\"Content-Type\", \"application/json\")\n\tw.WriteHeader(http.StatusOK)\n\tif _, err := w.Write([]byte(\"[]\")); err != nil {\n\t\tlog.Printf(\"write response failed: %v\", err)\n\t}\n}\n");
        putF(files, "internal/handler/" + entLow + "_handler_test.go",
             "package handler\n\nimport (\n\t\"net/http\"\n\t\"net/http/httptest\"\n\t\"testing\"\n)\n\nfunc TestList" + tablePascal + "(t *testing.T) {\n\treq := httptest.NewRequest(http.MethodGet, \"/" + table + "\", nil)\n\trec := httptest.NewRecorder()\n\tList" + tablePascal + "(rec, req)\n\tif rec.Code != http.StatusOK {\n\t\tt.Fatalf(\"expected 200, got %d\", rec.Code)\n\t}\n}\n");
    } else if (stack == "rust") {
        std::string rFields;
        std::string rInit;
        for (const auto& f : fields) {
            std::string sn = codegenToSnakeCase(f.name);
            rFields += "    pub " + sn + ": " + rustType(f.type) + ",\n";
            std::string def = (f.type == "int") ? "0" : (f.type == "float" ? "0.0" : (f.type == "bool" ? "false" : "String::from(\"demo\")"));
            rInit += "            " + sn + ": " + def + ",\n";
        }
        putF(files, "src/models/" + entLow + ".rs",
             "#[derive(Debug, Clone, PartialEq)]\npub struct " + entity + " {\n    pub id: i64,\n" + rFields + "}\n");
        putF(files, "src/errors.rs",
             "#[derive(Debug, Clone, PartialEq)]\npub enum AppError {\n    NotFound,\n    Validation(String),\n}\n");
        putF(files, "src/models/" + entLow + "_test.rs",
             "#[cfg(test)]\nmod tests {\n    use super::" + entity + ";\n\n    #[test]\n    fn " + codegenToSnakeCase(entity) + "_roundtrip_id() {\n        let item = " + entity + " {\n            id: 1,\n" + rInit + "        };\n        assert_eq!(item.id, 1);\n    }\n}\n");
    } else if (stack == "vue") {
        std::string iface;
        for (const auto& f : fields) iface += "  " + f.name + ": " + tsType(f.type) + ";\n";
        putF(files, "src/types/" + entLow + ".ts",
             "export interface " + entity + " {\n  id: number;\n" + iface + "}\n");
        putF(files, "src/components/" + entity + "Crud.vue",
             "<script setup lang=\"ts\">\nimport { ref } from 'vue';\nimport type { " + entity + " } from '../types/" + entLow + "';\n\nconst items = ref<" + entity + "[]>([]);\n</script>\n\n<template>\n  <section class=\"crud-panel\">\n    <h1>" + entity + "</h1>\n    <ul>\n      <li v-for=\"item in items\" :key=\"item.id\">{{ item.id }}</li>\n    </ul>\n  </section>\n</template>\n\n<style scoped>\n.crud-panel {\n  display: grid;\n  gap: 12px;\n}\n</style>\n");
        putF(files, "src/styles/" + table + ".css",
             ":root {\n  --crud-gap: 12px;\n}\n");
    } else if (stack == "svelte") {
        std::string iface;
        for (const auto& f : fields) iface += "  " + f.name + ": " + tsType(f.type) + ";\n";
        putF(files, "src/lib/types/" + entLow + ".ts",
             "export interface " + entity + " {\n  id: number;\n" + iface + "}\n");
        putF(files, "src/lib/components/" + entity + "Crud.svelte",
             "<script lang=\"ts\">\n  import type { " + entity + " } from '../types/" + entLow + "';\n  let { items = [] }: { items?: " + entity + "[] } = $props();\n</script>\n\n<section class=\"crud-panel\">\n  <h1>" + entity + "</h1>\n  {#each items as item}\n    <div>{item.id}</div>\n  {/each}\n</section>\n\n<style>\n  .crud-panel {\n    display: grid;\n    gap: 12px;\n  }\n</style>\n");
        putF(files, "src/lib/styles/" + table + ".css",
             ":root {\n  --crud-gap: 12px;\n}\n");
    } else {
        error = "Unknown crud stack: " + stackRaw;
        return false;
    }

    outManifest = CodegenValue::makeMap(std::move(files));
    return true;
}

} // namespace stdlib
} // namespace nevaarize
