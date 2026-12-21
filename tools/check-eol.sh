#!/bin/sh
# Refuse CRLF, mixed line endings, a lone CR, or a missing LF rule in any
# tracked file. Cheap enough to run before configure.
#
# Usage: tools/check-eol.sh [--attrs-source <tree-ish>]
set -eu

attrs_source=
case "${1:-}" in
    "") ;;
    --attrs-source)
        [ "$#" -eq 2 ] || { printf '%s\n' 'Usage: tools/check-eol.sh [--attrs-source <tree-ish>]' >&2; exit 2; }
        attrs_source=$(git rev-parse --verify --end-of-options "$2^{commit}") || {
            printf '%s\n' "check-eol: not a commit: $2" >&2; exit 2; }
        ;;
    *) printf '%s\n' 'Usage: tools/check-eol.sh [--attrs-source <tree-ish>]' >&2; exit 2 ;;
esac

root=$(git rev-parse --show-toplevel)
cd "$root"

failed=0
report() { printf 'check-eol: %s\n' "$*" >&2; failed=1; }

# 1. No CRLF or mixed content in the index or the working tree. This scan sees
# only Git's four line-ending states: a file holding a lone CR is classified
# i/-text w/-text, so step 3 is the only catcher for that case.
states=$(git ls-files --eol | awk '
    { for (i = 1; i <= 2; i++)
        if ($i == "i/crlf" || $i == "i/mixed" || $i == "w/crlf" || $i == "w/mixed")
            { print; next } }')
if [ -n "$states" ]; then
    report "CRLF or mixed line endings in tracked files:"
    printf '%s\n' "$states" >&2
fi

# 2. Every tracked path resolves to eol=lf and to a text rule. eol=lf alone is
# vacuous for a binary glob: `binary` leaves eol=lf and only unsets text.
files=$(git -c core.quotepath=off ls-files)
count=$(printf '%s\n' "$files" | grep -c . || true)
attrs=$(printf '%s\n' "$files" | git check-attr --stdin text eol \
    ${attrs_source:+--source="$attrs_source"})
if [ "$(printf '%s\n' "$attrs" | grep -c ': ' || true)" -ne $((count * 2)) ]; then
    report "attribute lookup did not answer for every tracked path"
fi
printf '%s\n' "$attrs" | awk -F': ' '
    NF == 3 && $2 == "eol" && $3 != "lf" { print "check-eol: " $1 " eol=" $3; bad = 1 }
    NF == 3 && $2 == "text" && ($3 == "unset" || $3 == "unspecified") {
        print "check-eol: " $1 " text=" $3; bad = 1 }
    END { if (bad) exit 1 }' >&2 || failed=1

# 3. No carriage return in a tracked text file. A lone CR makes git treat the
# file as binary, so step 1 cannot see it; this scan is the only catcher.
cr=$(printf '\r')
scan_cr() {
    label=$1
    shift
    if found=$(git grep "$@" -I -l -e "$cr"); then
        report "carriage return in tracked $label content:"
        printf '%s\n' "$found" >&2
    else
        status=$?
        [ "$status" -eq 1 ] || report "carriage-return scan failed (git grep exit $status)"
    fi
}
scan_cr index --cached
scan_cr working-tree

[ "$failed" -eq 0 ] || { printf '%s\n' 'check-eol: failed' >&2; exit 1; }
printf '%s\n' 'check-eol: passed'
