#!/usr/bin/env bash
# Nevaarize installer: fetch a source archive, build the static release binary,
# verify it, and install it into a user-selected directory.

set -euo pipefail

DEFAULT_REPO="gtkrshnaaa/nevaarize"
DEFAULT_REF="main"
RAW_INSTALL_URL="https://raw.githubusercontent.com/${DEFAULT_REPO}/main/scripts/install.sh"

REPO="${NEVAARIZE_REPO:-$DEFAULT_REPO}"
REF="${NEVAARIZE_REF:-$DEFAULT_REF}"
INSTALL_DIR="${NEVAARIZE_INSTALL_DIR:-}"
SOURCE_DIR="${NEVAARIZE_SOURCE_DIR:-}"
ARCHIVE_URL="${NEVAARIZE_ARCHIVE_URL:-}"
BUILD_JOBS="${NEVAARIZE_BUILD_JOBS:-}"
CXX_BIN="${NEVAARIZE_CXX:-}"
ARCHIVE_URL_PROVIDED=0
SOURCE_DIR_PROVIDED=0

BAR_WIDTH=24
PROGRESS_ACTIVE=0
USE_PROGRESS=0
if [ -t 1 ] && [ "${TERM:-dumb}" != "dumb" ] && [ -z "${NEVAARIZE_NO_PROGRESS:-}" ]; then
    USE_PROGRESS=1
fi

progress_newline() {
    if [ "$USE_PROGRESS" -eq 1 ] && [ "$PROGRESS_ACTIVE" -eq 1 ]; then
        printf '\n'
        PROGRESS_ACTIVE=0
    fi
}

update_progress() {
    local percent="$1"
    local label="$2"
    [ "$percent" -lt 0 ] && percent=0
    [ "$percent" -gt 100 ] && percent=100
    local filled=$((percent * BAR_WIDTH / 100))
    local empty=$((BAR_WIDTH - filled))
    local bar_filled=""
    local bar_empty=""
    printf -v bar_filled '%*s' "$filled" ''
    bar_filled="${bar_filled// /#}"
    printf -v bar_empty '%*s' "$empty" ''
    bar_empty="${bar_empty// /-}"
    if [ "$USE_PROGRESS" -eq 1 ]; then
        printf '\r  [%s%s] %3d%%  %-34s' "$bar_filled" "$bar_empty" "$percent" "$label"
        PROGRESS_ACTIVE=1
    else
        printf '  [%s%s] %3d%%  %s\n' "$bar_filled" "$bar_empty" "$percent" "$label"
    fi
}

die() {
    progress_newline
    echo "[x] $*" >&2
    exit 1
}

usage() {
    cat <<EOF
Nevaarize installer

Quick install:
  curl -fsSL ${RAW_INSTALL_URL} | bash

Usage:
  curl -fsSL ${RAW_INSTALL_URL} | bash -s -- [options]
  bash scripts/install.sh [options]

Options:
  --install-dir DIR   Install binary into DIR (default: \$HOME/.local/bin)
  --ref REF           GitHub branch, tag, or commit to download (default: main)
  --repo OWNER/NAME   GitHub repository (default: ${DEFAULT_REPO})
  --archive-url URL   Custom source archive URL (default: GitHub archive for --ref)
  --source-dir DIR    Build from a local source checkout instead of downloading
  --compiler CXX      C++26 compiler executable (default: clang++, then g++)
  --build-jobs N      Parallel make jobs (default: min(nproc, 4))
  -h, --help          Show this help

Environment overrides:
  NEVAARIZE_INSTALL_DIR, NEVAARIZE_REF, NEVAARIZE_REPO, NEVAARIZE_ARCHIVE_URL,
  NEVAARIZE_SOURCE_DIR, NEVAARIZE_CXX, NEVAARIZE_BUILD_JOBS

Requirements:
  Linux x86-64, bash, curl (or python3 for archive download), tar, GNU make,
  python3, and Clang 18+ or GCC 14+ with C++26 support.
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --install-dir)
            [ "$#" -ge 2 ] || die "--install-dir requires a directory argument"
            INSTALL_DIR="$2"
            shift 2
            ;;
        --install-dir=*)
            INSTALL_DIR="${1#*=}"
            shift
            ;;
        --ref)
            [ "$#" -ge 2 ] || die "--ref requires a branch, tag, or commit argument"
            REF="$2"
            shift 2
            ;;
        --ref=*)
            REF="${1#*=}"
            shift
            ;;
        --repo)
            [ "$#" -ge 2 ] || die "--repo requires an owner/name argument"
            REPO="$2"
            shift 2
            ;;
        --repo=*)
            REPO="${1#*=}"
            shift
            ;;
        --archive-url)
            [ "$#" -ge 2 ] || die "--archive-url requires a URL argument"
            ARCHIVE_URL="$2"
            ARCHIVE_URL_PROVIDED=1
            shift 2
            ;;
        --archive-url=*)
            ARCHIVE_URL="${1#*=}"
            ARCHIVE_URL_PROVIDED=1
            shift
            ;;
        --source-dir)
            [ "$#" -ge 2 ] || die "--source-dir requires a directory argument"
            SOURCE_DIR="$2"
            SOURCE_DIR_PROVIDED=1
            shift 2
            ;;
        --source-dir=*)
            SOURCE_DIR="${1#*=}"
            SOURCE_DIR_PROVIDED=1
            shift
            ;;
        --compiler)
            [ "$#" -ge 2 ] || die "--compiler requires an executable argument"
            CXX_BIN="$2"
            shift 2
            ;;
        --compiler=*)
            CXX_BIN="${1#*=}"
            shift
            ;;
        --build-jobs)
            [ "$#" -ge 2 ] || die "--build-jobs requires a numeric argument"
            BUILD_JOBS="$2"
            shift 2
            ;;
        --build-jobs=*)
            BUILD_JOBS="${1#*=}"
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            die "Unknown option: $1 (run with --help for usage)"
            ;;
    esac
done

if [ "$ARCHIVE_URL_PROVIDED" -eq 1 ] && [ "$SOURCE_DIR_PROVIDED" -eq 1 ]; then
    die "Use either --archive-url or --source-dir, not both"
fi

if [ -z "$INSTALL_DIR" ]; then
    [ -n "${HOME:-}" ] || die "HOME is not set; pass --install-dir or set NEVAARIZE_INSTALL_DIR"
    INSTALL_DIR="${HOME}/.local/bin"
fi

if [ -z "$BUILD_JOBS" ]; then
    if command -v nproc >/dev/null 2>&1; then
        BUILD_JOBS="$(nproc 2>/dev/null || echo 1)"
    else
        BUILD_JOBS=1
    fi
    if [ "$BUILD_JOBS" -gt 4 ] 2>/dev/null; then
        BUILD_JOBS=4
    fi
fi
case "$BUILD_JOBS" in
    ''|*[!0-9]*) die "--build-jobs must be a positive integer" ;;
esac
[ "$BUILD_JOBS" -ge 1 ] || die "--build-jobs must be at least 1"

OS_NAME="$(uname -s 2>/dev/null || echo unknown)"
ARCH_NAME="$(uname -m 2>/dev/null || echo unknown)"
[ "$OS_NAME" = "Linux" ] || die "Nevaarize requires Linux (detected: $OS_NAME)"
case "$ARCH_NAME" in
    x86_64|amd64) ;;
    *) die "Nevaarize requires Linux x86-64 (detected: $ARCH_NAME)" ;;
esac

for cmd in make tar python3 install; do
    command -v "$cmd" >/dev/null 2>&1 || die "Missing required command: $cmd"
done

if [ -z "$CXX_BIN" ]; then
    if command -v clang++ >/dev/null 2>&1; then
        CXX_BIN="clang++"
    elif command -v g++ >/dev/null 2>&1; then
        CXX_BIN="g++"
    else
        die "No C++26 compiler found; install Clang 18+ or GCC 14+, or pass --compiler"
    fi
fi
if [ -x "$CXX_BIN" ]; then
    CXX_PATH="$CXX_BIN"
elif command -v "$CXX_BIN" >/dev/null 2>&1; then
    CXX_PATH="$(command -v "$CXX_BIN")"
else
    die "Compiler not found: $CXX_BIN"
fi

if [ -n "$SOURCE_DIR" ]; then
    [ -d "$SOURCE_DIR" ] || die "Local source directory not found: $SOURCE_DIR"
    SOURCE_DIR="$(cd "$SOURCE_DIR" && pwd -P)"
else
    if [[ ! "$REPO" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]]; then
        die "Repository must use owner/name format: $REPO"
    fi
    if [[ -z "$REF" || "$REF" =~ [[:space:]] ]]; then
        die "Invalid ref: $REF"
    fi
fi

mkdir -p -- "$INSTALL_DIR" 2>/dev/null || die "Unable to create install directory: $INSTALL_DIR"
[ -w "$INSTALL_DIR" ] || die "Install directory is not writable: $INSTALL_DIR (pass --install-dir DIR)"
INSTALL_DIR="$(cd "$INSTALL_DIR" && pwd -P)"

TMP_ROOT="${TMPDIR:-/tmp}"
[ -d "$TMP_ROOT" ] || mkdir -p -- "$TMP_ROOT" || die "Unable to create temporary directory root: $TMP_ROOT"
TMP_DIR="$(mktemp -d "${TMP_ROOT%/}/nevaarize-install.XXXXXX")" || die "Failed to create temporary directory"
WORK_DIR="${TMP_DIR}/source"
INSTALL_TMP=""
mkdir -p -- "$WORK_DIR"

cleanup() {
    if [ -n "$INSTALL_TMP" ]; then
        rm -f -- "$INSTALL_TMP"
    fi
    rm -rf -- "$TMP_DIR"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

fetch_archive() {
    local url="$1"
    local out="$2"
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --retry 3 --connect-timeout 15 "$url" -o "$out"
    else
        python3 - "$url" "$out" <<'PY'
import sys
import urllib.request

url, out = sys.argv[1], sys.argv[2]
try:
    with urllib.request.urlopen(url, timeout=30) as response, open(out, "wb") as handle:
        while True:
            chunk = response.read(65536)
            if not chunk:
                break
            handle.write(chunk)
except Exception as exc:
    print(f"[x] Download failed: {exc}", file=sys.stderr)
    raise SystemExit(1)
PY
    fi
}

copy_local_source() {
    tar -C "$SOURCE_DIR" \
        --exclude='./.[!.]*' --exclude='./..?*' \
        --exclude='./build' --exclude='./bin' --exclude='./dist' \
        --exclude='./z_listing' --exclude='./tests/fuzz/corpus_*' \
        --exclude='./tests/output' --exclude='__pycache__' \
        --exclude='*.nmod' --exclude='*.o' --exclude='*.a' --exclude='*.so' \
        --exclude='./examples/stdlibtest/stdClaw/data/*.csv' \
        --exclude='./examples/stdlibtest/stdClaw/data/*.json' \
        -cf - . | tar -C "$WORK_DIR" -xf -
}

run_stage_pulse() {
    local label="$1"
    local start_pct="$2"
    local end_pct="$3"
    local log_file="$4"
    shift 4
    if [ "$USE_PROGRESS" -eq 0 ]; then
        if "$@" >"$log_file" 2>&1; then
            update_progress "$end_pct" "$label"
            return 0
        fi
        return 1
    fi
    "$@" >"$log_file" 2>&1 &
    local pid=$!
    local max_offset=$((end_pct - start_pct))
    if [ "$max_offset" -gt 0 ]; then
        max_offset=$((max_offset - 1))
    fi
    local pos=0
    local dir=1
    while kill -0 "$pid" 2>/dev/null; do
        update_progress "$((start_pct + pos))" "$label"
        if [ "$max_offset" -gt 0 ]; then
            if [ $((pos + dir)) -gt "$max_offset" ] || [ $((pos + dir)) -lt 0 ]; then
                dir=$((dir * -1))
            fi
            pos=$((pos + dir))
        fi
        sleep 0.1
    done
    local status=0
    wait "$pid" || status=$?
    if [ "$status" -eq 0 ]; then
        update_progress "$end_pct" "$label"
        return 0
    fi
    return "$status"
}

run_build_stage() {
    local expected_objects="$1"
    local start_pct=35
    local end_pct=85
    local label="Building release binary"
    local log_file="${TMP_DIR}/build.log"
    if [ "$USE_PROGRESS" -eq 0 ]; then
        if make -C "$WORK_DIR" -j"$BUILD_JOBS" CXX="$CXX_PATH" release >"$log_file" 2>&1; then
            update_progress "$end_pct" "$label"
            return 0
        fi
        return 1
    fi
    make -C "$WORK_DIR" -j"$BUILD_JOBS" CXX="$CXX_PATH" release >"$log_file" 2>&1 &
    local pid=$!
    while kill -0 "$pid" 2>/dev/null; do
        local built=0
        if [ -d "${WORK_DIR}/build" ]; then
            built="$(find "${WORK_DIR}/build" -type f -name '*.o' 2>/dev/null | wc -l | tr -d ' ')"
        fi
        if [ "$built" -gt "$expected_objects" ]; then
            built="$expected_objects"
        fi
        if [ "$expected_objects" -gt 0 ] && [ "$built" -ge "$expected_objects" ]; then
            update_progress "$((end_pct - 1))" "Linking release binary"
        elif [ "$expected_objects" -gt 0 ] && [ "$built" -gt 0 ]; then
            local pct=$((start_pct + (end_pct - start_pct) * built / expected_objects))
            update_progress "$pct" "${label} ${built}/${expected_objects}"
        else
            update_progress "$start_pct" "$label"
        fi
        sleep 0.15
    done
    local status=0
    wait "$pid" || status=$?
    if [ "$status" -eq 0 ]; then
        update_progress "$end_pct" "$label"
        return 0
    fi
    return "$status"
}

if [ -n "$SOURCE_DIR" ]; then
    SOURCE_DISPLAY="local checkout (${SOURCE_DIR})"
else
    if [ -n "$ARCHIVE_URL" ]; then
        RESOLVED_ARCHIVE_URL="$ARCHIVE_URL"
        SOURCE_DISPLAY="${RESOLVED_ARCHIVE_URL}"
    else
        RESOLVED_ARCHIVE_URL="https://github.com/${REPO}/archive/${REF}.tar.gz"
        SOURCE_DISPLAY="${REPO} @ ${REF}"
    fi
fi

echo "Nevaarize Installer"
echo ""
printf '  %-9s %s\n' "platform" "${OS_NAME} ${ARCH_NAME}"
printf '  %-9s %s\n' "compiler" "${CXX_PATH}"
printf '  %-9s %s\n' "source" "${SOURCE_DISPLAY}"
printf '  %-9s %s\n' "target" "${INSTALL_DIR}/nevaarize"
echo ""

if [ -n "$SOURCE_DIR" ]; then
    if ! run_stage_pulse "Preparing local source" 0 35 "${TMP_DIR}/source.log" copy_local_source; then
        progress_newline
        if [ -s "${TMP_DIR}/source.log" ]; then
            tail -n 10 "${TMP_DIR}/source.log" >&2
        fi
        die "Failed to prepare local source tree: ${SOURCE_DIR}"
    fi
else
    ARCHIVE_FILE="${TMP_DIR}/nevaarize-source.tar.gz"
    if ! run_stage_pulse "Downloading source archive" 0 25 "${TMP_DIR}/download.log" fetch_archive "$RESOLVED_ARCHIVE_URL" "$ARCHIVE_FILE"; then
        progress_newline
        if [ -s "${TMP_DIR}/download.log" ]; then
            tail -n 5 "${TMP_DIR}/download.log" >&2
        fi
        die "Failed to download source archive: ${RESOLVED_ARCHIVE_URL}"
    fi
    [ -s "$ARCHIVE_FILE" ] || die "Downloaded source archive is empty: ${RESOLVED_ARCHIVE_URL}"
    if ! run_stage_pulse "Extracting source archive" 25 35 "${TMP_DIR}/extract.log" tar -xzf "$ARCHIVE_FILE" --strip-components=1 -C "$WORK_DIR"; then
        progress_newline
        if [ -s "${TMP_DIR}/extract.log" ]; then
            tail -n 5 "${TMP_DIR}/extract.log" >&2
        fi
        die "Failed to extract source archive: ${RESOLVED_ARCHIVE_URL}"
    fi
fi

[ -f "${WORK_DIR}/Makefile" ] || die "Source tree is missing Makefile (check --ref, --repo, or archive layout)"
[ -f "${WORK_DIR}/scripts/check_dependencies.py" ] || die "Source tree is missing dependency policy guard"

EXPECTED_OBJECTS="$(find "${WORK_DIR}/core/src" "${WORK_DIR}/core/stdlib/src" -type f -name '*.cpp' 2>/dev/null | wc -l | tr -d ' ')"
if ! run_build_stage "$EXPECTED_OBJECTS"; then
    progress_newline
    if [ -s "${TMP_DIR}/build.log" ]; then
        echo "[x] Build log (last 20 lines):" >&2
        tail -n 20 "${TMP_DIR}/build.log" >&2
    fi
    die "Release build failed; ensure ${CXX_PATH} supports C++26 (-std=c++26) and retry"
fi

BUILT_BINARY="${WORK_DIR}/bin/nevaarize"
[ -x "$BUILT_BINARY" ] || die "Build completed but release binary is missing: ${BUILT_BINARY}"

if [ "$USE_PROGRESS" -eq 1 ]; then
    update_progress 85 "Installing binary"
fi
INSTALL_TMP="${INSTALL_DIR}/.nevaarize.install.$$"
if ! install -m 755 "$BUILT_BINARY" "$INSTALL_TMP"; then
    die "Failed to stage binary in ${INSTALL_DIR}"
fi
if ! mv -f -- "$INSTALL_TMP" "${INSTALL_DIR}/nevaarize"; then
    die "Failed to install binary to ${INSTALL_DIR}/nevaarize"
fi
INSTALL_TMP=""
INSTALLED_BINARY="${INSTALL_DIR}/nevaarize"
update_progress 92 "Installing binary"

if [ "$USE_PROGRESS" -eq 1 ]; then
    update_progress 92 "Verifying installation"
fi
VERSION_OUTPUT="$("$INSTALLED_BINARY" --version)" || die "Installed binary failed to run: ${INSTALLED_BINARY} --version"
VERSION_LINE="${VERSION_OUTPUT%%$'\n'*}"
SMOKE_SCRIPT="${TMP_DIR}/smoke.nva"
printf 'print("nevaarize-install-ok")\n' > "$SMOKE_SCRIPT"
SMOKE_OUTPUT="$("$INSTALLED_BINARY" "$SMOKE_SCRIPT")" || die "Installed binary failed smoke execution"
[ "$SMOKE_OUTPUT" = "nevaarize-install-ok" ] || die "Installed binary produced unexpected smoke output: ${SMOKE_OUTPUT}"
update_progress 100 "Installation complete"
progress_newline

echo ""
echo "[OK] Installed ${VERSION_LINE}"
echo "     Binary: ${INSTALLED_BINARY}"

case ":${PATH:-}:" in
    *":${INSTALL_DIR}:"*) ;;
    *)
        SHELL_PROFILE="~/.bashrc"
        case "$(basename "${SHELL:-bash}")" in
            zsh) SHELL_PROFILE="~/.zshrc" ;;
        esac
        echo ""
        echo "[!] ${INSTALL_DIR} is not in your PATH."
        echo "    export PATH=\"${INSTALL_DIR}:\$PATH\""
        echo "    Persist: echo 'export PATH=\"${INSTALL_DIR}:\$PATH\"' >> ${SHELL_PROFILE}"
        ;;
esac

echo ""
echo "Run: nevaarize docs"
