#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "$0")/../../../../../.." && pwd)"
NEVAARIZE="${NEVAARIZE:-$ROOT_DIR/bin/nevaarize}"
BASE_DIR="$(cd "$(dirname "$0")/.." && pwd)"
OUT_TMP="$(mktemp /tmp/supremacy_aot_probe.XXXXXX)"
trap 'rm -f "$OUT_TMP"' EXIT

ENTRYPOINTS=(
    "engine/cli/sovereign.nva"
    "public/main.nva"
    "public/serve.nva"
    "tests/runSupremacyTests.nva"
)

echo "Supremacy True AOT Dry-Run Probe"
echo "Compiler: $NEVAARIZE"
echo "Base: $BASE_DIR"
echo "---"

for rel in "${ENTRYPOINTS[@]}"; do
    target="$BASE_DIR/$rel"
    echo "[PROBE] $rel"
    if "$NEVAARIZE" build "$target" -o "$OUT_TMP" >/tmp/supremacy_aot_out.txt 2>&1; then
        echo "  PASS: $(cat /tmp/supremacy_aot_out.txt)"
    else
        echo "  FAIL (expected gap report):"
        sed 's/^/    /' /tmp/supremacy_aot_out.txt
    fi
done
rm -f /tmp/supremacy_aot_out.txt
