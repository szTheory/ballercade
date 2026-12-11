#!/bin/sh
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 [--sanitizers]" \
        "Build and run Ballercade's complete public host gates in a temporary directory." >&2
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
tmp_root=$(mktemp -d "${TMPDIR:-/tmp}/ballercade-public.XXXXXX")
cleanup() { rm -rf "$tmp_root"; }
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
build_dir="$tmp_root/build"
parallelism=${CMAKE_BUILD_PARALLEL_LEVEL:-2}

printf 'Public gate: source=%s sanitizers=%s\n' "$root" "$sanitizers"
cmake -S . -B "$build_dir" \
    -DBALLERCADE_LIBRETRO=ON \
    -DBALLERCADE_LIBFUTURO_FIT=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"
cmake --build "$build_dir" --parallel "$parallelism" --target \
    ballercade_native_gate ballercade_libretro_gate ballercade_libfuturo_gate
ctest --test-dir "$build_dir" --output-on-failure --stop-on-failure \
    --no-tests=error -L '^ballercade$'
if [ "$sanitizers" = ON ]; then
    sh tools/check-magic-mutation.sh --sanitizers
else
    sh tools/check-magic-mutation.sh
fi

if [ "$sanitizers" = ON ]; then
    printf '%s\n' \
        'Public sanitizer gate passed: native, Libretro, pinned LibFuturo control/reference, and Magic oracle mutation.'
else
    printf '%s\n' \
        'Public gate passed: native, Libretro, pinned LibFuturo control/reference, and Magic oracle mutation.'
fi
