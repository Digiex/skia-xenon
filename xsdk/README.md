# Skia for the Xbox 360 (xsdk)

This branch, `xenon`, is mono/skia at the commit SkiaSharp 3.119.4 pins (`7dbfc07`, Skia m119) with what the Xbox 360
needs as commits on it: Skia kept little-endian in memory on a big-endian CPU, a VMX backend for the raster pipeline,
blits in bands across Xenon's six hardware threads, and Ganesh's Vulkan backend kept to what vulkan4xenon and xost
take. [dotnet-runtime-xenon](https://github.com/Digiex/dotnet-runtime-xenon) links the libraries into a .NET title for
SkiaSharp and Avalonia; its `src/mono/xsdk/CONSOLE.md` has what the console runs found, change by change.

This folder holds the console's build of it and its checks.

## Building

In WSL (or Linux), with xsdk checked out and built at `~/xsdk` and its GCC at `~/xsdk-gcc`. Use the `adk` branch of
[jessenic/xsdk](https://github.com/jessenic/xsdk/tree/adk), xenosworks/xsdk's `main` with its open pull requests merged
(xost's fixes for Skia's shaders among them); the GPU checks build against vulkan4xenon from the `adk` branch of
[jessenic/vulkan4xenon](https://github.com/jessenic/vulkan4xenon/tree/adk), the same for vulkan4xenon:

```sh
git clone -b xenon https://github.com/Digiex/skia-xenon.git ~/build/skia-xenon
cd ~/build/skia-xenon && python3 tools/git-sync-deps
XSDK=~/xsdk xsdk/build_skia.sh                                     # ~/build/skia-xsdk, Skia on the CPU
SKIA_GPU=vulkan XSDK=~/xsdk xsdk/build_skia.sh ~/build/skia-xsdk-vk  # Ganesh on vulkan4xenon too
```

The out folder gets `libSkiaSharp.a`, `libHarfBuzzSharp.a` and the libraries they need, and `skia-xenon.commit`: the
commit they were built from, which dotnet-runtime-xenon's `link_check.sh` compares with the one it was tested with.

`build_skia.sh` builds Skia's raster pipeline with its VMX backend:
- **Flags:** Skia is compiled with `-maltivec -fno-tree-vectorize -fno-tree-slp-vectorize`, every file, since GCC
  won't mix `-maltivec` and `-mno-altivec` objects' vector ABIs. `-DSKNX_NO_SIMD` keeps SkVx scalar: as VMX vectors
  it made shapes slower.
- **The scalar pipeline:** `SKIA_SIMD=scalar` builds it instead, with `-mno-altivec`, for comparisons. Name another
  out folder (`... build_skia.sh ~/build/skia-xsdk-scalar`): the default is the VMX build's folder.
- **Shadows:** a solid shape whose paint has only a blur image filter (Avalonia's box shadows) is drawn with a mask
  filter's blur of the same sigma, for speed. `SKIA_SHADOW_MASK_BLUR=0` builds without that.
- **The gate:** after building, the script checks every library for instructions Xenon's VMX128 dropped (`vmule*`,
  `vmulo*`, `vmladduhm`, `vmsum*`, `vmhadd*`, `vsum*`), and fails if it finds one. GCC emits them for any integer
  vector multiply, so code that multiplies integer vectors must do it lane by lane.
- **Threads:** under `__XSDK__`, large blits run in bands on all six hardware threads (`src/core/SkParallelRows.h`,
  the pool at the end of `SkRasterPipelineBlitter.cpp`). `env:XSDK_BAND_CHUNKS=n` in a .NET title's `app.txt` sets
  the chunks per thread (default 2). A pipeline joins in only when `SkRasterPipeline::isThreadSafe()` says none of
  its stages writes its context; a new stage that does must be added to its list.

## Checks

- **`blur_divcheck.c`** (any C compiler on the PC) checks the VMX blur loop's float divide against Skia's integer
  one for every window; the loop's window range comes from it.
- **`gpu-probe/`** checks Ganesh on Vulkan. `build_skia_host.sh` builds this tree for the PC (gcc, Ganesh on Vulkan)
  and `build_v4x_host.sh` vulkan4xenon's device queries; `run_probe.sh` draws `probe.cpp`'s scenes on Mesa's
  lavapipe and compiles every SPIR-V module Skia made with xost's compiler for the PC (`xost_check.py`).
  `build_probe_xsdk.sh` builds the same probe for the console, against a `SKIA_GPU=vulkan` build.

## Changing it

Commit to `xenon` and push. A dotnet-runtime-xenon commit that needs the change moves its tested commit
(`src/mono/xsdk/skia-xenon.commit`) to it. The early commits here replay what was `src/mono/xsdk/skia-xsdk.patch`
there, each named after the runtime commit it was part of.
