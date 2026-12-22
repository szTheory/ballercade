#!/bin/sh
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 [--sanitizers]" \
        "Check that the public control tests reject named single-rule mutants of" \
        "the shipped preset, table, local map and host adapter." >&2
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
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-controls-mutation.XXXXXX")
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

# The clean baseline proves the oracles pass before any mutation is applied, and
# the same configure then serves every mutant.
cmake -S "$source_dir" -B "$mutant_build" -DBALLERCADE_LIBRETRO=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$mutant_build" --parallel "$parallelism" \
    --target ballercade_content_tests ballercade_libretro_gate
ctest --test-dir "$mutant_build" --output-on-failure --stop-on-failure \
    --no-tests=error -R '^ballercade_(content_identity_fixtures|content_preset_default|content_control_resolve|libretro|libretro_boundaries|libretro_options)$'

# Restore every file a mutant may edit so each mutation starts from pristine
# source.
restore_sources() {
    cp src/content/content.h "$source_dir/src/content/content.h"
    cp src/content/control_table.c "$source_dir/src/content/control_table.c"
    cp src/content/presets.c "$source_dir/src/content/presets.c"
    cp src/content/control_map.c "$source_dir/src/content/control_map.c"
    cp src/host/libretro.c "$source_dir/src/host/libretro.c"
}

apply_mutant() {
    # -I: never let the checkout or an inherited PYTHONPATH shadow a stdlib module.
    python3 -I - "$source_dir" "$1" <<'PY'
from pathlib import Path
import sys

root = Path(sys.argv[1])
name = sys.argv[2]

# Each entry is (relative path, original text, mutant text). Every anchor must
# occur exactly once, so a drifted source fails the harness instead of silently
# applying a different edit.
edits = {
    "hash_ignored": [
        ("src/content/control_table.c",
         "        if (rows[i].size == identity->size && strcmp(rows[i].sha1_hex, hex) == 0)\n",
         "        if (rows[i].size == identity->size)\n"),
    ],
    "option_key_renamed": [
        ("src/content/content.h",
         '#define BALLERCADE_CONTROL_OPTION_KEY "ballercade_control_preset"\n',
         '#define BALLERCADE_CONTROL_OPTION_KEY "ballercade_control_preset_renamed"\n'),
    ],
    "keypad_x_bit_wrong": [
        ("src/content/presets.c",
         "    {BALLERCADE_PAD_X, BALLERCADE_BINDING_KEYPAD_ALIAS, 0u, 0u, 22u, 0},\n",
         "    {BALLERCADE_PAD_X, BALLERCADE_BINDING_KEYPAD_ALIAS, 0u, 0u, 21u, 0},\n"),
    ],
    "map_override_broken": [
        ("src/content/control_map.c",
         "            if (strcmp(entries[i].sha1_hex, hex) != 0) continue;\n",
         "            if (strcmp(entries[i].sha1_hex, hex) != 0) break;\n"),
    ],
    "cart_size_2k_refused": [
        ("src/host/libretro.c",
         "    if (game->size != BALLERCADE_CART_2K_BYTES &&\n"
         "        game->size != BALLERCADE_CART_4K_BYTES && game->size != BALLERCADE_CART_BYTES)\n",
         "    if (game->size != BALLERCADE_CART_4K_BYTES && game->size != BALLERCADE_CART_BYTES)\n"),
    ],
    "refusal_rearms_on_identical_set": [
        ("src/host/libretro.c",
         "    /* Only an actual value change re-arms the refusal. */\n"
         "    if (device == core.controller_device) return;\n",
         ""),
    ],
}

for relative, original, mutant in edits[name]:
    path = root / relative
    source = path.read_text()
    if source.count(original) != 1:
        raise SystemExit("mutant %s: expected anchor exactly once in %s" % (name, relative))
    path.write_text(source.replace(original, mutant, 1))
PY
}

check_mutant() {
    name=$1
    test_name=$2
    marker=$3
    log="$tmp_root/$name.log"

    restore_sources
    apply_mutant "$name"
    # One mutant edits src/content/content.h, a header several translation units
    # include, so every object goes; deleting is deterministic where a
    # same-second mtime is invisible to Make 3.81. The link products go too, or
    # the archive and test binary would be judged current at whole-second
    # resolution and the stale clean binary would pass.
    find "$mutant_build" -name '*.o' -delete
    find "$mutant_build" \( -name 'libballercade_content.a' \
        -o -name 'libballercade_machine.a' -o -name 'libballercade_machine_debug.a' \
        -o -name 'ballercade_content_tests' -o -name 'ballercade_libretro_tests' \
        -o -name 'ballercade_libretro.so' \) -delete
    cmake --build "$mutant_build" --parallel "$parallelism" \
        --target ballercade_content_tests ballercade_libretro_gate

    set +e
    ctest --test-dir "$mutant_build" --output-on-failure --stop-on-failure \
        --no-tests=error -R "^${test_name}\$" >"$log" 2>&1
    mutant_status=$?
    set -e
    cat "$log"
    if [ "$mutant_status" -eq 0 ]; then
        printf 'control mutant=%s test=%s status=survived reason=no-assertion-failed\n' \
            "$name" "$test_name" >&2
        exit 1
    fi
    first=$(grep -m1 -F 'ASSERTION:' "$log" || true)
    if [ -z "$first" ] ||
       ! printf '%s\n' "$first" | grep -Fq "$marker" ||
       grep -Eq 'Timeout|AddressSanitizer|UndefinedBehaviorSanitizer|runtime error:' "$log"; then
        printf 'Control mutant %s failed for a reason other than the intended assertion %s.\n' \
            "$name" "$marker" >&2
        exit 1
    fi
    printf 'mutant=%s test=%s status=killed reason=%s\n' "$name" "$test_name" "$marker"
}

check_mutant hash_ignored ballercade_content_identity_fixtures CONTROL_HASH_ORACLE
check_mutant option_key_renamed ballercade_libretro_options CONTROL_PRESET_KEY_ORACLE
# Wizard-binding proof: the wizard_qualified_on_default observer proves Wizard
# resolves by identity to the default preset, so the default preset's X alias
# (bit 22) is the Wizard start binding. This mutant changes it to bit 21 and
# must fail the marked CONTROL_KEYPAD_ORACLE assertion. No second Wizard
# mutant is added: a duplicate edit would be byte-identical.
check_mutant keypad_x_bit_wrong ballercade_content_preset_default CONTROL_KEYPAD_ORACLE
check_mutant map_override_broken ballercade_content_control_resolve CONTROL_OVERRIDE_ORACLE
check_mutant cart_size_2k_refused ballercade_libretro_boundaries CONTROL_SIZE_ORACLE
check_mutant refusal_rearms_on_identical_set ballercade_libretro_players 'screen_messages == expected_messages'

printf 'Control mutation check passed: clean oracles passed; every single-rule mutant failed at its intended assertion (sanitizers=%s).\n' \
    "$sanitizers"
