#!/usr/bin/env bash
# Prepare pinned static dependencies (SDL3, MoltenVK, OpenAL Soft) for Apple
# mobile lanes (iphoneos-arm64, iphonesimulator-arm64, xros-arm64, xrsimulator-arm64).
#
# MoltenVK is a Vulkan-on-Metal translation layer, never a native Metal renderer.
# Only the official non-private-API Khronos MoltenVK release asset is permitted.
#
# Usage:
#   tools/build/prepare_apple_mobile_deps.sh --lane <lane> [--output-root DIR]
#   tools/build/prepare_apple_mobile_deps.sh --lane <lane> --verify-only [--output-root DIR]
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"

# ---------------------------------------------------------------------------
# PINNED DEPENDENCY CONSTANTS
# ---------------------------------------------------------------------------
SDL3_VERSION="3.4.18"
SDL3_SOURCE_DIR="${PROJECT_ROOT}/subprojects/SDL3-${SDL3_VERSION}"
SDL3_PATCH_DIR="${PROJECT_ROOT}/subprojects/packagefiles/sdl3/apple"

# Pinned OpenAL Soft 1.25.2 (same pin as tools/build/prepare_macos_openal_soft.sh).
OPENAL_SOFT_VERSION="1.25.2"
OPENAL_SOFT_ARCHIVE_SHA256="fb27e5839aa11f0e5b9d33756965291fad5d6909ab928ea1f796f4a1a6877894"
OPENAL_SOFT_ARCHIVE_URL="https://github.com/kcat/openal-soft/archive/refs/tags/${OPENAL_SOFT_VERSION}.tar.gz"

# Pinned MoltenVK v1.4.1 official multi-platform release archive (non-private-API).
# Note: MoltenVK-all-privateapi.tar is explicitly forbidden.
MOLTENVK_VERSION="v1.4.1"
MOLTENVK_TAR_NAME="MoltenVK-all.tar"
MOLTENVK_TAR_URL="https://github.com/KhronosGroup/MoltenVK/releases/download/${MOLTENVK_VERSION}/${MOLTENVK_TAR_NAME}"
# Digest of the pinned MoltenVK-all.tar (v1.4.1), taken from the GitHub
# release API's asset `digest` field, which GitHub computes server-side:
#   GET https://api.github.com/repos/KhronosGroup/MoltenVK/releases/tags/v1.4.1
#   -> assets[MoltenVK-all.tar].digest, size 173033984 bytes
# It has not been confirmed by hashing a local download. The first macOS run
# that fetches the tar is that confirmation: every run verifies the tar, cached
# or fresh, against this constant and fails closed on a mismatch.
# OPENQ4_MOLTENVK_ALL_SHA256, when set, must name this same digest.
MOLTENVK_TAR_SHA256="2c498bf8c98b88ba1e84c1f153403d4c1a8490c122d9e2a3df238b25d4e10557"

lane=""
output_root=""
cache_dir="${PROJECT_ROOT}/.tmp/downloads"
verify_only=0

log() {
    printf 'prepare_apple_mobile_deps: %s\n' "$*"
}

die() {
    printf 'prepare_apple_mobile_deps: error: %s\n' "$*" >&2
    exit 1
}

usage() {
    cat <<'EOF'
Usage: tools/build/prepare_apple_mobile_deps.sh --lane <lane> [options]

Builds and stages pinned static libraries for Apple mobile openQ4 builds:
  - SDL 3.4.18 (with subprojects/packagefiles/sdl3/apple/*.patch applied at --fuzz=0)
  - OpenAL Soft 1.25.2 (static CoreAudio backend with embedded HRTF data)
  - MoltenVK v1.4.1 static slice (official Khronos non-private-API release)

Lanes:
  iphoneos-arm64          iOS / iPadOS device (arm64, iOS 16.0+)
  iphonesimulator-arm64   iOS / iPadOS simulator (arm64, iOS 16.0+)
  xros-arm64              visionOS device (arm64, visionOS 2.5+)
  xrsimulator-arm64       visionOS simulator (arm64, visionOS 2.5+)

Options:
  --lane <lane>         Required target lane.
  --output-root <dir>   Output prefix (default: <repo>/.tmp/apple-deps/<lane>, where
                        mobile/apple/project.yml and build_apple_mobile.sh look).
  --cache-dir <dir>     Download cache directory (default: <repo>/.tmp/downloads).
  --verify-only         Verify an already-prepared prefix without rebuilding.
  -h, --help            Show this help.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --lane)
            lane="${2:?--lane requires a value}"
            shift 2
            ;;
        --output-root)
            output_root="${2:?--output-root requires a value}"
            shift 2
            ;;
        --cache-dir)
            cache_dir="${2:?--cache-dir requires a value}"
            shift 2
            ;;
        --verify-only)
            verify_only=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            usage >&2
            die "Unknown argument: $1"
            ;;
    esac
done

[[ -n "${lane}" ]] || { usage >&2; die "--lane is required"; }

case "${lane}" in
    iphoneos-arm64)
        apple_sdk="iphoneos"
        cmake_system_name="iOS"
        deployment_target="16.0"
        triple="arm64-apple-ios16.0"
        moltenvk_slice="ios-arm64"
        ;;
    iphonesimulator-arm64)
        apple_sdk="iphonesimulator"
        cmake_system_name="iOS"
        deployment_target="16.0"
        triple="arm64-apple-ios16.0-simulator"
        moltenvk_slice="ios-arm64_x86_64-simulator"
        ;;
    xros-arm64)
        apple_sdk="xros"
        cmake_system_name="visionOS"
        deployment_target="2.5"
        triple="arm64-apple-xros2.5"
        moltenvk_slice="xros-arm64"
        ;;
    xrsimulator-arm64)
        apple_sdk="xrsimulator"
        cmake_system_name="visionOS"
        deployment_target="2.5"
        triple="arm64-apple-xros2.5-simulator"
        moltenvk_slice="xros-arm64_x86_64-simulator"
        ;;
    *)
        die "Unsupported lane '${lane}'"
        ;;
esac

if [[ -z "${output_root}" ]]; then
    output_root="${PROJECT_ROOT}/.tmp/apple-deps/${lane}"
fi

sha256_file() {
    if command -v shasum >/dev/null 2>&1; then
        shasum -a 256 "$1" | awk '{print tolower($1)}'
    elif command -v sha256sum >/dev/null 2>&1; then
        sha256sum "$1" | awk '{print tolower($1)}'
    else
        die "Neither shasum nor sha256sum is available."
    fi
}

validate_prepared_root() {
    local root="$1"
    for req in \
        "${root}/include/SDL3/SDL.h" \
        "${root}/include/AL/al.h" \
        "${root}/lib/libSDL3.a" \
        "${root}/lib/libopenal.a" \
        "${root}/lib/libMoltenVK.a" \
        "${root}/share/licenses/sdl3/LICENSE.txt" \
        "${root}/share/licenses/openal-soft/COPYING" \
        "${root}/share/licenses/moltenvk/LICENSE" \
        "${root}/share/sdl3-apple-patches.sha256"; do
        [[ -s "${req}" && ! -L "${req}" ]] || die "Missing, empty, or symlinked artifact: ${req}"
    done
    log "verified prepared Apple mobile dependency prefix (${lane}): ${root}"
}

if [[ "${verify_only}" -eq 1 ]]; then
    validate_prepared_root "${output_root}"
    exit 0
fi

[[ "$(uname -s)" == "Darwin" ]] || die "Building Apple mobile dependencies requires a macOS host with Xcode."

if [[ -n "${OPENQ4_MOLTENVK_ALL_SHA256:-}" ]]; then
    requested_mvk_sha="$(printf '%s' "${OPENQ4_MOLTENVK_ALL_SHA256}" | tr '[:upper:]' '[:lower:]')"
    [[ "${requested_mvk_sha}" == "${MOLTENVK_TAR_SHA256}" ]] ||
        die "OPENQ4_MOLTENVK_ALL_SHA256 (${OPENQ4_MOLTENVK_ALL_SHA256}) differs from the pinned ${MOLTENVK_TAR_NAME} digest ${MOLTENVK_TAR_SHA256}"
fi

for tool in cmake curl lipo ninja patch python3 tar xcrun; do
    command -v "${tool}" >/dev/null 2>&1 || die "Required tool not found on PATH: ${tool}"
done

# The SDL3 tree is a Meson wrap-file source that a fresh checkout lacks.
# Provision it, or re-extract a stale one, with the helper the contract tests
# use, so the Apple patches apply on top of the wrap's own diff_files.
python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); from wrap_sources import wrap_source; wrap_source("sdl3")' \
    "${PROJECT_ROOT}/tools/tests" ||
    die "Cannot provision the SDL3 source tree from subprojects/sdl3.wrap (needs Meson and network access)"
[[ -d "${SDL3_SOURCE_DIR}" ]] || die "Missing SDL3 source tree: ${SDL3_SOURCE_DIR}"
[[ -d "${SDL3_PATCH_DIR}" ]] || die "Missing SDL3 Apple patch directory: ${SDL3_PATCH_DIR}"

sdk_path="$(xcrun --sdk "${apple_sdk}" --show-sdk-path)"
[[ -d "${sdk_path}" ]] || die "Unable to resolve Xcode SDK path for '${apple_sdk}'"

# .tmp holds the work directory below even when both roots point elsewhere.
mkdir -p "${PROJECT_ROOT}/.tmp" "${cache_dir}" "${output_root}/include" "${output_root}/lib" "${output_root}/lib/pkgconfig" "${output_root}/share/licenses"

work_root="$(mktemp -d "${PROJECT_ROOT}/.tmp/apple-deps-work-${lane}.XXXXXX")"
cleanup() {
    rm -rf -- "${work_root}"
}
trap cleanup EXIT

# ---------------------------------------------------------------------------
# 1. SDL 3.4.18 (static archive with Apple patches applied at --fuzz=0)
# ---------------------------------------------------------------------------
sdl_src_copy="${work_root}/sdl3-src"
cp -R "${SDL3_SOURCE_DIR}" "${sdl_src_copy}"
patch_manifest="${work_root}/sdl3-apple-patches.concat"
: > "${patch_manifest}"
for patch_file in "${SDL3_PATCH_DIR}"/*.patch; do
    [[ -f "${patch_file}" ]] || continue
    log "applying SDL3 patch $(basename "${patch_file}")"
    patch --fuzz=0 --forward --batch -d "${sdl_src_copy}" -p1 < "${patch_file}"
    cat "${patch_file}" >> "${patch_manifest}"
done
sdl_patch_digest="$(sha256_file "${patch_manifest}")"

cmake \
    -S "${sdl_src_copy}" \
    -B "${work_root}/sdl3-build" \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME="${cmake_system_name}" \
    -DCMAKE_OSX_SYSROOT="${sdk_path}" \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="${deployment_target}" \
    -DCMAKE_C_FLAGS="-target ${triple}" \
    -DCMAKE_CXX_FLAGS="-target ${triple}" \
    -DCMAKE_INSTALL_PREFIX="${output_root}" \
    -DSDL_SHARED=OFF \
    -DSDL_STATIC=ON \
    -DSDL_TESTS=OFF \
    -DSDL_EXAMPLES=OFF \
    -DSDL_VULKAN=ON \
    -DSDL_METAL=ON \
    -DSDL_OPENGLES=OFF \
    -DSDL_OPENGL=OFF
cmake --build "${work_root}/sdl3-build" --parallel
cmake --install "${work_root}/sdl3-build"

mkdir -p "${output_root}/share/licenses/sdl3"
cp -L "${sdl_src_copy}/LICENSE.txt" "${output_root}/share/licenses/sdl3/LICENSE.txt"
printf '%s\n' "${sdl_patch_digest}" > "${output_root}/share/sdl3-apple-patches.sha256"

# ---------------------------------------------------------------------------
# 2. OpenAL Soft 1.25.2 (static CoreAudio archive)
# ---------------------------------------------------------------------------
openal_tar="${cache_dir}/openal-soft-${OPENAL_SOFT_VERSION}.tar.gz"
if [[ ! -f "${openal_tar}" ]]; then
    log "downloading ${OPENAL_SOFT_ARCHIVE_URL}"
    curl --fail --location --retry 5 --retry-delay 3 --connect-timeout 30 --max-time 900 \
        --output "${openal_tar}.partial" "${OPENAL_SOFT_ARCHIVE_URL}"
    mv -f "${openal_tar}.partial" "${openal_tar}"
fi
actual_openal_sha="$(sha256_file "${openal_tar}")"
[[ "${actual_openal_sha}" == "${OPENAL_SOFT_ARCHIVE_SHA256}" ]] ||
    die "OpenAL Soft SHA-256 mismatch: expected ${OPENAL_SOFT_ARCHIVE_SHA256}, got ${actual_openal_sha}"

tar -xzf "${openal_tar}" -C "${work_root}"
openal_src="${work_root}/openal-soft-${OPENAL_SOFT_VERSION}"
cmake \
    -S "${openal_src}" \
    -B "${work_root}/openal-build" \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME="${cmake_system_name}" \
    -DCMAKE_OSX_SYSROOT="${sdk_path}" \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="${deployment_target}" \
    -DCMAKE_C_FLAGS="-target ${triple}" \
    -DCMAKE_CXX_FLAGS="-target ${triple} -stdlib=libc++" \
    -DCMAKE_INSTALL_PREFIX="${output_root}" \
    -DLIBTYPE=STATIC \
    -DALSOFT_BACKEND_COREAUDIO=ON \
    -DALSOFT_REQUIRE_COREAUDIO=ON \
    -DALSOFT_BACKEND_JACK=OFF \
    -DALSOFT_BACKEND_WAVE=OFF \
    -DALSOFT_EMBED_HRTF_DATA=ON \
    -DALSOFT_EXAMPLES=OFF \
    -DALSOFT_UTILS=OFF \
    -DALSOFT_TESTS=OFF \
    -DALSOFT_INSTALL_CONFIG=OFF \
    -DALSOFT_INSTALL_EXAMPLES=OFF \
    -DALSOFT_INSTALL_HRTF_DATA=OFF \
    -DALSOFT_INSTALL_UTILS=OFF \
    -DALSOFT_NO_CONFIG_UTIL=ON \
    -DALSOFT_OSX_FRAMEWORK=OFF
cmake --build "${work_root}/openal-build" --parallel
cmake --install "${work_root}/openal-build"

mkdir -p "${output_root}/share/licenses/openal-soft"
cp -L "${PROJECT_ROOT}/src/external/openal-soft/COPYING" "${output_root}/share/licenses/openal-soft/COPYING"

# ---------------------------------------------------------------------------
# 3. MoltenVK static archive (official non-private-API Khronos release)
# ---------------------------------------------------------------------------
mvk_tar="${cache_dir}/moltenvk-${MOLTENVK_VERSION}-${MOLTENVK_TAR_NAME}"
if [[ ! -f "${mvk_tar}" ]]; then
    log "downloading ${MOLTENVK_TAR_URL}"
    curl --fail --location --retry 5 --retry-delay 3 --connect-timeout 30 --max-time 900 \
        --output "${mvk_tar}.partial" "${MOLTENVK_TAR_URL}"
    mv -f "${mvk_tar}.partial" "${mvk_tar}"
fi
actual_mvk_sha="$(sha256_file "${mvk_tar}")"
[[ "${actual_mvk_sha}" == "${MOLTENVK_TAR_SHA256}" ]] ||
    die "MoltenVK SHA-256 mismatch: expected ${MOLTENVK_TAR_SHA256}, got ${actual_mvk_sha} (${mvk_tar}; delete it to download again)"

mkdir -p "${work_root}/moltenvk"
tar -xf "${mvk_tar}" -C "${work_root}/moltenvk"
mvk_lib="$(find "${work_root}/moltenvk" -path "*/MoltenVK.xcframework/${moltenvk_slice}/libMoltenVK.a" -print -quit)"
[[ -f "${mvk_lib}" ]] || die "MoltenVK static slice '${moltenvk_slice}/libMoltenVK.a' not found in ${mvk_tar}"

# Extract thin arm64 slice when the xcframework slice is fat (simulator slices).
if lipo -archs "${mvk_lib}" | grep -q 'x86_64'; then
    lipo "${mvk_lib}" -thin arm64 -output "${output_root}/lib/libMoltenVK.a"
else
    cp -L "${mvk_lib}" "${output_root}/lib/libMoltenVK.a"
fi

mkdir -p "${output_root}/share/licenses/moltenvk"
# Prefer the licence at the release package root; the in-tree notice carries
# the same Apache-2.0 text when the package has none there.
mvk_license="${work_root}/moltenvk/MoltenVK/LICENSE"
[[ -f "${mvk_license}" ]] || mvk_license="${PROJECT_ROOT}/LICENSES/MoltenVK.txt"
cp -L "${mvk_license}" "${output_root}/share/licenses/moltenvk/LICENSE"

validate_prepared_root "${output_root}"
log "prepared Apple mobile dependencies for ${lane} at ${output_root}"
