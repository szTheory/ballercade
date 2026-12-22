#!/bin/sh
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 [--sanitizers]" \
        "Build and run Ballercade's complete public host gates in a temporary directory." >&2
}

sanitizers=OFF
case "${1:-}" in
    "") ;;
    --sanitizers)
        [ "$#" -eq 1 ] || { usage; exit 2; }
        sanitizers=ON
        ;;
    -h|--help) usage; exit 0 ;;
    *) usage; exit 2 ;;
esac

root=$(git rev-parse --show-toplevel)
cd "$root"
# Cheap and read-only: run the shared cheap gate before configure. A CI lane
# that already ran the `cheap-gate` job sets BALLERCADE_SKIP_CHEAP=1 so it does
# not repeat the same checks.
if [ "${BALLERCADE_SKIP_CHEAP:-0}" != 1 ]; then
    sh tools/cheap-gate.sh
fi
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-public.XXXXXX")
cleanup() { rm -rf "$tmp_root"; }
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
build_dir="$tmp_root/build"
parallelism=${CMAKE_BUILD_PARALLEL_LEVEL:-2}

printf 'Public gate: source=%s sanitizers=%s\n' "$root" "$sanitizers"
cmake -S . -B "$build_dir" \
    -DBALLERCADE_LIBRETRO=ON \
    -DBALLERCADE_LIBFUTURO_FIT=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$build_dir" --parallel "$parallelism" --target \
    ballercade_native_gate ballercade_libretro_gate ballercade_libfuturo_gate
ctest --test-dir "$build_dir" --output-on-failure --stop-on-failure \
    --parallel "${CTEST_PARALLEL_LEVEL:-4}" \
    --output-junit "$tmp_root/ctest.xml" \
    --no-tests=error -L '^ballercade$'
python3 -I tools/check-test-inventory.py --lane linux --junit "$tmp_root/ctest.xml"
# The mutation check proves that the tests reject wrong rules. One plain run
# shows that; rebuilding every mutant again under sanitizers adds no coverage of
# shipped code. The script still accepts --sanitizers for manual use.
if [ "$sanitizers" = OFF ]; then
    sh tools/check-magic-mutation.sh
    sh tools/check-controls-mutation.sh
fi

if [ "$sanitizers" = ON ]; then
    # A misconfigured sanitizer build would otherwise pass silently: prove the
    # compiler actually instrumented the machine tests. nm reads the symbol
    # table, where __asan_/__ubsan_ live; a byte-level scan misses them
    # (measured: 0 matches on a sanitized binary vs 1000 symbols from nm). The
    # sanitizer build keeps its default flags (no CMAKE_BUILD_TYPE, no strip),
    # so the symbol table exists; a stripped binary reports none and fails
    # closed.
    binary="$build_dir/ballercade_machine_tests"
    if ! nm "$binary" 2>/dev/null | grep -qE '__asan_|__ubsan_'; then
        printf '%s\n' \
            "Sanitizer build did not instrument ballercade_machine_tests: no __asan_ or __ubsan_ symbol in $binary" >&2
        exit 1
    fi
    printf '%s\n' \
        'Public sanitizer gate passed: native, Libretro, and pinned LibFuturo control/reference.'
else
    printf '%s\n' \
        'Public gate passed: native, Libretro, pinned LibFuturo control/reference, Magic oracle mutation, and control oracle mutation.'
fi
