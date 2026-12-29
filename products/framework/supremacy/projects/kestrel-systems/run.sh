#!/usr/bin/env bash
set -euo pipefail

PORT="${1:-19999}"
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../../../../.." && pwd)"
TEMPLATE_PUBLIC="${SCRIPT_DIR}/../../template/public"
NEVAARIZE_BIN="${NEVAARIZE_BIN:-${REPO_ROOT}/bin/nevaarize}"

[ -x "$NEVAARIZE_BIN" ] || { echo "nevaarize binary not found: $NEVAARIZE_BIN" >&2; exit 1; }

cd "$TEMPLATE_PUBLIC"
exec env \
    SUPREMACY_ADMIN_USER="${SUPREMACY_ADMIN_USER:-admin}" \
    SUPREMACY_ADMIN_PASSWORD="${SUPREMACY_ADMIN_PASSWORD:-password}" \
    SUPREMACY_SESSION_SECRET="${SUPREMACY_SESSION_SECRET:-supremacy-live-preview-secret-0123456789abcdef}" \
    "$NEVAARIZE_BIN" serve.nva "$PORT"
