# Supremacy Framework

Pure Nevaarize full-stack web framework with MVC conventions, atomic `.bone.nva` views, an opinionated engine DSL (`routeDsl`, `model`, `response`), and a standalone zero-engine True AOT CLI (`supremacy sovereign`).

## Folder Structure

```text
products/framework/supremacy/
├── install.sh                 # Compiles template/supremacy/engine/cli/sovereign.nva
├── README.md
├── ROADMAP.md
├── template/
│   └── supremacy/             # Clean reusable framework template (installed via curl | bash)
│       ├── app/
│       ├── config/
│       ├── database/
│       ├── engine/
│       ├── public/
│       ├── routes/
│       ├── skeleton/
│       ├── storage/
│       ├── tests/
│       └── views/
└── projects/                  # Standalone web apps built with Supremacy
    ├── README.md
    └── kestrel-systems/       # Complete independent showcase app
```

## Quick Commands

Install the standalone CLI:

```bash
bash products/framework/supremacy/install.sh --source-dir "$PWD/products/framework/supremacy"
```

Run framework template tests:

```bash
./bin/nevaarize products/framework/supremacy/template/supremacy/tests/runSupremacyTests.nva
```

Run the Kestrel Systems standalone project:

```bash
bash products/framework/supremacy/projects/kestrel-systems/run.sh 19999
```
