#!/bin/sh
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 [--sanitizers | --mutation-only]" \
        "Build and run Ballercade's complete public host gates in a temporary directory." \
        "--mutation-only runs only the concurrent oracle mutation check (the CI mutation-gate lane)." >&2
}

sanitizers=OFF
mutation_only=0
case "${1:-}" in
    "") ;;
    --sanitizers)
        [ "$#" -eq 1 ] || { usage; exit 2; }
        sanitizers=ON
        ;;
    --mutation-only)
        [ "$#" -eq 1 ] || { usage; exit 2; }
        mutation_only=1
        ;;
    -h|--help) usage; exit 0 ;;
    *) usage; exit 2 ;;
esac

root=$(git rev-parse --show-toplevel)
cd "$root"
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-public.XXXXXX")
cleanup() { rm -rf "$tmp_root"; }
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

# The mutation check proves that the tests reject wrong rules. One plain run
# shows that; rebuilding every mutant again under sanitizers adds no coverage of
# shipped code. The script still accepts --sanitizers for manual use.
#
# The two scripts are independent — each uses its own mktemp tree, and the shared
# z80.h cache is locked — so they run concurrently. They keep the default build
# parallelism: measured on this host, the concurrent pair is 13 s at the default
# and 22 s capped at one job each, against 20 s serial, so capping loses. Each log
# goes to a file and is printed only after both waits, so the two streams cannot
# interleave mid-line. The override variables exist so this failure propagation
# can be exercised with stub scripts.
run_mutations() {
    magic_script=${BALLERCADE_MAGIC_MUTATION:-tools/check-magic-mutation.sh}
    controls_script=${BALLERCADE_CONTROLS_MUTATION:-tools/check-controls-mutation.sh}
    sh "$magic_script" >"$tmp_root/magic-mutation.log" 2>&1 &
    magic_pid=$!
    sh "$controls_script" >"$tmp_root/controls-mutation.log" 2>&1 &
    controls_pid=$!
    magic_status=0
    controls_status=0
    wait "$magic_pid" || magic_status=$?
    wait "$controls_pid" || controls_status=$?
    cat "$tmp_root/magic-mutation.log" "$tmp_root/controls-mutation.log"
    if [ "$magic_status" -ne 0 ] || [ "$controls_status" -ne 0 ]; then
        printf 'Public gate: a mutation script failed (magic=%s controls=%s).\n' \
            "$magic_status" "$controls_status" >&2
        exit 1
    fi
}

if [ "$mutation_only" = 1 ]; then
    printf 'Public gate: mutation-only source=%s sanitizers=%s\n' "$root" "$sanitizers"
    run_mutations
    printf '%s\n' \
        'Public mutation gate passed: Magic oracle and control oracle mutants were rejected.'
    exit 0
fi

# Cheap and read-only: run the shared cheap gate before configure. A CI lane
# that already ran the `cheap-gate` job sets BALLERCADE_SKIP_CHEAP=1 so it does
# not repeat the same checks.
if [ "${BALLERCADE_SKIP_CHEAP:-0}" != 1 ]; then
    sh tools/cheap-gate.sh
fi
build_dir="$tmp_root/build"
parallelism=${CMAKE_BUILD_PARALLEL_LEVEL:-2}

printf 'Public gate: source=%s sanitizers=%s\n' "$root" "$sanitizers"
cmake -S . -B "$build_dir" \
    -DBALLERCADE_LIBRETRO=ON \
    -DBALLERCADE_LIBFUTURO_FIT=ON \
    -DBALLERCADE_WEB_ADAPTER=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$build_dir" --parallel "$parallelism" --target \
    ballercade_native_gate ballercade_libretro_gate ballercade_libfuturo_gate \
    ballercade_web_gate
ctest --test-dir "$build_dir" --output-on-failure --stop-on-failure \
    --parallel "${CTEST_PARALLEL_LEVEL:-4}" \
    --output-junit "$tmp_root/ctest.xml" \
    --no-tests=error -L '^ballercade$'
python3 -I tools/check-test-inventory.py --lane linux --junit "$tmp_root/ctest.xml"
if [ "$sanitizers" = OFF ]; then
    if [ "${BALLERCADE_SKIP_MUTATION:-0}" = 1 ]; then
        # The mutation-gate lane runs the same check; a success line must not
        # claim coverage this run did not exercise.
        printf '%s\n' \
            'Public gate: mutation checks skipped (BALLERCADE_SKIP_MUTATION=1); the mutation-gate lane owns that coverage.'
    else
        run_mutations
    fi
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
        'Public sanitizer gate passed: native, Libretro, web reference, and pinned LibFuturo control/reference.'
elif [ "${BALLERCADE_SKIP_MUTATION:-0}" = 1 ]; then
    printf '%s\n' \
        'Public gate passed: native, Libretro, web reference, pinned LibFuturo control/reference (mutation coverage runs in the mutation-gate lane).'
else
    printf '%s\n' \
        'Public gate passed: native, Libretro, web reference, pinned LibFuturo control/reference, Magic oracle mutation, and control oracle mutation.'
fi
