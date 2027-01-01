#!/usr/bin/env bash
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
src=${1:-"$here/../src"}
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CXX:-g++}" -std=c++23 -O3 -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -I"$src" "$here/Renderer96Bench.cpp" "$src/client/systems/gfx/Tessellator.cpp" -o "$out/bench"
"$out/bench"
