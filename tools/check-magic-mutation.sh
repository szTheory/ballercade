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
mutant_build="$tmp_root/mutant-build"

# Every build runs from a private copy. The checkout is never edited.
mkdir -p "$source_dir/src/machine" "$source_dir/src/host" "$source_dir/src/content" \
    "$source_dir/include" "$source_dir/tests" "$source_dir/tools" "$source_dir/cmake"
cp CMakeLists.txt "$source_dir/CMakeLists.txt"
cp cmake/fetch_z80.cmake "$source_dir/cmake/fetch_z80.cmake"
cp include/ballercade.h "$source_dir/include/ballercade.h"
cp src/machine/machine.c "$source_dir/src/machine/machine.c"
cp src/machine/machine_internal.h "$source_dir/src/machine/machine_internal.h"
cp src/machine/machine_debug.h "$source_dir/src/machine/machine_debug.h"
cp src/host/libretro.c "$source_dir/src/host/libretro.c"
cp src/content/content.h src/content/sha1.c src/content/identity.c \
    src/content/control_table.c src/content/control_table.inc \
    src/content/presets.c src/content/control_map.c "$source_dir/src/content/"
cp tests/check_runner.cmake tests/generate_fixture.c tests/test_libretro.c \
    tests/test_machine.c tests/test_content.c tests/sha1_vectors.inc \
    tests/graphics_cart.h tests/host_compat.h tests/generate_graphics_cart.c \
    tests/check_graphics_cart.cmake "$source_dir/tests/"
cp tools/ballercade-run.c "$source_dir/tools/ballercade-run.c"

# One configure serves the clean baseline and every mutant. The baseline proves
# the oracles pass before any mutation is applied; each mutant then rebuilds
# incrementally in the same build directory.
cmake -S "$source_dir" -B "$mutant_build" -DBALLERCADE_LIBRETRO=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$mutant_build" --parallel "$parallelism" \
    --target ballercade_native_gate ballercade_libretro_gate
ctest --test-dir "$mutant_build" --output-on-failure --stop-on-failure \
    --no-tests=error -R '^ballercade_(magic|magic_transform|libretro_graphics|port08_dump|intercept|irq_trace)$'

apply_mutant() {
    cp src/machine/machine.c "$source_dir/src/machine/machine.c"
    # -I: never let the checkout or an inherited PYTHONPATH shadow a stdlib module.
    python3 -I - "$source_dir/src/machine/machine.c" "$1" <<'PY'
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
    "shift_amount_off_by_one": [
        ("2u * (machine->magic_control & 0x03u)",
         "2u * ((machine->magic_control + 1u) & 0x03u)")],
    "flop_omitted": [(flop, flop.replace("flop_magic_pixels(transformed)",
                                         "flop_magic_pixels(flop_magic_pixels(transformed))"))],
    "shift_over_rotate": [(rotate_or_shift,
                           rotate_or_shift.replace("0x04u", "0x80u"))],
    "collision_from_raw_byte": [(collide, collide.replace("previous, transformed", "previous, value"))],
    "sticky_latest_collisions": [("unsigned flags = machine->magic_intercept & 0x0fu;",
                                  "unsigned flags = machine->magic_intercept;")],
    "port08_keeps_flags": [("        machine->magic_intercept = 0;\n        return flags;",
                            "        return flags;")],
    "ack_not_retained": [
        ("kind == BALLERCADE_TRACE_MAGIC_WRITE || kind == BALLERCADE_TRACE_FRAME ||\n"
         "           kind == BALLERCADE_TRACE_INTERRUPT_ACK;",
         "kind == BALLERCADE_TRACE_MAGIC_WRITE || kind == BALLERCADE_TRACE_FRAME;")],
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
    # A mutant written in the same second as the previous build can be judged
    # fresh by Make 3.81, so delete the object the edit can invalidate instead
    # of trusting mtimes. Every Magic mutant edits src/machine/machine.c. The
    # link products go too: the archive and the test binary would otherwise be
    # compared against the rebuilt object at whole-second resolution and read as
    # current, leaving the stale clean binary to pass.
    find "$mutant_build" -name 'machine.c.o' -delete
    find "$mutant_build" \( -name 'libballercade_machine.a' \
        -o -name 'libballercade_machine_debug.a' \
        -o -name 'ballercade_machine_tests' -o -name 'ballercade_libretro_tests' \
        -o -name 'ballercade_libretro.so' \) -delete
    cmake --build "$mutant_build" --parallel "$parallelism" \
        --target ballercade_native_gate ballercade_libretro_gate

    set +e
    ctest --test-dir "$mutant_build" --output-on-failure --stop-on-failure \
        --no-tests=error -R "^${test_name}\$" >"$log" 2>&1
    mutant_status=$?
    set -e
    cat "$log"
    if [ "$mutant_status" -eq 0 ]; then
        printf 'mutant=%s test=%s status=survived reason=no-assertion-failed\n' "$name" "$test_name" >&2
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
    printf 'mutant=%s test=%s status=killed reason=%s\n' "$name" "$test_name" "$marker"
}

check_mutant xor_to_and ballercade_magic MAGIC_XOR_ORACLE
check_mutant shift_amount_off_by_one ballercade_magic_transform 'MAGIC_TRANSFORM_ORACLE shift1:'
check_mutant flop_omitted ballercade_magic_transform 'MAGIC_TRANSFORM_ORACLE flop:'
check_mutant shift_over_rotate ballercade_magic_transform 'MAGIC_TRANSFORM_ORACLE rotate_clockwise:'
check_mutant collision_from_raw_byte ballercade_magic_transform 'MAGIC_TRANSFORM_ORACLE flop_xor:'
check_mutant sticky_latest_collisions ballercade_intercept 'INTERCEPT_ORACLE read 4:'
check_mutant port08_keeps_flags ballercade_intercept 'INTERCEPT_ORACLE read 3:'
check_mutant ack_not_retained ballercade_irq_trace 'IRQ_RETENTION_ORACLE one-slot'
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
# After reset a shift-selecting port write always clears the carry before use.
printf '%s\n' 'mutant=carry_kept_on_reset status=equivalent reason=control-write-clears-before-use'

printf 'Magic mutation check passed: clean oracle passed; every single-rule mutant failed at its intended assertion (sanitizers=%s).\n' \
    "$sanitizers"
