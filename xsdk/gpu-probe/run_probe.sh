#!/bin/bash
# Builds probe.cpp against the host Skia (build_skia_host.sh) and vulkan4xenon's query code (build_v4x_host.sh, run
# first), runs it on Mesa's lavapipe and checks every SPIR-V module Skia made with xost's compiler for the PC (xsdk's
# build/host/libxsc.so, xost_check.py). In WSL:
#   bash run_probe.sh [skia tree, default this one] [out folder, default ~/build/spv]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SKIA=${1:-$(cd "$HERE/../.." && pwd)}
OUT=${2:-~/build/spv}
cd "$SKIA"
EGL=$(ls /usr/lib/x86_64-linux-gnu/libEGL.so* 2>/dev/null | head -1)
g++ -std=c++17 -O1 -w -DSK_GANESH -DSK_VULKAN -I. -Iinclude/third_party/vulkan "$HERE/probe.cpp" out/host-vk/libskia.a ~/build/v4x-host/*.o \
    -o ~/build/gpuprobe -ldl -lpthread $EGL 2>&1 | grep -v "ld: warning" | head -20
mkdir -p "$OUT" && rm -f "$OUT"/*.spv "$OUT"/sksl_*.txt "$OUT"/*.png
VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json ~/build/gpuprobe "$OUT"
python3 "$HERE/xost_check.py" "$OUT"
