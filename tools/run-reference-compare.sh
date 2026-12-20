#!/bin/sh
# Local-only reference comparison against a pinned MAME build.
#
# This script is never called by tools/test-public.sh, CMake, tests or CI. It
# needs a locally built MAME and a local pin note kept in an ignored directory.
#
# Exit codes:
#   0 equal (or --check-pin / --candidate-only succeeded)
#   1 difference found
#   2 usage error or unsafe reference directory
#   3 no alignment (never a pass)
#   4 SKIPPED: no local reference configuration
#   5 REFUSED: the MAME build is not the pinned build
#   6 harness error
#   7 NOT LIVE (--prove-live): a wrong candidate was not distinguished
#
# --reference NAME selects a row in tools/reference/references.tsv (default
# mame-bb68346). The selected row's commit must match the pin note. An
# undeclared name is refused before any run.
#
# --cart polled|interrupt picks the program. The polled cart (default for a
# comparison) needs no interrupt and is aligned on its done marker at screen
# address 0x4004. The interrupt cart (default for --candidate-only) is aligned
# on its counter at 0x4003. Every declared reference accepts it: the superseded
# row runs it to produce the no-alignment negative control, and the current row
# runs it for the positive comparison.
set -eu

default_reference=mame-bb68346
reference=$default_reference
GRAPHICS_FRAMES=3

usage() {
    printf '%s\n' \
        "Usage: $0 [--reference NAME] [--firmware generated|owner]" \
        "          [--candidate-binary PATH]" \
        "          [--candidate-only] [--check-pin] [--mame-script PATH]" \
        "          [--cart polled|interrupt] [--prove-live]" \
        "          [--generated-cart FILE]" \
        "          [--owner-cart FILE --firmware owner]" \
        "Compare the candidate with the pinned MAME build using local-only inputs." >&2
}

firmware_mode=generated
candidate_binary=
candidate_only=0
check_pin=0
mame_script=
cart_choice=
generated_cart=
owner_cart=
prove_live=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --reference)
            [ "$#" -ge 2 ] || { usage; exit 2; }
            reference=$2
            shift 2 ;;
        --firmware)
            [ "$#" -ge 2 ] || { usage; exit 2; }
            firmware_mode=$2
            case "$firmware_mode" in generated|owner) ;; *) usage; exit 2 ;; esac
            shift 2 ;;
        --candidate-binary)
            [ "$#" -ge 2 ] || { usage; exit 2; }
            candidate_binary=$2
            shift 2 ;;
        --candidate-only) candidate_only=1; shift ;;
        --check-pin) check_pin=1; shift ;;
        --prove-live) prove_live=1; shift ;;
        --mame-script)
            [ "$#" -ge 2 ] || { usage; exit 2; }
            mame_script=$2
            shift 2 ;;
        --generated-cart)
            [ "$#" -ge 2 ] && [ -n "$2" ] || { usage; exit 2; }
            generated_cart=$2
            shift 2 ;;
        --owner-cart)
            [ "$#" -ge 2 ] && [ -n "$2" ] || { usage; exit 2; }
            owner_cart=$2
            shift 2 ;;
        --cart)
            [ "$#" -ge 2 ] || { usage; exit 2; }
            cart_choice=$2
            case "$cart_choice" in polled|interrupt) ;; *) usage; exit 2 ;; esac
            shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) usage; exit 2 ;;
    esac
done

root=$(git rev-parse --show-toplevel)

# (0) Resolve the selected reference from the registry by exact first-column
# match. The registry ships beside this script, so it is resolved from the
# script's directory, not from the work tree being compared. No prefix match,
# no case folding and no fallback row: an undeclared name is refused before any
# cart or binary is touched.
script_dir=$(cd "$(dirname "$0")" && pwd -P)
registry=$script_dir/reference/references.tsv
[ -f "$registry" ] || { printf 'harness error: reference registry is missing\n' >&2; exit 6; }
ref_commit=$(awk -F'\t' -v name="$reference" 'NR > 1 && $1 == name { print $2; exit }' "$registry")
[ -n "$ref_commit" ] || { printf 'undeclared reference: %s\n' "$reference" >&2; exit 2; }

if [ -n "$generated_cart" ]; then
    if [ -n "$cart_choice" ] || [ "$prove_live" -eq 1 ] || [ "$check_pin" -eq 1 ] ||
        [ "$candidate_only" -eq 1 ] || [ -n "$mame_script" ] ||
        [ "$firmware_mode" != generated ] || [ ! -f "$generated_cart" ]; then
        usage
        exit 2
    fi
    cart_choice=generated
fi
if [ -n "$owner_cart" ]; then
    if [ -n "$cart_choice" ] || [ "$prove_live" -eq 1 ] || [ "$check_pin" -eq 1 ] ||
        [ "$candidate_only" -eq 1 ] || [ -n "$mame_script" ] ||
        [ "$firmware_mode" != owner ] || [ ! -f "$owner_cart" ]; then
        usage
        exit 2
    fi
    cart_choice=owner
fi

if [ "$check_pin" -eq 1 ] && [ "$candidate_only" -eq 1 ]; then
    usage
    printf -- '--check-pin cannot be combined with --candidate-only: the pin guard would be skipped\n' >&2
    exit 2
fi

if [ -z "$cart_choice" ]; then
    if [ "$candidate_only" -eq 1 ]; then cart_choice=interrupt; else cart_choice=polled; fi
fi
case "$cart_choice" in
    owner)
        cart_frames=120; cart_records=5; cart_marker_offset=4 ;;
    generated)
        cart_frames=1; cart_records=1
        cart_marker_offset=4; cart_align=marker:0x4004 ;;
    polled)
        cart_file=ballercade-polled-cart.bin; cart_frames=1
        cart_records=1; cart_marker_offset=4; cart_align=marker:0x4004 ;;
    interrupt)
        cart_file=ballercade-graphics-cart.bin; cart_frames=$GRAPHICS_FRAMES
        cart_records=3; cart_marker_offset=3; cart_align=marker:0x4003 ;;
esac

# (1) Locate the reference directory and require that it is not tracked content.
if [ -n "${BALLERCADE_REFERENCE_DIR:-}" ]; then
    ref=$BALLERCADE_REFERENCE_DIR
else
    common=$(cd "$(git rev-parse --git-common-dir)/.." && pwd -P)
    ref=$common/.local/reference
fi
if [ -d "$ref" ]; then
    ref_phys=$(cd "$ref" && pwd -P)
    root_phys=$(cd "$root" && pwd -P)
    case "$ref_phys" in
        "$root_phys"|"$root_phys"/*)
            if ! git -C "$root" check-ignore -q "$ref_phys"; then
                printf 'unsafe reference directory: %s is inside the work tree and not ignored\n' "$ref" >&2
                printf 'unsafe reference directory\n'
                exit 2
            fi ;;
    esac
    ref=$ref_phys
fi

# (2) No local configuration means nothing was compared.
if [ ! -f "$ref/config" ]; then
    printf 'SKIPPED: no local reference configuration, nothing was compared\n'
    exit 4
fi

# (3) Parse key=value lines without sourcing. Bare keys serve the default
# reference; mame_binary.<name> and pin_note.<name> override them for a
# declared registry row. Every other key is refused.
mame_binary=
pin_note=
owner_firmware=
ref_mame=
ref_pin=
seen=" "
resolve() {
    case "$1" in
        /*) printf '%s\n' "$1" ;;
        *) printf '%s/%s\n' "$ref" "$1" ;;
    esac
}
while IFS= read -r line || [ -n "$line" ]; do
    case "$line" in
        ''|'#'*) continue ;;
        *=*) ;;
        *) printf 'unknown config line\n' >&2; exit 2 ;;
    esac
    key=${line%%=*}
    value=${line#*=}
    case "$seen" in
        *" $key "*) printf 'repeated config key: %s\n' "$key" >&2; exit 2 ;;
    esac
    seen="$seen$key "
    case "$key" in
        mame_binary)
            mame_binary=$(resolve "$value") ;;
        pin_note)
            pin_note=$(resolve "$value") ;;
        owner_firmware)
            owner_firmware=$(resolve "$value") ;;
        mame_binary.*|pin_note.*)
            suffix=${key#*.}
            if ! awk -F'\t' -v name="$suffix" \
                    'NR > 1 && $1 == name { found = 1; exit } END { exit !found }' "$registry"; then
                printf 'unknown config key: %s\n' "$key" >&2
                exit 2
            fi
            if [ "$suffix" = "$reference" ]; then
                case "$key" in
                    mame_binary.*) ref_mame=$(resolve "$value") ;;
                    pin_note.*) ref_pin=$(resolve "$value") ;;
                esac
            fi ;;
        *) printf 'unknown config key: %s\n' "$key" >&2; exit 2 ;;
    esac
done < "$ref/config"

# The selected reference's keys win over the bare keys when both are present.
if [ -n "$ref_mame" ]; then mame_binary=$ref_mame; fi
if [ -n "$ref_pin" ]; then pin_note=$ref_pin; fi

if [ "$firmware_mode" = owner ] && [ -z "$owner_firmware" ]; then
    printf 'owner firmware requested but the config has no owner_firmware key\n' >&2
    exit 2
fi

sha256_of() {
    if command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print $1}'
    else
        sha256sum "$1" | awk '{print $1}'
    fi
}

note_value() {
    sed -n "s/^$1=//p" "$pin_note" | sed -n '1p'
}

refuse() {
    printf 'REFUSED: %s\n' "$1"
    exit 5
}

# (4) Pin guard. The binary is never executed before its digest matches.
if [ "$candidate_only" -eq 0 ]; then
    [ -n "$pin_note" ] && [ -f "$pin_note" ] || refuse "pin note is missing"
    note_commit=$(note_value commit)
    note_digest=$(note_value binary_sha256)
    note_version=$(note_value version_line)
    [ -n "$note_commit" ] && [ -n "$note_digest" ] && [ -n "$note_version" ] \
        || refuse "pin note lacks commit, binary_sha256 or version_line"
    [ "$note_commit" = "$ref_commit" ] || refuse "pin note commit is not the pinned commit"
    [ -n "$mame_binary" ] && [ -f "$mame_binary" ] && [ -x "$mame_binary" ] \
        || refuse "MAME binary is missing or not executable"
    actual_digest=$(sha256_of "$mame_binary")
    [ "$actual_digest" = "$note_digest" ] || refuse "binary digest does not match the pin note"
    actual_version=$("$mame_binary" -version 2>/dev/null | sed -n '1p') || actual_version=
    [ "$actual_version" = "$note_version" ] || refuse "binary version line does not match the pin note"
    if [ "$check_pin" -eq 1 ]; then
        printf 'PIN OK\n'
        exit 0
    fi
fi

# (4b) Liveness proof: a candidate with one wrong Magic rule must be caught.
if [ "$prove_live" -eq 1 ]; then
    # The baseline builds from the work tree and the wrong candidate from
    # HEAD, so any tracked modification (staged or not) could add a difference
    # other than the one mutation and fake a LIVE verdict.
    if ! git -C "$root" diff --quiet HEAD --; then
        printf 'refusing --prove-live: tracked files differ from HEAD; commit or stash first\n' >&2
        exit 2
    fi
    if [ -n "${BALLERCADE_REFERENCE_BUILD_DIR:-}" ]; then
        live_build=$BALLERCADE_REFERENCE_BUILD_DIR
    else
        live_suffix=$(printf '%s' "$root" | cksum | awk '{print $1}')
        live_build=$ref/build-$live_suffix
    fi
    live_tmp=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-prove-live.XXXXXX")
    trap 'rm -rf "$live_tmp"' EXIT
    trap 'exit 129' HUP
    trap 'exit 130' INT
    trap 'exit 143' TERM
    live_rc=0
    sh "$0" --reference "$reference" --firmware "$firmware_mode" --cart "$cart_choice" >"$live_tmp/base.out" 2>&1 || live_rc=$?
    cat "$live_tmp/base.out"
    case "$live_rc" in 0|1) ;; *) printf 'harness error: baseline comparison exited %s\n' "$live_rc" >&2; exit 6 ;; esac
    if [ "$live_rc" -eq 0 ]; then live_base=equal; else live_base=difference; fi
    grep '^difference ' "$live_tmp/base.out" | sort > "$live_tmp/base.diff" || : > "$live_tmp/base.diff"
    if ! sh "$root/tools/reference/build-wrong-candidate.sh" "$live_tmp/scratch" \
            --deps-from "$live_build" >"$live_tmp/build.out" 2>&1; then
        cat "$live_tmp/build.out" >&2
        printf 'harness error: wrong candidate build failed\n' >&2
        exit 6
    fi
    cat "$live_tmp/build.out"
    wrong=$(sed -n 's/^wrong-candidate=//p' "$live_tmp/build.out")
    live_rc=0
    sh "$0" --reference "$reference" --firmware "$firmware_mode" --cart "$cart_choice" \
        --candidate-binary "$wrong" >"$live_tmp/wrong.out" 2>&1 || live_rc=$?
    cat "$live_tmp/wrong.out"
    grep '^difference ' "$live_tmp/wrong.out" | sort > "$live_tmp/wrong.diff" || : > "$live_tmp/wrong.diff"
    new=$(comm -13 "$live_tmp/base.diff" "$live_tmp/wrong.diff" | sed -n '1p')
    if [ "$live_rc" -eq 1 ] && [ -n "$new" ]; then
        # first new difference in comparator order (key, then address)
        first=$(grep -F -x -v -f "$live_tmp/base.diff" "$live_tmp/wrong.out" | grep '^difference ' | sed -n '1p')
        printf 'LIVE: baseline=%s; wrong candidate rejected; first new difference: %s\n' "$live_base" "$first"
        exit 0
    fi
    printf 'NOT LIVE: the wrong candidate was not distinguished from the baseline\n'
    exit 7
fi

# (5) Per-run isolated directory.
run_id=$(date -u +%Y%m%dT%H%M%SZ)-$$
run=$ref/runs/$run_id
mkdir -p "$run/roms/astrocde" "$run/mame/cfg" "$run/mame/nvram" "$run/mame/snap" "$run/mame/home"
printf 'run_id=%s\n' "$run_id"
printf 'cart=%s\n' "$cart_choice"

# (6) Build the candidate quietly; output only on failure.
if [ -n "${BALLERCADE_REFERENCE_BUILD_DIR:-}" ]; then
    build_dir=$BALLERCADE_REFERENCE_BUILD_DIR
else
    suffix=$(printf '%s' "$root" | cksum | awk '{print $1}')
    build_dir=$ref/build-$suffix
fi
build_log=$run/candidate-build.log
if ! { cmake -S "$root" -B "$build_dir" \
        && cmake --build "$build_dir" --target \
            ballercade-run ballercade_fixture_files ballercade_graphics_cart_file \
            ballercade_polled_cart_file; } \
        >"$build_log" 2>&1; then
    cat "$build_log" >&2
    printf 'harness error: candidate build failed\n' >&2
    exit 6
fi

# (7) Firmware.
firmware=$run/roms/astrocde/astro.bin
if [ "$firmware_mode" = owner ]; then
    [ -f "$owner_firmware" ] || { printf 'harness error: owner firmware file is missing\n' >&2; exit 6; }
    cp "$owner_firmware" "$firmware"
    printf 'NOTE: owner firmware, results are local-only and not reproducible from a public checkout\n'
else
    cp "$build_dir/ballercade-boot.bin" "$firmware"
    size=$(wc -c < "$firmware" | tr -d ' ')
    [ "$size" = 8192 ] || { printf 'harness error: generated firmware is %s bytes, expected 8192\n' "$size" >&2; exit 6; }
fi

# (8) Candidate run.
if [ -n "$generated_cart" ]; then
    cp -- "$generated_cart" "$run/cart.bin"
elif [ -n "$owner_cart" ]; then
    cp -- "$owner_cart" "$run/cart.bin"
else
    cp "$build_dir/$cart_file" "$run/cart.bin"
fi
runner=${candidate_binary:-$build_dir/ballercade-run}
set --
if [ "$cart_choice" = owner ]; then
    set -- --dump-magic "$run/candidate-magic.txt"
fi
if ! "$runner" --firmware "$firmware" --cart "$run/cart.bin" \
        --frames "$cart_frames" --dump-state "$run/candidate-dump.txt" "$@" >"$run/candidate-run.log" 2>&1; then
    cat "$run/candidate-run.log" >&2
    printf 'harness error: candidate run failed\n' >&2
    exit 6
fi
if [ "$candidate_only" -eq 1 ]; then
    printf 'NOTE: candidate only, nothing was compared\n'
    exit 0
fi

# (9) MAME half.
script_src=$root/tools/reference/mame-dump.lua
if [ -n "$mame_script" ]; then
    script_src=$mame_script
    printf 'NOTE: non-default capture script\n'
fi
if [ ! -f "$script_src" ]; then
    printf 'harness error: capture script is missing\n' >&2
    exit 6
fi
rm -f "$run/mame-dump.txt"
{
    printf 'BC = { out_path = "mame-dump.txt", records = %s, marker_offset = %s, cart = "%s" }\n' \
        "$cart_records" "$cart_marker_offset" "$cart_choice"
    cat "$script_src"
} > "$run/capture.lua"

mame_args="astrocde -rompath roms -cart cart.bin -video none -sound none -nothrottle -skip_gameinfo -noreadconfig -seconds_to_run 20 -autoboot_script capture.lua -cfg_directory mame/cfg -nvram_directory mame/nvram -snapshot_directory mame/snap -homepath mame/home"
mame_cmd="$mame_binary $mame_args"
{
    printf 'reference=%s\n' "$reference"
    printf 'pin_commit=%s\n' "$note_commit"
    printf 'mame_binary_sha256=%s\n' "$actual_digest"
    printf 'cart_kind=%s\n' "$cart_choice"
    printf 'firmware_kind=%s\n' "$firmware_mode"
    printf 'firmware_sha256=%s\n' "$(sha256_of "$firmware")"
    printf 'cart_sha256=%s\n' "$(sha256_of "$run/cart.bin")"
    printf 'capture_lua_sha256=%s\n' "$(sha256_of "$run/capture.lua")"
    printf 'runner_sha256=%s\n' "$(sha256_of "$runner")"
    printf 'mame_command=%s\n' "$mame_cmd"
} > "$run/run-info.txt"

# Execute the verified binary by quoted path. Only the fixed option list is
# word-split; mame_binary may contain spaces or glob characters. mame_cmd is
# kept for run-info.txt only.
# shellcheck disable=SC2086
set -- "$mame_binary" $mame_args
mame_rc=0
(
    cd "$run"
    SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-dummy} python3 -I -c '
import subprocess
import sys

with open("mame.log", "wb") as log:
    try:
        result = subprocess.run(sys.argv[1:], stdout=log, stderr=subprocess.STDOUT, timeout=120)
    except subprocess.TimeoutExpired:
        log.write(b"reference harness: MAME exceeded the wall-clock limit\n")
        sys.exit(124)
    sys.exit(result.returncode)
' "$@"
) || mame_rc=$?
if [ "$mame_rc" -ne 0 ]; then
    printf 'harness error: MAME failed (exit %s); read %s/mame.log (private)\n' "$mame_rc" "$run" >&2
    exit 6
fi
if [ -n "$mame_script" ]; then
    printf 'PROBE run_id=%s\n' "$run_id"
    exit 0
fi
if [ ! -s "$run/mame-dump.txt" ]; then
    printf 'harness error: MAME wrote no dump; read %s/mame.log (private)\n' "$run" >&2
    exit 6
fi

if [ "$cart_choice" = owner ]; then
    cmp_rc=0
    python3 -I "$root/tools/reference/compare-owner.py" "$run" || cmp_rc=$?
    case "$cmp_rc" in 0|1) exit "$cmp_rc" ;; *) exit 6 ;; esac
fi

cmp_rc=0
set --
if [ "$cart_choice" = generated ]; then
    set -- --at 165 --max-differences 4105
fi
python3 -I "$root/tools/reference/compare.py" --align "$cart_align" \
    "$@" "$run/candidate-dump.txt" "$run/mame-dump.txt" || cmp_rc=$?
case "$cmp_rc" in
    0|1|3) exit "$cmp_rc" ;;
    *) printf 'harness error: comparator rejected a dump (exit %s)\n' "$cmp_rc" >&2; exit 6 ;;
esac
