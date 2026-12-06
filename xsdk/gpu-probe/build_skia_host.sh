#!/bin/bash
# Host (x86-64, gcc) Skia with Ganesh on Vulkan, for dumping the shaders it makes (run_probe.sh). In WSL:
#   bash build_skia_host.sh [skia tree, default this one]. GL is built too, as SkiaSharp's C API (src/c) needs it.
set -e
cd ${1:-$(dirname "$0")/../..}
bin/gn gen out/host-vk --args='
  is_debug=false is_official_build=true cc="gcc" cxx="g++"
  skia_enable_ganesh=true skia_use_vulkan=true skia_use_vma=false skia_use_gl=true skia_use_egl=true skia_use_x11=false
  skia_enable_tools=false skia_use_expat=false skia_use_icu=false skia_use_fontconfig=false
  skia_enable_fontmgr_custom_directory=true skia_use_freetype=true
  skia_use_system_freetype2=false skia_use_system_harfbuzz=false skia_use_harfbuzz=false
  skia_use_system_libjpeg_turbo=false skia_use_system_libpng=false skia_use_system_libwebp=false
  skia_use_system_zlib=false skia_use_dng_sdk=false skia_use_piex=false skia_use_libheif=false
  skia_use_libavif=false skia_use_libjxl_decode=false skia_enable_pdf=false skia_use_xps=false
  extra_cflags_cc=["-Wno-error","-w"] extra_cflags=["-w","-DSK_VK_XENOS_CAPS"]'
ninja -C out/host-vk skia > ~/build/skia-host-vk.log 2>&1 || { grep -m10 -B2 "error" ~/build/skia-host-vk.log; exit 1; }
ls -la out/host-vk/libskia.a
