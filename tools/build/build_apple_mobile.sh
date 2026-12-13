#!/usr/bin/env bash
# End-to-end macOS build driver for openQ4 iOS, iPadOS, and visionOS targets.
#
# Usage:
#   tools/build/build_apple_mobile.sh \
#     --lane iphoneos-arm64|iphonesimulator-arm64|xros-arm64|xrsimulator-arm64 \
#     [--config Debug|Release] [--public] [--team TEAM_ID] \
#     [--version 0.15.0] [--build-number 1] [--package-ipa out.ipa]

set -euo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
LANE="iphonesimulator-arm64"
CONFIG="Release"
PUBLIC_BUILD=0
TEAM_ID=""
MARKETING_VERSION="0.15.0"
BUILD_NUMBER="1"
PACKAGE_IPA=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --lane) LANE="$2"; shift 2 ;;
    --config) CONFIG="$2"; shift 2 ;;
    --public) PUBLIC_BUILD=1; shift ;;
    --team) TEAM_ID="$2"; shift 2 ;;
    --version) MARKETING_VERSION="$2"; shift 2 ;;
    --build-number) BUILD_NUMBER="$2"; shift 2 ;;
    --package-ipa) PACKAGE_IPA="$2"; shift 2 ;;
    *) echo "Unknown option: $1" >&2; exit 2 ;;
  esac
done

case "${LANE}" in
  iphoneos-arm64)
    SCHEME="openQ4"
    SDK="iphoneos"
    DESTINATION="generic/platform=iOS"
    ;;
  iphonesimulator-arm64)
    SCHEME="openQ4"
    SDK="iphonesimulator"
    DESTINATION="generic/platform=iOS Simulator"
    ;;
  xros-arm64)
    SCHEME="openQ4-visionOS"
    SDK="xros"
    DESTINATION="generic/platform=visionOS"
    ;;
  xrsimulator-arm64)
    SCHEME="openQ4-visionOS"
    SDK="xrsimulator"
    DESTINATION="generic/platform=visionOS Simulator"
    ;;
  *)
    echo "Unsupported Apple lane: ${LANE}" >&2
    exit 2
    ;;
esac

DEPS_ROOT="${REPO_ROOT}/.tmp/apple-deps/${LANE}"
BUILD_DIR="${REPO_ROOT}/builddir-apple-${LANE}"
CROSS_FILE="${REPO_ROOT}/.tmp/apple-cross-${LANE}.ini"
DERIVED_DATA="${REPO_ROOT}/.tmp/apple-derived-${LANE}"

echo "==> [1/6] Preparing pinned Apple dependencies (${LANE})"
# Run through bash: the script is not stored executable in Git.
bash "${REPO_ROOT}/tools/build/prepare_apple_mobile_deps.sh" --lane "${LANE}" --output-root "${DEPS_ROOT}"

echo "==> [2/6] Generating Meson cross file (${CROSS_FILE})"
python3 "${REPO_ROOT}/tools/build/apple_mobile_cross.py" \
  --lane "${LANE}" \
  --out "${CROSS_FILE}"

echo "==> [3/6] Compiling static engine archive + unified game_arm64.dylib via Meson"
# meson.build skips the dedicated server on Apple mobile lanes by itself.
MESON_ARGS=(
  --cross-file "${CROSS_FILE}"
  -Dbuildtype=debugoptimized
  -Dstatic_renderer_vk=true
  "-Dapple_mobile_lane=${LANE}"
  "-Dapple_deps_root=${DEPS_ROOT}"
  -Dbuild_renderer_gl=false
  -Dbuild_renderer_gles=disabled
  -Dopenxr=disabled
)
if [[ -d "${BUILD_DIR}" ]]; then
  meson setup --reconfigure "${BUILD_DIR}" "${REPO_ROOT}" "${MESON_ARGS[@]}"
else
  meson setup "${BUILD_DIR}" "${REPO_ROOT}" "${MESON_ARGS[@]}"
fi
meson compile -C "${BUILD_DIR}"

echo "==> [4/6] Generating Xcode project via XcodeGen"
(
  cd "${REPO_ROOT}/mobile/apple"
  xcodegen generate --spec project.yml
)

echo "==> [5/6] Building ${SCHEME} (${CONFIG}, ${SDK})"
XCODE_ARGS=(
  -project "${REPO_ROOT}/mobile/apple/openQ4.xcodeproj"
  -scheme "${SCHEME}"
  -configuration "${CONFIG}"
  -sdk "${SDK}"
  -destination "${DESTINATION}"
  -derivedDataPath "${DERIVED_DATA}"
  "OPENQ4_APPLE_LANE=${LANE}"
  "MARKETING_VERSION=${MARKETING_VERSION}"
  "CURRENT_PROJECT_VERSION=${BUILD_NUMBER}"
)
if [[ -n "${TEAM_ID}" ]]; then
  XCODE_ARGS+=("DEVELOPMENT_TEAM=${TEAM_ID}" "CODE_SIGNING_ALLOWED=YES")
else
  XCODE_ARGS+=("CODE_SIGNING_ALLOWED=NO" "CODE_SIGNING_REQUIRED=NO" "CODE_SIGN_IDENTITY=")
fi
if [[ "${PUBLIC_BUILD}" -eq 1 ]]; then
  XCODE_ARGS+=("GCC_PREPROCESSOR_DEFINITIONS=\$(inherited) OPENQ4_PUBLIC_BUILD=1")
fi
xcodebuild "${XCODE_ARGS[@]}" build

APP_PATH="${DERIVED_DATA}/Build/Products/${CONFIG}-${SDK}/openQ4.app"
echo "==> [6/6] Verifying bundle (${APP_PATH})"
VERIFY_ARGS=(--bundle "${APP_PATH}" --lane "${LANE}")
if [[ "${PUBLIC_BUILD}" -eq 1 ]]; then
  VERIFY_ARGS+=(--public)
fi
python3 "${REPO_ROOT}/tools/build/verify_apple_bundle.py" "${VERIFY_ARGS[@]}"

if [[ -n "${PACKAGE_IPA}" ]]; then
  python3 "${REPO_ROOT}/tools/build/package_apple_ipa.py" \
    --app "${APP_PATH}" \
    --lane "${LANE}" \
    --version "${MARKETING_VERSION}" \
    --build-number "${BUILD_NUMBER}" \
    --output "${PACKAGE_IPA}"
fi

echo "==> Done: ${APP_PATH}"
