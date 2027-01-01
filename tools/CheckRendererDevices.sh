#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(mktemp -d)
trap 'rm -rf "$out"' EXIT
conduit=${PERLIN_CONDUIT_DIR:-../conduit-main}
"${CXX:-g++}" -std=c++23 -O2 -Isrc tools/TransferCheck.cpp -o "$out/transfers"
"$out/transfers"
"${CXX:-g++}" -std=c++23 -O2 -Isrc tools/GreedyJobsCheck.cpp -o "$out/greedy"
"$out/greedy"
"${CXX:-g++}" -std=c++23 -O1 -pthread -ffunction-sections -Wl,--gc-sections -Isrc -I"$conduit/include" -I"$conduit/src" tools/RendererDevices.cpp \
    "$conduit"/src/{shader_library,core,parallel_recorder,render_profile,null/null_device,common/state_validator}.cpp -o "$out/devices"
"$out/devices"
