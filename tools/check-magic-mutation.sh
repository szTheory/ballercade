#!/bin/sh
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 [--sanitizers]" \
        "Check that the public Magic tests and the host regression reject single-rule" \
        "mutants of the machine." >&2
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

cmake -S . -B "$build_dir" -DBALLERCADE_LIBRETRO=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$build_dir" --parallel "$parallelism" \
    --target ballercade_native_gate ballercade_libretro_gate
ctest --test-dir "$build_dir" --output-on-failure --stop-on-failure \
    --no-tests=error -R '^ballercade_(magic|magic_transform|libretro_graphics|port08_dump)$'

mkdir -p "$source_dir/src/machine" "$source_dir/src/host" "$source_dir/include" \
    "$source_dir/tests" "$source_dir/tools"
cp CMakeLists.txt "$source_dir/CMakeLists.txt"
cp include/ballercade.h "$source_dir/include/ballercade.h"
cp src/machine/machine.c "$source_dir/src/machine/machine.c"
cp src/machine/machine_internal.h "$source_dir/src/machine/machine_internal.h"
cp src/machine/machine_debug.h "$source_dir/src/machine/machine_debug.h"
cp src/host/libretro.c "$source_dir/src/host/libretro.c"
cp tests/check_runner.cmake tests/generate_fixture.c tests/test_libretro.c \
    tests/test_machine.c tests/graphics_cart.h tests/generate_graphics_cart.c \
    tests/check_graphics_cart.cmake "$source_dir/tests/"
cp tools/ballercade-run.c "$source_dir/tools/ballercade-run.c"

# Removing the carry clear from reset is not a mutant: no guest program can
# observe it, because enabling shift needs a port 0x0C write that clears it too.
apply_mutant() {
    cp src/machine/machine.c "$source_dir/src/machine/machine.c"
    python3 - "$source_dir/src/machine/machine.c" "$1" <<'PY'
from pathlib import Path
import sys

path = Path(sys.argv[1])
name = sys.argv[2]
source = path.read_text()
rotate_or_shift = "        if ((machine->magic_control & 0x04u) != 0u) {\n"
flop = ("        if ((machine->magic_control & 0x40u) != 0u) "
        "transformed = flop_magic_pixels(transformed);\n")
collide = ("        if ((machine->magic_control & 0x30u) != 0u)\n"
           "            record_intercept(machine, previous, transformed);\n")
or_line = ("        if ((machine->magic_control & 0x10u) != 0u) "
           "transformed |= previous;\n")
xor_line = ("        else if ((machine->magic_control & 0x20u) != 0u) "
            "transformed ^= previous;\n")
carry_clear = "        machine->magic_shift_data = 0;\n"
control_write = ("        machine->magic_control = value;\n"
                 "        machine->magic_low_nibble_next = false;\n" + carry_clear)
edits = {
    "xor_to_and": [("transformed ^= previous;", "transformed &= previous;")],
    "flop_before_shift": [(flop, ""), (rotate_or_shift, flop + rotate_or_shift)],
    "carry_not_stored": [("machine->magic_shift_data = pixels;", "(void)pixels;")],
    "carry_kept_on_control_write": [
        (control_write, control_write.replace(carry_clear, ""))],
    "collide_before_flop": [(collide, ""), (flop, collide + flop)],
    "xor_before_or": [(or_line + xor_line,
        "        if ((machine->magic_control & 0x20u) != 0u) transformed ^= previous;\n"
        "        else if ((machine->magic_control & 0x10u) != 0u) transformed |= previous;\n")],
    "xor_to_or": [("transformed ^= previous;", "transformed |= previous;")],
    "snapshot_clears_port08": [
        ("    out->port08 = machine->magic_intercept;\n",
         "    out->port08 = machine->magic_intercept;\n"
         "    ((ballercade_machine *)machine)->magic_intercept = 0;\n")],
    "irq_never_raised": [("machine->scanline_irq_pending = true;",
                          "machine->scanline_irq_pending = false;")],
}
for original, mutant in edits[name]:
    if source.count(original) != 1:
        raise SystemExit("mutant %s: expected each source anchor exactly once" % name)
    source = source.replace(original, mutant, 1)
path.write_text(source)
PY
}

check_mutant() {
    name=$1
    test_name=$2
    marker=$3
    log="$tmp_root/$name.log"

    apply_mutant "$name"
    cmake --build "$mutant_build" --parallel "$parallelism" --clean-first \
        --target ballercade_native_gate ballercade_libretro_gate

    set +e
    ctest --test-dir "$mutant_build" --output-on-failure --stop-on-failure \
        --no-tests=error -R "^${test_name}\$" >"$log" 2>&1
    mutant_status=$?
    set -e
    cat "$log"
    if [ "$mutant_status" -eq 0 ]; then
        printf 'Magic mutant %s survived the public oracle.\n' "$name" >&2
        exit 1
    fi
    if ! grep -Fq "$marker" "$log" ||
       ! grep -q 'ASSERTION:' "$log" ||
       grep -Eq 'Timeout|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:' \
           "$log"; then
        printf 'Magic mutant %s failed for a reason other than the intended assertion.\n' \
            "$name" >&2
        exit 1
    fi
    printf 'Magic mutant %s rejected at %s\n' "$name" "$marker"
}

cmake -S "$source_dir" -B "$mutant_build" -DBALLERCADE_LIBRETRO=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"

check_mutant xor_to_and ballercade_magic MAGIC_XOR_ORACLE
check_mutant flop_before_shift ballercade_magic_transform \
    'MAGIC_TRANSFORM_ORACLE shift1_flop:'
check_mutant carry_not_stored ballercade_magic_transform \
    'MAGIC_TRANSFORM_ORACLE shift1:'
check_mutant carry_kept_on_control_write ballercade_magic_transform \
    'MAGIC_TRANSFORM_ORACLE carry_same_value_control:'
check_mutant collide_before_flop ballercade_magic_transform \
    'MAGIC_TRANSFORM_ORACLE shift1_flop_xor:'
check_mutant xor_before_or ballercade_magic_transform \
    'MAGIC_TRANSFORM_ORACLE shift1_flop_or_wins:'
check_mutant flop_before_shift ballercade_libretro_graphics \
    'GRAPHICS_ORACLE draw:'
check_mutant carry_not_stored ballercade_libretro_graphics \
    'GRAPHICS_ORACLE draw:'
check_mutant collide_before_flop ballercade_libretro_graphics \
    'GRAPHICS_ORACLE collision:'
check_mutant xor_to_or ballercade_libretro_graphics \
    'GRAPHICS_ORACLE draw:'
check_mutant irq_never_raised ballercade_libretro_graphics \
    'GRAPHICS_ORACLE interrupt: frame 3:'
check_mutant snapshot_clears_port08 ballercade_port08_dump \
    'PORT08_DUMP_ORACLE pending_after_dump:'

printf 'Magic mutation check passed: clean oracle passed; every single-rule mutant failed at its intended assertion (sanitizers=%s).\n' \
    "$sanitizers"
