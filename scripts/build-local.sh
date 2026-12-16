#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.."
build_dir="${VOXGLEAM_BUILD_DIR:-build-local}"
cmake -S . -B "$build_dir" -DCMAKE_BUILD_TYPE=Release "$@"
cmake --build "$build_dir" --config Release --parallel "${VOXGLEAM_JOBS:-2}"
ctest --test-dir "$build_dir" -C Release --output-on-failure
if command -v node >/dev/null 2>&1; then node --test tests/viewer/manifest.test.cjs; fi
