#!/usr/bin/env bash
# Compatibility shim for the interactive end-to-end suite; the real entry point is scripts/e2e/e2e.py.
#
#   scripts/e2e/run-e2e.sh <build-dir> [scenario-filter] [options]   ==   uv run scripts/e2e/e2e.py <same arguments>
#
# Without uv this falls back to `python3 e2e.py`, which then needs numpy, rich and psutil installed (missing modules
# make the suite exit 77, i.e. SKIPPED under ctest). See test/e2e/README.md for the options.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if command -v uv >/dev/null 2>&1; then
    exec uv run --quiet "$HERE/e2e.py" "$@"
fi
exec python3 -B "$HERE/e2e.py" "$@"
