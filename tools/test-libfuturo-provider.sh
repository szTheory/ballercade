#!/bin/sh
set -eu

usage() {
    printf '%s\n' \
        "Usage: $0 [--sanitizers]" \
        "Build the pinned provider; verify its source route and normal relocated SDK." \
        "Set BALLERCADE_PROVIDER_SDK_DIR with the evidence directory to export a Linux x86_64 Release SDK." \
        "Set BALLERCADE_PROVIDER_EVIDENCE_DIR to a new directory to keep the verified report and receipt." >&2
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

if [ -n "${BALLERCADE_PROVIDER_SDK_DIR:-}" ] && [ "$sanitizers" = ON ]; then
    printf '%s\n' 'ERROR: SDK export is unavailable with sanitizers' >&2
    exit 1
fi

root=$(git rev-parse --show-toplevel)
cd "$root"
if [ -n "${BALLERCADE_PROVIDER_SDK_DIR:-}" ]; then
    [ "$(uname -s)/$(uname -m)" = Linux/x86_64 ] || {
        printf '%s\n' 'ERROR: SDK export requires Linux/x86_64' >&2; exit 1;
    }
    git_status=$(git status --porcelain) || {
        printf '%s\n' 'ERROR: cannot verify Git state' >&2; exit 1;
    }
    [ -z "$git_status" ] || {
        printf '%s\n' 'ERROR: SDK export requires a clean Git worktree' >&2; exit 1;
    }
    [ -n "${BALLERCADE_PROVIDER_EVIDENCE_DIR:-}" ] || {
        printf '%s\n' 'ERROR: SDK export requires an evidence directory' >&2; exit 1;
    }
    for output in "$BALLERCADE_PROVIDER_EVIDENCE_DIR" "$BALLERCADE_PROVIDER_SDK_DIR"; do
        if [ -e "$output" ] || [ -L "$output" ] || [ ! -d "$(dirname "$output")" ]; then
            printf '%s\n' 'ERROR: SDK export requires fresh output paths with existing parents' >&2
            exit 1
        fi
    done
fi
tmp_parent=${TMPDIR:-/tmp}
tmp_root=$(mktemp -d "${tmp_parent%/}/ballercade-libfuturo.XXXXXX")
pending_evidence=
pending_sdk=
cleanup() {
    if [ -n "$pending_sdk" ]; then
        rm -f -- "$pending_sdk/libfuturo-sdk.tar.gz" "$pending_sdk/libfuturo-sdk.tar.gz.sha256"
        rmdir -- "$pending_sdk"
    fi
    if [ -n "$pending_evidence" ]; then
        rm -f -- "$pending_evidence/receipt.md" "$pending_evidence/qualification.report.gz" \
            "$pending_evidence/sdk-identity.json"
        rmdir -- "$pending_evidence"
    fi
    rm -rf "$tmp_root"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

build_dir="$tmp_root/producer build"
stage_prefix="$tmp_root/staged SDK with space"
moved_prefix="$tmp_root/moved SDK with space"
consumer_project="$tmp_root/consumer project"
consumer_build="$tmp_root/consumer build"
negative_build="$tmp_root/negative consumer build"
wrong_version_build="$tmp_root/wrong-version consumer build"
parallelism=${CMAKE_BUILD_PARALLEL_LEVEL:-2}
libfuturo_pin=3fa087b6faada31427d9fd0e1e80ccf378391a80
nesturbator_pin=2338608ab184f040620a30d17756f5e06a42d4e3
z80_sha=6ca70ffd91b1bdbaf00f7a41e7092b326145fd1c95dcdd7bb01183370de734f3

fail() {
    printf 'ERROR: %s\n' "$*" >&2
    exit 1
}

# Single source of truth for the provider package version: the CMake file the
# provider build and the consumer audit both consume.
expected_package_version=$(sed -n \
    's/^set(BALLERCADE_PROVIDER_PACKAGE_VERSION "\(.*\)")$/\1/p' \
    cmake/BallercadeProviderVersion.cmake)
[ -n "$expected_package_version" ] ||
    fail "could not read BALLERCADE_PROVIDER_PACKAGE_VERSION from cmake/BallercadeProviderVersion.cmake"
# The stock upstream version the pinned SDK installs; the overlay must replace it.
stock_package_version=0.4.0

sha256_file() {
    if command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print $1}'
    else
        shasum -a 256 "$1" | awk '{print $1}'
    fi
}

manifest_value() {
    local _manifest_file=$1
    local _manifest_key=$2
    sed -n "s/^${_manifest_key}=//p" "$_manifest_file" | sed -n '1p'
}

require_manifest_value() {
    local _manifest_file=$1
    local _manifest_key=$2
    local _expected=$3
    local _actual
    _actual=$(manifest_value "$_manifest_file" "$_manifest_key")
    [ "$_actual" = "$_expected" ] ||
        fail "the provider manifest ${_manifest_key} is '${_actual}', expected '${_expected}'"
}

compare_archive_members() {
    local _archive_source=$1
    local _archive_installed=$2
    local _member
    # Ignore archive symbol-table members (Darwin `__.SYMDEF*`, GNU `/`):
    # `ranlib` may rewrite the index even when every object member is
    # identical, so only object member order and bytes are compared.
    ar t "$_archive_source" | grep -v -e '^__\.SYMDEF' -e '^/$' \
        > "$tmp_root/source.members" || true
    ar t "$_archive_installed" | grep -v -e '^__\.SYMDEF' -e '^/$' \
        > "$tmp_root/installed.members" || true
    cmp "$tmp_root/source.members" "$tmp_root/installed.members" >/dev/null ||
        fail "source and installed archive object member order differs"
    [ -s "$tmp_root/source.members" ] ||
        fail "the LibFuturo archive has no object members"
    [ -z "$(LC_ALL=C sort "$tmp_root/source.members" | uniq -d)" ] ||
        fail "duplicate archive member names make the archive comparison ambiguous"
    while IFS= read -r _member; do
        ar p "$_archive_source" "$_member" > "$tmp_root/source.member"
        ar p "$_archive_installed" "$_member" > "$tmp_root/installed.member"
        cmp "$tmp_root/source.member" "$tmp_root/installed.member" >/dev/null ||
            fail "source and installed archive member bytes differ: $_member"
    done < "$tmp_root/source.members"
}

cache_value() {
    sed -n "s/^$1:[^=]*=//p" "$build_dir/CMakeCache.txt" | sed -n '1p'
}

write_manifest() {
    local prefix=$1
    local output=$2
    local file
    local relative
    find "$prefix" -type f -print | LC_ALL=C sort > "$tmp_root/manifest-paths"
    : > "$output"
    while IFS= read -r file; do
        relative=${file#"$prefix"/}
        printf '%s  %s\n' "$(sha256_file "$file")" "$relative" >> "$output"
    done < "$tmp_root/manifest-paths"
}

resolve_dir() {
    (cd "$1" 2>/dev/null && pwd -P)
}

printf 'LibFuturo provider qualification: sanitizers=%s\n' "$sanitizers"
cmake -S "$root" -B "$build_dir" \
    -DBUILD_TESTING=ON \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$stage_prefix" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DCMAKE_INSTALL_DATADIR=share \
    -DBALLERCADE_LIBFUTURO_PROVIDER=ON \
    -DBALLERCADE_SANITIZERS="$sanitizers"

if ! cmake --build "$build_dir" --verbose --parallel "$parallelism" \
    --target ballercade_libfuturo_provider_gate > "$tmp_root/source-build.log" 2>&1; then
    cat "$tmp_root/source-build.log" >&2
    fail "source provider build failed"
fi
provider_filter='^ballercade_libfuturo_'
ctest --test-dir "$build_dir" --output-on-failure --stop-on-failure \
    --no-tests=error -R "$provider_filter"

source_report="$build_dir/ballercade-libfuturo-source.report"
[ -s "$source_report" ] || fail "the source consumer did not write its report"
grep -Fx 'format=ballercade-libfuturo-source-v1' "$source_report" >/dev/null ||
    fail "the source report has an unexpected format"
grep -Fx "source_commit=$libfuturo_pin" "$source_report" >/dev/null ||
    fail "the source report does not identify the pinned SDK"
grep -Fx 'profile=ballercade-astrocade-home-v1' "$source_report" >/dev/null ||
    fail "the source report is missing the Ballercade profile"
grep -Fx 'configuration=ballercade-home-default' "$source_report" >/dev/null ||
    fail "the source report is missing the effective configuration"
grep -Fx 'api_revision=1' "$source_report" >/dev/null ||
    fail "the source report is missing API revision 1"
report_api=$(sed -n 's/^api_revision=//p' "$source_report")
report_behavior=$(sed -n 's/^behavior_revision=//p' "$source_report")
grep -Fx 'behavior_revision=5' "$source_report" >/dev/null ||
    fail "the source report is missing behavior revision 5"
grep '^canonical_trace_bytes=[1-9][0-9]*$' "$source_report" >/dev/null ||
    fail "the source report is missing its full canonical trace length"

for frame in 1 2 3; do
    grep -Fx "case.graphics.frame.$frame.literal_pixels=matched" "$source_report" >/dev/null ||
        fail "the canonical report is missing its literal graphics check for frame $frame"
done

libfuturo_source="$build_dir/_deps/ballercade_libfuturo_source-src"
[ -d "$libfuturo_source/.git" ] || [ -f "$libfuturo_source/.git" ] ||
    fail "the exact LibFuturo source checkout is absent"
sdk_revision=$(git -C "$libfuturo_source" rev-parse HEAD)
[ "$sdk_revision" = "$libfuturo_pin" ] || fail "the LibFuturo source pin changed"

nesturbator_source=
find "$build_dir/_deps" -name .git -print > "$tmp_root/git-markers"
while IFS= read -r git_marker; do
    candidate=${git_marker%/.git}
    origin=$(git -C "$candidate" remote get-url origin 2>/dev/null || true)
    if [ "$origin" = "https://github.com/szTheory/nesturbator.git" ]; then
        nesturbator_source=$candidate
        break
    fi
done < "$tmp_root/git-markers"
[ -n "$nesturbator_source" ] || fail "the pinned Nesturbator source checkout is absent"
nesturbator_revision=$(git -C "$nesturbator_source" rev-parse HEAD)
[ "$nesturbator_revision" = "$nesturbator_pin" ] || fail "the Nesturbator source pin changed"

source_archive="$build_dir/_deps/ballercade_libfuturo_source-build/liblibfuturo.a"
[ -f "$source_archive" ] || fail "the pinned LibFuturo target archive is missing"
source_archive_link=_deps/ballercade_libfuturo_source-build/liblibfuturo.a
grep -F -- "$source_archive_link" "$tmp_root/source-build.log" >/dev/null ||
    fail "the source consumer build did not link the identified LibFuturo archive"
source_archive_sha=$(sha256_file "$source_archive")
patch_sha=$(sha256_file cmake/LibfuturoBallercadeProvider.patch)
cp "$source_report" "$tmp_root/source.report"

mkdir -p "$consumer_project/tests"
cp tests/libfuturo_provider_consumer.c "$consumer_project/tests/"
cp tests/graphics_cart.h "$consumer_project/tests/"
cp tests/libfuturo-installed/CMakeLists.txt "$consumer_project/CMakeLists.txt"
cp tests/libfuturo-installed/check_installed_package.cmake "$consumer_project/"
cp "$build_dir/ballercade-boot.bin" "$consumer_project/boot.bin"
cp "$build_dir/ballercade-cart.bin" "$consumer_project/cart.bin"

cmake --install "$build_dir" --config Release --prefix "$stage_prefix"
# The configured prefix and the install prefix match above, so a relative
# install dir baked against the configure-time prefix would still pass. Install
# again into a different --prefix and prove the overlay and manifest follow it.
alternate_prefix="$tmp_root/alternate prefix"
cmake --install "$build_dir" --config Release --prefix "$alternate_prefix" >/dev/null
alternate_config_version="$alternate_prefix/lib/cmake/libfuturo/libfuturoConfigVersion.cmake"
[ -f "$alternate_config_version" ] ||
    fail "a --prefix install is missing the LibFuturo config version file"
grep -F "set(PACKAGE_VERSION \"$expected_package_version\")" "$alternate_config_version" >/dev/null ||
    fail "a --prefix install kept the upstream config version instead of the Ballercade overlay"
alternate_manifest="$alternate_prefix/share/libfuturo/provider-manifest.txt"
[ -f "$alternate_manifest" ] ||
    fail "a --prefix install did not write the provider manifest into that prefix"
alternate_archive="$alternate_prefix/lib/liblibfuturo.a"
[ -f "$alternate_archive" ] ||
    fail "a --prefix install is missing the LibFuturo archive"
require_manifest_value "$alternate_manifest" archive_sha256 \
    "$(sha256_file "$alternate_archive")"
rm -rf "$alternate_prefix"
[ -f "$stage_prefix/share/licenses/ballercade/THIRD-PARTY-NOTICES.md" ] ||
    fail "the provider SDK is missing Ballercade's Z80 notice"
grep -F 'chips Z80 header' \
    "$stage_prefix/share/licenses/ballercade/THIRD-PARTY-NOTICES.md" >/dev/null ||
    fail "the installed Ballercade notice does not cover the Z80 header"
[ -f "$stage_prefix/share/licenses/libfuturo/LICENSE" ] ||
    fail "the installed SDK is missing the upstream LibFuturo license"
[ -f "$stage_prefix/share/licenses/nesturbator/LICENSE" ] ||
    fail "the installed SDK is missing the upstream Nesturbator license"
[ -f "$stage_prefix/LICENSE" ] ||
    fail "the installed SDK is missing the prefix-root Nesturbator license"
[ -f "$stage_prefix/share/licenses/ballercade/LICENSE" ] ||
    fail "the installed SDK is missing Ballercade's license"

marker="$stage_prefix/share/libfuturo/ballercade-provider.marker"
[ -f "$marker" ] || fail "the installed SDK is missing the Ballercade provider marker"
grep -Fx "package_version=$expected_package_version" "$marker" >/dev/null ||
    fail "the provider marker does not advertise package version $expected_package_version"
grep -Fx 'provider=ballercade' "$marker" >/dev/null ||
    fail "the provider marker does not identify Ballercade"
marker_lines=$(grep -c '^[a-z_]*=' "$marker" || true)
[ "$marker_lines" -eq 2 ] ||
    fail "the provider marker must contain exactly two key=value lines"

provider_manifest="$stage_prefix/share/libfuturo/provider-manifest.txt"
[ -f "$provider_manifest" ] || fail "the installed SDK is missing the provider manifest"
manifest_keys=$(sed -n 's/^\([a-z0-9_]*\)=.*/\1/p' "$provider_manifest")
[ "$(printf '%s\n' "$manifest_keys" | wc -l | tr -d ' ')" -eq 11 ] ||
    fail "the provider manifest must contain exactly eleven key=value lines"
[ "$(printf '%s\n' "$manifest_keys" | LC_ALL=C sort -u | wc -l | tr -d ' ')" -eq 11 ] ||
    fail "the provider manifest has a duplicate key"
[ "$manifest_keys" = "$(printf '%s\n' "$manifest_keys" | LC_ALL=C sort)" ] ||
    fail "the provider manifest keys are not sorted"
require_manifest_value "$provider_manifest" package_version "$expected_package_version"
require_manifest_value "$provider_manifest" provider ballercade
require_manifest_value "$provider_manifest" libfuturo_commit "$libfuturo_pin"
require_manifest_value "$provider_manifest" patch_sha256 "$patch_sha"
require_manifest_value "$provider_manifest" profile_ids \
    'ballercade-astrocade-home-v1,ballercade-astrocade-home-v2'
require_manifest_value "$provider_manifest" behavior_revision_v1 "$report_behavior"
require_manifest_value "$provider_manifest" behavior_revision_v2 6
manifest_notices=$(manifest_value "$provider_manifest" notices)
[ -n "$manifest_notices" ] || fail "the provider manifest has no notices"
printf '%s\n' "$manifest_notices" | tr ',' '\n' > "$tmp_root/manifest-notices"
while IFS= read -r notice; do
    [ -n "$notice" ] || fail "the provider manifest has an empty notice path"
    case "$notice" in
        /*) notice_path=$notice ;;
        *) notice_path=$stage_prefix/$notice ;;
    esac
    [ -f "$notice_path" ] ||
        fail "the provider manifest names a missing notice: $notice"
done < "$tmp_root/manifest-notices"

staged_archive="$stage_prefix/lib/liblibfuturo.a"
[ -f "$staged_archive" ] || fail "the normal install did not contain lib/liblibfuturo.a"
staged_archive_sha=$(sha256_file "$staged_archive")
require_manifest_value "$provider_manifest" archive_sha256 "$staged_archive_sha"

if ! nm -g --defined-only "$staged_archive" > "$tmp_root/nm-defined" 2>/dev/null; then
    nm -gU "$staged_archive" > "$tmp_root/nm-defined" 2>/dev/null ||
        fail "nm could not read the staged LibFuturo archive"
fi
# Drop archive member header lines and blank lines, strip the leading
# underscore some platforms add, and keep only the provider's symbols.
sed -n 's/^[0-9a-fA-F][0-9a-fA-F]* [A-Za-z] _\{0,1\}\(ballercade_[A-Za-z0-9_]*\)$/\1/p' \
    "$tmp_root/nm-defined" | LC_ALL=C sort > "$tmp_root/ballercade-symbols"
symbol_count=$(wc -l < "$tmp_root/ballercade-symbols" | tr -d ' ')
[ "$symbol_count" -ge 1 ] ||
    fail "the staged LibFuturo archive defines no ballercade_* symbols (vacuous duplicate check)"
symbol_duplicates=$(uniq -d "$tmp_root/ballercade-symbols")
[ -z "$symbol_duplicates" ] ||
    fail "the staged LibFuturo archive defines duplicate ballercade_* symbols: $symbol_duplicates"
archive_members_identical=no
if [ "$source_archive_sha" != "$staged_archive_sha" ]; then
    if [ "$(uname -s)" = Darwin ]; then
        compare_archive_members "$source_archive" "$staged_archive"
        archive_members_identical=yes
    else
        fail "the staged LibFuturo archive differs from the source consumer's archive ($source_archive_sha vs $staged_archive_sha)"
    fi
fi

write_manifest "$stage_prefix" "$tmp_root/staged.manifest"
mv "$stage_prefix" "$moved_prefix"
[ ! -e "$stage_prefix" ] || fail "the original staged SDK path still exists"
write_manifest "$moved_prefix" "$tmp_root/moved.manifest"
cmp "$tmp_root/staged.manifest" "$tmp_root/moved.manifest" >/dev/null ||
    fail "the moved SDK manifest changed"

cmake_version=$(cmake --version | sed -n '1p')
generator=$(cache_value CMAKE_GENERATOR)
compiler=$(cache_value CMAKE_C_COMPILER)
make_program=$(cache_value CMAKE_MAKE_PROGRAM)
[ -n "$make_program" ] || fail "the producer build program path is missing"
compiler_metadata=$(find "$build_dir/CMakeFiles" -name CMakeCCompiler.cmake \
    -type f -print | sed -n '1p')
[ -n "$compiler_metadata" ] || fail "the CMake compiler identity file is missing"
compiler_id=$(sed -n 's/^set(CMAKE_C_COMPILER_ID "\(.*\)")/\1/p' \
    "$compiler_metadata" | sed -n '1p')
compiler_version=$(sed -n 's/^set(CMAKE_C_COMPILER_VERSION "\(.*\)")/\1/p' \
    "$compiler_metadata" | sed -n '1p')
configuration=$(cache_value CMAKE_BUILD_TYPE)
source_revision=$(git rev-parse HEAD)
source_status=clean
[ -z "$(git status --porcelain)" ] || source_status=dirty
adapter_sha=$(sha256_file src/host/libfuturo.c)
cadence_header_sha=$(sha256_file src/host/ballercade_cadence.h)
machine_sha=$(sha256_file src/machine/machine.c)
machine_header_sha=$(sha256_file src/machine/machine_internal.h)
public_header_sha=$(sha256_file include/ballercade.h)
# The pinned header lives in the shared cache CMakeLists.txt resolves, not in a
# per-build _deps directory any more. Mirror its precedence exactly: LOCALAPPDATA
# is a Windows-only fallback, so a non-Windows host that happens to set it still
# resolves $HOME/.cache, as CMake does.
case "$(uname -s 2>/dev/null || true)" in
    MINGW*|MSYS*|CYGWIN*) windows=1 ;;
    *) windows=0 ;;
esac
if [ -n "${BALLERCADE_DEPS_CACHE:-}" ]; then
    z80_header="$BALLERCADE_DEPS_CACHE/chips/z80.h"
elif [ -n "${XDG_CACHE_HOME:-}" ]; then
    z80_header="$XDG_CACHE_HOME/ballercade/deps/chips/z80.h"
elif [ "$windows" = 1 ] && [ -n "${LOCALAPPDATA:-}" ]; then
    z80_header="$LOCALAPPDATA/ballercade/deps/chips/z80.h"
else
    z80_header="${HOME:-}/.cache/ballercade/deps/chips/z80.h"
fi
z80_actual_sha=$(sha256_file "$z80_header")
[ "$z80_actual_sha" = "$z80_sha" ] || fail "the vendored Z80 header digest changed"
boot_sha=$(sha256_file "$consumer_project/boot.bin")
cart_sha=$(sha256_file "$consumer_project/cart.bin")
build_id=$(sed -n 's/^build_id=//p' "$tmp_root/source.report")
[ -n "$build_id" ] || fail "the source report has no SDK build ID"

rm -rf "$build_dir"
[ ! -e "$build_dir" ] || fail "the producer build and overlay were not removed"
[ ! -e "$stage_prefix" ] || fail "the original install prefix was not removed by relocation"

missing_prefix="$tmp_root/missing SDK"
if cmake -S "$consumer_project" -B "$negative_build" \
    -G "$generator" \
    -DCMAKE_C_COMPILER="$compiler" \
    -DCMAKE_MAKE_PROGRAM="$make_program" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_PACKAGE_ROOT_PATH=OFF \
    -DCMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH=OFF \
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF \
    -DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF \
    -DCMAKE_FIND_USE_INSTALL_PREFIX=OFF \
    -DCMAKE_PREFIX_PATH= \
    -DCMAKE_FIND_ROOT_PATH= \
    "-DLF_PACKAGE_CONFIG_DIR=$missing_prefix/lib/cmake/libfuturo" \
    "-DLF_PACKAGE_VERSION=$expected_package_version" \
    "-DLF_INSTALL_PREFIX=$missing_prefix" \
    "-DLF_BOOT_FIXTURE=$consumer_project/boot.bin" \
    "-DLF_CART_FIXTURE=$consumer_project/cart.bin" \
    "-DLF_REPORT=$tmp_root/absent.report" \
    "-DLF_TARGET_REPORT=$tmp_root/absent-targets.report" \
    "-DLF_SDK_COMMIT=$libfuturo_pin" \
    "-DLF_MANIFEST=$missing_prefix/share/libfuturo/provider-manifest.txt" \
    "-DLF_MARKER=$missing_prefix/share/libfuturo/ballercade-provider.marker" \
    "-DLF_EXPECTED_PATCH_SHA256=$patch_sha" \
    "-DLF_EXPECTED_NESTURBATOR_COMMIT=$nesturbator_revision" \
    "-DLF_EXPECTED_Z80_SHA256=$z80_actual_sha" > "$tmp_root/absent-prefix.log" 2>&1; then
    fail "configure unexpectedly succeeded for a missing package prefix"
fi
grep -F 'libfuturoConfig.cmake' "$tmp_root/absent-prefix.log" >/dev/null || {
    cat "$tmp_root/absent-prefix.log" >&2
    fail "the absent-prefix configure did not fail because libfuturoConfig.cmake was missing"
}

if cmake -S "$consumer_project" -B "$wrong_version_build" \
    -G "$generator" \
    -DCMAKE_C_COMPILER="$compiler" \
    -DCMAKE_MAKE_PROGRAM="$make_program" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_PACKAGE_ROOT_PATH=OFF \
    -DCMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH=OFF \
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF \
    -DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF \
    -DCMAKE_FIND_USE_INSTALL_PREFIX=OFF \
    -DCMAKE_PREFIX_PATH= \
    -DCMAKE_FIND_ROOT_PATH= \
    "-DLF_PACKAGE_CONFIG_DIR=$moved_prefix/lib/cmake/libfuturo" \
    "-DLF_PACKAGE_VERSION=$stock_package_version" \
    "-DLF_INSTALL_PREFIX=$moved_prefix" \
    "-DLF_BOOT_FIXTURE=$consumer_project/boot.bin" \
    "-DLF_CART_FIXTURE=$consumer_project/cart.bin" \
    "-DLF_REPORT=$tmp_root/wrong-version.report" \
    "-DLF_TARGET_REPORT=$tmp_root/wrong-version-targets.report" \
    "-DLF_SDK_COMMIT=$libfuturo_pin" \
    "-DLF_MANIFEST=$moved_prefix/share/libfuturo/provider-manifest.txt" \
    "-DLF_MARKER=$moved_prefix/share/libfuturo/ballercade-provider.marker" \
    "-DLF_EXPECTED_PATCH_SHA256=$patch_sha" \
    "-DLF_EXPECTED_NESTURBATOR_COMMIT=$nesturbator_revision" \
    "-DLF_EXPECTED_Z80_SHA256=$z80_actual_sha" > "$tmp_root/wrong-version.log" 2>&1; then
    fail "configure unexpectedly succeeded for an exact $stock_package_version request against the $expected_package_version package"
fi
grep -F "$stock_package_version" "$tmp_root/wrong-version.log" >/dev/null || {
    cat "$tmp_root/wrong-version.log" >&2
    fail "the version-confusion configure did not name the requested $stock_package_version"
}

target_report="$tmp_root/moved-targets.report"
build_log="$tmp_root/moved-build.log"
[ ! -e "$consumer_build" ] ||
    fail "the consumer build directory already exists; the configure is not from a fresh cache"
[ ! -e "$consumer_build/CMakeCache.txt" ] ||
    fail "the consumer CMake cache already exists; the configure is not from a fresh cache"
case "$moved_prefix" in
    *" "*) ;;
    *) fail "the moved prefix path must contain a space" ;;
esac
case "$consumer_build" in
    *" "*) ;;
    *) fail "the consumer build path must contain a space" ;;
esac
env -u CMAKE_PREFIX_PATH -u CMAKE_FRAMEWORK_PATH -u CMAKE_APPBUNDLE_PATH \
    -u CMAKE_FIND_ROOT_PATH -u CMAKE_SYSROOT -u CMAKE_TOOLCHAIN_FILE \
    -u PKG_CONFIG_PATH cmake -S "$consumer_project" -B "$consumer_build" \
    -G "$generator" \
    -DCMAKE_C_COMPILER="$compiler" \
    -DCMAKE_MAKE_PROGRAM="$make_program" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF \
    -DCMAKE_FIND_USE_PACKAGE_ROOT_PATH=OFF \
    -DCMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH=OFF \
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF \
    -DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF \
    -DCMAKE_FIND_USE_INSTALL_PREFIX=OFF \
    -DCMAKE_PREFIX_PATH= \
    -DCMAKE_FIND_ROOT_PATH= \
    "-DLF_PACKAGE_CONFIG_DIR=$moved_prefix/lib/cmake/libfuturo" \
    "-DLF_PACKAGE_VERSION=$expected_package_version" \
    "-DLF_INSTALL_PREFIX=$moved_prefix" \
    "-DLF_BOOT_FIXTURE=$consumer_project/boot.bin" \
    "-DLF_CART_FIXTURE=$consumer_project/cart.bin" \
    "-DLF_REPORT=$tmp_root/moved.report" \
    "-DLF_TARGET_REPORT=$target_report" \
    "-DLF_SDK_COMMIT=$libfuturo_pin" \
    "-DLF_MANIFEST=$moved_prefix/share/libfuturo/provider-manifest.txt" \
    "-DLF_MARKER=$moved_prefix/share/libfuturo/ballercade-provider.marker" \
    "-DLF_EXPECTED_PATCH_SHA256=$patch_sha" \
    "-DLF_EXPECTED_NESTURBATOR_COMMIT=$nesturbator_revision" \
    "-DLF_EXPECTED_Z80_SHA256=$z80_actual_sha" \
    "-DLF_SANITIZERS=$sanitizers" \
    "-DLF_FORBIDDEN_PATHS=$stage_prefix;$build_dir;$root"

consumer_cache="$consumer_build/CMakeCache.txt"
[ -f "$consumer_cache" ] || fail "the moved consumer configure did not write a CMake cache"
# Compare canonical paths: CMake normalizes `//` and a symlinked TMPDIR can make
# the recorded path differ textually from $moved_prefix even when it is inside.
moved_prefix_real=$(resolve_dir "$moved_prefix") ||
    fail "the moved prefix is not a directory: $moved_prefix"
consumer_libfuturo_dir=$(sed -n 's/^libfuturo_DIR:PATH=//p' "$consumer_cache" | sed -n '1p')
[ -n "$consumer_libfuturo_dir" ] || fail "the moved consumer cache does not record libfuturo_DIR"
consumer_libfuturo_dir_real=$(resolve_dir "$consumer_libfuturo_dir") ||
    fail "libfuturo_DIR is not a directory: $consumer_libfuturo_dir"
case "$consumer_libfuturo_dir_real" in
    "$moved_prefix_real"/*) ;;
    *) fail "libfuturo_DIR resolves outside the moved prefix: $consumer_libfuturo_dir" ;;
esac

libfuturo_archive=$(sed -n 's/^libfuturo_archive=//p' "$target_report")
nesturbator_archive=$(sed -n 's/^nesturbator_archive=//p' "$target_report")
package_version=$(sed -n 's/^package_version=//p' "$target_report")
package_config_dir=$(sed -n 's/^package_config_dir=//p' "$target_report")
[ "$package_version" = "$expected_package_version" ] ||
    fail "the moved consumer recorded package_version '$package_version', expected $expected_package_version"
[ -n "$package_config_dir" ] || fail "the moved consumer did not record package_config_dir"
package_config_dir_real=$(resolve_dir "$package_config_dir") ||
    fail "package_config_dir is not a directory: $package_config_dir"
case "$package_config_dir_real" in
    "$moved_prefix_real"/*) ;;
    *) fail "package_config_dir resolves outside the moved prefix: $package_config_dir" ;;
esac
[ -f "$libfuturo_archive" ] || fail "the moved LibFuturo archive is missing"
[ -f "$nesturbator_archive" ] || fail "the moved Nesturbator archive is missing"
libfuturo_archive_sha=$(sha256_file "$libfuturo_archive")
nesturbator_archive_sha=$(sha256_file "$nesturbator_archive")

if ! cmake --build "$consumer_build" --verbose --parallel "$parallelism" \
    --config Release > "$build_log" 2>&1; then
    cat "$build_log" >&2
    fail "the independent moved-package consumer build failed"
fi
for forbidden in "$stage_prefix" "$build_dir" "$root"; do
    if grep -F -- "$forbidden" "$build_log" >/dev/null; then
        fail "the moved consumer build refers to a removed producer path"
    fi
done
ctest --test-dir "$consumer_build" --build-config Release \
    --output-on-failure --stop-on-failure --no-tests=error \
    -R '^ballercade_libfuturo_'
[ -s "$tmp_root/moved.report" ] || fail "the moved consumer did not write its report"
grep -Fx 'format=ballercade-libfuturo-source-v1' "$tmp_root/moved.report" >/dev/null ||
    fail "the moved report has an unexpected format"
grep -Fx "source_commit=$libfuturo_pin" "$tmp_root/moved.report" >/dev/null ||
    fail "the moved report does not identify the pinned SDK"
grep -Fx 'profile=ballercade-astrocade-home-v1' "$tmp_root/moved.report" >/dev/null ||
    fail "the moved report is missing the Ballercade profile"
grep -Fx 'configuration=ballercade-home-default' "$tmp_root/moved.report" >/dev/null ||
    fail "the moved report is missing the effective configuration"
grep -Fx 'api_revision=1' "$tmp_root/moved.report" >/dev/null ||
    fail "the moved report is missing API revision 1"
grep -Fx 'behavior_revision=5' "$tmp_root/moved.report" >/dev/null ||
    fail "the moved report is missing behavior revision 5"
grep '^canonical_trace_bytes=[1-9][0-9]*$' "$tmp_root/moved.report" >/dev/null ||
    fail "the moved report is missing its full canonical trace length"
cmp "$tmp_root/source.report" "$tmp_root/moved.report" >/dev/null ||
    fail "the moved consumer report differs from the source report"

find "$moved_prefix" -type f -print > "$tmp_root/installed-files"
installed_file_count=$(wc -l < "$tmp_root/installed-files" | tr -d ' ')
scanned_file_count=0
skipped_file_count=0
while IFS= read -r installed_file; do
    if [ "$sanitizers" = ON ] && ! grep -Iq . "$installed_file" 2>/dev/null; then
        # ASan/UBSan metadata embeds source paths in the instrumented archive.
        # It is not a shipped artifact; the digest and symbol gates cover it.
        skipped_file_count=$((skipped_file_count + 1))
        continue
    fi
    scanned_file_count=$((scanned_file_count + 1))
    for forbidden in "$stage_prefix" "$build_dir" "$root"; do
        if grep -a -F -- "$forbidden" "$installed_file" >/dev/null 2>&1; then
            fail "an installed file refers to a removed producer path: ${installed_file#"$moved_prefix"/}"
        fi
    done
done < "$tmp_root/installed-files"
# The non-vacuity guard is about the files actually scanned, not the total:
# in sanitizer mode every text file must still be checked.
[ "$scanned_file_count" -ge 1 ] ||
    fail "the moved prefix has no text files to path-scan (vacuous path scan)"

moved_manifest="$moved_prefix/share/libfuturo/provider-manifest.txt"
[ -f "$moved_manifest" ] || fail "the moved SDK is missing the provider manifest"
require_manifest_value "$moved_manifest" libfuturo_commit "$libfuturo_pin"
require_manifest_value "$moved_manifest" nesturbator_commit "$nesturbator_revision"
require_manifest_value "$moved_manifest" patch_sha256 "$patch_sha"
require_manifest_value "$moved_manifest" z80_sha256 "$z80_actual_sha"
require_manifest_value "$moved_manifest" profile_ids \
    'ballercade-astrocade-home-v1,ballercade-astrocade-home-v2'
require_manifest_value "$moved_manifest" behavior_revision_v1 "$report_behavior"
require_manifest_value "$moved_manifest" behavior_revision_v2 6
moved_notices=$(manifest_value "$moved_manifest" notices)
[ -n "$moved_notices" ] || fail "the moved provider manifest has no notices"
printf '%s\n' "$moved_notices" | tr ',' '\n' > "$tmp_root/moved-manifest-notices"
while IFS= read -r notice; do
    [ -n "$notice" ] || fail "the moved provider manifest has an empty notice path"
    case "$notice" in
        /*) notice_path=$notice ;;
        *) notice_path=$moved_prefix/$notice ;;
    esac
    [ -f "$notice_path" ] ||
        fail "the moved provider manifest names a missing notice: $notice"
done < "$tmp_root/moved-manifest-notices"

# Two-way notices gate: every installed license or notice file must be named in
# the manifest, so a newly installed notice cannot ship unlisted. Match any
# basename that looks like a license or notice, not just LICENSE and
# THIRD-PARTY-NOTICES*, because optional upstream components install notices
# under other names (THIRD_PARTY_NOTICES.md, SingleStepTests-LICENSE,
# THIRD-PARTY-ymfm.txt, NOTICE).
find "$moved_prefix" -type f \( \
    -iname '*LICENSE*' -o -iname '*NOTICE*' -o -iname '*COPYING*' \
    -o -iname 'THIRD[-_]PARTY*' \) -print > "$tmp_root/installed-notices"
installed_notice_count=$(wc -l < "$tmp_root/installed-notices" | tr -d ' ')
[ "$installed_notice_count" -ge 1 ] ||
    fail "the moved prefix contains no installed notice files (vacuous notices check)"
while IFS= read -r notice_file; do
    notice_relative=${notice_file#"$moved_prefix"/}
    case ",$moved_notices," in
        *",$notice_relative,"*) ;;
        *",$notice_file,"*) ;;
        *) fail "an installed notice is absent from the manifest notices: $notice_relative" ;;
    esac
done < "$tmp_root/installed-notices"

trace_sha=$(sha256_file "$tmp_root/moved.report")
installed_libfuturo_sha=$(sha256_file "$libfuturo_archive")
[ "$installed_libfuturo_sha" = "$libfuturo_archive_sha" ] ||
    fail "the moved LibFuturo archive digest changed during the consumer build"

manifest_sha=$(sha256_file "$moved_manifest")
manifest_key_inventory=$(printf '%s\n' "$manifest_keys" | tr '\n' ',' | sed 's/,$//')
if [ -z "$symbol_duplicates" ]; then
    symbol_duplicate_count=0
else
    symbol_duplicate_count=$(printf '%s\n' "$symbol_duplicates" | wc -l | tr -d ' ')
fi
report_equality=identical

sdk_export_result=
if [ -n "${BALLERCADE_PROVIDER_SDK_DIR:-}" ]; then
    [ "$sanitizers" = OFF ] || fail "SDK export requires sanitizers OFF"
    [ "$configuration" = Release ] || fail "SDK export requires Release"
    [ "$(uname -s)/$(uname -m)" = Linux/x86_64 ] || fail "SDK export requires Linux/x86_64"
    git_status=$(git status --porcelain) || fail "cannot verify Git state"
    [ -z "$git_status" ] || fail "SDK export requires a clean Git worktree"
    [ -n "${BALLERCADE_PROVIDER_EVIDENCE_DIR:-}" ] || fail "SDK export requires an evidence directory"
    python3 -I -c 'import json,sys
keys = ("revision", "libfuturo_commit", "nesturbator_commit", "z80_commit", "z80_sha256", "patch_sha256", "provider", "package_version", "build_id", "target", "compiler", "cmake", "generator", "image", "image_version", "configuration", "sanitizers", "inventory_sha256")
with open(sys.argv[1], "w", encoding="utf-8") as f:
    json.dump(dict(zip(keys, sys.argv[2:])), f, indent=2, sort_keys=True)
    f.write("\n")' "$tmp_root/sdk-identity.json" \
        "$source_revision" "$sdk_revision" "$nesturbator_revision" \
        7ef8776f637a6424ac615da64de6b968b06de791 "$z80_actual_sha" "$patch_sha" \
        ballercade "$package_version" "$build_id" "$(uname -s)/$(uname -m)" \
        "$compiler_id $compiler_version" "$cmake_version" "$generator" \
        "${ImageOS:-$(uname -s)}" "${ImageVersion:-$(uname -r)}" "$configuration" "$sanitizers" \
        "$(sha256_file "$tmp_root/moved.manifest")"
    sdk_export_result=$(python3 -I "$root/tools/verify-libfuturo-sdk.py" export \
        --prefix "$moved_prefix" --manifest "$tmp_root/moved.manifest" \
        --identity "$tmp_root/sdk-identity.json" --output "$BALLERCADE_PROVIDER_SDK_DIR" \
        --forbidden "$root" --forbidden "$tmp_root") ||
        fail "SDK export verification failed"
    pending_sdk=$BALLERCADE_PROVIDER_SDK_DIR
fi

receipt="$tmp_root/receipt.md"
{
    printf '%s\n\n' '### Ballercade LibFuturo relocated qualification'
    printf 'Ballercade revision: `%s` (%s worktree)\n' "$source_revision" "$source_status"
    printf 'LibFuturo: `%s`\n' "$sdk_revision"
    printf 'Nesturbator: `%s`\n' "$nesturbator_revision"
    printf 'Provider patch SHA-256: `%s`\n' "$patch_sha"
    printf 'Provider input SHA-256: adapter `%s`, cadence header `%s`, machine `%s`, private header `%s`, public header `%s`\n' \
        "$adapter_sha" "$cadence_header_sha" "$machine_sha" "$machine_header_sha" "$public_header_sha"
    printf 'Z80 header: `7ef8776f637a6424ac615da64de6b968b06de791` SHA-256 `%s`\n' "$z80_actual_sha"
    printf 'Fixtures SHA-256: boot `%s`, cart `%s`\n' "$boot_sha" "$cart_sha"
    printf 'Toolchain: %s; %s %s; %s; %s; %s\n' \
        "$(uname -s)/$(uname -m)" "$compiler_id" "$compiler_version" \
        "$cmake_version" "$generator" "$configuration"
    printf 'Sanitizer instrumentation: %s\n' "$sanitizers"
    printf 'Profile: `ballercade-astrocade-home-v1`; configuration: `ballercade-home-default`; API/behavior: `%s/%s`; build ID: `%s`\n' "$report_api" "$report_behavior" "$build_id"
    printf 'Archive SHA-256: LibFuturo `%s`, Nesturbator `%s`\n' \
        "$libfuturo_archive_sha" "$nesturbator_archive_sha"
    printf 'Source/moved canonical report SHA-256: `%s`\n' "$trace_sha"
    printf 'Package: `libfuturo %s` (Ballercade provider); marker `%s`, manifest `%s`\n' \
        "$package_version" 'share/libfuturo/ballercade-provider.marker' \
        'share/libfuturo/provider-manifest.txt'
    printf 'Package manifest SHA-256: `%s`; keys: %s\n' \
        "$manifest_sha" "$manifest_key_inventory"
    printf 'Provider archive symbols: %s unique `ballercade_*`, %s duplicates\n' \
        "$symbol_count" "$symbol_duplicate_count"
    printf 'Installed files path-scanned: %s of %s; skipped as binary sanitizer metadata: %s; producer-path matches: 0\n' \
        "$scanned_file_count" "$installed_file_count" "$skipped_file_count"
    printf 'Source/moved report equality: %s\n' "$report_equality"
    if [ -n "$sdk_export_result" ]; then
        printf 'SDK export identity, SHA-256 and object counts: `%s`\n' "$sdk_export_result"
        printf 'SDK runner image: `%s` version `%s`; target: `%s`\n' \
            "${ImageOS:-$(uname -s)}" "${ImageVersion:-$(uname -r)}" "$(uname -s)/$(uname -m)"
    fi
    if [ "$archive_members_identical" = yes ]; then
        printf 'Source/staged LibFuturo archives: hashes differ (`%s` / `%s`) after Darwin `ranlib`; ordered object member names and every object member byte match (symbol table ignored)\n' \
            "$source_archive_sha" "$staged_archive_sha"
    else
        printf 'Source/staged LibFuturo archive bytes: identical (`%s`)\n' "$source_archive_sha"
    fi
    printf '\n%s\n' 'Relative install manifest (SHA-256 then installed path):'
    printf '\n```text\n'
    cat "$tmp_root/moved.manifest"
    printf '```\n'
} > "$receipt"
cat "$receipt"
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    cat "$receipt" >> "$GITHUB_STEP_SUMMARY"
fi
if [ -n "${BALLERCADE_PROVIDER_EVIDENCE_DIR:-}" ]; then
    gzip -n -c "$tmp_root/moved.report" > "$tmp_root/qualification.report.gz"
    mkdir -- "$BALLERCADE_PROVIDER_EVIDENCE_DIR"
    pending_evidence=$BALLERCADE_PROVIDER_EVIDENCE_DIR
    cp -- "$receipt" "$tmp_root/qualification.report.gz" "$BALLERCADE_PROVIDER_EVIDENCE_DIR/"
    if [ -n "$sdk_export_result" ]; then
        cp -- "$tmp_root/sdk-identity.json" "$BALLERCADE_PROVIDER_EVIDENCE_DIR/"
    fi
    pending_sdk=
    pending_evidence=
fi
