# Supremacy

Full-stack and backend-only web framework written in pure Nevaarize (`.nva`).

## Quick Install CLI

Install the standalone zero-engine `supremacy` binary into `$HOME/.local/bin`:

```bash
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/products/framework/supremacy/install.sh | bash
supremacy sovereign help
supremacy sovereign version
```

Requirements: `nevaarize` installed in `PATH` on Linux x86-64.

## Architecture

The project root exposes a clean MVC surface for application code, while all framework internals, rules, compilers, and CLI tooling live inside `engine/`.

```text
supremacy/
|-- public/
|   |-- main.nva               # Application entry point
|   `-- assets/                # Static assets (fullstack mode)
|-- routes/
|   |-- web.nva                # HTML routes (.bone.nva)
|   `-- api.nva                # JSON / API-only routes
|-- app/
|   |-- controllers/           # Request handlers
|   |-- models/                # Entity definitions
|   `-- middleware/            # Application middleware
|-- views/
|   |-- layouts/               # Base .bone.nva layouts
|   `-- welcome.bone.nva       # Default view template
|-- database/
|   |-- migrations/            # Schema migrations
|   `-- seeders/               # Database seeders
|-- config/
|   `-- app.nva                # Mode (fullstack / api) and DB settings
|-- storage/
|   |-- cache/                 # Compiled .bone.nva cache
|   `-- logs/                  # Runtime logs
|-- engine/                    # Untouched framework core
|   |-- kernel.nva             # Bootstrap and lifecycle
|   |-- router.nva             # Route rules and dispatch
|   |-- orm.nva                # Model rules and query builder (SQLite-first)
|   |-- bone.nva               # .bone.nva HTML escaping and compiler
|   |-- http.nva               # Request, response, middleware pipeline
|   |-- security.nva           # Session, cookie, CSRF, validator
|   |-- errors.nva             # Dev/prod error formatter
|   `-- cli/
|       |-- sovereign.nva      # CLI runner (creator/controller commands)
|       `-- commands/          # serve, make, migrate, newApp
`-- tests/
    `-- runSupremacyTests.nva
```

All Supremacy source code, engine modules, storage adapters, template engine, and CLI tooling live strictly inside `products/framework/supremacy/` (with core internals under `engine/`). No external `products/driver/` dependency is used.
