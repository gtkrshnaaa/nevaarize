# Todo & Work Backlog

This directory serves as the centralized workspace backlog and historical record for tasks, features, and roadmaps within Nevaarize.

## Directory Structure

- [`planned-uncompleted-work/`](./planned-uncompleted-work/): Historical 245-case algorithm backlog from the 1000-case master roadmap. All cases are implemented and verified in `examples/richcodesample/`; the directory name is preserved for path stability.

## Status & Workflow

1. **Backlog Reconciliation**: The 245-case backlog is complete with zero pending cases. See [`planned-uncompleted-work/README.md`](./planned-uncompleted-work/README.md) for current counts.
2. **State Resilience**: Task metadata, complexity bounds, and requirements remain versioned directly in git for auditability.
3. **Execution Pipeline**: Implement algorithms in `examples/richcodesample/`, verify correctness against the JIT compilation runtime, and close corresponding tasks in-stride via atomic git micro-commits. Run `./scripts/test.sh backlog` to verify every backlog target exists, is marked complete, and executes with exit 0 and zero `[FAIL]` output.
