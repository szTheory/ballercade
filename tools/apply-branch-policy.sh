#!/bin/sh
# Apply or check the main-branch policy from ci/branch-policy.ruleset.json.
#
# Apply is idempotent and ordered so the branch is never less protected than it
# is today: patch the merge settings, create or update the ruleset, read it back
# and verify every rule plus current_user_can_bypass, and only then remove the
# legacy classic protection. Before that removal, the live protection body is
# projected to a PUT-shaped body, saved under .local/branch-policy/, re-verified,
# and paired with a syntax-checked rollback script whose commands are printed.
# An unknown field, an inexpressible shape or a failed verification refuses with
# the protection intact.
#
# --check performs the same comparisons read-only and reports every drifted key
# with its checked-in and live values. It needs a repo admin token: a 403 is a
# refusal, never a skip.
#
# Usage: tools/apply-branch-policy.sh [--check]
set -eu

root=$(git rev-parse --show-toplevel)
cd "$root"

usage() {
    printf '%s\n' \
        "Usage: $0 [--check]" \
        "Applies the main-branch ruleset and merge settings, then removes the" \
        "legacy classic protection after verifying the replacement. --check is" \
        "read-only and reports drift. A repo admin token is required." >&2
    exit 2
}

mode=apply
case "${1:-}" in
    '')
        if [ "$#" -ne 0 ]; then usage; fi
        ;;
    --check)
        if [ "$#" -ne 1 ]; then usage; fi
        mode=check
        ;;
    -h|--help)
        printf '%s\n' "Usage: $0 [--check]" >&2
        exit 0
        ;;
    *)
        usage
        ;;
esac

command -v gh >/dev/null 2>&1 || {
    printf '%s\n' 'gh is required.' >&2
    exit 1
}
command -v python3 >/dev/null 2>&1 || {
    printf '%s\n' 'python3 is required.' >&2
    exit 1
}

policy="$root/ci/branch-policy.ruleset.json"
if [ ! -f "$policy" ]; then
    printf '%s\n' "missing $policy" >&2
    exit 2
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-branch-policy.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

needs_admin() {
    printf '%s\n' "REFUSE: this needs a repo admin token: $1" >&2
    exit 1
}

repo=$(gh repo view --json nameWithOwner -q .nameWithOwner) || {
    printf '%s\n' 'gh cannot resolve the repository; sign in first.' >&2
    exit 1
}

# Parse the checked-in body once so a malformed file is a usage error before any
# API call, in both modes.
policy_name=$(python3 -I - "$policy" <<'PY'
import json
import sys

try:
    print(json.load(open(sys.argv[1], encoding="utf-8"))["name"])
except (OSError, json.JSONDecodeError, KeyError) as error:
    print(f"cannot read the ruleset body {sys.argv[1]}: {error}", file=sys.stderr)
    sys.exit(2)
PY
) || exit 2

# ---- merge settings -------------------------------------------------------

settings="$tmp/settings.json"
if gh api "repos/$repo" >"$settings" 2>"$tmp/stderr"; then
    :
else
    if grep -q 'HTTP 403' "$tmp/stderr"; then needs_admin "repos/$repo"; fi
    printf '%s\n' "REFUSE: cannot read repos/$repo: $(cat "$tmp/stderr")" >&2
    exit 1
fi

if [ "$mode" = apply ]; then
    # Capture the live values for the rollback before changing them. An absent
    # setting must not silently become the string "none", which the API rejects
    # for a boolean field.
    originals=$(python3 -I - "$settings" <<'PY'
import json
import sys

try:
    body = json.load(open(sys.argv[1], encoding="utf-8"))
except (OSError, json.JSONDecodeError) as error:
    print(f"cannot parse the repository settings: {error}", file=sys.stderr)
    sys.exit(2)
values = {}
for key in ("allow_merge_commit", "allow_squash_merge", "allow_rebase_merge"):
    value = body.get(key)
    if not isinstance(value, bool):
        print(f"merge setting {key} is {value!r}, not a boolean", file=sys.stderr)
        sys.exit(2)
    values[key] = value
print(" ".join(
    f"-F {key}={str(value).lower()}" for key, value in values.items()))
PY
) || exit 2

    if gh api -X PATCH "repos/$repo" \
        -F allow_merge_commit=true -F allow_squash_merge=false \
        -F allow_rebase_merge=false >"$tmp/out" 2>"$tmp/stderr"; then
        printf '%s\n' 'applied: merge settings (merge only)'
    else
        if grep -q 'HTTP 403' "$tmp/stderr"; then needs_admin "PATCH repos/$repo"; fi
        printf '%s\n' "REFUSE: cannot patch the merge settings: $(cat "$tmp/stderr")" >&2
        exit 1
    fi
fi

# ---- ruleset --------------------------------------------------------------

rulesets="$tmp/rulesets.json"
if gh api "repos/$repo/rulesets" >"$rulesets" 2>"$tmp/stderr"; then
    :
else
    if grep -q 'HTTP 403' "$tmp/stderr"; then needs_admin "repos/$repo/rulesets"; fi
    printf '%s\n' "REFUSE: cannot read the rulesets: $(cat "$tmp/stderr")" >&2
    exit 1
fi

ruleset_id=$(python3 -I - "$rulesets" "$policy" <<'PY'
import json
import sys

try:
    name = json.load(open(sys.argv[2], encoding="utf-8"))["name"]
    listed = json.load(open(sys.argv[1], encoding="utf-8"))
except (OSError, json.JSONDecodeError, KeyError) as error:
    print(f"cannot read the ruleset list or body: {error}", file=sys.stderr)
    sys.exit(2)
for entry in listed:
    if entry.get("name") == name:
        print(entry.get("id"))
        break
PY
) || exit 2

ruleset_drift() { # $1 live json -> one accumulated line on stdout
    python3 -I - "$policy" "$1" <<'PY'
import json
import sys

try:
    policy = json.load(open(sys.argv[1], encoding="utf-8"))
    live = json.load(open(sys.argv[2], encoding="utf-8"))
except (OSError, json.JSONDecodeError) as error:
    print(f"cannot parse the ruleset: {error}", file=sys.stderr)
    sys.exit(2)

problems = []


def project(want, have, path):
    if isinstance(want, dict):
        if not isinstance(have, dict):
            problems.append(f"{path}: checked-in object, live {type(have).__name__}")
            return
        for key, value in want.items():
            if key not in have:
                problems.append(f"{path}.{key}: missing live")
            else:
                project(value, have[key], f"{path}.{key}")
    elif isinstance(want, list):
        # GitHub omits an empty list (conditions.exclude, for one) from some
        # responses; an absent list is equivalent to the checked-in empty list.
        if have is None and want == []:
            return
        if not isinstance(have, list) or len(have) != len(want):
            problems.append(f"{path}: checked-in {want!r}, live {have!r}")
            return
        for index, (a, b) in enumerate(zip(want, have)):
            project(a, b, f"{path}[{index}]")
    elif want != have:
        problems.append(f"{path}: checked-in {want!r}, live {have!r}")


for key in ("name", "target", "enforcement"):
    if live.get(key) != policy.get(key):
        problems.append(
            f"{key}: checked-in {policy.get(key)!r}, live {live.get(key)!r}")
project(policy.get("conditions"), live.get("conditions"), "conditions")
project(policy.get("bypass_actors"), live.get("bypass_actors"), "bypass_actors")

live_rules = {rule.get("type"): rule for rule in live.get("rules") or []}
for rule in policy.get("rules") or []:
    kind = rule.get("type")
    if kind not in live_rules:
        problems.append(f"ruleset rule {kind}: missing live")
    else:
        project(rule, live_rules[kind], f"ruleset rule {kind}")

if live.get("current_user_can_bypass") != "pull_requests_only":
    problems.append(
        "current_user_can_bypass: live "
        f"{live.get('current_user_can_bypass')!r}, expected 'pull_requests_only'")

print("; ".join(problems))
PY
}

# ---- check mode -----------------------------------------------------------

if [ "$mode" = check ]; then
    settings_drift=$(python3 -I - "$settings" <<'PY'
import json
import sys

try:
    body = json.load(open(sys.argv[1], encoding="utf-8"))
except (OSError, json.JSONDecodeError) as error:
    print(f"cannot parse the repository settings: {error}", file=sys.stderr)
    sys.exit(2)
want = {"allow_merge_commit": True, "allow_squash_merge": False,
        "allow_rebase_merge": False}
for key, value in want.items():
    if body.get(key) is not value:
        print(f"merge settings {key}: checked-in {value!r}, live {body.get(key)!r}")
PY
) || exit 2

    drift=""
    if [ -n "$settings_drift" ]; then
        drift="$settings_drift"
    fi

    if [ -z "$ruleset_id" ]; then
        if [ -n "$drift" ]; then
            drift="$drift; "
        fi
        drift="${drift}ruleset $policy_name: absent"
    else
        live="$tmp/live.json"
        if gh api "repos/$repo/rulesets/$ruleset_id" >"$live" 2>"$tmp/stderr"; then
            found=$(ruleset_drift "$live") || exit 2
            if [ -n "$found" ]; then
                if [ -n "$drift" ]; then
                    drift="$drift; "
                fi
                drift="$drift$found"
            fi
        else
            if grep -q 'HTTP 403' "$tmp/stderr"; then
                needs_admin "repos/$repo/rulesets/$ruleset_id"
            fi
            printf '%s\n' "REFUSE: cannot read ruleset $ruleset_id: $(cat "$tmp/stderr")" >&2
            exit 1
        fi
    fi

    if gh api "repos/$repo/branches/main/protection" >"$tmp/protection.json" 2>"$tmp/stderr"; then
        if [ -n "$drift" ]; then
            drift="$drift; "
        fi
        drift="${drift}legacy classic protection is still present on main"
    else
        if grep -q 'HTTP 403' "$tmp/stderr"; then
            needs_admin "repos/$repo/branches/main/protection"
        fi
        if grep -q 'HTTP 404' "$tmp/stderr"; then
            :
        else
            printf '%s\n' "REFUSE: cannot read the legacy protection: $(cat "$tmp/stderr")" >&2
            exit 1
        fi
    fi

    if [ -n "$drift" ]; then
        printf '%s\n' "REFUSE: $drift" >&2
        exit 1
    fi
    printf '%s\n' "OK: main branch policy matches the checked-in ruleset"
    exit 0
fi

# ---- apply: write the ruleset --------------------------------------------

if [ -z "$ruleset_id" ]; then
    written="$tmp/written.json"
    if gh api -X POST "repos/$repo/rulesets" --input "$policy" \
        >"$written" 2>"$tmp/stderr"; then
        :
    else
        if grep -q 'HTTP 403' "$tmp/stderr"; then needs_admin "POST repos/$repo/rulesets"; fi
        printf '%s\n' "REFUSE: cannot create the ruleset: $(cat "$tmp/stderr")" >&2
        exit 1
    fi
    ruleset_id=$(python3 -I - "$written" <<'PY'
import json
import sys

try:
    print(json.load(open(sys.argv[1], encoding="utf-8"))["id"])
except (OSError, json.JSONDecodeError, KeyError) as error:
    print(f"cannot read the created ruleset id: {error}", file=sys.stderr)
    sys.exit(2)
PY
) || exit 2
    printf '%s\n' "applied: ruleset $policy_name (created, id $ruleset_id)"
else
    if gh api -X PUT "repos/$repo/rulesets/$ruleset_id" --input "$policy" \
        >"$tmp/written.json" 2>"$tmp/stderr"; then
        :
    else
        if grep -q 'HTTP 403' "$tmp/stderr"; then
            needs_admin "PUT repos/$repo/rulesets/$ruleset_id"
        fi
        printf '%s\n' "REFUSE: cannot update the ruleset: $(cat "$tmp/stderr")" >&2
        exit 1
    fi
    printf '%s\n' "applied: ruleset $policy_name (updated, id $ruleset_id)"
fi

# ---- apply: verify the live ruleset before touching protection -----------

live="$tmp/live.json"
if gh api "repos/$repo/rulesets/$ruleset_id" >"$live" 2>"$tmp/stderr"; then
    :
else
    if grep -q 'HTTP 403' "$tmp/stderr"; then
        needs_admin "repos/$repo/rulesets/$ruleset_id"
    fi
    printf '%s\n' "REFUSE: cannot read ruleset $ruleset_id: $(cat "$tmp/stderr")" >&2
    exit 1
fi
found=$(ruleset_drift "$live") || exit 2
if [ -n "$found" ]; then
    printf '%s\n' "REFUSE: the live ruleset does not match the checked-in body: $found" >&2
    exit 1
fi
printf '%s\n' 'verified: ruleset rules and current_user_can_bypass'

# ---- apply: project, save and verify the legacy protection ----------------

protection="$tmp/protection.json"
if gh api "repos/$repo/branches/main/protection" >"$protection" 2>"$tmp/stderr"; then
    :
else
    if grep -q 'HTTP 403' "$tmp/stderr"; then
        needs_admin "repos/$repo/branches/main/protection"
    fi
    if grep -q 'HTTP 404' "$tmp/stderr"; then
        printf '%s\n' 'legacy classic protection: absent'
        printf '%s\n' 'OK: main branch policy applied'
        exit 0
    fi
    printf '%s\n' "REFUSE: cannot read the legacy protection: $(cat "$tmp/stderr")" >&2
    exit 1
fi

stamp=$(date -u +%Y%m%dT%H%M%SZ)
save_dir="$root/.local/branch-policy"
mkdir -p "$save_dir"
saved="$save_dir/classic-protection-$stamp.json"
signature_file="$tmp/signatures"

if ! python3 -I - "$protection" "$saved" "$signature_file" <<'PY'
import json
import sys

source, target, signature_file = sys.argv[1], sys.argv[2], sys.argv[3]
try:
    body = json.load(open(source, encoding="utf-8"))
except (OSError, json.JSONDecodeError) as error:
    print(f"cannot parse the protection body: {error}", file=sys.stderr)
    sys.exit(2)
if not isinstance(body, dict):
    print("the protection body is not a JSON object", file=sys.stderr)
    sys.exit(2)

BOOLEANS = ("enforce_admins", "required_linear_history", "allow_force_pushes",
            "allow_deletions", "block_creations",
            "required_conversation_resolution", "lock_branch",
            "allow_fork_syncing")
KNOWN = set(BOOLEANS) | {"url", "required_status_checks",
                         "required_pull_request_reviews", "restrictions",
                         "required_signatures"}
problems = []
for key in body:
    if key not in KNOWN:
        problems.append(
            f"unknown protection field {key!r}; the PUT cannot express it")

projected = {}
for key in BOOLEANS:
    if key not in body:
        problems.append(f"protection is missing {key!r}")
        continue
    value = body[key]
    enabled = value.get("enabled") if isinstance(value, dict) else value
    if not isinstance(enabled, bool):
        problems.append(f"{key} is not a boolean")
        continue
    projected[key] = enabled

rsc = body.get("required_status_checks")
if rsc is None:
    projected["required_status_checks"] = None
elif isinstance(rsc, dict):
    check = {}
    for field in ("strict", "contexts", "checks"):
        if field not in rsc:
            problems.append(f"required_status_checks is missing {field!r}")
        else:
            check[field] = rsc[field]
    if "strict" in check and not isinstance(check["strict"], bool):
        problems.append("required_status_checks.strict is not a boolean")
    if "contexts" in check and not isinstance(check["contexts"], list):
        problems.append("required_status_checks.contexts is not a list")
    if "checks" in check and not isinstance(check["checks"], list):
        problems.append("required_status_checks.checks is not a list")
    projected["required_status_checks"] = check
else:
    problems.append("required_status_checks is not an object")

reviews = body.get("required_pull_request_reviews")
if reviews:
    if not isinstance(reviews, dict):
        problems.append("required_pull_request_reviews is not an object")
    else:
        out = {}
        for field in ("dismiss_stale_reviews", "require_code_owner_reviews",
                      "required_approving_review_count",
                      "require_last_push_approval"):
            if field in reviews:
                out[field] = reviews[field]
        dismissal = reviews.get("dismissal_restrictions") or {}
        converted = {}
        for kind, identity in (("users", "login"), ("teams", "slug"),
                               ("apps", "slug")):
            entries = dismissal.get(kind) or []
            values = []
            for entry in entries:
                if not isinstance(entry, dict) or not entry.get(identity):
                    problems.append(
                        f"dismissal_restrictions {kind} entry has no {identity}")
                    continue
                # The PUT expects logins/slugs as strings; the GET returns
                # objects ({login}, {slug}), so flatten each one.
                values.append(entry[identity])
            converted[kind] = values
        out["dismissal_restrictions"] = converted
        allowances = reviews.get("bypass_pull_request_allowances") or {}
        for kind in ("users", "teams", "apps"):
            if allowances.get(kind):
                problems.append(
                    f"bypass_pull_request_allowances {kind} is non-empty; "
                    "refusing to convert it")
        out["bypass_pull_request_allowances"] = {
            "users": [], "teams": [], "apps": []}
        projected["required_pull_request_reviews"] = out

restrictions = body.get("restrictions")
if restrictions:
    if not isinstance(restrictions, dict):
        problems.append("restrictions is not an object")
    else:
        converted = {}
        for kind, identity in (("users", "login"), ("teams", "slug"),
                               ("apps", "slug")):
            entries = restrictions.get(kind) or []
            values = []
            for entry in entries:
                if not isinstance(entry, dict) or not entry.get(identity):
                    problems.append(
                        f"restrictions {kind} entry has no {identity}")
                    continue
                # The PUT expects logins/slugs as strings; the GET returns
                # objects ({login}, {slug}), so flatten each one.
                values.append(entry[identity])
            converted[kind] = values
        projected["restrictions"] = converted

signatures = body.get("required_signatures")
enabled = bool(isinstance(signatures, dict) and signatures.get("enabled"))
with open(signature_file, "w", encoding="utf-8") as handle:
    handle.write("true\n" if enabled else "false\n")

if problems:
    for problem in problems:
        print(problem, file=sys.stderr)
    sys.exit(1)

with open(target, "w", encoding="utf-8") as handle:
    json.dump(projected, handle, indent=2, sort_keys=True)
    handle.write("\n")
PY
then
    printf '%s\n' 'REFUSE: the legacy protection body could not be projected to a PUT body; leaving it in place.' >&2
    exit 1
fi

if ! python3 -I - "$saved" <<'PY'
import json
import sys

try:
    body = json.load(open(sys.argv[1], encoding="utf-8"))
except (OSError, json.JSONDecodeError) as error:
    print(f"cannot parse the saved protection body: {error}", file=sys.stderr)
    sys.exit(1)

BOOLEANS = ("enforce_admins", "required_linear_history", "allow_force_pushes",
            "allow_deletions", "block_creations",
            "required_conversation_resolution", "lock_branch",
            "allow_fork_syncing")
allowed = set(BOOLEANS) | {"required_status_checks",
                           "required_pull_request_reviews", "restrictions"}
problems = []
extra = set(body) - allowed
if extra:
    problems.append(f"unexpected saved keys: {sorted(extra)}")
for key in BOOLEANS:
    if key not in body or not isinstance(body[key], bool):
        problems.append(f"{key} is not a JSON boolean")
rsc = body.get("required_status_checks")
if rsc is not None:
    if not isinstance(rsc, dict):
        problems.append("required_status_checks is not an object")
    else:
        if set(rsc) - {"strict", "contexts", "checks"}:
            problems.append("required_status_checks has extra keys")
        if not isinstance(rsc.get("strict"), bool):
            problems.append("required_status_checks.strict is not a boolean")
        if not isinstance(rsc.get("contexts"), list):
            problems.append("required_status_checks.contexts is not a list")
        if not isinstance(rsc.get("checks"), list):
            problems.append("required_status_checks.checks is not a list")


def string_lists(value, label):
    """The PUT takes logins/slugs as strings, never GET-shaped objects."""
    if value is None:
        return
    if not isinstance(value, dict):
        problems.append(f"{label} is not an object")
        return
    for kind in ("users", "teams", "apps"):
        entries = value.get(kind)
        if not isinstance(entries, list):
            problems.append(f"{label}.{kind} is not a list")
            continue
        for entry in entries:
            if not isinstance(entry, str):
                problems.append(f"{label}.{kind} entry is not a string")


reviews = body.get("required_pull_request_reviews")
if reviews is not None:
    if not isinstance(reviews, dict):
        problems.append("required_pull_request_reviews is not an object")
    else:
        for field in ("dismiss_stale_reviews", "require_code_owner_reviews",
                      "require_last_push_approval"):
            if field in reviews and not isinstance(reviews[field], bool):
                problems.append(
                    f"required_pull_request_reviews.{field} is not a boolean")
        count = reviews.get("required_approving_review_count")
        if count is not None and (
                not isinstance(count, int) or isinstance(count, bool)):
            problems.append(
                "required_pull_request_reviews.required_approving_review_count "
                "is not an integer")
        string_lists(reviews.get("dismissal_restrictions"),
                     "dismissal_restrictions")
        string_lists(reviews.get("bypass_pull_request_allowances"),
                     "bypass_pull_request_allowances")
string_lists(body.get("restrictions"), "restrictions")


def keys_of(value):
    if isinstance(value, dict):
        for key, child in value.items():
            yield key
            yield from keys_of(child)
    elif isinstance(value, list):
        for child in value:
            yield from keys_of(child)


if "url" in set(keys_of(body)):
    problems.append("the saved body contains a url key")
if "required_signatures" in body:
    problems.append("the saved body contains required_signatures")

if problems:
    for problem in problems:
        print(problem, file=sys.stderr)
    sys.exit(1)
PY
then
    printf '%s\n' 'REFUSE: the saved protection body failed verification; leaving the protection in place.' >&2
    exit 1
fi

rollback="$save_dir/rollback-$stamp.sh"
{
    printf '%s\n' '#!/bin/sh' 'set -eu' \
        '# Roll back the main branch policy applied by tools/apply-branch-policy.sh.' \
        '# Restore classic protection first: the ruleset is stricter, so the two' \
        '# can overlap, and a failed restore must never leave main unprotected.'
    printf 'gh api -X PUT "repos/%s/branches/main/protection" --input "%s"\n' \
        "$repo" "$saved"
    if [ "$(cat "$signature_file")" = true ]; then
        printf 'gh api -X POST "repos/%s/branches/main/protection/required_signatures"\n' \
            "$repo"
    fi
    printf 'gh api -X PATCH "repos/%s" %s\n' "$repo" "$originals"
    # The ruleset may already be gone: a 404 means a previous run finished the
    # delete, so only any other failure is fatal. This makes the rollback
    # re-runnable after a partial failure.
    # The rollback script must contain a literal $out; do not expand it here.
    # shellcheck disable=SC2016
    printf '%s\n' \
        '# A 404 here means the ruleset is already gone; re-running is safe.' \
        'if ! out=$(gh api -X DELETE "repos/'"$repo"'/rulesets/'"$ruleset_id"'" 2>&1); then' \
        '    case "$out" in' \
        '        *"HTTP 404"*) : ;;' \
        '        *) printf "%s\n" "$out" >&2; exit 1 ;;' \
        '    esac' \
        'fi'
} >"$rollback"

if ! sh -n "$rollback"; then
    printf '%s\n' 'REFUSE: the generated rollback script is not valid sh; leaving the protection in place.' >&2
    exit 1
fi

printf '%s\n' 'rollback: verified'
printf '%s\n' "saved: $saved"
printf '%s\n' 'rollback commands:'
while IFS= read -r line; do
    printf '  %s\n' "$line"
done <"$rollback"

if gh api -X DELETE "repos/$repo/branches/main/protection" \
    >"$tmp/out" 2>"$tmp/stderr"; then
    printf '%s\n' 'removed: legacy classic protection on main'
else
    if grep -q 'HTTP 404' "$tmp/stderr"; then
        printf '%s\n' 'removed: legacy classic protection (already absent)'
    elif grep -q 'HTTP 403' "$tmp/stderr"; then
        needs_admin "DELETE repos/$repo/branches/main/protection"
    else
        printf '%s\n' "REFUSE: cannot delete the legacy protection: $(cat "$tmp/stderr")" >&2
        exit 1
    fi
fi
printf '%s\n' 'OK: main branch policy applied'
