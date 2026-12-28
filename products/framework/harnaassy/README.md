# Harnaassy

Agentic coding framework written in pure Nevaarize (`.nva`).

## Design Goals

- Built directly on top of Nevaarize `harness`, `orchestrator`, `http`, `json`, `system`, and `crypto` stdlib modules.
- Structured tool execution, bounded sandboxed workers, durable event logging, and deterministic verification loops.
- Zero external dependencies and zero foreign extension ABI.

## Layout

- `src/agent.nva`: Minimal starter structure for an agent descriptor.
- `cli/harnaassy.nva`: Starter CLI entry point.
