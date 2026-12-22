#!/bin/sh
# The shared cheap checks: run before the expensive lanes, locally and in CI.
#
# tools/test-public.sh calls this by default, and the `cheap-gate` job runs it
# before every expensive lane in .github/workflows/public-history.yml. Each
# check is cheap and read-only; a failure here skips the expensive builds.
set -eu

root=$(git rev-parse --show-toplevel)
cd "$root"

failed=0
report() { printf 'cheap-gate: %s\n' "$*" >&2; failed=1; }

sh tools/check-eol.sh || report 'check-eol failed'

[ "$failed" -eq 0 ] || { printf '%s\n' 'cheap-gate: failed' >&2; exit 1; }
printf '%s\n' 'cheap-gate: passed'
