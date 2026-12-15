#!/bin/sh
# Build the committed tree with one deliberately wrong Magic rule, in a scratch
# directory outside the repository. Used only by the local reference oracle's
# --prove-live check. Never edits a tracked file.
#
# Usage: sh tools/reference/build-wrong-candidate.sh SCRATCH_DIR [--deps-from BUILD_DIR]
# BALLERCADE_WRONG_RULE: xor_to_or (default) or none (an unmodified control).
#
# Exit codes: 0 built, 2 usage or unsafe scratch directory, 3 patch anchor not
# found exactly once, 1 any other failure.
set -eu

usage() {
    printf 'Usage: %s SCRATCH_DIR [--deps-from BUILD_DIR]\n' "$0" >&2
}

[ "$#" -ge 1 ] || { usage; exit 2; }
scratch=$1
shift
deps_from=
while [ "$#" -gt 0 ]; do
    case "$1" in
        --deps-from)
            [ "$#" -ge 2 ] || { usage; exit 2; }
            deps_from=$2
            shift 2 ;;
        *) usage; exit 2 ;;
    esac
done

rule=${BALLERCADE_WRONG_RULE:-xor_to_or}
case "$rule" in xor_to_or|none) ;; *) printf 'unknown wrong rule\n' >&2; exit 2 ;; esac

root=$(git rev-parse --show-toplevel)
root_phys=$(cd "$root" && pwd -P)

parent=$(dirname "$scratch")
[ -d "$parent" ] || { printf 'scratch parent directory does not exist\n' >&2; exit 2; }
parent_phys=$(cd "$parent" && pwd -P)
scratch_phys=$parent_phys/$(basename "$scratch")
case "$scratch_phys" in
    "$root_phys"|"$root_phys"/*)
        printf 'scratch directory is inside the repository\n' >&2
        exit 2 ;;
esac
if [ -e "$scratch_phys" ] && [ -n "$(ls -A "$scratch_phys" 2>/dev/null)" ]; then
    printf 'scratch directory exists and is not empty\n' >&2
    exit 2
fi
if ! git -C "$root" diff --quiet HEAD --; then
    printf 'tracked files have uncommitted changes\n' >&2
    exit 2
fi

mkdir -p "$scratch_phys/src"
git -C "$root" archive HEAD | tar -x -C "$scratch_phys/src"

target=$scratch_phys/src/src/machine/machine.c
tracked=$root/src/machine/machine.c
if [ "$rule" = xor_to_or ]; then
    python3 -I - "$target" <<'PY' || exit 3
from pathlib import Path
import sys
path = Path(sys.argv[1])
source = path.read_text()
original = "transformed ^= previous;"
if source.count(original) != 1:
    raise SystemExit("wrong rule anchor must occur exactly once")
path.write_text(source.replace(original, "transformed |= previous;", 1))
PY
    if cmp -s "$target" "$tracked"; then
        printf 'patched file is identical to the tracked file\n' >&2
        exit 1
    fi
else
    if ! cmp -s "$target" "$tracked"; then
        printf 'control file differs from the tracked file\n' >&2
        exit 1
    fi
fi

if [ -n "$deps_from" ] && [ -d "$deps_from/_deps" ]; then
    mkdir -p "$scratch_phys/build"
    cp -R "$deps_from/_deps" "$scratch_phys/build/_deps"
fi
cmake -S "$scratch_phys/src" -B "$scratch_phys/build" >"$scratch_phys/build.log" 2>&1 \
    && cmake --build "$scratch_phys/build" --target ballercade-run >>"$scratch_phys/build.log" 2>&1 \
    || { cat "$scratch_phys/build.log" >&2; printf 'wrong candidate build failed\n' >&2; exit 1; }

if ! git -C "$root" diff --quiet -- src include; then
    printf 'a tracked source file changed\n' >&2
    exit 1
fi
printf 'mutation=%s\n' "$rule"
printf 'wrong-candidate=%s\n' "$scratch_phys/build/ballercade-run"
