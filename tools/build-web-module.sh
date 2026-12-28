#!/bin/sh
# Build the web module libfuturo-astrocade.mjs and .wasm from public pins:
# LibFuturo's header and browser bridge at the pinned commit, the pinned chips
# z80.h and the pinned Emscripten image. Also writes the generated tone fixture.
#
#   sh tools/build-web-module.sh [OUTPUT_DIR]     default build/web
#
# Needs Docker, git, curl, tar, a C compiler and Python 3. No firmware or game
# files are read.
#
# The container has no network and no view of the host: the sources are streamed
# in and the two module files are streamed out. Bind mounts are avoided because
# Docker Desktop keeps a stale handle to a directory that was deleted and then
# created again, which fails the next build into the same place.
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
repository=$(pin BALLERCADE_WEB_LIBFUTURO_REPOSITORY)
commit=$(pin BALLERCADE_WEB_LIBFUTURO_COMMIT)
header_sha256=$(pin BALLERCADE_WEB_LIBFUTURO_HEADER_SHA256)
image=$(pin BALLERCADE_WEB_EMSDK_IMAGE)
platform=$(pin BALLERCADE_WEB_PLATFORM)
version=$(pin BALLERCADE_WEB_VERSION)
build_id=$(pin BALLERCADE_WEB_BUILD_ID)
profile=$(identifier WEB_PROFILE_ID)
configuration=$(identifier WEB_CONFIGURATION_ID)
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

mkdir -p "$out"
out=$(CDPATH='' cd -- "$out" && pwd -P)
# The entries removed below must never be the checkout's own directories.
case "$root/" in
    "${out%/}/"*) fail 'the output directory must not be the source tree or contain it' ;;
esac
# These entries are ours; start clean so a stale file cannot enter the module.
rm -rf "$out/source/libfuturo" "$out/source/chips" "$out/build" "$out/fixtures"
rm -f "$out/$module.mjs" "$out/$module.wasm"
mkdir -p "$out/source/libfuturo" "$out/source/chips" "$out/build"

libfuturo="$out/source/libfuturo"
git init -q "$libfuturo"
GIT_TERMINAL_PROMPT=0 git -C "$libfuturo" fetch -q --depth 1 "$repository" "$commit"
git -C "$libfuturo" -c advice.detachedHead=false checkout -q FETCH_HEAD
[ "$(git -C "$libfuturo" rev-parse HEAD)" = "$commit" ] || fail 'the fetched LibFuturo commit is not the pin'
verify_sha256 "$libfuturo/include/libfuturo/libfuturo.h" "$header_sha256" 'libfuturo.h'

curl --fail --silent --show-error --location --proto '=https' \
    --output "$out/source/chips/z80.h" "$z80_url"
verify_sha256 "$out/source/chips/z80.h" "$z80_sha256" 'z80.h'

# Remove only the container this run created.
container="ballercade-web-module-$$"
client=''
cleanup() {
    if [ -n "$client" ]; then kill -KILL "$client" 2>/dev/null || true; fi
    docker rm -f "$container" >/dev/null 2>&1 || true
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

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
tar -cf - -C /tmp/out "$MODULE.mjs" "$MODULE.wasm" >&3
'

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
tar -xf "$out/build/outputs.tar" -C "$out" "$module.mjs" "$module.wasm"
for artifact in "$module.mjs" "$module.wasm"; do
    [ -s "$out/$artifact" ] || fail "the build did not write $artifact"
done

# The tone fixture is generated test material: a boot program and a cartridge.
cc -std=c17 "$root/tests/generate_fixture.c" -o "$out/build/generate_fixture"
"$out/build/generate_fixture" "$out/build/boot.bin" "$out/build/tone-cart.bin"
python3 -I "$root/tools/pack-web-content.py" --firmware "$out/build/boot.bin" \
    --cart "$out/build/tone-cart.bin" --output "$out/fixtures/tone.bcpk"

printf 'Built %s\n' "$out/$module.mjs"
