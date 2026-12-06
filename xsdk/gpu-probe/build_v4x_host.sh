#!/bin/bash
# vulkan4xenon's physical_device.c, format.c and host.c built for the PC, their entry points renamed (v4x_rename.h),
# with what they need from the rest of it (v4x_shims.c), for probe.cpp to answer Skia's device queries with. In WSL:
#   bash build_v4x_host.sh [vulkan4xenon tree] [xsdk tree]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
V4X=${1:-~/build/vulkan4xenon}
XSDK=${2:-~/xsdk}
mkdir -p ~/build/v4x-host
for f in "$V4X/src/physical_device.c" "$V4X/src/format.c" "$V4X/src/host.c" "$HERE/v4x_shims.c"; do
  gcc -std=gnu17 -O1 -w -c -include "$HERE/v4x_rename.h" -I"$V4X/include" -I"$V4X/third_party/vulkan-headers/include" \
      -I"$V4X/src" -I"$XSDK/include" "$f" -o ~/build/v4x-host/$(basename "$f" .c).o
done
ls ~/build/v4x-host
