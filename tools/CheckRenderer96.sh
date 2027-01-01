#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
"${CXX:-g++}" -std=c++23 -O2 -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Isrc -I"${PERLIN_CONDUIT_DIR:-../conduit-main}/include" tools/Renderer96Check.cpp \
    src/client/systems/gfx/Tessellator.cpp src/render/chunk/{FaceMask,GreedyMesher}.cpp -o "$out/check"
"$out/check"
for test in hiz_batch terrain_coarse_reuse terrain_history terrain_single_run taa_history terrain_atlas_sampling; do
    python3 "tests/renderer/${test}_selftest.py"
done
