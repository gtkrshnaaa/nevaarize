# Nevaarize Installation Guide

This guide covers installing Nevaarize on Linux x86-64 from the official GitHub repository. The installer builds the static release binary from source, so it works without prebuilt release artifacts and verifies the toolchain and dependency policy before installing. It displays a clean minimal header and progress bar while keeping verbose compiler output out of the console.

## Quick Install

Run this command in a Bash shell:

```bash
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh | bash
```

Use `-fsSL` with a single `f`. The flags mean fail on HTTP errors (`-f`), silent progress (`-s`), show errors even when silent (`-S`), and follow redirects (`-L`). `-ffsSL` is not the documented flag combination.

The installer:

1. Verifies Linux x86-64 and checks for `make`, `tar`, `python3`, and a C++26 compiler.
2. Downloads the current `main` source archive over HTTPS and extracts it into a temporary directory.
3. Builds the release binary with the strict dependency guard enabled while showing object-count progress in the bar.
4. Installs `nevaarize` atomically into `$HOME/.local/bin/nevaarize`.
5. Verifies the installed binary with `--version` and a smoke program, then removes temporary files.
6. Prints PATH guidance if `$HOME/.local/bin` is not currently in your `PATH`.

Compiler and `make` output are captured and hidden on success. If the build fails, the installer prints only the last 20 log lines before exiting non-zero. In an interactive terminal the progress bar updates in place; redirected logs receive deterministic plain progress lines without carriage-return artifacts.

The installer does not edit your shell configuration files and does not require `sudo` for the default user-local installation.

## Requirements

| Requirement | Details |
|:---|:---|
| Operating system | Linux x86-64 with x86-64-v2 support (SSE4.2, POPCNT, CMPXCHG16B) |
| Shell | Bash for the piped installer, or Bash to run `scripts/install.sh` directly |
| Download tools | `curl` for the one-liner command; the script also falls back to Python 3 `urllib` when `curl` is unavailable |
| Archive tools | `tar` with gzip support |
| Build tools | GNU `make` and Python 3 for the dependency policy guard |
| C++ compiler | Clang 18 or newer (preferred) or GCC 14 or newer with C++26 (`-std=c++26`) support |
| Runtime dependencies | None. The release binary is static and links only allowlisted system C/C++ runtime libraries |
| Optional | Docker for the repository verification sandbox (`./scripts/test.sh`) |

Check your compiler before installing:

```bash
clang++ --version
g++ --version
```

The compiler must accept C++26 mode. The installer selects `clang++` when available, then falls back to `g++`. Use `--compiler` to select a specific executable such as `clang++-21` or `g++-14`.

## Install Options

The one-liner accepts options through `bash -s --`:

```bash
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh | bash -s -- [options]
```

| Option | Environment override | Default | Purpose |
|:---|:---|:---|:---|
| `--install-dir DIR` | `NEVAARIZE_INSTALL_DIR` | `$HOME/.local/bin` | Directory for the installed `nevaarize` binary |
| `--ref REF` | `NEVAARIZE_REF` | `main` | GitHub branch, tag, or commit archive to build |
| `--repo OWNER/NAME` | `NEVAARIZE_REPO` | `gtkrshnaaa/nevaarize` | GitHub repository in `owner/name` format |
| `--archive-url URL` | `NEVAARIZE_ARCHIVE_URL` | GitHub archive for `--ref` | Custom `.tar.gz` source archive URL |
| `--source-dir DIR` | `NEVAARIZE_SOURCE_DIR` | unset | Build from a local source checkout instead of downloading |
| `--compiler CXX` | `NEVAARIZE_CXX` | `clang++`, then `g++` | C++26 compiler executable |
| `--build-jobs N` | `NEVAARIZE_BUILD_JOBS` | `min(nproc, 4)` | Parallel `make` jobs |
| `-h`, `--help` | none | none | Print installer usage and exit |

Command-line options override environment variables. When using environment variables with a pipe, place the assignment on the `bash` side of the pipeline:

```bash
# Stop the installer if any pipeline stage fails
set -o pipefail

# Install into a custom user directory
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh \
  | bash -s -- --install-dir "$HOME/tools/bin"

# Build a pinned branch or tag from the GitHub archive
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh \
  | bash -s -- --ref v0.10.0

# Select GCC and limit build concurrency
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh \
  | bash -s -- --compiler g++ --build-jobs 2

# Environment override example (assignment applies to bash, not curl)
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh \
  | NEVAARIZE_INSTALL_DIR="$HOME/.local/bin" bash
```

`--source-dir` and `--archive-url` are mutually exclusive.

## PATH Setup

The default installation directory is `$HOME/.local/bin`. If it is not in your current `PATH`, the installer prints the exact export line. You can enable it immediately in the current shell:

```bash
export PATH="$HOME/.local/bin:$PATH"
```

Persist the change for Bash by adding it to `~/.bashrc`:

```bash
echo 'export PATH="$HOME/.local/bin:$PATH"' >> ~/.bashrc
source ~/.bashrc
```

For Zsh, use `~/.zshrc`:

```bash
echo 'export PATH="$HOME/.local/bin:$PATH"' >> ~/.zshrc
source ~/.zshrc
```

For Fish:

```fish
fish_add_path "$HOME/.local/bin"
```

## Verify the Installation

Run the installed binary and inspect its built-in documentation:

```bash
nevaarize --version
nevaarize docs
nevaarize docs getting-started
nevaarize docs module orchestrator
```

Create and run a hello-world program:

```bash
cat > hello.nva <<'EOF'
print("Hello, Nevaarize!")
EOF

nevaarize hello.nva
```

Expected output:

```text
Hello, Nevaarize!
```

The installed binary is standalone. It includes the terminal manual and embedded standard library summaries, while `nevaarize docs module <name>` loads canonical Markdown files from `docs/stdlib/<name>.md` when `NEVAARIZE_DOCS_DIR` or a repository checkout is available.

## Install for All Users

Prefer the default user-local installation unless you need a system-wide binary. To install into `/usr/local/bin`, use a reviewed copy of the script and run it with `sudo`:

```bash
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh \
  -o /tmp/nevaarize-install.sh
less /tmp/nevaarize-install.sh

sudo bash /tmp/nevaarize-install.sh --install-dir /usr/local/bin
rm -f /tmp/nevaarize-install.sh
```

Reviewing the script before running it with elevated privileges is recommended. The installer itself only writes the `nevaarize` binary into the selected install directory and uses a temporary build directory that is removed on exit.

## Install from a Local Checkout or Custom Archive

From an existing repository checkout, the installer copies the source into a temporary build tree, excluding build artifacts, builds a fresh release binary, and installs it:

```bash
git clone https://github.com/gtkrshnaaa/nevaarize.git
cd nevaarize
bash scripts/install.sh --source-dir . --install-dir "$HOME/.local/bin"
```

You can also provide a GitHub-style `.tar.gz` archive containing a single top-level directory:

```bash
bash scripts/install.sh \
  --archive-url "https://example.com/nevaarize-main.tar.gz" \
  --install-dir "$HOME/.local/bin"
```

For repository development, the Docker sandbox remains the recommended workflow:

```bash
./scripts/test.sh build
./scripts/test.sh run examples/basics.nva
./scripts/test.sh installer
```

## Manual Installation

If you prefer to run each step yourself instead of using the installer:

```bash
set -euo pipefail

curl -fsSL https://github.com/gtkrshnaaa/nevaarize/archive/main.tar.gz \
  -o /tmp/nevaarize-source.tar.gz
mkdir -p /tmp/nevaarize-source
tar -xzf /tmp/nevaarize-source.tar.gz --strip-components=1 -C /tmp/nevaarize-source

make -C /tmp/nevaarize-source -j"$(nproc)" CXX=clang++ release
install -m 755 /tmp/nevaarize-source/bin/nevaarize "$HOME/.local/bin/nevaarize"

"$HOME/.local/bin/nevaarize" --version
rm -rf /tmp/nevaarize-source /tmp/nevaarize-source.tar.gz
```

The release build runs the strict dependency guard before compilation and audits the linked binary after linking. External libraries, package manifests, vendored code, and dynamic loading APIs are rejected.

## Maintainer Release Packaging

Maintainers can build a deterministic local release archive containing the static binary, documentation, manifest, and SHA256 checksum without a remote build service:

```bash
make package
# Or override the output directory or version
bash scripts/package.sh --output /tmp/nevaarize-dist --version v0.10.0
./scripts/test.sh packaging
```

The full packaging contract, archive layout, checksum verification, and reproducibility details are documented in [docs/RELEASE.md](RELEASE.md). Release archives are produced locally; no GitHub Actions workflow is required.

## Update and Uninstall

To update a user-local installation, run the quick install command again. The installer replaces the binary atomically after the new build succeeds.

To uninstall the default user-local binary:

```bash
rm -f "$HOME/.local/bin/nevaarize"
```

For a system-wide installation:

```bash
sudo rm -f /usr/local/bin/nevaarize
```

The installer does not modify shell profiles, so remove any PATH export or `fish_add_path` entry you added manually if you no longer need it.

## Security Notes

- The quick install fetches the installer and source archive over HTTPS from GitHub.
- The installer builds from source in a private temporary directory and verifies the installed binary with a smoke program.
- The strict dependency policy guard runs during the release build and audits the final binary linkage.
- The installer refuses non-Linux or non-x86-64 hosts and fails before building when required tools are missing.
- Temporary source and build files are removed on success, failure, and interrupt signals.
- The installer does not use `sudo`, modify shell startup files, or install files outside the chosen install directory.

If you want to inspect the installer first, download it and read it before running:

```bash
curl -fsSL https://raw.githubusercontent.com/gtkrshnaaa/nevaarize/main/scripts/install.sh \
  -o /tmp/nevaarize-install.sh
less /tmp/nevaarize-install.sh
bash /tmp/nevaarize-install.sh --help
```

## Troubleshooting

| Symptom | Cause and fix |
|:---|:---|
| `curl: (22) The requested URL returned error: 404` | The branch, tag, ref, or repository is invalid. Check `--ref` and `--repo`; the default ref is `main`. |
| `curl: command not found` | Install `curl` or invoke `scripts/install.sh` with another download method. The script falls back to Python 3 `urllib` for archive downloads when run directly. |
| `Missing required command: make` or `tar` or `python3` | Install the missing build prerequisite and rerun the installer. |
| `No C++26 compiler found` | Install Clang 18+ or GCC 14+, or pass `--compiler /path/to/clang++`. |
| `C++26 mode is unavailable in clang++` | The selected compiler is too old. Install a newer compiler or pass `--compiler g++` with GCC 14+. |
| `Install directory is not writable` | Choose a writable path with `--install-dir "$HOME/.local/bin"` or run with sufficient permissions. |
| `nevaarize: command not found` after install | Add `$HOME/.local/bin` (or your chosen install directory) to `PATH` and open a new shell. |
| `Failed to download source archive` | Check network connectivity, proxy settings, and the selected ref. You can test the archive URL directly with `curl -fsSL`. |
| Release build fails on dependency policy | Ensure the source archive is complete and unmodified, and that `python3 scripts/check_dependencies.py --source-only` succeeds. |
| `Nevaarize requires Linux x86-64` | The release target only supports Linux x86-64-v2 and newer. |

For repository verification and contribution setup, see [Getting Started](mddocs/GETTINGSTARTED.md), [Testing and Hardening Status](internals/testing-and-hardening-plan.md), and [Dependency Policy](internals/dependency-policy.md).
