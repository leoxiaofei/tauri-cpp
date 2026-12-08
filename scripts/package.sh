#!/usr/bin/env bash
# Build installable packages for the HelloTauri example.
# Usage: scripts/package.sh [build-dir] [build-type] [extra cpack args...]
set -euo pipefail

build_dir="${1:-build}"
build_type="${2:-Release}"
shift $(( $# > 2 ? 2 : $# )) || true

cache="$build_dir/CMakeCache.txt"
[ -f "$cache" ] || { echo "No CMake cache in '$build_dir'. Configure and build first." >&2; exit 1; }

cpack="$(sed -n 's/^CMAKE_CPACK_COMMAND:INTERNAL=//p' "$cache" | head -n1)"
[ -n "$cpack" ] || { echo "cpack not found in $cache" >&2; exit 1; }

(cd "$build_dir" && "$cpack" -C "$build_type" "$@")

if [ -d "$build_dir/packages" ]; then
  ls -lh "$build_dir/packages"
else
  echo "warning: no packages directory was produced" >&2
fi
