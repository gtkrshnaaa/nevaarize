#!/usr/bin/env bash
set -euo pipefail

PORT="${1:-20000}"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../../../../.." && pwd)"
NEVAARIZE_BIN="${NEVAARIZE_BIN:-${REPO_ROOT}/bin/nevaarize}"

[ -x "$NEVAARIZE_BIN" ] || { echo "nevaarize binary not found: $NEVAARIZE_BIN" >&2; exit 1; }

cd "${SCRIPT_DIR}/public"
exec "$NEVAARIZE_BIN" serve.nva "$PORT"
