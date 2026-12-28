# Contributing to Nevaarize

Thank you for your interest in Nevaarize. The repository is public and open source under the MIT License, but it is currently being developed and maintained by its author as an independent, personal engineering project.

## Contribution Availability

External contributions are not being actively solicited at this stage. Pull requests, issues, and feature proposals may not be reviewed, answered, or merged promptly. Some pull requests may remain open for an extended period or be closed if they do not align with the current architecture, style, verification requirements, or roadmap. This is not a judgment on the value of your interest or work.

You are welcome to read the code, learn from it, report a clear bug with a minimal reproduction, or share a thoughtful suggestion. Please read the [Code of Conduct](CODE_OF_CONDUCT.md) before participating in project spaces.

## Reporting Issues

Useful bug reports include:

- Nevaarize version from `nevaarize --version`.
- Operating system, architecture, and relevant `NEVAARIZE_*` environment variables.
- A minimal `.nva` script or command that reproduces the issue.
- Expected output and actual output, including whether `--verify-jit`, `--jit-no-opt`, or `--eval-oracle` changes the result.
- Whether the issue occurs in release, stress-GC, ASan, UBSan, or TSan builds.

Do not include secrets, tokens, private keys, or personal data in public issues. For security-sensitive reports, follow the [Security Policy](https://github.com/gtkrshnaaa/nevaarize/wiki/Security-Policy) and avoid public disclosure.

## Development Standards

The repository follows these engineering rules:

- **Zero external dependencies**: only the C++26 standard library, compiler intrinsic headers, and allowlisted Linux/POSIX headers. Do not add package manifests, vendored code, prebuilt objects, external link flags, or dynamic loading.
- **Target contract**: Linux x86-64-v2 baseline with runtime AVX2 and AVX-512 dispatch for SIMD helpers. Do not use `-march=native`.
- **No syntax changes by default**: language syntax and grammar remain stable unless explicitly approved.
- **Framework-agnostic core (mandatory)**: `core/` and `core/stdlib/` must never hardcode framework names, folder layouts (such as `engine/cli/` or `cli/`), template syntax, or ORM conventions. Read [`docs/internals/framework-agnostic-core.md`](docs/internals/framework-agnostic-core.md) before touching the runtime or CLI.
- **Task-driven workflow**: all tracked changes belong to a local task in `tasks/` with `tasks/CURRENT.md` locked. Keep one cohesive task per feature or fix and commit atomically with task references.
- **Verification evidence**: every fix needs concrete test or command evidence. Mock theater, tautological assertions, and mocking the unit under test are forbidden.
- **Permanent regression lock (mandatory)**: every real bug fixed MUST add a permanent `<NNN>-<slug>.nva` + `<NNN>-<slug>.expected` regression test under [`tests/regressions/`](tests/regressions/README.md) with `Regression`/`Fix`/`Root cause` header comments and pass 3-way parity (`JIT` == `--jit-no-opt` == `--eval-oracle`) before closing the task or merging.
- **Documentation**: all source comments, documentation, tests, and commit messages use English with no emojis and no em dashes. Keep README, `docs/`, embedded terminal docs, and the GitHub Wiki synchronized.
- **Sandbox testing**: run builds, tests, fuzzers, sanitizers, and benchmarks through `./scripts/test.sh` so containers are capped at 50 percent of currently free host CPU and RAM.

## Useful Commands

```bash
./scripts/test.sh build
./scripts/test.sh run --verify-jit tests/golden/01_arithmetic_and_promotion.nva
./scripts/test.sh all
./scripts/test.sh docs
./scripts/test.sh hygiene
./scripts/test.sh validator
./bin/nevaarize tests/regressions/runRegressions.nva
./scripts/test.sh verify
```

The exact command table and full gate matrix are in the [Testing and Verification wiki page](https://github.com/gtkrshnaaa/nevaarize/wiki/Testing-and-Verification). The development workflow, repository layout, module checklist, and documentation surfaces are described in the [Contributing and Development Workflow wiki page](https://github.com/gtkrshnaaa/nevaarize/wiki/Contributing-and-Development-Workflow).

## Pull Request Checklist

- [ ] The change respects the MIT License and Code of Conduct.
- [ ] The change stays within the zero-dependency C++26 and Linux x86-64-v2 policy.
- [ ] Language syntax and grammar are unchanged unless explicitly approved.
- [ ] Relevant tests are added or updated with real assertions and execution evidence.
- [ ] For every bug fix, a permanent regression test (`<NNN>-<slug>.nva` + `.expected`) is added under `tests/regressions/` and passes `runRegressions.nva`.
- [ ] Relevant documentation and wiki pages are updated.
- [ ] All authored text is English with no emojis and no em dashes.
- [ ] The full verification pipeline or the relevant sandbox gates pass.

## License

By contributing, you agree that your contributions are licensed under the MIT License. See [LICENSE](LICENSE) for details.
