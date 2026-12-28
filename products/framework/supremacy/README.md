# Supremacy

Full-stack and backend-only web framework written in pure Nevaarize (`.nva`).

## Design Goals

- Choose full-stack mode (HTTP server + `.bone.nva` templates + assets) or API-only backend mode.
- Template engine (`.bone.nva`) compiles to cached pure `.nva` code with automatic HTML escaping by default.
- SQLite-first pure `.nva` database layer planned under `products/driver/`, expandable to PostgreSQL and other protocols.
- Single-command project scaffolding and CLI tooling (replacing Laravel Artisan style commands).
- Zero external dependencies and zero changes required to Nevaarize core grammar.

## Layout

- `src/bone.nva`: Minimal starter for `.bone.nva` HTML escaping and template rendering.
- `cli/supremacy.nva`: Starter CLI entry point using `system.parseArgs`.
- `templates/welcome.bone.nva`: Sample `.bone.nva` template.
