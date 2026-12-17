#!/bin/sh
set -eu

root=$(git rev-parse --show-toplevel)
cd "$root"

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

# Fail closed: a git failure must never read as "no leak" (no pipefail in sh).
scan_failed() {
    printf '%s\n' 'Public evidence scan could not read Git objects; refusing.' >&2
    exit 1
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
