#!/bin/sh
# Prepare a Deck acceptance from an immutable candidate run.
#
# Downloads the exact artifact the acceptance is taken on, proves it matches the
# run's recorded digest and source commit, and prints the evidence-record fields
# to paste into docs/release-evidence-v1.5.md. Read-only against GitHub.
#
# Usage: tools/prepare-deck-candidate.sh --run <run-id> [--tag v1.5] [--out DIR]
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 --run <run-id> [--tag v1.5] [--out DIR]" \
        "Downloads the candidate artifact for a Deck candidate run and prints" \
        "the acceptance-record fields." >&2
    exit 2
}

run_id=""
tag="v1.5"
out_dir="."
while [ "$#" -gt 0 ]; do
    case "$1" in
        --run) run_id=${2:-}; shift 2 ;;
        --tag) tag=${2:-}; shift 2 ;;
        --out) out_dir=${2:-}; shift 2 ;;
        -h|--help) usage ;;
        *) usage ;;
    esac
done
case "$run_id" in
    ''|*[!0-9]*) usage ;;
esac

command -v gh >/dev/null 2>&1 || {
    printf '%s\n' "gh is required." >&2
    exit 1
}
command -v unzip >/dev/null 2>&1 || {
    printf '%s\n' "unzip is required." >&2
    exit 1
}

repo=$(gh repo view --json nameWithOwner -q .nameWithOwner)
mkdir -p "$out_dir"
package="$out_dir/ballercade-$tag-linux-x86_64.zip"

json() { python3 -I -c "$1"; }

run_json=$(gh api "repos/$repo/actions/runs/$run_id")
head_sha=$(printf '%s' "$run_json" | json 'import json,sys; print(json.load(sys.stdin)["head_sha"])')
artifacts=$(gh api "repos/$repo/actions/runs/$run_id/artifacts")
count=$(printf '%s' "$artifacts" | json 'import json,sys; print(len(json.load(sys.stdin)["artifacts"]))')
[ "$count" = 1 ] || {
    printf '%s\n' "Expected one artifact on run $run_id, found $count." >&2
    exit 1
}
artifact_id=$(printf '%s' "$artifacts" | json 'import json,sys; print(json.load(sys.stdin)["artifacts"][0]["id"])')
artifact_name=$(printf '%s' "$artifacts" | json 'import json,sys; print(json.load(sys.stdin)["artifacts"][0]["name"])')
artifact_digest=$(printf '%s' "$artifacts" | json 'import json,sys; print(json.load(sys.stdin)["artifacts"][0]["digest"])')
archive_sha=${artifact_digest#sha256:}

gh api "repos/$repo/actions/artifacts/$artifact_id/zip" > "$package"
actual_sha=$(shasum -a 256 "$package" | awk '{print $1}')
[ "$actual_sha" = "$archive_sha" ] || {
    printf '%s\n' "Archive digest mismatch: recorded $archive_sha, downloaded $actual_sha." >&2
    exit 1
}

# Extract to files and check unzip's status: a pipeline would turn an unzip
# failure into the hash of empty input.
manifest="$out_dir/candidate-manifest.json"
unzip -p "$package" candidate-manifest.json > "$manifest" || {
    printf '%s\n' "Cannot read candidate-manifest.json from $package." >&2
    exit 1
}
built=$(json 'import json,sys; print(json.load(sys.stdin)["source_sha"])' < "$manifest")
[ "$built" = "$head_sha" ] || {
    printf '%s\n' "Manifest source_sha $built does not match the run head $head_sha." >&2
    exit 1
}
rm -f "$manifest"

core_file="$out_dir/ballercade_libretro.so"
unzip -p "$package" core/ballercade_libretro.so > "$core_file" || {
    printf '%s\n' "Cannot read core/ballercade_libretro.so from $package." >&2
    exit 1
}
core_sha=$(shasum -a 256 "$core_file" | awk '{print $1}')
rm -f "$core_file"

# The same verifier the release runs; refuse before printing fields if the
# archive is not internally consistent.
script_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
python3 -I "$script_dir/verify-deck-candidate.py" "$package" \
    --archive-sha "$archive_sha" --core-sha "$core_sha" >/dev/null || {
    printf '%s\n' "The candidate archive failed verification." >&2
    exit 1
}

printf '%s\n' "Candidate run $run_id ($artifact_name)"
printf '%s\n' "Archive: $package"
printf '%s\n' ""
printf '%s\n' "Acceptance-record fields:"
printf 'candidate_source_sha: %s\n' "$head_sha"
printf 'candidate_archive_sha256: %s\n' "$archive_sha"
printf 'candidate_core_sha256: %s\n' "$core_sha"
printf 'candidate_run_id: %s\n' "$run_id"
printf 'candidate_artifact_id: %s\n' "$artifact_id"
