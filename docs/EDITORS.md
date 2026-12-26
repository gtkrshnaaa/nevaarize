# Editor Integration and Language Server

Nevaarize includes a native Language Server Protocol server that runs over stdin and stdout. It is built into the static binary, requires no external runtime dependencies, and uses the same lexer, parser, and static validator as `nevaarize -grammar`.

## Starting the Server

Configure your editor's LSP client to launch:

```bash
nevaarize lsp
```

The command accepts no arguments. It reads Content-Length framed JSON-RPC 2.0 messages from stdin and writes framed responses and notifications to stdout. Standard output is reserved exclusively for protocol frames, so editor clients can capture stdout directly. The server exits with status `0` after a `shutdown` request followed by an `exit` notification and exits non-zero on malformed transport framing.

## Capabilities

`initialize` advertises these capabilities:

- Incremental document synchronization: `textDocumentSync` with `openClose: true` and `change: 2`; ranged content changes are applied in order before revalidating.
- Diagnostics through `textDocument/publishDiagnostics`.
- Hover help through `textDocument/hover`.
- Completions through `textDocument/completion` with `.` as a trigger character.
- Definition, references, rename, document symbols, and workspace symbols.
- Signature help with `(` and `,` trigger characters.
- Full semantic tokens with keyword, function, struct, and variable token types.
- Code actions for supported quick fixes.

Supported lifecycle methods are `initialize`, `initialized`, `shutdown`, and `exit`. Unknown requests return JSON-RPC error code `-32601`; unknown notifications are ignored. Malformed JSON messages return code `-32700`.

## Diagnostics

Opening or changing a document analyzes the in-memory text with `GrammarChecker`. For `file://` URIs the analyzer receives the decoded local filesystem path (including percent-encoded components and `file://localhost` host forms), so relative local imports resolve exactly as they do in CLI validation. Diagnostics use zero-based LSP ranges, map validator errors/warnings/performance hints to LSP severities `1`/`2`/`4`, include the rule identifier in `code`, set `source` to `nevaarize`, and strip ANSI formatting and source-pointer decoration from messages. Closing a document publishes an empty diagnostic list and removes the stored document text.

## Hover and Completion

Hover returns markdown descriptions for Nevaarize keywords, built-in functions, standard library module names, and identifiers. For standard library module names it points to `nevaarize docs module <name>`.

Completion provides context-aware suggestions:

- After `alias.`, where the document imports a standard library module with `import stdlib <module> as <alias>`, completion lists matching methods for that module. The implicit `simd.` namespace is also supported.
- In normal identifier positions, completion lists keywords, built-in functions, and standard library module names filtered by the current prefix.

## Editor Examples

Neovim 0.10 or newer can start the server with the built-in `vim.lsp.start` API:

```lua
vim.lsp.start({
  name = "nevaarize",
  cmd = { vim.fn.exepath("nevaarize"), "lsp" },
  root_dir = vim.fn.getcwd(),
})
```

For other editors, use any generic LSP client that supports stdio transport, set the launch command to `nevaarize lsp`, and associate the `.nva` file extension with language ID `nevaarize`. No network listener or background daemon is required.

## Verification

Run the protocol test suite inside the resource-capped Docker sandbox:

```bash
./scripts/test.sh lsp
./scripts/test.sh verify
```

`tests/lsp/run_lsp_tests.py` verifies 11 core checks and `tests/lsp/run_lsp_extended_tests.py` verifies 14 extended checks over real framed stdio: CLI help advertisement, initialize core and extended capabilities, valid and invalid diagnostics, full and incremental `didChange`, relative local import resolution from `file://` URIs, `didClose` clearing and document removal, module hover, alias method completion, definition, references, rename, document symbols, workspace symbols, signature help, semantic tokens, code actions, unknown-method error responses, and clean shutdown/exit lifecycle.

## Debug Adapter Protocol

`nevaarize dap` runs a Content-Length framed Debug Adapter Protocol server over stdin/stdout using the reference evaluator debug hook. It supports `initialize`, `launch` with a `program` source path, `setBreakpoints`, `configurationDone`, `threads`, `stackTrace` with source-located frames, `scopes`, bounded `variables` snapshots, `next`, `stepIn`, `stepOut`, `continue`, and `disconnect`. Debug output stays on the protocol channel and bounded local variables never include environment secrets. The deterministic profiler (`nevaarize --profile`) and JIT byte disassembler (`nevaarize --dump-asm`) are documented in the root CLI table.


## Production Language Services

The LSP server indexes bounded workspaces up to 256 `.nva` files, 4 MiB total, and depth 8. It supports cross-file definition, references, rename, workspace symbols, document links for local imports, document formatting, range formatting with validated ranges, semantic tokens, signature help, code actions, incremental synchronization, and bounded open-document storage (256 documents, 4 MiB each).

The DAP server supports conditional breakpoints, logpoints with `{expression}` interpolation, function breakpoints, exception filters, pause, bounded evaluate and setExpression, watch scopes, nested variable expansion (depth 4, 64 children per node, 256 references), and source-located stack traces. Expression evaluation is limited to 1024 bytes and 128 tokens without side effects.
