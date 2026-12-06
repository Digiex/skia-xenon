#!/bin/bash
# Builds probe.cpp for the console, against the console's Skia with Ganesh on Vulkan (SKIA_GPU=vulkan build_skia.sh)
# and vulkan4xenon, into a stage folder: default.xex, fonts\ (DejaVu Sans, as the PC's run draws with) and out\. In WSL:
#   XSDK=<xsdk checkout, built> bash build_probe_xsdk.sh <stage folder> [skia tree, default this one] [skia out] [vulkan4xenon tree]
# The xex is xsdk's (elf2xex); a devkit takes it re-packed (xextool -r a -m d, as the devkit scripts do).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
xsdk=$(cd "${XSDK:?set XSDK to an xsdk checkout, built}" && pwd)
gcc=${XSDK_GCC:-$HOME/xsdk-gcc}/bin
stage=${1:?usage: build_probe_xsdk.sh <stage folder> [skia tree, default this one] [skia out] [vulkan4xenon tree]}
skia=${2:-$(cd "$here/../.." && pwd)}
out=${3:-$HOME/build/skia-xsdk-vk}
v4x=${4:-$HOME/build/vulkan4xenon}
mkdir -p "$stage/fonts" "$stage/out" "$out/probe"

# The flags Skia was built with that change the ABI or what its headers declare (build_skia.sh): AltiVec on, as GCC
# won't mix vector ABIs.
"$gcc/powerpc-xsdk-elf-g++" -mcpu=cell -maltivec -fno-pic -mstrict-align -O2 -std=c++17 -fno-exceptions -fno-rtti \
	-DSK_GANESH -DSK_VULKAN -DSKNX_NO_SIMD -DI_ACKNOWLEDGE_SKIA_DOES_NOT_SUPPORT_BIG_ENDIAN \
	-I"$skia" -I"$skia/include/third_party/vulkan" -I"$xsdk/include" \
	-c "$here/probe.cpp" -o "$out/probe/probe.o"
"$gcc/powerpc-xsdk-elf-g++" -mcpu=cell -static -nostdlib -T "$xsdk/src/xsdk.ld" -Wl,-Map,"$out/probe/probe.map" \
	"$out/probe/probe.o" -o "$out/probe/probe.elf" \
	-Wl,--start-group "$out/libskia.a" "$out/libskcms.a" "$out/libpng.a" "$out/libzlib.a" "$out/libjpeg.a" \
	"$out/libwebp.a" "$out/libwuffs.a" "$out/libfreetype2.a" "$v4x/build/libvulkan4xenon.a" -lstdc++ \
	"$xsdk/build/libxsdk.a" -lc -lm -lgcc -Wl,--end-group
python3 "$xsdk/tools/elf2xex.py" "$out/probe/probe.elf" "$stage/default.xex"
cp /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf "$stage/fonts/"
ls -la "$stage/default.xex"
