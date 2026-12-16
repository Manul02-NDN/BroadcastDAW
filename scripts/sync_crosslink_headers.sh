#!/usr/bin/env bash
# Copies the two header-only CrossLink bus files (SHM Ring v2 + mapping) from a CrossLink checkout into include/crosslink.
# Usage: scripts/sync_crosslink_headers.sh [path/to/CrossLink]   (default: ../CrossLink next to this repository)
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
src=${1:-"$root/../CrossLink"}
for f in cl_virtual_shm.h cl_shm_map.hpp; do
  cp "$src/include/crosslink/$f" "$root/include/crosslink/$f"
done
echo "synced cl_virtual_shm.h + cl_shm_map.hpp from $(cd "$src" && git describe --tags --always 2>/dev/null || echo "$src")"
