#!/bin/sh
# Local-only guard test for tools/run-reference-compare.sh. Not part of ctest.
# Uses synthetic stand-ins in a scratch directory; never runs real MAME unless
# --real is given and a local pin note exists.
set -eu

real=0
case "${1:-}" in
    "") ;;
    --real) real=1 ;;
    *) printf 'Usage: %s [--real]\n' "$0" >&2; exit 2 ;;
esac

root=$(git rev-parse --show-toplevel)
orch=$root/tools/run-reference-compare.sh
registry=$root/tools/reference/references.tsv
NAME_DEFAULT=mame-bb68346
NAME_SUPERSEDED=mame-148ff81
# The pins come from the registry, never from a literal: the first data row is
# the default reference and the superseded row is looked up by name.
PIN=$(awk -F'\t' 'NR > 1 { print $2; exit }' "$registry")
PIN_SUPERSEDED=$(awk -F'\t' -v name="$NAME_SUPERSEDED" 'NR > 1 && $1 == name { print $2; exit }' "$registry")
[ -n "$PIN" ] && [ -n "$PIN_SUPERSEDED" ] || { printf 'FAIL: registry lacks a row\n' >&2; exit 1; }
scratch=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-guards.XXXXXX")
trap 'rm -rf "$scratch"' EXIT
export BALLERCADE_REFERENCE_BUILD_DIR=${BALLERCADE_REFERENCE_BUILD_DIR:-$scratch/build}

failed=0
out=$scratch/out.txt

sha() {
    if command -v shasum >/dev/null 2>&1; then shasum -a 256 "$1" | awk '{print $1}'
    else sha256sum "$1" | awk '{print $1}'; fi
}

# run_case NAME EXPECTED_STATUS EXPECTED_TEXT REFDIR [orchestrator args...]
run_case() {
    name=$1; want=$2; text=$3; dir=$4; shift 4
    set +e
    BALLERCADE_REFERENCE_DIR=$dir sh "$orch" "$@" >"$out" 2>&1
    got=$?
    set -e
    if [ "$got" != "$want" ]; then
        printf 'FAIL %s: exit %s, wanted %s\n' "$name" "$got" "$want"; failed=1
    elif [ -n "$text" ] && ! grep -q "$text" "$out"; then
        printf 'FAIL %s: output lacks "%s"\n' "$name" "$text"; failed=1
    else
        printf 'PASS %s\n' "$name"
    fi
}

# make_ref DIR VERSION_OUT NOTE_COMMIT NOTE_VERSION [digest-override] [dump-mode]
# Writes a stand-in binary that records a marker file when executed. The config
# declares both registry rows; the superseded row gets its own note carrying
# that row's commit, and the default row reuses PIN.txt. dump-mode "header"
# leaves a header-only dump, as a reference that never reaches a block does.
make_ref() {
    d=$1; ver=$2; ncommit=$3; nver=$4
    dump_mode=${6:-}
    mkdir -p "$d"
    {
        printf '#!/bin/sh\n'
        printf 'touch "%s/executed.marker"\n' "$d"
        printf '[ "${1:-}" != astrocde ] || touch "%s/ran.marker"\n' "$d"
        if [ "$dump_mode" = header ]; then
            printf '[ "${1:-}" != astrocde ] || printf "format=ballercade-state-dump-1\\n" > mame-dump.txt\n'
        fi
        printf 'printf "%%s\\n" "%s"\n' "$ver"
    } > "$d/mame"
    chmod +x "$d/mame"
    digest=${5:-$(sha "$d/mame")}
    printf 'commit=%s\nbinary_sha256=%s\nversion_line=%s\n' "$ncommit" "$digest" "$nver" > "$d/PIN.txt"
    printf 'commit=%s\nbinary_sha256=%s\nversion_line=%s\n' "$PIN_SUPERSEDED" "$digest" "$nver" > "$d/PIN-$NAME_SUPERSEDED.txt"
    # The default row's per-reference key reuses PIN.txt so the commit and
    # missing-note cases still exercise the note the selected row reads.
    printf 'mame_binary=mame\npin_note=PIN.txt\n' > "$d/config"
    printf 'mame_binary.%s=mame\npin_note.%s=PIN.txt\n' \
        "$NAME_DEFAULT" "$NAME_DEFAULT" >> "$d/config"
    printf 'mame_binary.%s=mame\npin_note.%s=PIN-%s.txt\n' \
        "$NAME_SUPERSEDED" "$NAME_SUPERSEDED" "$NAME_SUPERSEDED" >> "$d/config"
}

V289='0.289 (unknown)'
VPIN='0.289 (pinned stand-in)'

# 1 no config
mkdir -p "$scratch/empty"
run_case no-config 4 '^SKIPPED' "$scratch/empty"

# 2 unsafe tracked directory
before=$(git -C "$root" status --short | wc -l | tr -d ' ')
run_case unsafe-directory 2 'unsafe reference directory' "$root/tools"
after=$(git -C "$root" status --short | wc -l | tr -d ' ')
[ "$before" = "$after" ] || { printf 'FAIL unsafe-directory: work tree changed\n'; failed=1; }

# 3 wrong digest, Homebrew style version; stand-in must never execute
make_ref "$scratch/digest" "$V289" "$PIN" "$V289" "0000000000000000000000000000000000000000000000000000000000000000"
run_case wrong-digest 5 'REFUSED.*digest' "$scratch/digest"
if [ -e "$scratch/digest/executed.marker" ]; then
    printf 'FAIL wrong-digest-not-executed: stand-in was run\n'; failed=1
else
    printf 'PASS wrong-digest-not-executed\n'
fi

# 4 other commit
make_ref "$scratch/commit" "$VPIN" "deadbeef" "$VPIN"
run_case wrong-commit 5 'REFUSED.*commit' "$scratch/commit"

# 5 missing note
make_ref "$scratch/nonote" "$VPIN" "$PIN" "$VPIN"
rm "$scratch/nonote/PIN.txt"
run_case missing-note 5 'REFUSED.*pin note' "$scratch/nonote"

# 6 missing binary
make_ref "$scratch/nobin" "$VPIN" "$PIN" "$VPIN"
rm "$scratch/nobin/mame"
run_case missing-binary 5 'REFUSED.*binary' "$scratch/nobin"

# 7 version mismatch with matching digest
make_ref "$scratch/version" "$VPIN" "$PIN" "$V289"
run_case wrong-version 5 'REFUSED.*version' "$scratch/version" --check-pin

# 8 accepted stand-in
make_ref "$scratch/ok" "$VPIN" "$PIN" "$VPIN"
run_case check-pin-ok 0 'PIN OK' "$scratch/ok" --check-pin

# 8b --check-pin with --candidate-only must never report PIN OK
run_case check-pin-candidate-only 2 'cannot be combined' "$scratch/ok" --check-pin --candidate-only
if grep -q 'PIN OK' "$out"; then
    printf 'FAIL check-pin-candidate-only: printed PIN OK\n'; failed=1
fi

# 8c a path with a space and a glob character must run the verified binary
spdir="$scratch/sp ace [x]*"
make_ref "$spdir" "$VPIN" "$PIN" "$VPIN"
run_case space-in-path 6 '' "$spdir"
if [ -e "$spdir/ran.marker" ]; then
    printf 'PASS space-in-path-executed-verified-binary\n'
else
    printf 'FAIL space-in-path: verified binary was not executed\n'; failed=1
fi

# 8d --prove-live refuses a work tree whose tracked files differ from HEAD
dirty=$scratch/dirty-repo
mkdir -p "$dirty"
git -C "$dirty" init -q
printf 'one\n' > "$dirty/CMakeLists.txt"
git -C "$dirty" add CMakeLists.txt
git -C "$dirty" -c user.name=t -c user.email=t@example.invalid commit -q -m init
printf 'two\n' > "$dirty/CMakeLists.txt"
set +e
(cd "$dirty" && BALLERCADE_REFERENCE_DIR=$scratch/ok sh "$orch" --prove-live >"$out" 2>&1)
got=$?
set -e
if [ "$got" = 2 ] && grep -q 'differ from HEAD' "$out"; then
    printf 'PASS prove-live-dirty-tree\n'
else
    cat "$out"
    printf 'FAIL prove-live-dirty-tree: exit %s\n' "$got"; failed=1
fi

# 9 unknown config key
make_ref "$scratch/badkey" "$VPIN" "$PIN" "$VPIN"
printf 'surprise=1\n' >> "$scratch/badkey/config"
run_case unknown-key 2 'unknown config key' "$scratch/badkey" --check-pin

# 10 owner firmware without key
make_ref "$scratch/noowner" "$VPIN" "$PIN" "$VPIN"
run_case owner-without-key 2 'owner_firmware' "$scratch/noowner" --firmware owner

# 11 candidate-only
make_ref "$scratch/cand" "$VPIN" "$PIN" "$VPIN"
set +e
BALLERCADE_REFERENCE_DIR=$scratch/cand sh "$orch" --candidate-only >"$out" 2>&1
got=$?
set -e
run_dir=$(sed -n 's/^run_id=//p' "$out" | sed -n '1p')
fw=$scratch/cand/runs/$run_dir/roms/astrocde/astro.bin
dump=$scratch/cand/runs/$run_dir/candidate-dump.txt
if [ "$got" = 0 ] && grep -q 'NOTE: candidate only' "$out" && [ -f "$fw" ] \
    && [ "$(wc -c < "$fw" | tr -d ' ')" = 8192 ] && [ -f "$dump" ] \
    && [ "$(grep -c '^frame=' "$dump")" = 3 ]; then
    printf 'PASS candidate-only\n'
else
    cat "$out"
    printf 'FAIL candidate-only: exit %s or output files wrong\n' "$got"; failed=1
fi

# 12 unknown cart choice
run_case cart-bogus 2 '' "$scratch/empty" --cart bogus

# 13 an undeclared reference is refused before any run
run_case reference-undeclared 2 'undeclared reference' "$scratch/empty" --reference nope --cart interrupt

# 13b the default reference accepts the interrupt cart: the old blanket refusal is gone
make_ref "$scratch/interrupt-default" "$VPIN" "$PIN" "$VPIN" "" header
set +e
BALLERCADE_REFERENCE_DIR=$scratch/interrupt-default sh "$orch" \
    --reference "$NAME_DEFAULT" --cart interrupt >"$out" 2>&1
got=$?
set -e
if [ "$got" = 3 ] && grep -q 'no-alignment' "$out" \
    && ! grep -q 'interrupt cart cannot be compared' "$out"; then
    printf 'PASS reference-default-interrupt\n'
else
    cat "$out"
    printf 'FAIL reference-default-interrupt: exit %s\n' "$got"; failed=1
fi

# 13c the superseded reference runs the interrupt cart to no-alignment and
# records which reference it ran against
make_ref "$scratch/superseded" "$VPIN" "$PIN" "$VPIN" "" header
set +e
BALLERCADE_REFERENCE_DIR=$scratch/superseded sh "$orch" \
    --reference "$NAME_SUPERSEDED" --cart interrupt >"$out" 2>&1
got=$?
set -e
run_dir=$(sed -n 's/^run_id=//p' "$out" | sed -n '1p')
info=$scratch/superseded/runs/$run_dir/run-info.txt
if [ "$got" = 3 ] && grep -q 'no-alignment' "$out" \
    && grep -q "^reference=$NAME_SUPERSEDED\$" "$info"; then
    printf 'PASS reference-superseded-interrupt\n'
else
    cat "$out"
    printf 'FAIL reference-superseded-interrupt: exit %s\n' "$got"; failed=1
fi

# 13d a pin note whose commit differs from the selected row is refused
make_ref "$scratch/row-mismatch" "$VPIN" "$PIN" "$VPIN"
printf 'commit=%s\nbinary_sha256=%s\nversion_line=%s\n' \
    "$PIN" "$(sha "$scratch/row-mismatch/mame")" "$VPIN" > "$scratch/row-mismatch/PIN-$NAME_SUPERSEDED.txt"
run_case reference-row-commit-mismatch 5 'REFUSED.*commit' \
    "$scratch/row-mismatch" --reference "$NAME_SUPERSEDED" --check-pin

# 13e the default reference is selectable explicitly and still reports PIN OK
run_case reference-default-pinned 0 'PIN OK' "$scratch/ok" --check-pin --reference "$NAME_DEFAULT"

# 14 candidate-only with the polled cart: one block with hand-derived bytes
set +e
BALLERCADE_REFERENCE_DIR=$scratch/cand sh "$orch" --candidate-only --cart polled >"$out" 2>&1
got=$?
set -e
run_dir=$(sed -n 's/^run_id=//p' "$out" | sed -n '1p')
dump=$scratch/cand/runs/$run_dir/candidate-dump.txt
if [ "$got" = 0 ] && grep -q '^cart=polled' "$out" && [ -f "$dump" ] \
    && [ "$(grep -c '^frame=' "$dump")" = 1 ] \
    && [ "$(sed -n 's/^screen=\(..\)\(..\)\(..\)\(..\)\(..\).*/\1\2\3 \4 \5/p' "$dump")" = "482202 00 a5" ] \
    && [ "$(sed -n 's/^screen=\(.\{80\}\)\(..\).*/\2/p' "$dump")" = 01 ]; then
    printf 'PASS candidate-only-polled\n'
else
    cat "$out"
    printf 'FAIL candidate-only-polled: exit %s or dump wrong\n' "$got"; failed=1
fi

if [ "$real" -eq 1 ]; then
    realref=${BALLERCADE_REFERENCE_DIR:-$(cd "$(git rev-parse --git-common-dir)/.." && pwd -P)/.local/reference}
    if [ ! -f "$realref/config" ]; then
        printf 'FAIL real: no local config\n'; failed=1
    else
        bin=$(sed -n 's/^mame_binary=//p' "$realref/config" | sed -n '1p')
        case "$bin" in /*) ;; *) bin=$realref/$bin ;; esac
        # The bare keys serve the default reference. PIN.txt still names the
        # superseded commit, so using it here would trip the commit guard and
        # hide the digest refusal this case exists to prove.
        note=$(sed -n 's/^pin_note=//p' "$realref/config" | sed -n '1p')
        case "$note" in /*) ;; *) note=$realref/$note ;; esac
        if [ -z "$bin" ] || [ -z "$note" ] || [ ! -f "$bin" ] || [ ! -f "$note" ]; then
            printf 'FAIL real: local config lacks a binary or pin note\n'; failed=1
        else
            mkdir -p "$scratch/real"
            cp "$bin" "$scratch/real/mame"
            printf '\0' >> "$scratch/real/mame"
            printf 'mame_binary=%s/real/mame\npin_note=%s\n' "$scratch" "$note" > "$scratch/real/config"
            run_case real-tampered-binary 5 'REFUSED.*digest' "$scratch/real"
            run_case real-check-pin 0 'PIN OK' "$realref" --check-pin
        fi
    fi
fi

if [ "$failed" -ne 0 ]; then exit 1; fi
printf 'All oracle guard cases passed.\n'
