#!/bin/sh
# The shared cheap checks: run before the expensive lanes, locally and in CI.
#
# tools/test-public.sh calls this by default, and the `cheap-gate` job runs it
# before every expensive lane in .github/workflows/public-history.yml. Each
# check is cheap and read-only; a failure here skips the expensive builds.
#
# Coverage tradeoff: the three Python tests below (release closeout, release
# inputs, replay scene) used to be registered in CTest and therefore ran on the
# Windows lane in platform-checks.yml. They now run here, on Linux and macOS only, and
# the Windows lane no longer runs them. The cheap gate is not part of
# platform-checks.yml, so those tests have no Windows coverage.
set -eu

root=$(git rev-parse --show-toplevel)
cd "$root"

failed=0
report() { printf 'cheap-gate: %s\n' "$*" >&2; failed=1; }

sh tools/check-eol.sh || report 'check-eol failed'
sh tools/check-public-tree.sh --index || report 'public-tree index scan failed'
python3 -I tools/check-branch-policy-contexts.py || report 'branch policy contexts failed'

if command -v actionlint >/dev/null 2>&1; then
    # actionlint silently skips its shell rules when shellcheck is absent and
    # still exits 0, so a green lint would not have checked any `run:` script.
    if ! command -v shellcheck >/dev/null 2>&1; then
        report 'shellcheck is missing; actionlint would silently skip its shell rules'
    fi
    actionlint -no-color || report 'actionlint failed'
elif [ "${BALLERCADE_REQUIRE_ACTIONLINT:-0}" = 1 ]; then
    # CI sets this so a missing install or PATH regression fails the required
    # check instead of passing with zero lint coverage.
    report 'actionlint is required but not installed'
else
    printf '%s\n' 'cheap-gate: actionlint not installed; the workflow lint did not run (CI installs it)' >&2
fi

python3 -I tests/test_milestone_close.py || report 'milestone closeout test failed'
python3 -I tests/test_release_closeout.py || report 'release closeout test failed'
python3 -I tests/test_release_record.py || report 'release record test failed'
python3 -I tests/test_release_preflight.py || report 'release preflight test failed'
python3 -I tests/test_release_inputs.py || report 'release inputs test failed'
python3 -I tests/test_replay_scene.py || report 'replay scene test failed'
python3 -I tests/test_branch_policy.py || report 'branch policy test failed'
python3 -I tests/test_stuck_drafts.py || report 'stuck drafts test failed'
python3 -I tests/test_verify_libfuturo_sdk.py || report 'LibFuturo SDK archive test failed'
python3 -I tests/test_web_tools.py || report 'web module tools test failed'
python3 -I tests/test_workflow_contract.py || report 'workflow contract test failed'

[ "$failed" -eq 0 ] || { printf '%s\n' 'cheap-gate: failed' >&2; exit 1; }
printf '%s\n' 'cheap-gate: passed'
