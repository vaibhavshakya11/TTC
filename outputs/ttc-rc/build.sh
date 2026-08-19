#!/usr/bin/env bash
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
cxx=${CXX:-c++}
"$cxx" -O3 -DNDEBUG -Wno-deprecated-builtins -Wno-nontrivial-memcall \
  -std=c++20 -pthread \
  -I "$here/../../external/rctree-queries/include" \
  -I "$here/../../external/rctree-queries/RCtrees" \
  "$here/ttc_rc_bench.cpp" -o "$here/ttc_rc_bench"
