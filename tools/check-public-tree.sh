#!/bin/sh
set -eu

root=$(git rev-parse --show-toplevel)
cd "$root"

# Fail closed: a git failure must never read as "no leak" (no pipefail in sh).
# Defined before the first scan so an unreadable object reports the intended
# message and exit status instead of "command not found" (127).
scan_failed() {
    printf '%s\n' 'Public tree scan could not read Git objects; refusing.' >&2
    exit 1
}

case "${1:-}" in
    --index) [ "$#" -eq 1 ] || exit 2 ;;
    --history)
        [ "$#" -eq 2 ]
        revision=$(git rev-parse --verify --end-of-options "$2^{commit}")
        if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
            printf '%s\n' 'The public history check requires a full checkout.' >&2
            exit 1
        fi
        ;;
    # A pull request only adds the commits between its merge base and its head.
    # Scanning that range keeps the cost proportional to the change instead of
    # the repository age, while a push to main still uses --history HEAD.
    --base)
        [ "$#" -eq 2 ] || exit 2
        base=$(git rev-parse --verify --end-of-options "$2^{commit}") || exit 2
        if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
            printf '%s\n' 'The public history check requires a full checkout.' >&2
            exit 1
        fi
        head=$(git rev-parse --verify HEAD)
        merge_base=$(git merge-base "$base" "$head") || {
            printf '%s\n' "The public history check could not find a merge base for $2 and HEAD." >&2
            exit 1
        }
        # `git merge-base` without --all prints exactly one base even on a
        # criss-cross history, so the revision below is always well formed.
        # Capture the full output first: piping git through head would hide a
        # merge-base failure behind head's exit status and fail open.
        revision="$merge_base..$head"
        ;;
    *) printf '%s\n' "Usage: $0 --index | --history <commit> | --base <commit>" >&2; exit 2 ;;
esac

# Reserved private paths at the root and at any depth: :(top) alone matches
# only the root, so a nested src/.local or docs/.planning slipped through.
set -- "$@" ':(top,icase).planning' ':(top,icase).local' ':(top,icase).gsd' \
    ':(glob,icase)**/.planning' ':(glob,icase)**/.planning/**' \
    ':(glob,icase)**/.local' ':(glob,icase)**/.local/**' \
    ':(glob,icase)**/.gsd' ':(glob,icase)**/.gsd/**'
mode=$1
shift
if [ "$mode" = --index ]; then
    blocked=$(git ls-files -- "$@")
else
    shift
    blocked=$(git log --full-history -1 --format=%H "$revision" -- "$@")
fi

if [ -n "$blocked" ]; then
    printf '%s\n' 'Public Git contains a reserved private path (.planning, .local or .gsd).' >&2
    exit 1
fi

# Identity literals: a 40-hex SHA-1 or 64-hex SHA-256 in a shipped file under
# src/, tests/, data/, include/, docs/ (except docs/reference-evidence) or
# tools/ must be provenance-checked. The pinned CC0 list, its pin, the generated
# fixture identities, the generated table, the FIPS vectors, the web module's
# native-derived expected hashes and the reference documents and scripts that
# record pinned hashes are the only allow-listed files. Evidence records are
# excluded here because the evidence scan below owns them and they legitimately
# record provenance hashes.
#
# Scope is exactly the pathspec below, not "everything shipped". Root-level files
# (CMakeLists.txt, THIRD-PARTY-NOTICES.md, cmake/*.cmake) and .github/workflows/
# are deliberately excluded: they carry dependency and action pins rather than
# Ballercade identities, and allow-listing those files wholesale would let a
# retail identity literal through anyway. Add a path here only together with its
# legitimate pins in hex_allowed_list.
# One list drives both the index and history scans so they cannot drift.
hex_pattern='(^|[^0-9a-fA-F])[0-9a-fA-F]{40}([0-9a-fA-F]{24})?([^0-9a-fA-F]|$)'
hex_allowed_list=' data/mame/astrocde.xml data/mame/PIN.txt data/controls/generated_fixtures.tsv src/content/control_table.inc tests/sha1_vectors.inc tests/libfuturo_web/expected.json docs/libfuturo-contract-v2-proposal.md docs/libfuturo-fit.md docs/libfuturo-qualification.md docs/libretro-harness.md docs/reference-oracle-spike.md docs/stock-home.md docs/release-evidence-v1.5.md docs/release-evidence-v1.6.md docs/release-evidence-v1.7.md docs/release-evidence-v1.7.1.md tools/reference/README.md tools/reference/references.tsv tools/reference/test-oracle-guards.sh tools/run-reference-compare.sh tools/test-libfuturo-provider.sh tools/verify-deck-candidate.py '
hex_exclude=':(exclude)docs/reference-evidence'
hex_allowed() {
    case "$hex_allowed_list" in
        *" $1 "*) return 0 ;;
        *) return 1 ;;
    esac
}
hex_leak=0

# git grep exits 1 for both "no match" and "could not read an object" (it
# prints the error on stderr). Capture stderr so only a silent exit 1 is read
# as a clean scan; an unreadable tracked blob must fail closed.
hex_err=$(mktemp) || scan_failed
trap 'rm -f "$hex_err"' 0

if [ "$mode" = --index ]; then
    # No -I: a binary tracked file under these paths can carry an ASCII 40-hex
    # run, and skipping binary files would let that literal through.
    if hex_files=$(git grep --cached -l -E -e "$hex_pattern" -- \
        src tests data include docs tools "$hex_exclude" 2>"$hex_err"); then
        # A match in any readable file makes git grep exit 0 even when another
        # tracked blob could not be read; that error reaches only stderr. One
        # allow-listed match (control_table.inc always matches) must not mask an
        # unreadable blob, so fail closed on any stderr here too.
        if [ -s "$hex_err" ]; then scan_failed; fi
    else
        status=$?
        if [ "$status" -ne 1 ] || [ -s "$hex_err" ]; then scan_failed; fi
    fi
    for file in $hex_files; do
        hex_allowed "$file" || hex_leak=1
    done
    # git grep's ERE cannot match across a NUL, and a non-ASCII byte after the
    # run can defeat the boundary classes, so a literal inside a binary blob
    # slips through even with --text. Give every scoped file a second pass with
    # NULs removed and other non-printable bytes blanked, keeping the boundary
    # classes so a 41- or 65-hex near miss still passes.
    scoped_files=$(git -c core.quotepath=off ls-files -- \
        src tests data include docs tools "$hex_exclude") || scan_failed
    for file in $scoped_files; do
        hex_allowed "$file" && continue
        git show ":$file" 2>/dev/null | LC_ALL=C tr -d '\000' | LC_ALL=C tr -c '[:print:]\n' ' ' |
            LC_ALL=C grep -Eq -- "$hex_pattern" && hex_leak=1 || {
            _grep_status=$?
            [ "$_grep_status" -eq 1 ] || scan_failed
        }
    done
else
    # --text: without it git prints "Binary files ... differ" instead of the
    # content, so a literal added inside a binary blob would never be tested.
    # --no-renames: a 100% rename has no added lines, so without it a literal
    # moved out of an allow-listed path into an unscanned one would pass. With
    # it, the rename is a delete plus an add under the new path and the added
    # lines are tested.
    if hex_patch=$(git log --full-history -m --no-renames -p --no-ext-diff --no-textconv --text --format= \
        "$revision" -- src tests data include docs tools "$hex_exclude" 2>"$hex_err"); then
        if [ -s "$hex_err" ]; then scan_failed; fi
    else
        scan_failed
    fi
    # The path parse assumes no spaces in tracked paths, matching the evidence
    # scan below; only added content lines inside a hunk are tested.
    # Strip NULs BEFORE awk: BWK awk ends a record at NUL, so a binary line
    # would otherwise reach the pattern check truncated to its leading "+".
    hex_added=$(printf '%s\n' "$hex_patch" | LC_ALL=C tr -d '\000' | LC_ALL=C awk -v allowed="$hex_allowed_list" '
        /^diff --git / { file=$4; sub(/^b\//,"",file);
            skip=(index(allowed, " " file " ") > 0); h=0; next }
        /^@@/ { h=1; next }
        h && /^\+/ && !skip { print }
    ')
    # Non-printable bytes are blanked so a binary line's surrounding bytes
    # cannot defeat the boundary classes; the classes stay, so a 41- or 65-hex
    # near miss still passes.
    # grep exits 2 on an error; that is "could not look", never "no leak".
    # The && / || form keeps errexit inert and still captures grep's status.
    printf '%s\n' "$hex_added" | LC_ALL=C tr -c '[:print:]\n' ' ' | LC_ALL=C grep -Eq -- "$hex_pattern" && hex_leak=1 || {
        _grep_status=$?
        [ "$_grep_status" -eq 1 ] || scan_failed
    }
fi

if [ "$hex_leak" -ne 0 ]; then
    printf '%s\n' 'Public Git contains an unprovenanced 40/64-hex identity literal.' >&2
    exit 1
fi

# Evidence records: only README.md and *.claim, and no filesystem path or
# retail-style name in a record or in a file name.
evidence=docs/reference-evidence
extensions='bin|rom|zip|7z|rar|gz|tgz|tar|img|dat|a78|a52|a26|a80|nes|sfc|smc|gb|gba|gen|sms|iso|exe|cart|crt|snap|png|jpg|log|lua|py|sh'
# A parenthesized year, or a region, prototype, revision or multi-value tag.
tags="\\([0-9]{4}\\)|\\((usa|europe|japan|world|proto[^)]*|rev[^)]*|[^)]*,[^)]*)\\)"
leak_text="[/\\\\~]|\\.(local|planning|gsd)|\\.($extensions)([^a-z0-9]|\$)|$tags"
leak_name="\\.(local|planning|gsd)|\\.($extensions)([^a-z0-9]|\$)|$tags"
# Allow-list: a record is named for a generated program or the shared cart, then
# the first seven hex digits of its source_sha. Anything else is refused by shape.
allowed_name='^(generated-[a-z0-9_-]+|graphics-cart)-[0-9a-f]{7}\.claim$'

evidence_leak=0
bad_name() {
    base=${1##*/}
    case "$base" in
        *.claim) ;;
        *) return 0 ;;
    esac
    printf '%s\n' "$base" | grep -Eq -- "$allowed_name" || return 0
    printf '%s\n' "$base" | grep -Eiq -- "$leak_name" && return 0 || {
        _grep_status=$?
        [ "$_grep_status" -eq 1 ] || scan_failed
        return 1
    }
}

if [ "$mode" = --index ]; then
    files=$(git -c core.quotepath=off ls-files -- "$evidence" ":(exclude)$evidence/README.md") || scan_failed
    for file in $files; do
        content=$(git show ":$file") || scan_failed
        if bad_name "$file"; then
            evidence_leak=1
            continue
        fi
        # grep exits 2 on an error; that is "could not look", never "no leak".
        printf '%s\n' "$content" | grep -Eiq -- "$leak_text" && evidence_leak=1 || {
            _grep_status=$?
            [ "$_grep_status" -eq 1 ] || scan_failed
        }
    done
else
    names=$(git -c core.quotepath=off log --full-history -m --format= --name-only "$revision" -- "$evidence" ":(exclude)$evidence/README.md") || scan_failed
    for file in $names; do
        if bad_name "$file"; then
            evidence_leak=1
        fi
    done
    # --text: without it a binary record's diff is "Binary files differ", so a
    # path or retail name inside it would never be tested.
    patch=$(git log --full-history -m -p --no-ext-diff --no-textconv --text --format= "$revision" -- "$evidence" ":(exclude)$evidence/README.md") || scan_failed
    # Only lines inside a hunk are content. A header "+++ b/path" is not, and a
    # content line that itself begins "++" must still be tested. NULs are
    # stripped and non-printables blanked so awk cannot end a record early.
    added=$(printf '%s\n' "$patch" | LC_ALL=C tr -d '\000' | LC_ALL=C tr -c '[:print:]\n' ' ' | LC_ALL=C awk '/^diff /{h=0} /^@@/{h=1; next} h && /^\+/')
    printf '%s\n' "$added" | grep -Eiq -- "$leak_text" && evidence_leak=1 || {
        _grep_status=$?
        [ "$_grep_status" -eq 1 ] || scan_failed
    }
fi

if [ "$evidence_leak" -ne 0 ]; then
    printf '%s\n' 'Public Git contains an evidence record with a filesystem path or retail filename.' >&2
    exit 1
fi
