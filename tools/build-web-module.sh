#!/bin/sh
# Build the web module libfuturo-astrocade.mjs and .wasm from public pins:
# LibFuturo's header and browser bridge at the pinned commit, the pinned chips
# z80.h and the pinned Emscripten image. The output folder also gets licence
# notices, core.json, build-info.txt and generated test fixtures. Check it with
# tools/check-web-module.mjs.
#
#   sh tools/build-web-module.sh [OUTPUT_DIR]     default build/web
#
# The script replaces entries in OUTPUT_DIR, so the directory must be empty or
# carry the .web-module-output mark of an earlier run. Inside this checkout it
# must be under build/, and it is never inside LIBFUTURO_SOURCE.
#
# Needs Docker, git, curl, tar, a C compiler and Python 3. No firmware or game
# files are read.
#
# LIBFUTURO_SOURCE=DIR compiles against a local LibFuturo checkout instead of
# the pin, so LibFuturo can try its current bridge. The checkout is only read,
# and build-info.txt marks the output as not the pinned build.
#
# The container has no network and no view of the host: the sources are streamed
# in and the results are streamed out. Bind mounts are avoided because Docker
# Desktop keeps a stale handle to a directory that was deleted and then created
# again, which fails the next build into the same place.
set -eu

fail() {
    printf 'build-web-module: %s\n' "$*" >&2
    exit 1
}

[ "$#" -le 1 ] || { printf 'Usage: %s [OUTPUT_DIR]\n' "$0" >&2; exit 2; }
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
out=${1:-"$root/build/web"}
pins="$root/cmake/WebModulePins.cmake"
adapter="$root/src/host/libfuturo_web.c"
module=libfuturo-astrocade

# Each value is read from the one file that defines it.
pin() {
    value=$(sed -n "s/^set($1 \"\(.*\)\")\$/\1/p" "$pins")
    [ -n "$value" ] || fail "$1 is not set in cmake/WebModulePins.cmake"
    printf '%s' "$value"
}
identifier() {
    value=$(sed -n "s/^#define $1 \"\(.*\)\"\$/\1/p" "$adapter")
    [ -n "$value" ] || fail "$1 is not defined in the web adapter"
    printf '%s' "$value"
}
number() {
    value=$(sed -n "s/^#define $1 \([0-9][0-9]*\)U\$/\1/p" "$adapter")
    [ -n "$value" ] || fail "$1 is not defined in the web adapter"
    printf '%s' "$value"
}
repository=$(pin BALLERCADE_WEB_LIBFUTURO_REPOSITORY)
commit=$(pin BALLERCADE_WEB_LIBFUTURO_COMMIT)
header_sha256=$(pin BALLERCADE_WEB_LIBFUTURO_HEADER_SHA256)
image=$(pin BALLERCADE_WEB_EMSDK_IMAGE)
platform=$(pin BALLERCADE_WEB_PLATFORM)
version=$(pin BALLERCADE_WEB_VERSION)
build_id=$(pin BALLERCADE_WEB_BUILD_ID)
core=$(identifier WEB_CORE_ID)
profile=$(identifier WEB_PROFILE_ID)
configuration=$(identifier WEB_CONFIGURATION_ID)
api_revision=$(number WEB_API_REVISION)
behavior_revision=$(number WEB_BEHAVIOR_REVISION)
z80_sha256=$(sed -n 's/^set(BALLERCADE_Z80_SHA256 "\([0-9a-f]*\)")$/\1/p' "$root/CMakeLists.txt")
z80_url=$(sed -n 's/^ *"-DURL=\(https:\/\/raw\.githubusercontent\.com\/floooh\/chips\/[^"]*\/z80\.h\)"$/\1/p' "$root/CMakeLists.txt")
[ -n "$z80_sha256" ] && [ -n "$z80_url" ] || fail 'the z80.h pin was not found in CMakeLists.txt'

sha256_of() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | cut -d ' ' -f 1
    else
        shasum -a 256 "$1" | cut -d ' ' -f 1
    fi
}
verify_sha256() {
    [ "$(sha256_of "$1")" = "$2" ] || fail "$3 does not match its pinned SHA-256"
}

docker info >/dev/null 2>&1 || fail 'Docker must be running for the pinned Emscripten build'

origin=''
if [ -n "${LIBFUTURO_SOURCE:-}" ]; then
    origin=$(CDPATH='' cd -- "$LIBFUTURO_SOURCE" 2>/dev/null && pwd -P) ||
        fail 'LIBFUTURO_SOURCE is not a directory'
    [ "$(git -C "$origin" rev-parse --show-toplevel 2>/dev/null)" = "$origin" ] ||
        fail 'LIBFUTURO_SOURCE must be the root of a LibFuturo git checkout'
fi

# Resolve the output directory without creating it: a refused run writes
# nothing. ".." is refused below a missing directory, because mkdir would walk
# it to a place the checks had not looked at.
existing=$out
missing=''
while [ ! -d "$existing" ]; do
    name=$(basename -- "$existing")
    [ "$name" != .. ] || fail 'the output path must not use .. below a missing directory'
    missing="/$name$missing"
    existing=$(dirname -- "$existing")
done
existing=$(CDPATH='' cd -P -- "$existing" && pwd -P)
out="${existing%/}$missing"

# Print the name of the entry of directory $2 that is or holds $1, and fail when
# $1 is not below $2. Directories are compared by identity, not by spelling, so
# a case-insensitive disk cannot slip a path past these checks.
entry_below() {
    at=$1
    while [ "$at" != / ]; do
        up=$(dirname -- "$at")
        if [ "$up" -ef "$2" ]; then
            basename -- "$at"
            return 0
        fi
        at=$up
    done
    return 1
}
# The entries removed below must never be the checkout's own directories.
if [ "$out" -ef "$root" ] || entry_below "$root" "$out" >/dev/null; then
    fail 'the output directory must not be the source tree or contain it'
fi
if entry=$(entry_below "$out" "$root"); then
    [ "$entry" = build ] || fail 'inside the source tree the output directory must be under build/'
fi
# A local LibFuturo checkout is only read.
if [ -n "$origin" ]; then
    if [ "$out" -ef "$origin" ] || entry_below "$out" "$origin" >/dev/null; then
        fail 'the output directory must not be inside LIBFUTURO_SOURCE'
    fi
    if entry_below "$origin" "$out" >/dev/null; then
        fail 'LIBFUTURO_SOURCE must not be inside the output directory'
    fi
fi

mkdir -p "$out"
marker="$out/.web-module-output"
entries=$(ls -A "$out") || fail 'cannot list the output directory'
[ -z "$entries" ] || [ -f "$marker" ] ||
    fail 'the output directory is not empty and this script did not create it: remove it or name another'
: >"$marker"

# Remove only the container this run created. Tar headers carry the local user's
# name, so no archive stays behind however the run ends.
container="ballercade-web-module-$$"
client=''
cleanup() {
    if [ -n "$client" ]; then kill -KILL "$client" 2>/dev/null || true; fi
    docker rm -f "$container" >/dev/null 2>&1 || true
    rm -f "$out/build/libfuturo-files" "$out/build/libfuturo.tar" \
        "$out/build/inputs.tar" "$out/build/outputs.tar"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

# These entries are ours; start clean so a stale file cannot enter the module.
rm -rf "$out/source/libfuturo" "$out/source/chips" "$out/build" "$out/fixtures" \
    "$out/licenses" "$out/expect"
rm -f "$out/$module.mjs" "$out/$module.wasm" "$out/core.json" "$out/build-info.txt"
mkdir -p "$out/source/libfuturo" "$out/source/chips" "$out/build"

libfuturo="$out/source/libfuturo"
if [ -z "$origin" ]; then
    git init -q "$libfuturo"
    GIT_TERMINAL_PROMPT=0 git -C "$libfuturo" fetch -q --depth 1 "$repository" "$commit"
    git -C "$libfuturo" -c advice.detachedHead=false checkout -q FETCH_HEAD
    [ "$(git -C "$libfuturo" rev-parse HEAD)" = "$commit" ] || fail 'the fetched LibFuturo commit is not the pin'
    verify_sha256 "$libfuturo/include/libfuturo/libfuturo.h" "$header_sha256" 'libfuturo.h'
    libfuturo_revision=$commit
    libfuturo_pinned=yes
else
    libfuturo_revision=$(git -C "$origin" rev-parse HEAD)
    # Without the lock, status does not rewrite the checkout's index.
    changes=$(GIT_OPTIONAL_LOCKS=0 git -C "$origin" status --porcelain)
    [ -z "$changes" ] || libfuturo_revision="$libfuturo_revision-dirty"
    libfuturo_pinned=no
    # The tracked files the build and the check use, as they are on disk.
    git -C "$origin" ls-files -z -- LICENSE package.json include examples/browser-player scripts \
        >"$out/build/libfuturo-files"
    COPYFILE_DISABLE=1 tar -C "$origin" --null -T "$out/build/libfuturo-files" \
        -cf "$out/build/libfuturo.tar"
    tar -xf "$out/build/libfuturo.tar" -C "$libfuturo"
fi
for needed in LICENSE include/libfuturo/libfuturo.h examples/browser-player/bridge.c \
    examples/browser-player/palette.h examples/browser-player/NOTICE-palette.md scripts/fp; do
    [ -s "$libfuturo/$needed" ] || fail "LibFuturo has no $needed"
done

curl --fail --silent --show-error --location --proto '=https' \
    --output "$out/source/chips/z80.h" "$z80_url"
verify_sha256 "$out/source/chips/z80.h" "$z80_sha256" 'z80.h'

# Runs inside the container. Standard output carries only the result archive.
build='
set -eu
exec 3>&1 1>&2
mkdir /tmp/in /tmp/objects /tmp/out
tar -xf - -C /tmp/in
cd /tmp/objects
ballercade_flags="-O3 -std=c17 -Wall -Wextra -Werror -I/tmp/in/include
    -I/tmp/in/src/host -I/tmp/in/src/machine -I/tmp/in/libfuturo/include
    -isystem /tmp/in/chips"
emcc $ballercade_flags -c /tmp/in/src/machine/machine.c -o machine.o
emcc $ballercade_flags "-DLF_BUILD_ID=\"$BUILD_ID\"" \
    -c /tmp/in/src/host/libfuturo_web.c -o adapter.o
emcc -O3 -std=c17 -I/tmp/in/libfuturo/include \
    "-DLFWEB_PROFILE_ID=\"$PROFILE\"" "-DLFWEB_CONFIGURATION_ID=\"$CONFIGURATION\"" \
    "-DLFWEB_CORE_VERSION=\"$VERSION\"" "-DLF_BUILD_ID=\"$BUILD_ID\"" \
    -c /tmp/in/libfuturo/examples/browser-player/bridge.c -o bridge.o
emcc -O3 bridge.o adapter.o machine.o \
    -sENVIRONMENT=web,node -sMODULARIZE=1 -sEXPORT_ES6=1 \
    -sEXPORT_NAME=createLibFuturoBallercade \
    -sEXPORTED_FUNCTIONS=_main,_malloc,_free \
    -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,UTF8ToString,stringToUTF8,lengthBytesUTF8 \
    -sALLOW_MEMORY_GROWTH=1 -sEXIT_RUNTIME=0 -sSTACK_SIZE=262144 \
    -sERROR_ON_UNDEFINED_SYMBOLS=1 \
    -o "/tmp/out/$MODULE.mjs"
emscripten=/emsdk/upstream/emscripten
mkdir -p /tmp/out/licenses/emscripten /tmp/out/licenses/musl /tmp/out/licenses/compiler-rt
cp "$emscripten/LICENSE" "$emscripten/AUTHORS" /tmp/out/licenses/emscripten/
cp "$emscripten/system/lib/libc/musl/COPYRIGHT" /tmp/out/licenses/musl/
cp "$emscripten/system/lib/compiler-rt/LICENSE.TXT" \
    "$emscripten/system/lib/compiler-rt/CREDITS.TXT" /tmp/out/licenses/compiler-rt/
tar -cf - -C /tmp/out "$MODULE.mjs" "$MODULE.wasm" licenses >&3
'

revision=$(git -C "$root" rev-parse HEAD)
changes=$(GIT_OPTIONAL_LOCKS=0 git -C "$root" status --porcelain)
[ -z "$changes" ] || revision="$revision-dirty"

# macOS tar would otherwise add metadata entries the container does not need.
COPYFILE_DISABLE=1 tar --no-xattrs -cf "$out/build/inputs.tar" --exclude=.git \
    -C "$root" include src/machine src/host -C "$out/source" libfuturo chips

# The build runs in the background so a signal is not held back until it ends.
docker run --rm -i --init --network none --platform "$platform" --name "$container" \
    -e "PROFILE=$profile" -e "CONFIGURATION=$configuration" \
    -e "VERSION=$version" -e "BUILD_ID=$build_id" -e "MODULE=$module" \
    "$image" sh -c "$build" <"$out/build/inputs.tar" >"$out/build/outputs.tar" &
client=$!
wait "$client"
client=''
tar -xf "$out/build/outputs.tar" -C "$out" "$module.mjs" "$module.wasm" licenses

mkdir -p "$out/licenses/ballercade" "$out/licenses/libfuturo"
cp "$root/LICENSE" "$root/THIRD-PARTY-NOTICES.md" "$out/licenses/ballercade/"
cp "$libfuturo/LICENSE" "$libfuturo/examples/browser-player/NOTICE-palette.md" \
    "$out/licenses/libfuturo/"

# The fixtures are generated test material: one boot program and five cartridges.
for generator in fixture graphics_cart web_witness_cart; do
    cc -std=c17 "$root/tests/generate_$generator.c" -o "$out/build/generate_$generator"
done
"$out/build/generate_fixture" "$out/build/boot.bin" "$out/build/tone.bin"
"$out/build/generate_graphics_cart" "$out/build/graphics.bin"
"$out/build/generate_web_witness_cart" 2048 "$out/build/witness-2k.bin"
"$out/build/generate_web_witness_cart" 4096 "$out/build/witness-4k.bin"
"$out/build/generate_web_witness_cart" 8192 "$out/build/witness-8k.bin"
for name in tone graphics witness-2k witness-4k witness-8k; do
    python3 -I "$root/tools/pack-web-content.py" --firmware "$out/build/boot.bin" \
        --cart "$out/build/$name.bin" --output "$out/fixtures/$name.bcpk"
done

printf '{"core":"%s","version":"%s","sourceRevision":"%s","apiRevision":%s,"abiRevision":1,"behaviorRevision":%s,"buildId":"%s","profiles":["%s"],"configurations":["%s"]}\n' \
    "$core" "$version" "$revision" "$api_revision" "$behavior_revision" \
    "$build_id" "$profile" "$configuration" >"$out/core.json"
printf 'libfuturo_revision=%s\nlibfuturo_pinned=%s\nemsdk_image=%s\nplatform=%s\n' \
    "$libfuturo_revision" "$libfuturo_pinned" "$image" "$platform" >"$out/build-info.txt"

for output in "$module.mjs" "$module.wasm" core.json build-info.txt \
    licenses/ballercade/LICENSE licenses/ballercade/THIRD-PARTY-NOTICES.md \
    licenses/libfuturo/LICENSE licenses/libfuturo/NOTICE-palette.md \
    licenses/emscripten/LICENSE licenses/emscripten/AUTHORS licenses/musl/COPYRIGHT \
    licenses/compiler-rt/LICENSE.TXT licenses/compiler-rt/CREDITS.TXT \
    fixtures/tone.bcpk fixtures/graphics.bcpk fixtures/witness-2k.bcpk fixtures/witness-4k.bcpk \
    fixtures/witness-8k.bcpk; do
    [ -s "$out/$output" ] || fail "the build did not write $output"
done

printf 'Built %s\n' "$out"
[ "$libfuturo_pinned" = yes ] ||
    printf 'This is not the pinned build: LibFuturo came from LIBFUTURO_SOURCE at %s\n' "$libfuturo_revision"
for artifact in "$module.mjs" "$module.wasm"; do
    printf 'SHA-256 %s  %s\n' "$(sha256_of "$out/$artifact")" "$artifact"
done
