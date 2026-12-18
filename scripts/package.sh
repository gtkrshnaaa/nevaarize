#!/usr/bin/env bash
# Nevaarize deterministic release packaging for Linux x86_64.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
BINARY="${ROOT_DIR}/bin/nevaarize"
OUTPUT_DIR="${ROOT_DIR}/dist"
VERSION=""
SKIP_BUILD=0
STAGE_ROOT=""

usage() {
    cat <<EOF
Nevaarize release packager

Usage:
  bash scripts/package.sh [options]

Options:
  --output DIR        Output directory (default: ${ROOT_DIR}/dist)
  --version VERSION   Package version override (default: binary --version)
  --skip-build        Skip dependency policy check and release build
  -h, --help          Show this help

Environment:
  BUILD_JOBS          Parallel make jobs used when building release

Artifacts:
  nevaarize-<version>-linux-x86_64.tar.gz
  nevaarize-<version>-linux-x86_64.tar.gz.sha256
  nevaarize-<version>-linux-x86_64.manifest.json

The archive contains bin/nevaarize, README.md, LICENSE, docs/INSTALLATION.md,
docs/stdlib/*.md, and manifest.json with fixed ownership, modes, and mtimes.
EOF
}

die() {
    echo "[x] $*" >&2
    exit 1
}

cleanup() {
    if [ -n "${STAGE_ROOT:-}" ] && [ -d "$STAGE_ROOT" ]; then
        rm -rf "$STAGE_ROOT"
    fi
}
trap cleanup EXIT

while [ "$#" -gt 0 ]; do
    case "$1" in
        --output)
            [ "$#" -ge 2 ] || die "--output requires a directory argument"
            OUTPUT_DIR="$2"
            shift 2
            ;;
        --output=*)
            OUTPUT_DIR="${1#*=}"
            shift
            ;;
        --version)
            [ "$#" -ge 2 ] || die "--version requires a version argument"
            VERSION="$2"
            shift 2
            ;;
        --version=*)
            VERSION="${1#*=}"
            shift
            ;;
        --skip-build)
            SKIP_BUILD=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            die "Unknown option: $1"
            ;;
    esac
done

for tool in python3 cp chmod mkdir mktemp; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        die "Missing required command: $tool"
    fi
done

if [ "$SKIP_BUILD" -eq 0 ]; then
    if ! command -v make >/dev/null 2>&1; then
        die "Missing required command: make"
    fi
    python3 "$ROOT_DIR/scripts/check_dependencies.py" --source-only
    make -C "$ROOT_DIR" -j"${BUILD_JOBS:-1}" release
fi

[ -x "$BINARY" ] || die "Release binary not found or not executable: $BINARY"
if [ ! -f "$ROOT_DIR/README.md" ]; then
    die "Missing required file: $ROOT_DIR/README.md"
fi
if [ ! -f "$ROOT_DIR/LICENSE" ]; then
    die "Missing required file: $ROOT_DIR/LICENSE"
fi
if [ ! -f "$ROOT_DIR/docs/INSTALLATION.md" ]; then
    die "Missing required file: $ROOT_DIR/docs/INSTALLATION.md"
fi
stdlib_docs=("$ROOT_DIR"/docs/stdlib/*.md)
if [ ! -e "${stdlib_docs[0]}" ]; then
    die "Missing required documentation: $ROOT_DIR/docs/stdlib/*.md"
fi
if [ ! -f "$SCRIPT_DIR/package_release.py" ]; then
    die "Missing packaging helper: $SCRIPT_DIR/package_release.py"
fi

if [ -z "$VERSION" ]; then
    IFS= read -r first_line < <("$BINARY" --version)
    VERSION="${first_line#Nevaarize }"
    VERSION="${VERSION%% *}"
fi
if [[ ! "$VERSION" =~ ^v[0-9][0-9A-Za-z._-]*$ ]]; then
    die "Invalid version: $VERSION"
fi

if ! mkdir -p "$OUTPUT_DIR" 2>/dev/null; then
    die "Cannot create output directory: $OUTPUT_DIR"
fi
if [ ! -d "$OUTPUT_DIR" ]; then
    die "Output path is not a directory: $OUTPUT_DIR"
fi
OUTPUT_DIR="$(cd "$OUTPUT_DIR" && pwd)"

TMP_ROOT="${TMPDIR:-/tmp}"
mkdir -p "$TMP_ROOT" 2>/dev/null || TMP_ROOT="/tmp"
STAGE_ROOT="$(mktemp -d "${TMP_ROOT%/}/nevaarize-package.XXXXXX")" || die "Cannot create temporary directory"
PACKAGE_NAME="nevaarize-${VERSION}-linux-x86_64"
PACKAGE_DIR="${STAGE_ROOT}/${PACKAGE_NAME}"

mkdir -p "${PACKAGE_DIR}/bin" "${PACKAGE_DIR}/docs/stdlib"
cp "$BINARY" "${PACKAGE_DIR}/bin/nevaarize"
chmod 0755 "${PACKAGE_DIR}/bin/nevaarize"
cp "$ROOT_DIR/README.md" "${PACKAGE_DIR}/README.md"
chmod 0644 "${PACKAGE_DIR}/README.md"
cp "$ROOT_DIR/LICENSE" "${PACKAGE_DIR}/LICENSE"
chmod 0644 "${PACKAGE_DIR}/LICENSE"
cp "$ROOT_DIR/docs/INSTALLATION.md" "${PACKAGE_DIR}/docs/INSTALLATION.md"
chmod 0644 "${PACKAGE_DIR}/docs/INSTALLATION.md"
for doc in "${stdlib_docs[@]}"; do
    cp "$doc" "${PACKAGE_DIR}/docs/stdlib/"
    chmod 0644 "${PACKAGE_DIR}/docs/stdlib/$(basename "$doc")"
done

python3 "$SCRIPT_DIR/package_release.py" \
    --stage "$PACKAGE_DIR" \
    --package-name "$PACKAGE_NAME" \
    --version "$VERSION" \
    --output-dir "$OUTPUT_DIR"

IFS=' ' read -r archive_sha _ < "${OUTPUT_DIR}/${PACKAGE_NAME}.tar.gz.sha256"
echo "[OK] Packaged nevaarize ${VERSION}"
echo "  archive:  ${OUTPUT_DIR}/${PACKAGE_NAME}.tar.gz"
echo "  checksum: ${OUTPUT_DIR}/${PACKAGE_NAME}.tar.gz.sha256"
echo "  manifest: ${OUTPUT_DIR}/${PACKAGE_NAME}.manifest.json"
echo "  sha256:   ${archive_sha}"
