#!/usr/bin/env bash
# Syncs the latest CrossLink Audio SDK (v1.0.0) from a local LanVid/CrossLink repo
# into ./third_party/CrossLinkSDK for clean find_package(CrossLinkSDK REQUIRED) builds.

set -euo pipefail

DAW_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LANVID_SRC="${1:-/Users/pasha_mac/LanVid/lanvid}"
INSTALL_PREFIX="${2:-$DAW_ROOT/third_party/CrossLinkSDK}"
BUILD_DIR="$DAW_ROOT/build/_crosslink_sdk_sync"

if [ ! -f "$LANVID_SRC/CMakeLists.txt" ]; then
  echo "[ERROR] CrossLink source repo not found at: $LANVID_SRC" >&2
  echo "Usage: $0 [/path/to/lanvid] [/install/prefix]" >&2
  exit 1
fi

GEN="Unix Makefiles"
if command -v ninja >/dev/null 2>&1; then GEN="Ninja"; fi

echo "[INFO] Building CrossLink Audio SDK from $LANVID_SRC..."
cmake -S "$LANVID_SRC" -B "$BUILD_DIR" -G "$GEN" \
  -DCMAKE_BUILD_TYPE=Release \
  -DLANVID_SDK_COMPONENTS=AUDIO \
  -DLANVID_SDK_CORE_ONLY=ON \
  -DLANVID_BUILD_SHARED=ON \
  -DLANVID_BUILD_TESTS=OFF

cmake --build "$BUILD_DIR" --parallel

echo "[INFO] Installing CrossLinkSDK to $INSTALL_PREFIX..."
rm -rf "$INSTALL_PREFIX"
cmake --install "$BUILD_DIR" --prefix "$INSTALL_PREFIX"
rm -rf "$BUILD_DIR"

echo "[OK] CrossLinkSDK synced to $INSTALL_PREFIX"
