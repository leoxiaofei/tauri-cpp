#!/usr/bin/env bash
# Build helper for macOS and Linux.
#
#   ./scripts/build.sh                 # Release build + tests
#   ./scripts/build.sh Debug           # Debug build
#   ./scripts/build.sh Release --gui   # also run the WebView2/WKWebView/WebKitGTK
#                                      # end-to-end self test (needs a display;
#                                      # on Linux wrap in xvfb-run)
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_type="Release"
run_gui=0
build_dir="${root}/build"

for argument in "$@"; do
  case "${argument}" in
    Debug|Release|RelWithDebInfo|MinSizeRel) build_type="${argument}" ;;
    --gui) run_gui=1 ;;
    --build-dir=*) build_dir="${argument#--build-dir=}" ;;
    *) echo "unknown argument: ${argument}" >&2; exit 2 ;;
  esac
done

if ! command -v cmake >/dev/null 2>&1; then
  # pip --user installs land here on macOS.
  if [ -d "${HOME}/Library/Python" ]; then
    PATH="$(ls -d "${HOME}"/Library/Python/*/bin 2>/dev/null | tail -1):${PATH}"
    export PATH
  fi
fi

generator_args=()
if command -v ninja >/dev/null 2>&1; then
  generator_args=(-G Ninja)
fi

cmake -S "${root}" -B "${build_dir}" "${generator_args[@]}" \
  -DCMAKE_BUILD_TYPE="${build_type}" \
  -DTAURI_BUILD_TESTS=ON \
  -DTAURI_BUILD_EXAMPLES=ON \
  -DTAURI_BUILD_BENCHMARKS=OFF
cmake --build "${build_dir}" -j "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

ctest --test-dir "${build_dir}" --output-on-failure -C "${build_type}"

if [ "${run_gui}" -eq 1 ]; then
  example_dir="${build_dir}/examples/hello"
  if [ "$(uname -s)" = "Linux" ]; then
    command -v xvfb-run >/dev/null 2>&1 || {
      echo "xvfb-run is required for the GUI test on Linux" >&2
      exit 1
    }
    (cd "${example_dir}" && xvfb-run -a ./HelloTauri --self-test)
  else
    (cd "${example_dir}" && ./HelloTauri --self-test)
  fi
fi
