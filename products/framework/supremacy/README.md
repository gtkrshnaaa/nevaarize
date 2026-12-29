# Supremacy Framework

Pure Nevaarize full-stack web framework with MVC conventions, atomic `.bone.nva` views, an opinionated engine DSL (`routeDsl`, `model`, `response`), and a standalone zero-engine True AOT CLI (`supremacy sovereign`).

## Folder Structure

```text
products/framework/supremacy/
├── install.sh      # Compiles the Sovereign CLI into a static ELF64 binary
├── README.md
├── ROADMAP.md
├── template/       # Reusable framework template (engine/, app/, views/, routes/, database/, storage/, tests/)
└── projects/       # Real-world applications built with Supremacy
    ├── README.md
    └── kestrel-systems/
```

## Quick Commands

Install the standalone CLI:

```bash
bash products/framework/supremacy/install.sh --source-dir "$PWD/products/framework/supremacy"
```

Run framework tests:

```bash
./bin/nevaarize products/framework/supremacy/template/tests/runSupremacyTests.nva
```

Inspect framework developer docs (human or machine-readable JSON):

```bash
supremacy sovereign docs
supremacy sovereign docs dsl --json
```

Run the Kestrel Systems sample project:

```bash
bash products/framework/supremacy/projects/kestrel-systems/run.sh 19999
```
