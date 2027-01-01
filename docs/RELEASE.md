# Nevaarize Release Packaging

Nevaarize ships as a static Linux x86_64-v2 binary with zero runtime dependencies. Release artifacts are produced locally through a deterministic packaging pipeline and verified inside the same Docker sandbox used for the rest of the repository. The repository does not use GitHub Actions or any remote build service.

## Quick Packaging

Run the packager from a repository checkout inside the sandbox shell:

```bash
make package
```

The `make package` target depends on the release build and writes artifacts to `dist/` by default. You can also run the packager directly:

```bash
bash scripts/package.sh
bash scripts/package.sh --skip-build --output /tmp/nevaarize-dist --version v0.11.1
```

By default `scripts/package.sh` runs the strict dependency policy guard, builds the static release binary with `make release`, stages metadata and documentation, and writes the archive, checksum, and manifest through atomic replacement.

## Options

| Option | Purpose |
|:---|:---|
| `--output DIR` | Select the output directory. Default is `<repo>/dist`. |
| `--version VERSION` | Override the package version. Default is parsed from `bin/nevaarize --version`. |
| `--skip-build` | Skip the dependency policy check and release build; require an existing executable `bin/nevaarize`. |
| `-h`, `--help` | Print usage, artifact names, and environment options. |

`BUILD_JOBS` controls parallel make jobs when the packager invokes the release build. The packager rejects unknown options, malformed version strings, missing files, a missing or non-executable binary, and output paths that are not directories.

## Artifacts

Given a version such as `v0.11.1`, the output directory contains:

- `nevaarize-v0.11.1-linux-x86_64.tar.gz`: compressed release archive.
- `nevaarize-v0.11.1-linux-x86_64.tar.gz.sha256`: SHA256 checksum line with the archive filename.
- `nevaarize-v0.11.1-linux-x86_64.manifest.json`: package manifest identical to the manifest inside the archive.

Archive layout:

```text
nevaarize-v0.11.1-linux-x86_64/
  LICENSE
  README.md
  bin/nevaarize
  docs/INSTALLATION.md
  docs/stdlib/README.md
  docs/stdlib/<module>.md
  manifest.json
```

The internal `manifest.json` records `name`, `version`, `target` (`linux-x86_64`), `baseline` (`x86-64-v2`), `binary` (`path`, `sha256`, `size`), and the sorted `files` payload list. The packaged binary is executable (`0755`); documentation and manifest files use `0644`.

## Reproducibility and Verification

Archives are reproducible: entries are sorted by path, mtimes are fixed to epoch zero, ownership is normalized to root with empty user and group names, modes are normalized, and gzip headers carry no timestamp or original filename. Re-running the packager with the same binary and inputs produces byte-identical archive, checksum, and manifest files.

You can inspect the archive and checksum manually:

```bash
cd dist
sha256sum -c nevaarize-v0.11.1-linux-x86_64.tar.gz.sha256
tar -tzf nevaarize-v0.11.1-linux-x86_64.tar.gz | head
mkdir -p /tmp/nevaarize-package && tar -xzf nevaarize-v0.11.1-linux-x86_64.tar.gz -C /tmp/nevaarize-package
/tmp/nevaarize-package/nevaarize-v0.11.1-linux-x86_64/bin/nevaarize --version
/tmp/nevaarize-package/nevaarize-v0.11.1-linux-x86_64/bin/nevaarize docs module json
```

The manifest file list should match every regular payload file in the archive except `manifest.json` itself. Because the archive preserves `bin/nevaarize` next to `docs/stdlib`, `nevaarize docs module <name>` loads canonical Markdown pages from the extracted package without external documentation files.

Run the packaging verification gate inside the resource-capped Docker sandbox:

```bash
./scripts/test.sh packaging
./scripts/test.sh verify
```

`tests/packaging/run_package_tests.py` validates shell and Python syntax, help output, error handling, default build artifact creation, manifest metadata, archive prefix modes and deterministic metadata, checksum and payload parity, extracted binary version/smoke/canonical docs behavior, byte-identical rebuild determinism, `--version` override naming, and README/Makefile/test/documentation wiring.


## Signed Releases, SBOM, and Offline Verification

Release packaging requires `NEVAARIZE_RELEASE_SEED_HEX` to hold a 64-character hex Ed25519 seed. `scripts/package.sh` uses the staged Nevaarize binary's dependency-free Ed25519 implementation to sign the deterministic archive and derive the public key. The signing seed is read from the environment and never passed on the command line or embedded in the archive.

The output directory now contains:

- `nevaarize-<version>-linux-x86_64.tar.gz`
- `nevaarize-<version>-linux-x86_64.tar.gz.sha256`
- `nevaarize-<version>-linux-x86_64.tar.gz.sig` (128 hex characters, Ed25519 signature over archive bytes)
- `nevaarize-<version>-linux-x86_64.pub` (64 hex characters, Ed25519 public key)
- `nevaarize-<version>-linux-x86_64.manifest.json`
- `nevaarize-<version>-linux-x86_64.sbom.json` (deterministic SBOM with sorted file components and SHA-256 digests, zero external dependencies)

The archive includes `sbom.json`, `manifest.json`, the binary, documentation, and `LICENSE` with fixed ownership, modes, sorted members, and epoch-zero timestamps. `scripts/verify_release.py` performs offline verification of the checksum, Ed25519 signature through `nevaarize release verify`, manifest payload alignment, SBOM component hashes, archive member determinism, modes, and required files:

```bash
python3 scripts/verify_release.py --archive dist/nevaarize-v0.11.1-linux-x86_64.tar.gz --binary ./bin/nevaarize
```

Tampered archives, wrong signatures or public keys, missing metadata files, and nondeterministic archive metadata are rejected. `NEVAARIZE_RELEASE_SEED_HEX` must remain a secret outside test environments; rotate the release key through a protected local secret store.
