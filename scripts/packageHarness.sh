#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="${1:-1.0.0}"
NAME="nevaarize-harness-${VERSION}-linux-x64"
STAGE="${ROOT}/dist/stage/${NAME}"

"${ROOT}/scripts/test.sh" build

rm -rf "${ROOT}/dist/stage"
mkdir -p "${STAGE}/bin" "${STAGE}/examples/harness" "${STAGE}/docs/harness" "${STAGE}/docs/stdlib"

cp "${ROOT}/bin/nevaarize" "${STAGE}/bin/nevaarize"
cp "${ROOT}/examples/harness/echoHarness.nva" "${STAGE}/examples/harness/"
cp "${ROOT}/examples/harness/httpHarness.nva" "${STAGE}/examples/harness/"
cp "${ROOT}/docs/harness/protocol.md" "${STAGE}/docs/harness/"
cp "${ROOT}/docs/harness/BENCHMARKS.md" "${STAGE}/docs/harness/"
cp "${ROOT}/docs/stdlib/buffer.md" "${STAGE}/docs/stdlib/"
cp "${ROOT}/docs/stdlib/harness.md" "${STAGE}/docs/stdlib/"
cp "${ROOT}/docs/stdlib/json.md" "${STAGE}/docs/stdlib/"
cp "${ROOT}/docs/stdlib/string.md" "${STAGE}/docs/stdlib/"

cat > "${STAGE}/README.md" <<EOF
# Nevaarize Headless JSON Harness ${VERSION}

Single-binary headless JSON transport runtime for Linux x86-64.

## Quick Start

Run the stdio reference harness:

\`\`\`bash
printf '%s\n' '{"jsonrpc":"2.0","id":1,"method":"system.ping"}' \\
  | ./bin/nevaarize examples/harness/echoHarness.nva
\`\`\`

Unix socket transport:

\`\`\`bash
HARNESS_TRANSPORT=unix HARNESS_SOCKET_PATH=/tmp/nevaarize.sock \\
  ./bin/nevaarize examples/harness/echoHarness.nva
\`\`\`

HTTP adapter:

\`\`\`bash
./bin/nevaarize examples/harness/httpHarness.nva
\`\`\`

See docs/harness/protocol.md for the wire contract and docs/harness/BENCHMARKS.md for benchmark methodology.
EOF

tar -C "${ROOT}/dist/stage" -czf "${ROOT}/dist/${NAME}.tar.gz" "${NAME}"
(
    cd "${ROOT}/dist"
    sha256sum "${NAME}.tar.gz" > "${NAME}.tar.gz.sha256"
)
rm -rf "${ROOT}/dist/stage"
echo "[OK] Packaged ${ROOT}/dist/${NAME}.tar.gz"
cat "${ROOT}/dist/${NAME}.tar.gz.sha256"
