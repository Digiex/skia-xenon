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

## Uploads

Ganesh on vulkan4xenon stages each texture upload in a buffer, and where that buffer sits decides the upload's speed
(`src/gpu/ganesh/vk/GrVkGpu.cpp`, `xenosStagingSlice`):
- **Drawn by the GPU:** vulkan4xenon draws an upload from its write-combined memory when it can: the first level of
  an 8888 or R8 image larger than 16x16 whose 8888 target fits eDRAM, from a 4 KB aligned offset, rows as long as
  xsdk lays a linear texture's out (32 texels, then 256 bytes, at a time), into a rectangle on an 8-texel grid. Those
  uploads are staged there, 4 KB aligned: with Skia's own alignment (4 bytes) only an upload at the start of a staging
  buffer was drawn. Rows of other lengths are padded out to xsdk's in the staging buffer, and R8 drawn, from 64 KB up:
  a draw sets a target and resolves, so a glyph atlas's small updates stay on the CPU.
- **Copied by the CPU:** every other upload (other formats, small ones, mipmapped) vulkan4xenon copies on
  the CPU when it replays the command buffer. The CPU reads write-combined memory at about 21 MB/s, so those are staged
  in vulkan4xenon's cached memory instead, through a second staging manager whose buffers are made with
  `kStream_GrAccessPattern` (dynamic buffers are recycled by size and type alone, which would mix the two memories).
  The memory allocator (`XenosMemoryAllocator`, there, as VMA is off) asks for `HOST_CACHED` while that manager makes
  a buffer, and falls back to write-combined memory if the cached allocation fails. Ganesh recycles only dynamic
  buffers, so these were made and freed every frame (1.3 a present, 244 KB, in VideoApp): a stream transfer buffer
  now takes a scratch key of its own, its size rounded up to a power of two or three quarters of one, 64 KB at least,
  and is recycled.
- **For comparisons:** `env:SKIA_XENOS_STAGING=wc` in a .NET title's `app.txt` stages every upload in write-combined
  memory with Skia's own alignment, as before; `cached` stages every upload in cached memory.

On the devkit (2026-12-08, one host with the switch, Skia built with the old `~/xsdk-gcc-cmpdi` GCC; the Xbox 360
ADK's VideoApp and AvaloniaBench; before -> after):
- VideoApp's 854x480 clip as three Gray8 planes: Skia's flush 42.8 and 41.6 ms a frame -> 4.2 and 3.5 ms; frames
  presented in 2 s of play 41-42 -> 117-118. vulkan4xenon's profile: the copies took 24 ms a present, and all
  of the 347 KB a present uploaded came from write-combined memory; after, none did.
- The same clip as one BGRA bitmap (854 texels a row, never drawn): 59.6 and 58.6 ms -> 3.6 ms.
- A 1280x720 BGRA clip (drawn by the GPU before and after): 5.1 ms -> 3.8 ms. Staging it in cached memory instead took
  8.5 ms: the GPU's draw beats the CPU's copy where it can draw, so 8888 uploads aren't all moved.
- AvaloniaBench: no scene slower; the covers' scenes faster, grid 44.4 -> 49.5 fps (95th percentile 68.6 -> 37.2
  ms), tiles 53.3 -> 55.6 fps (29.4 -> 21.4 ms), pages 53.6 -> 54.4, hub 55.9 -> 56.6. The static scene's last frame
  is the same to the byte.

Again on the devkit (2026-12-09), recycled stream buffers, R8 and padded rows drawn, and vulkan4xenon's partial-row
uploads no longer read back (before -> after, Skia's flush a frame): VideoApp's Gray8 planes 3.3-4.4 ms -> 0.9-1.0
ms; the 854-wide BGRA clip, now drawn, 3.7 -> 0.9 ms; the 1280x720 BGRA clip 3.1 -> 2.0 ms. AvaloniaBench's scenes
within a frame or two of before, none slower, the static scene's last frame the same to the byte (in Xenia).

A cached staging buffer is a heap block (`memalign`), so a slice must never run past it. Ganesh's
`GrStagingBufferManager` tested a slice's fit as `size - offset` after rounding the offset up to the alignment, which
wraps when the rounded offset is past the end; the slice then went over the heap after the buffer (Silverdash's Blades
shell crashed in newlib's `free()`). The offset is tested first now.

## SkVx on xsdk

SkVx stays scalar (`SKNX_NO_SIMD`, Building), and two of its scalar paths were costly on Xenon
(`src/base/SkVx.h`, under `__XSDK__`):
- `Load` and `store` copy through a `void*`, which under `-mstrict-align` is a byte at a time: 16 loads and 16 stores
  for a float4. Overloads taking a `T*` (aligned for T) move each lane as one load or store.
- `min`, `max` and so `pin` selected by bit masks, moving each float lane into an integer register and back through
  memory, a load-hit-store stall each way. They compare lane by lane instead, the same choice NaN included.

Skia's own CPU time is a small share of AvaloniaBench's frames on the devkit (most of the render thread is managed
code), so these move little: Skia's render time a frame 1-2% lower in its heaviest scenes (2026-12-09, two runs each:
scroll 8.37-8.46 -> 8.21-8.22 ms, dots 14.24-14.30 -> 14.12-14.16 ms), frame rates unchanged, no scene slower, and
every frame the same in Xenia but for the bench's live figures.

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
