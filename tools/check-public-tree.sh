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
    --index) [ "$#" -eq 1 ] ;;
    --history)
        [ "$#" -eq 2 ]
        revision=$(git rev-parse --verify --end-of-options "$2^{commit}")
        if [ "$(git rev-parse --is-shallow-repository)" != false ]; then
            printf '%s\n' 'The public history check requires a full checkout.' >&2
            exit 1
        fi
        ;;
    *) printf '%s\n' "Usage: $0 --index | --history <commit>" >&2; exit 2 ;;
esac

set -- "$@" ':(top,icase).planning' ':(top,icase).local' ':(top,icase).gsd'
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
# fixture identities, the generated table, the FIPS vectors and the reference
# documents and scripts that record pinned hashes are the only allow-listed
# files. Evidence records are excluded here because the evidence scan below owns
# them and they legitimately record provenance hashes.
#
# Scope is exactly the pathspec below, not "everything shipped". Root-level files
# (CMakeLists.txt, THIRD-PARTY-NOTICES.md, cmake/*.cmake) and .github/workflows/
# are deliberately excluded: they carry dependency and action pins rather than
# Ballercade identities, and allow-listing those files wholesale would let a
# retail identity literal through anyway. Add a path here only together with its
# legitimate pins in hex_allowed_list.
# One list drives both the index and history scans so they cannot drift.
hex_pattern='(^|[^0-9a-fA-F])[0-9a-fA-F]{40}([0-9a-fA-F]{24})?([^0-9a-fA-F]|$)'
hex_allowed_list=' data/mame/astrocde.xml data/mame/PIN.txt data/controls/generated_fixtures.tsv src/content/control_table.inc tests/sha1_vectors.inc docs/libfuturo-contract-v2-proposal.md docs/libfuturo-fit.md docs/libfuturo-qualification.md docs/libretro-harness.md docs/reference-oracle-spike.md docs/stock-home.md docs/release-evidence-v1.5.md tools/reference/README.md tools/reference/test-oracle-guards.sh tools/run-reference-compare.sh tools/test-libfuturo-provider.sh tools/verify-deck-candidate.py '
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
    if hex_files=$(git grep --cached -I -l -E -e "$hex_pattern" -- \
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
else
    if hex_patch=$(git log --full-history -m -p --no-ext-diff --no-textconv --format= \
        "$revision" -- src tests data include docs tools "$hex_exclude" 2>"$hex_err"); then
        if [ -s "$hex_err" ]; then scan_failed; fi
    else
        scan_failed
    fi
    # The path parse assumes no spaces in tracked paths, matching the evidence
    # scan below; only added content lines inside a hunk are tested.
    hex_added=$(printf '%s\n' "$hex_patch" | awk -v allowed="$hex_allowed_list" '
        /^diff --git / { file=$4; sub(/^b\//,"",file);
            skip=(index(allowed, " " file " ") > 0); h=0; next }
        /^@@/ { h=1; next }
        h && /^\+/ && !skip { print }
    ')
    if printf '%s\n' "$hex_added" | grep -Eq -- "$hex_pattern"; then hex_leak=1; fi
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
    printf '%s\n' "$base" | grep -Eiq -- "$leak_name"
}

if [ "$mode" = --index ]; then
    files=$(git -c core.quotepath=off ls-files -- "$evidence" ":(exclude)$evidence/README.md")
    for file in $files; do
        content=$(git show ":$file") || scan_failed
        if bad_name "$file" || printf '%s\n' "$content" | grep -Eiq -- "$leak_text"; then
            evidence_leak=1
        fi
    done
else
    names=$(git -c core.quotepath=off log --full-history -m --format= --name-only "$revision" -- "$evidence" ":(exclude)$evidence/README.md") || scan_failed
    for file in $names; do
        if bad_name "$file"; then
            evidence_leak=1
        fi
    done
    patch=$(git log --full-history -m -p --no-ext-diff --no-textconv --format= "$revision" -- "$evidence" ":(exclude)$evidence/README.md") || scan_failed
    # Only lines inside a hunk are content. A header "+++ b/path" is not, and a
    # content line that itself begins "++" must still be tested.
    added=$(printf '%s\n' "$patch" | awk '/^diff /{h=0} /^@@/{h=1; next} h && /^\+/')
    if printf '%s\n' "$added" | grep -Eiq -- "$leak_text"; then
        evidence_leak=1
    fi
fi

if [ "$evidence_leak" -ne 0 ]; then
    printf '%s\n' 'Public Git contains an evidence record with a filesystem path or retail filename.' >&2
    exit 1
fi
