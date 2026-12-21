#!/bin/sh
# Refuse CRLF, mixed line endings, a lone CR, or a missing LF rule in any
# tracked text file. A path declared binary in .gitattributes is exempt only
# when its bytes are genuinely binary (contain a NUL byte); a text-content file
# hidden behind a binary glob is still refused, so an over-broad glob cannot
# silently drop EOL protection.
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

# True when the file's bytes contain a NUL, i.e. the content is genuinely
# binary. Reads the working-tree file, falling back to the index blob when the
# path is tracked but absent from the working tree. LC_ALL=C keeps tr from
# rejecting non-UTF-8 bytes as an illegal sequence.
contains_nul() {
    if [ -f "$1" ]; then
        total=$(LC_ALL=C wc -c < "$1" | tr -d ' ')
        stripped=$(LC_ALL=C tr -d '\000' < "$1" | LC_ALL=C wc -c | tr -d ' ')
    else
        total=$(git show ":$1" | LC_ALL=C wc -c | tr -d ' ')
        stripped=$(git show ":$1" | LC_ALL=C tr -d '\000' | LC_ALL=C wc -c | tr -d ' ')
    fi
    [ "$total" -ne "$stripped" ]
}

# 1. No CRLF or mixed content in the index or the working tree. This scan sees
# only Git's four line-ending states: a file holding a lone CR is classified
# i/-text w/-text, so step 3 is the only catcher for that case. A path declared
# binary (text=unset) is exempt here; step 2 still refuses one whose tracked
# bytes are text, so an over-broad glob cannot hide a text file, and step 2 owns
# the NUL test that decides whether a declared binary is genuinely binary.
states=$(git -c core.quotepath=off ls-files --eol | awk '
    { for (i = 1; i <= 2; i++)
        if ($i == "i/crlf" || $i == "i/mixed" || $i == "w/crlf" || $i == "w/mixed")
            { print; next } }')
if [ -n "$states" ]; then
    offenders=
    while IFS= read -r line; do
        [ -n "$line" ] || continue
        path=$(printf '%s\n' "$line" | cut -f2-)
        if git check-attr text -- "$path" | grep -q ': unset$'; then
            continue
        fi
        offenders="${offenders}${line}
"
    done <<EOF
$states
EOF
    if [ -n "$offenders" ]; then
        report "CRLF or mixed line endings in tracked files:"
        printf '%s' "$offenders" >&2
    fi
fi

# 2. Every tracked path must resolve to a text rule (text=auto or text=set)
# with eol=lf, or be a declared binary (text=unset) whose bytes are genuinely
# binary. `binary` expands to -text, so a -text path is accepted only when its
# content holds a NUL byte; a -text path whose bytes are text is an over-broad
# glob that would silently drop EOL protection. text=unspecified means no rule
# matched at all. Both are refused. Paths and values are parsed positionally
# from NUL-delimited check-attr output so a name containing ": " is not skipped.
count=$(git -c core.quotepath=off ls-files -z | LC_ALL=C tr -cd '\000' | wc -c | tr -d ' ')
attrs=$(git -c core.quotepath=off ls-files -z | \
    git check-attr -z --stdin ${attrs_source:+--source="$attrs_source"} text eol | \
    tr '\0' '\n')
# Two attributes (text, eol) times three NUL-delimited fields each
# (path, attribute, value) gives six lines per tracked path.
if [ "$(printf '%s\n' "$attrs" | grep -c . || true)" -ne $((count * 6)) ]; then
    report "attribute lookup did not answer for every tracked path"
fi
verdicts=$(printf '%s\n' "$attrs" | awk '
    NR % 3 == 1 { path = $0 }
    NR % 3 == 2 { attr = $0 }
    NR % 3 == 0 {
        if (attr == "text") text[path] = $0
        else if (attr == "eol") eol[path] = $0
    }
    END {
        for (p in text) {
            if (text[p] == "unspecified") print "fail\t" p " text=unspecified"
            else if (text[p] == "unset") print "binary\t" p
            else if (eol[p] != "lf") print "fail\t" p " eol=" eol[p]
        }
    }')
tab=$(printf '\t')
while IFS=$tab read -r kind rest; do
    [ -n "$kind" ] || continue
    case $kind in
        fail) report "$rest" ;;
        binary) contains_nul "$rest" || report "$rest text=unset (declared binary path holds text bytes, not a NUL-containing binary)" ;;
    esac
done <<EOF
$verdicts
EOF

# 3. No carriage return in a tracked text file. A lone CR makes git treat the
# file as binary, so step 1 cannot see it; this scan is the only catcher. `-I`
# skips both NUL-bearing content and paths declared -text, so a declared
# binary asset (a PNG with CR bytes, say) is exempt; step 2 still refuses a
# text-content file hidden behind a binary glob.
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
