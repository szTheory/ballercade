#!/bin/sh
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 [--sanitizers]" \
        "Prove the public Magic XOR test rejects a temporary XOR-to-AND mutant." >&2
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
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-magic-mutation.XXXXXX")
cleanup() { rm -rf "$tmp_root"; }
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
parallelism=${CMAKE_BUILD_PARALLEL_LEVEL:-2}
source_dir="$tmp_root/source"
build_dir="$tmp_root/clean-build"
mutant_source="$tmp_root/mutant-source"
mutant_build="$tmp_root/mutant-build"

cmake -S . -B "$build_dir" -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$build_dir" --parallel "$parallelism" --target ballercade_native_gate
ctest --test-dir "$build_dir" --output-on-failure --stop-on-failure \
    --no-tests=error -R '^ballercade_magic$'

mkdir -p "$source_dir/src/machine" "$source_dir/include" \
    "$source_dir/tests" "$source_dir/tools"
cp CMakeLists.txt "$source_dir/CMakeLists.txt"
cp include/ballercade.h "$source_dir/include/ballercade.h"
cp src/machine/machine.c "$source_dir/src/machine/machine.c"
cp src/machine/machine_internal.h "$source_dir/src/machine/machine_internal.h"
cp tests/check_runner.cmake tests/generate_fixture.c tests/test_machine.c \
    "$source_dir/tests/"
cp tools/ballercade-run.c "$source_dir/tools/ballercade-run.c"

python3 - "$source_dir/src/machine/machine.c" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
source = path.read_text()
original = "transformed ^= previous;"
mutant = "transformed &= previous;"
if source.count(original) != 1:
    raise SystemExit("expected exactly one Magic XOR transform to mutate")
path.write_text(source.replace(original, mutant, 1))
PY

cmake -S "$source_dir" -B "$mutant_build" \
    -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$mutant_build" --parallel "$parallelism" --target ballercade_native_gate

set +e
ctest --test-dir "$mutant_build" --output-on-failure --stop-on-failure \
    --no-tests=error -R '^ballercade_magic$' >"$tmp_root/mutant-ctest.log" 2>&1
mutant_status=$?
set -e
cat "$tmp_root/mutant-ctest.log"
if [ "$mutant_status" -eq 0 ]; then
    printf '%s\n' 'Magic XOR mutation survived the public oracle.' >&2
    exit 1
fi
if ! grep -q 'MAGIC_XOR_ORACLE' "$tmp_root/mutant-ctest.log" ||
   ! grep -q 'ASSERTION:' "$tmp_root/mutant-ctest.log" ||
   grep -Eq 'Timeout|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:' \
       "$tmp_root/mutant-ctest.log"; then
    printf '%s\n' \
        'Mutant failed for a reason other than the intended Magic XOR assertion.' >&2
    exit 1
fi

printf 'Magic XOR mutation check passed: clean oracle passed; XOR-to-AND mutant failed at the intended assertion (sanitizers=%s).\n' \
    "$sanitizers"
