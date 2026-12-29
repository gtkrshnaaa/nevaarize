#!/usr/bin/env bash
# Supremacy CLI installer: compile engine/cli/sovereign.nva into a standalone
# zero-engine Linux x86-64 ELF64 binary and install it into bin.

set -euo pipefail

DEFAULT_REPO="gtkrshnaaa/nevaarize"
DEFAULT_REF="main"
DEFAULT_INSTALL_DIR="${HOME}/.local/bin"
RAW_INSTALL_URL="https://raw.githubusercontent.com/${DEFAULT_REPO}/main/products/framework/supremacy/install.sh"

REPO="${SUPREMACY_REPO:-$DEFAULT_REPO}"
REF="${SUPREMACY_REF:-$DEFAULT_REF}"
INSTALL_DIR="${SUPREMACY_INSTALL_DIR:-$DEFAULT_INSTALL_DIR}"
SOURCE_DIR="${SUPREMACY_SOURCE_DIR:-}"
NEVAARIZE_BIN="${NEVAARIZE_BIN:-}"
TMP_DIR=""

die() {
    echo "[x] $*" >&2
    exit 1
}

cleanup() {
    if [ -n "${TMP_DIR:-}" ] && [ -d "$TMP_DIR" ]; then
        rm -rf "$TMP_DIR"
    fi
}
trap cleanup EXIT

usage() {
    cat <<EOF
Supremacy CLI installer

Quick install:
  curl -fsSL ${RAW_INSTALL_URL} | bash

Usage:
  curl -fsSL ${RAW_INSTALL_URL} | bash -s -- [options]
  bash products/framework/supremacy/install.sh [options]

Options:
  --install-dir DIR     Install binary into DIR (default: \$HOME/.local/bin)
  --source-dir DIR      Use a local Supremacy checkout instead of downloading
  --ref REF             GitHub branch, tag, or commit (default: ${DEFAULT_REF})
  --repo OWNER/NAME     GitHub repository (default: ${DEFAULT_REPO})
  --nevaarize-bin PATH  Path to the nevaarize binary (default: lookup in PATH)
  -h, --help            Show this help

Environment overrides:
  SUPREMACY_INSTALL_DIR, SUPREMACY_SOURCE_DIR, SUPREMACY_REF,
  SUPREMACY_REPO, NEVAARIZE_BIN
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --install-dir)
            [ "$#" -ge 2 ] || die "Missing value for --install-dir"
            INSTALL_DIR="$2"
            shift 2
            ;;
        --source-dir)
            [ "$#" -ge 2 ] || die "Missing value for --source-dir"
            SOURCE_DIR="$2"
            shift 2
            ;;
        --ref)
            [ "$#" -ge 2 ] || die "Missing value for --ref"
            REF="$2"
            shift 2
            ;;
        --repo)
            [ "$#" -ge 2 ] || die "Missing value for --repo"
            REPO="$2"
            shift 2
            ;;
        --nevaarize-bin)
            [ "$#" -ge 2 ] || die "Missing value for --nevaarize-bin"
            NEVAARIZE_BIN="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            die "Unknown option: $1 (use --help for usage)"
            ;;
    esac
done

[ "$(uname -s)" = "Linux" ] || die "Supremacy CLI requires Linux x86-64"
[ "$(uname -m)" = "x86_64" ] || die "Supremacy CLI requires x86_64 architecture"

if [ -z "$NEVAARIZE_BIN" ]; then
    if command -v nevaarize >/dev/null 2>&1; then
        NEVAARIZE_BIN="$(command -v nevaarize)"
    elif [ -x "./bin/nevaarize" ]; then
        NEVAARIZE_BIN="$(cd ./bin && pwd)/nevaarize"
    else
        die "nevaarize binary not found in PATH. Install Nevaarize first or pass --nevaarize-bin."
    fi
fi
[ -x "$NEVAARIZE_BIN" ] || die "nevaarize binary is not executable: $NEVAARIZE_BIN"

if [ -z "$SOURCE_DIR" ]; then
    command -v curl >/dev/null 2>&1 || die "curl is required to download Supremacy source"
    command -v tar >/dev/null 2>&1 || die "tar is required to extract Supremacy source"
    TMP_DIR="$(mktemp -d)"
    ARCHIVE_URL="https://github.com/${REPO}/archive/${REF}.tar.gz"
    echo "[*] Downloading ${ARCHIVE_URL}"
    curl -fsSL "$ARCHIVE_URL" -o "${TMP_DIR}/src.tar.gz"
    tar -xzf "${TMP_DIR}/src.tar.gz" -C "$TMP_DIR"
    EXTRACTED_ROOT="$(find "$TMP_DIR" -mindepth 1 -maxdepth 1 -type d | head -n 1)"
    [ -n "$EXTRACTED_ROOT" ] || die "Failed to locate extracted source directory"
    SOURCE_DIR="${EXTRACTED_ROOT}/products/framework/supremacy"
fi

ENTRY_FILE="${SOURCE_DIR}/template/supremacy/engine/cli/sovereign.nva"
if [ ! -f "$ENTRY_FILE" ] && [ -f "${SOURCE_DIR}/engine/cli/sovereign.nva" ]; then
    ENTRY_FILE="${SOURCE_DIR}/engine/cli/sovereign.nva"
fi
[ -f "$ENTRY_FILE" ] || die "Entry script not found: $ENTRY_FILE"

mkdir -p "$INSTALL_DIR"
TARGET_BIN="${INSTALL_DIR}/supremacy"
TMP_BIN="${TARGET_BIN}.tmp.$$"

echo "[*] Building standalone zero-engine binary: ${TARGET_BIN}"
"$NEVAARIZE_BIN" build "$ENTRY_FILE" -o "$TMP_BIN"
chmod 0755 "$TMP_BIN"
mv -f "$TMP_BIN" "$TARGET_BIN"

echo "[*] Verifying installed binary"
"$TARGET_BIN" sovereign version

echo "[OK] Installed Supremacy CLI to ${TARGET_BIN}"
case ":${PATH}:" in
    *":${INSTALL_DIR}:"*)
        echo "     Run: supremacy sovereign help"
        ;;
    *)
        echo "     Add ${INSTALL_DIR} to your PATH to run without ./:"
        echo "       export PATH=\"${INSTALL_DIR}:\$PATH\""
        ;;
esac
