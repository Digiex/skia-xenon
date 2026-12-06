// Draws what AvaloniaBench's scenes draw through Skia's Ganesh on Vulkan, at Vulkan 1.0 with no device features or
// extensions, as vulkan4xenon offers, each step also on a raster surface to compare the pixels with.
//
// On the PC (run_probe.sh) it draws on lavapipe and writes every SPIR-V module Skia makes to <out>/NNN.spv, so that
// xost can be tried on each; Skia's questions about the device (properties, limits, features, formats) are answered by
// vulkan4xenon's own code built for the PC (build_v4x_host.sh), and every call vulkan4xenon would refuse is logged as
// "REFUSED". Usage: probe <out folder>.
//
// On the console (__XSDK__, build_probe_xsdk.sh) it draws on vulkan4xenon itself, times what Skia's shaders and
// pipelines take to make, then times a frame like the tiles scene's on the GPU and on the CPU (CONSOLE.md, "The
// GPU"). It logs through xsdk's log and writes its pictures to game:\out.
#include <algorithm>
#include <cstdarg>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <set>
#include <vector>
#ifdef __XSDK__
#include <vulkan/vulkan.h>
#include "xsdk/log.h"
#else
#include <dlfcn.h>
#endif

#include "include/core/SkBitmap.h"
#include "include/core/SkBlurTypes.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkImage.h"
#include "include/core/SkMaskFilter.h"
#include "include/core/SkPath.h"
#include "include/core/SkPictureRecorder.h"
#include "include/core/SkRRect.h"
#include "include/core/SkSurface.h"
#include "include/core/SkTypeface.h"
#include "include/core/SkStream.h"
#include "include/encode/SkPngEncoder.h"
#include "include/effects/SkGradientShader.h"
#include "include/gpu/GrBackendSemaphore.h"
#include "include/gpu/GrBackendSurface.h"
#include "include/gpu/GrContextOptions.h"
#include "include/gpu/GrDirectContext.h"
#include "include/gpu/ganesh/SkImageGanesh.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/vk/GrVkBackendContext.h"
#include "include/gpu/ganesh/vk/GrVkBackendSurface.h"
#include "include/gpu/vk/GrVkTypes.h"
#include "include/gpu/vk/VulkanExtensions.h"
#include "include/gpu/vk/VulkanMemoryAllocator.h"
#include "include/ports/SkFontMgr_directory.h"

#ifdef __XSDK__
// vulkan4xenon answers for itself on the console, and refuses for itself.
#define v4x_GetPhysicalDeviceProperties vkGetPhysicalDeviceProperties
#define v4x_GetPhysicalDeviceFeatures vkGetPhysicalDeviceFeatures
#define v4x_GetPhysicalDeviceFormatProperties vkGetPhysicalDeviceFormatProperties
#define v4x_GetPhysicalDeviceImageFormatProperties vkGetPhysicalDeviceImageFormatProperties
#define v4x_EnumerateDeviceExtensionProperties vkEnumerateDeviceExtensionProperties
static bool v4x_attachment_format(VkFormat) { return true; }
static bool v4x_probe_vertex_format(VkFormat) { return true; }

// printf, a line at a time, to xsdk's log.
static void LogLine(const char* format, ...) {
    static char line[1024];
    static size_t used;
    va_list args;
    va_start(args, format);
    used += vsnprintf(line + used, sizeof line - used, format, args);
    va_end(args);
    if (used >= sizeof line) used = sizeof line - 1;
    if (used && line[used - 1] == '\n') {
        line[used - 1] = 0;
        xsdk_log_write("%s", line);
        used = 0;
    }
}
#define printf LogLine
#define puts(s) LogLine("%s\n", s)
#else
extern "C" {
// vulkan4xenon's answers (v4x_rename.h, v4x_shims.c).
void VKAPI_CALL v4x_GetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties*);
void VKAPI_CALL v4x_GetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures*);
void VKAPI_CALL v4x_GetPhysicalDeviceFormatProperties(VkPhysicalDevice, VkFormat, VkFormatProperties*);
VkResult VKAPI_CALL v4x_GetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType, VkImageTiling,
                                                               VkImageUsageFlags, VkImageCreateFlags,
                                                               VkImageFormatProperties*);
VkResult VKAPI_CALL v4x_EnumerateDeviceExtensionProperties(VkPhysicalDevice, const char*, uint32_t*,
                                                           VkExtensionProperties*);
bool v4x_attachment_format(VkFormat);
bool v4x_probe_vertex_format(VkFormat);
}
#endif

static double Now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
// Milliseconds spent making shader modules and pipelines (xost compiles on the console).
static double gModuleMs, gPipelineMs;
static int gPipelines;

static int gRefused;

struct ImageInfo { VkFormat format; uint32_t width, height, levels; VkSampleCountFlagBits samples; };
struct PassInfo { uint32_t colors; VkFormat color; VkSampleCountFlagBits samples; };
static std::map<VkImage, ImageInfo> gImages;
static std::map<VkRenderPass, PassInfo> gPasses;
static std::map<VkFramebuffer, VkExtent2D> gFramebuffers;
// What a step records, for counting what a frame costs the GPU.
struct Counts { int passes, smallAreas, draws, binds, uploads, uploadBytes, downloads, copies, blits, resolves, clears; };
static Counts gCounts;
static std::set<std::string> gProcNames;

static bool Is8888(VkFormat f) { return f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_B8G8R8A8_UNORM; }
#define REFUSE(...) (gRefused++, printf("REFUSED " __VA_ARGS__), printf("\n"))

static PFN_vkCreateGraphicsPipelines gRealCreateGraphicsPipelines;
static PFN_vkCreateRenderPass gRealCreateRenderPass;
static PFN_vkCreateImage gRealCreateImage;
static PFN_vkCreateDescriptorSetLayout gRealCreateDescriptorSetLayout;
static PFN_vkCreatePipelineLayout gRealCreatePipelineLayout;
static PFN_vkCreateBufferView gRealCreateBufferView;
static PFN_vkCreateSampler gRealCreateSampler;

static VkResult VKAPI_CALL CheckGraphicsPipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                                  const VkGraphicsPipelineCreateInfo* infos,
                                                  const VkAllocationCallbacks* alloc, VkPipeline* pipelines) {
    for (uint32_t i = 0; i < count; i++) {
        const VkPipelineVertexInputStateCreateInfo* v = infos[i].pVertexInputState;
        for (uint32_t a = 0; v && a < v->vertexAttributeDescriptionCount; a++)
            if (!v4x_probe_vertex_format(v->pVertexAttributeDescriptions[a].format))
                REFUSE("pipeline: vertex attribute %u format %d", a, v->pVertexAttributeDescriptions[a].format);
        if (v) {
            char line[512];
            int at = snprintf(line, sizeof line, "pipeline %d attributes:", gPipelines + (int)i);
            for (uint32_t a = 0; a < v->vertexAttributeDescriptionCount && at < (int)sizeof line - 32; a++) {
                const VkVertexInputAttributeDescription& d = v->pVertexAttributeDescriptions[a];
                at += snprintf(line + at, sizeof line - at, " %u:%d@%u", d.location, d.format, d.offset);
            }
            printf("%s\n", line);
        }
        const VkPipelineInputAssemblyStateCreateInfo* ia = infos[i].pInputAssemblyState;
        if (ia && ia->primitiveRestartEnable) REFUSE("pipeline: primitive restart");
        const VkPipelineColorBlendStateCreateInfo* cb = infos[i].pColorBlendState;
        if (cb && cb->logicOpEnable) REFUSE("pipeline: logic op");
        for (uint32_t a = 0; cb && a < cb->attachmentCount; a++) {
            const VkPipelineColorBlendAttachmentState& b = cb->pAttachments[a];
            if (b.blendEnable && (b.srcColorBlendFactor >= VK_BLEND_FACTOR_SRC1_COLOR ||
                                  b.dstColorBlendFactor >= VK_BLEND_FACTOR_SRC1_COLOR ||
                                  b.srcAlphaBlendFactor >= VK_BLEND_FACTOR_SRC1_COLOR ||
                                  b.dstAlphaBlendFactor >= VK_BLEND_FACTOR_SRC1_COLOR))
                REFUSE("pipeline: dual-source blend");
        }
        const VkPipelineMultisampleStateCreateInfo* ms = infos[i].pMultisampleState;
        if (ms && ms->sampleShadingEnable) REFUSE("pipeline: sample shading");
    }
    const double start = Now();
    VkResult r = gRealCreateGraphicsPipelines(device, cache, count, infos, alloc, pipelines);
    gPipelineMs += Now() - start;
    gPipelines += count;
    if (r != VK_SUCCESS) printf("pipeline: vkCreateGraphicsPipelines returned %d\n", r);
    return r;
}

static VkResult VKAPI_CALL CheckRenderPass(VkDevice device, const VkRenderPassCreateInfo* info,
                                           const VkAllocationCallbacks* alloc, VkRenderPass* pass) {
    for (uint32_t a = 0; a < info->attachmentCount; a++) {
        VkFormat f = info->pAttachments[a].format;
        if (f != VK_FORMAT_D24_UNORM_S8_UINT && !v4x_attachment_format(f))
            REFUSE("render pass: attachment %u format %d", a, f);
    }
    for (uint32_t s = 0; s < info->subpassCount; s++) {
        const VkSubpassDescription& d = info->pSubpasses[s];
        if (d.inputAttachmentCount) REFUSE("render pass: input attachments");
        if (d.pResolveAttachments) REFUSE("render pass: resolve attachments");
        for (uint32_t c = 0; c < d.colorAttachmentCount; c++)
            if (d.pColorAttachments[c].attachment == VK_ATTACHMENT_UNUSED) REFUSE("render pass: unused colour slot");
    }
    if (info->subpassCount > 1) REFUSE("render pass: %u subpasses", info->subpassCount);
    VkResult r = gRealCreateRenderPass(device, info, alloc, pass);
    if (r == VK_SUCCESS && info->subpassCount) {
        const VkSubpassDescription& d = info->pSubpasses[0];
        PassInfo pi = {d.colorAttachmentCount, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT};
        if (d.colorAttachmentCount && d.pColorAttachments[0].attachment != VK_ATTACHMENT_UNUSED) {
            pi.color = info->pAttachments[d.pColorAttachments[0].attachment].format;
            pi.samples = info->pAttachments[d.pColorAttachments[0].attachment].samples;
        }
        gPasses[*pass] = pi;
    }
    return r;
}

static VkResult VKAPI_CALL CheckImage(VkDevice device, const VkImageCreateInfo* info,
                                      const VkAllocationCallbacks* alloc, VkImage* image) {
    VkImageFormatProperties props;
    if (v4x_GetPhysicalDeviceImageFormatProperties(VK_NULL_HANDLE, info->format, info->imageType, info->tiling,
                                                   info->usage, info->flags, &props) != VK_SUCCESS)
        REFUSE("image: format %d tiling %d usage 0x%x", info->format, info->tiling, info->usage);
    else if (info->extent.width > props.maxExtent.width || info->extent.height > props.maxExtent.height ||
             info->mipLevels > props.maxMipLevels || !(info->samples & props.sampleCounts))
        REFUSE("image: %ux%u, %u levels, %d samples of format %d", info->extent.width, info->extent.height,
               info->mipLevels, info->samples, info->format);
    if (info->samples != VK_SAMPLE_COUNT_1_BIT) printf("note: image of %d samples, format %d\n", info->samples, info->format);
    VkResult r = gRealCreateImage(device, info, alloc, image);
    if (r == VK_SUCCESS)
        gImages[*image] = {info->format, info->extent.width, info->extent.height, info->mipLevels, info->samples};
    return r;
}

static VkResult VKAPI_CALL CheckDescriptorSetLayout(VkDevice device, const VkDescriptorSetLayoutCreateInfo* info,
                                                    const VkAllocationCallbacks* alloc,
                                                    VkDescriptorSetLayout* layout) {
    for (uint32_t b = 0; b < info->bindingCount; b++) {
        VkDescriptorType t = info->pBindings[b].descriptorType;
        if (t != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER && t != VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC &&
            t != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER)
            REFUSE("descriptor set layout: binding %u type %d", info->pBindings[b].binding, t);
        if (info->pBindings[b].pImmutableSamplers) printf("note: immutable sampler at binding %u\n", b);
    }
    return gRealCreateDescriptorSetLayout(device, info, alloc, layout);
}

static VkResult VKAPI_CALL CheckPipelineLayout(VkDevice device, const VkPipelineLayoutCreateInfo* info,
                                               const VkAllocationCallbacks* alloc, VkPipelineLayout* layout) {
    for (uint32_t r = 0; r < info->pushConstantRangeCount; r++)
        if (info->pPushConstantRanges[r].offset + info->pPushConstantRanges[r].size > 128)
            REFUSE("pipeline layout: push constants to %u bytes",
                   info->pPushConstantRanges[r].offset + info->pPushConstantRanges[r].size);
    return gRealCreatePipelineLayout(device, info, alloc, layout);
}

static VkResult VKAPI_CALL CheckBufferView(VkDevice device, const VkBufferViewCreateInfo* info,
                                          const VkAllocationCallbacks* alloc, VkBufferView* view) {
    REFUSE("buffer view of format %d", info->format);
    return gRealCreateBufferView(device, info, alloc, view);
}

static VkResult VKAPI_CALL CheckSampler(VkDevice device, const VkSamplerCreateInfo* info,
                                        const VkAllocationCallbacks* alloc, VkSampler* sampler) {
    if (info->compareEnable) REFUSE("sampler: compare");
    if (info->anisotropyEnable) REFUSE("sampler: anisotropy");
    return gRealCreateSampler(device, info, alloc, sampler);
}

static std::string gOut;
static PFN_vkCreateFramebuffer gRealCreateFramebuffer;
static VkResult VKAPI_CALL CheckFramebuffer(VkDevice device, const VkFramebufferCreateInfo* info,
                                            const VkAllocationCallbacks* alloc, VkFramebuffer* fb) {
    if (info->layers != 1) REFUSE("framebuffer: %u layers", info->layers);
    if (info->width > 4096 || info->height > 4096) REFUSE("framebuffer: %ux%u", info->width, info->height);
    VkResult r = gRealCreateFramebuffer(device, info, alloc, fb);
    if (r == VK_SUCCESS) gFramebuffers[*fb] = {info->width, info->height};
    return r;
}

// The commands vulkan4xenon checks when they're recorded or replayed (its docs/SUPPORT.md): a render area smaller
// than the framebuffer, copies, blits and resolves. Each is counted, and logged REFUSED where it would fail the
// command buffer.
static PFN_vkCmdBeginRenderPass gRealCmdBeginRenderPass;
static void VKAPI_CALL CheckBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo* info,
                                            VkSubpassContents contents) {
    gCounts.passes++;
    const VkExtent2D fb = gFramebuffers[info->framebuffer];
    const VkRect2D& a = info->renderArea;
    if (a.offset.x || a.offset.y || a.extent.width != fb.width || a.extent.height != fb.height) {
        gCounts.smallAreas++;
        const PassInfo& p = gPasses[info->renderPass];
        if (p.colors != 1 || !Is8888(p.color) || p.samples != VK_SAMPLE_COUNT_1_BIT)
            REFUSE("render pass: area %d,%d %ux%u of %ux%u, %u colours of format %d at %d samples", a.offset.x,
                   a.offset.y, a.extent.width, a.extent.height, fb.width, fb.height, p.colors, p.color, p.samples);
    }
    if (contents != VK_SUBPASS_CONTENTS_INLINE) printf("note: render pass of secondary command buffers\n");
    gRealCmdBeginRenderPass(cb, info, contents);
}

static PFN_vkCmdCopyBufferToImage gRealCmdCopyBufferToImage;
static void VKAPI_CALL CheckCopyBufferToImage(VkCommandBuffer cb, VkBuffer buffer, VkImage image, VkImageLayout layout,
                                              uint32_t count, const VkBufferImageCopy* regions) {
    for (uint32_t i = 0; i < count; i++) {
        gCounts.uploads++;
        gCounts.uploadBytes += regions[i].imageExtent.width * regions[i].imageExtent.height * 4;
        if (regions[i].bufferOffset % 4) REFUSE("copy buffer to image: offset %llu", (unsigned long long)regions[i].bufferOffset);
    }
    gRealCmdCopyBufferToImage(cb, buffer, image, layout, count, regions);
}

static PFN_vkCmdCopyImageToBuffer gRealCmdCopyImageToBuffer;
static void VKAPI_CALL CheckCopyImageToBuffer(VkCommandBuffer cb, VkImage image, VkImageLayout layout, VkBuffer buffer,
                                              uint32_t count, const VkBufferImageCopy* regions) {
    gCounts.downloads += count;
    gRealCmdCopyImageToBuffer(cb, image, layout, buffer, count, regions);
}

static bool WholeLevel(const ImageInfo& im, uint32_t level, VkOffset3D o, VkExtent3D e) {
    return !o.x && !o.y && e.width == std::max(1u, im.width >> level) && e.height == std::max(1u, im.height >> level);
}

static PFN_vkCmdCopyImage gRealCmdCopyImage;
static void VKAPI_CALL CheckCopyImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl,
                                      uint32_t count, const VkImageCopy* regions) {
    for (uint32_t i = 0; i < count; i++) {
        gCounts.copies++;
        const ImageInfo& s = gImages[src];
        const ImageInfo& d = gImages[dst];
        const VkImageCopy& r = regions[i];
        if (s.format == VK_FORMAT_D24_UNORM_S8_UINT) REFUSE("copy image: depth");
        const bool whole = WholeLevel(s, r.srcSubresource.mipLevel, r.srcOffset, r.extent) &&
                           WholeLevel(d, r.dstSubresource.mipLevel, r.dstOffset, r.extent);
        if (!whole && !(Is8888(s.format) && Is8888(d.format)))
            printf("note: copy image of part of a level, formats %d to %d, on the CPU\n", s.format, d.format);
    }
    gRealCmdCopyImage(cb, src, sl, dst, dl, count, regions);
}

static PFN_vkCmdBlitImage gRealCmdBlitImage;
static void VKAPI_CALL CheckBlitImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst, VkImageLayout dl,
                                      uint32_t count, const VkImageBlit* regions, VkFilter filter) {
    for (uint32_t i = 0; i < count; i++) {
        gCounts.blits++;
        const ImageInfo& s = gImages[src];
        const ImageInfo& d = gImages[dst];
        const VkImageBlit& r = regions[i];
        const int w = abs(r.dstOffsets[1].x - r.dstOffsets[0].x), h = abs(r.dstOffsets[1].y - r.dstOffsets[0].y);
        const bool gpu = s.format == d.format && Is8888(s.format) && !r.srcSubresource.mipLevel &&
                         !r.dstSubresource.mipLevel && w > 16 && h > 16;
        auto whole = [](const ImageInfo& im, uint32_t level, const VkOffset3D* o) {
            return !o[0].x && !o[0].y && (uint32_t)o[1].x == std::max(1u, im.width >> level) &&
                   (uint32_t)o[1].y == std::max(1u, im.height >> level);
        };
        const bool cpu = s.format == d.format && whole(s, r.srcSubresource.mipLevel, r.srcOffsets) &&
                         whole(d, r.dstSubresource.mipLevel, r.dstOffsets);
        if (!gpu && !cpu)
            REFUSE("blit image: format %d level %u to %d level %u, %dx%d", s.format, r.srcSubresource.mipLevel,
                   d.format, r.dstSubresource.mipLevel, w, h);
    }
    gRealCmdBlitImage(cb, src, sl, dst, dl, count, regions, filter);
}

static PFN_vkCmdResolveImage gRealCmdResolveImage;
static void VKAPI_CALL CheckResolveImage(VkCommandBuffer cb, VkImage src, VkImageLayout sl, VkImage dst,
                                         VkImageLayout dl, uint32_t count, const VkImageResolve* regions) {
    for (uint32_t i = 0; i < count; i++) {
        gCounts.resolves++;
        if (!WholeLevel(gImages[src], 0, regions[i].srcOffset, regions[i].extent)) REFUSE("resolve image: part of it");
    }
    gRealCmdResolveImage(cb, src, sl, dst, dl, count, regions);
}

static PFN_vkCmdClearAttachments gRealCmdClearAttachments;
static void VKAPI_CALL CountClearAttachments(VkCommandBuffer cb, uint32_t count, const VkClearAttachment* a,
                                             uint32_t rects, const VkClearRect* r) {
    gCounts.clears += rects;
    gRealCmdClearAttachments(cb, count, a, rects, r);
}

static PFN_vkCmdDraw gRealCmdDraw;
static void VKAPI_CALL CountDraw(VkCommandBuffer cb, uint32_t v, uint32_t i, uint32_t fv, uint32_t fi) {
    gCounts.draws++;
    gRealCmdDraw(cb, v, i, fv, fi);
}
static PFN_vkCmdDrawIndexed gRealCmdDrawIndexed;
static void VKAPI_CALL CountDrawIndexed(VkCommandBuffer cb, uint32_t n, uint32_t i, uint32_t fi, int32_t vo, uint32_t f) {
    gCounts.draws++;
    gRealCmdDrawIndexed(cb, n, i, fi, vo, f);
}
static PFN_vkCmdBindPipeline gRealCmdBindPipeline;
static void VKAPI_CALL CountBindPipeline(VkCommandBuffer cb, VkPipelineBindPoint bp, VkPipeline p) {
    gCounts.binds++;
    gRealCmdBindPipeline(cb, bp, p);
}

// Skia's SkSL for each pipeline, as text, to <out>/sksl_NNN.txt (in the order pipelines are made, not the modules').
class SkSLDump : public GrContextOptions::PersistentCache {
public:
    sk_sp<SkData> load(const SkData&) override { return nullptr; }
    void store(const SkData&, const SkData& data, const SkString&) override {
        char name[512];
        snprintf(name, sizeof name, "%s/sksl_%03d.txt", gOut.c_str(), fCount++);
        if (FILE* f = fopen(name, "wb")) {
            fwrite(data.data(), 1, data.size(), f);
            fclose(f);
        }
    }
    int fCount = 0;
};

static PFN_vkGetInstanceProcAddr gGetInstanceProc;
static PFN_vkCreateShaderModule gRealCreateShaderModule;
static int gModules;

static VkResult VKAPI_CALL DumpShaderModule(VkDevice device, const VkShaderModuleCreateInfo* info,
                                            const VkAllocationCallbacks* alloc, VkShaderModule* module) {
#ifndef __XSDK__
    char name[512];
    snprintf(name, sizeof name, "%s/%03d.spv", gOut.c_str(), gModules);
    if (FILE* f = fopen(name, "wb")) {
        fwrite(info->pCode, 1, info->codeSize, f);
        fclose(f);
    }
#endif
    gModules++;
    const double start = Now();
    VkResult r = gRealCreateShaderModule(device, info, alloc, module);
    gModuleMs += Now() - start;
    if (r != VK_SUCCESS) printf("shader module %d: vkCreateShaderModule returned %d\n", gModules - 1, r);
    return r;
}

// One VkDeviceMemory an allocation, as vulkan4xenon would be given.
class SimpleAllocator : public skgpu::VulkanMemoryAllocator {
public:
    SimpleAllocator(VkPhysicalDevice phys, VkDevice device, PFN_vkGetDeviceProcAddr gdpa,
                    PFN_vkGetPhysicalDeviceMemoryProperties gpmp)
            : fDevice(device) {
        gpmp(phys, &fProps);
#define LOAD(n) n = (PFN_##n)gdpa(device, #n)
        LOAD(vkAllocateMemory); LOAD(vkFreeMemory); LOAD(vkMapMemory); LOAD(vkUnmapMemory);
        LOAD(vkGetImageMemoryRequirements); LOAD(vkGetBufferMemoryRequirements);
        LOAD(vkBindImageMemory); LOAD(vkBindBufferMemory);
#undef LOAD
    }
    VkResult allocateImageMemory(VkImage image, uint32_t, skgpu::VulkanBackendMemory* memory) override {
        VkMemoryRequirements req;
        vkGetImageMemoryRequirements(fDevice, image, &req);
        VkResult r = allocate(req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memory);
        if (r == VK_SUCCESS) r = vkBindImageMemory(fDevice, image, fAllocs[*memory].memory, 0);
        return r;
    }
    VkResult allocateBufferMemory(VkBuffer buffer, BufferUsage usage, uint32_t,
                                  skgpu::VulkanBackendMemory* memory) override {
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(fDevice, buffer, &req);
        VkMemoryPropertyFlags want = usage == BufferUsage::kGpuOnly
                ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        VkResult r = allocate(req, want, memory);
        if (r == VK_SUCCESS) r = vkBindBufferMemory(fDevice, buffer, fAllocs[*memory].memory, 0);
        return r;
    }
    void getAllocInfo(const skgpu::VulkanBackendMemory& memory, skgpu::VulkanAlloc* alloc) const override {
        const Alloc& a = fAllocs.at(memory);
        alloc->fMemory = a.memory;
        alloc->fOffset = 0;
        alloc->fSize = a.size;
        alloc->fFlags = a.mappable ? skgpu::VulkanAlloc::kMappable_Flag : 0;
        alloc->fBackendMemory = memory;
    }
    VkResult mapMemory(const skgpu::VulkanBackendMemory& memory, void** data) override {
        return vkMapMemory(fDevice, fAllocs[memory].memory, 0, VK_WHOLE_SIZE, 0, data);
    }
    void unmapMemory(const skgpu::VulkanBackendMemory& memory) override {
        vkUnmapMemory(fDevice, fAllocs[memory].memory);
    }
    void freeMemory(const skgpu::VulkanBackendMemory& memory) override {
        vkFreeMemory(fDevice, fAllocs[memory].memory, nullptr);
        fAllocs.erase(memory);
    }
    std::pair<uint64_t, uint64_t> totalAllocatedAndUsedMemory() const override { return {0, 0}; }

private:
    struct Alloc { VkDeviceMemory memory; VkDeviceSize size; bool mappable; };
    VkResult allocate(const VkMemoryRequirements& req, VkMemoryPropertyFlags want,
                      skgpu::VulkanBackendMemory* memory) {
        for (int pass = 0; pass < 2; pass++) {
            for (uint32_t i = 0; i < fProps.memoryTypeCount; i++) {
                VkMemoryPropertyFlags flags = fProps.memoryTypes[i].propertyFlags;
                if (!(req.memoryTypeBits & (1u << i)) || (pass == 0 && (flags & want) != want)) continue;
                VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, i};
                VkDeviceMemory m;
                if (VkResult r = vkAllocateMemory(fDevice, &info, nullptr, &m); r != VK_SUCCESS) return r;
                *memory = ++fNext;
                fAllocs[*memory] = {m, req.size, (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0};
                return VK_SUCCESS;
            }
        }
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    VkDevice fDevice;
    VkPhysicalDeviceMemoryProperties fProps;
    std::map<skgpu::VulkanBackendMemory, Alloc> fAllocs;
    skgpu::VulkanBackendMemory fNext = 0;
    PFN_vkAllocateMemory vkAllocateMemory; PFN_vkFreeMemory vkFreeMemory; PFN_vkMapMemory vkMapMemory;
    PFN_vkUnmapMemory vkUnmapMemory; PFN_vkGetImageMemoryRequirements vkGetImageMemoryRequirements;
    PFN_vkGetBufferMemoryRequirements vkGetBufferMemoryRequirements; PFN_vkBindImageMemory vkBindImageMemory;
    PFN_vkBindBufferMemory vkBindBufferMemory;
};

// Bytes in the colour type's order, as a codec writes them: an SkColor stored as an integer has its bytes the other
// way round on the console, where skia-xsdk.patch keeps BGRA's bytes B, G, R, A in memory as on a little-endian CPU.
static sk_sp<SkImage> Cover(int w, int h) {
    SkBitmap bitmap;
    bitmap.allocN32Pixels(w, h);
    const bool bgra = bitmap.colorType() == kBGRA_8888_SkColorType;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t r = x * 255 / w, g = y * 255 / h, b = (x ^ y) & 255;
            uint8_t* p = (uint8_t*)bitmap.getAddr32(x, y);
            p[0] = bgra ? b : r;
            p[1] = g;
            p[2] = bgra ? r : b;
            p[3] = 255;
        }
    bitmap.setImmutable();
    return bitmap.asImage();
}

// One frame of the bench's tiles scene, roughly: 14 tiles, each a cover scaled into it at a fractional x, a gradient
// over its foot, a two-line caption, the whole tile in an opacity layer (Avalonia's Opacity).
static void Tiles(SkCanvas* c, sk_sp<SkTypeface> face, sk_sp<SkImage> cover, bool layered = true) {
    c->clear(0xFF101820);
    SkFont font(face, 17);
    SkColor fade[2] = {0x00000000, 0xE0000000};
    for (int i = 0; i < 14; i++) {
        const float x = 24.4f + (i % 7) * 194, y = 24 + (i / 7) * 250;
        SkPaint layer;
        layer.setAlphaf(i == 3 ? 1.0f : 0.85f);
        if (layered) c->saveLayer(SkRect::MakeXYWH(x, y, 176, 232), &layer);
        c->drawImageRect(cover, SkRect::MakeXYWH(x, y, 176, 232), SkSamplingOptions(SkFilterMode::kLinear), nullptr);
        SkPoint pts[2] = {{x, y + 140}, {x, y + 232}};
        SkPaint g;
        g.setShader(SkGradientShader::MakeLinear(pts, fade, nullptr, 2, SkTileMode::kClamp));
        c->drawRect(SkRect::MakeXYWH(x, y + 140, 176, 92), g);
        SkPaint t;
        t.setAntiAlias(true);
        t.setColor(SK_ColorWHITE);
        char line[64];
        snprintf(line, sizeof line, "Title %d", 200 + i);
        c->drawString(line, x + 8, y + 196, font, t);
        t.setColor(0xFFB0B0B0);
        c->drawString("Arcade (34)", x + 8, y + 218, font, t);
        if (layered) c->restore();
    }
}

#ifdef __XSDK__
// Frames as Avalonia's compositor makes them, on the display: a kept layer (an offscreen render target) redrawn inside
// a dirty rectangle alone, the shelf scrolling, no clear past it, so the pass loads what the layer holds; then the
// layer drawn into the swapchain image acquired, flushed for present and presented (FIFO, so at the display's rate).
static void Present(GrDirectContext* ctx, VkInstance instance, VkPhysicalDevice phys, VkDevice device, VkQueue queue,
                    sk_sp<SkTypeface> face, sk_sp<SkImage> cover) {
    uint32_t count = 1;
    VkDisplayPropertiesKHR display;
    if (vkGetPhysicalDeviceDisplayPropertiesKHR(phys, &count, &display) != VK_SUCCESS || !count) {
        printf("present: no display\n");
        return;
    }
    count = 1;
    VkDisplayModePropertiesKHR mode;
    vkGetDisplayModePropertiesKHR(phys, display.display, &count, &mode);
    VkDisplaySurfaceCreateInfoKHR surfaceInfo = {VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR};
    surfaceInfo.displayMode = mode.displayMode;
    surfaceInfo.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    surfaceInfo.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
    surfaceInfo.imageExtent = mode.parameters.visibleRegion;
    VkSurfaceKHR vkSurface;
    if (vkCreateDisplayPlaneSurfaceKHR(instance, &surfaceInfo, nullptr, &vkSurface) != VK_SUCCESS) {
        printf("present: no surface\n");
        return;
    }
    VkSwapchainCreateInfoKHR swapInfo = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    swapInfo.surface = vkSurface;
    swapInfo.minImageCount = 2;
    swapInfo.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    swapInfo.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    swapInfo.imageExtent = {1280, 720};
    swapInfo.imageArrayLayers = 1;
    swapInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    swapInfo.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    swapInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    swapInfo.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    swapInfo.clipped = VK_TRUE;
    VkSwapchainKHR swapchain;
    if (VkResult r = vkCreateSwapchainKHR(device, &swapInfo, nullptr, &swapchain); r != VK_SUCCESS) {
        printf("present: vkCreateSwapchainKHR returned %d\n", r);
        return;
    }
    VkImage images[4];
    count = 4;
    vkGetSwapchainImagesKHR(device, swapchain, &count, images);
    sk_sp<SkSurface> targets[4];
    for (uint32_t i = 0; i < count; i++) {
        GrVkImageInfo info;
        info.fImage = images[i];
        info.fImageTiling = VK_IMAGE_TILING_OPTIMAL;
        info.fImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        info.fFormat = VK_FORMAT_B8G8R8A8_UNORM;
        // Skia wants transfer bits on every image (check_image_info); the swapchain's images are drawn into only, never
        // copied to or from, so claiming them here costs nothing.
        info.fImageUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        info.fSampleCount = 1;
        info.fLevelCount = 1;
        GrBackendRenderTarget target = GrBackendRenderTargets::MakeVk(1280, 720, info);
        targets[i] = SkSurfaces::WrapBackendRenderTarget(ctx, target, kTopLeft_GrSurfaceOrigin,
                                                         kBGRA_8888_SkColorType, nullptr, nullptr);
        if (!targets[i]) {
            printf("present: swapchain image %u not wrapped\n", i);
            return;
        }
    }
    VkSemaphoreCreateInfo semInfo = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquired, rendered;
    vkCreateSemaphore(device, &semInfo, nullptr, &acquired);
    vkCreateSemaphore(device, &semInfo, nullptr, &rendered);

    sk_sp<SkSurface> layer = SkSurfaces::RenderTarget(ctx, skgpu::Budgeted::kNo,
                                                      SkImageInfo::Make(1280, 720, kBGRA_8888_SkColorType,
                                                                        kPremul_SkAlphaType));
    Tiles(layer->getCanvas(), face, cover, true);  // the whole layer once
    const SkRect shelf = SkRect::MakeXYWH(0, 0, 1280, 520);
    for (int dirty = 1; dirty >= 0; dirty--) {
        const int frames = 120;
        double tRecord = 0, tCompose = 0, tFlush = 0, tAcquire = 0, tPresent = 0;
        double start = 0;
        for (int i = -10; i < frames; i++) {
            if (i == 0) {
                tRecord = tCompose = tFlush = tAcquire = tPresent = 0;
                start = Now();
            }
            const double t0 = Now();
            uint32_t index;
            if (VkResult r = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
                r != VK_SUCCESS) {
                printf("present: vkAcquireNextImageKHR returned %d\n", r);
                return;
            }
            const double t1 = Now();
            // The shelf, a step along each frame, inside its rectangle (or the whole frame, cleared).
            SkCanvas* c = layer->getCanvas();
            c->save();
            if (dirty) c->clipRect(shelf);
            c->translate(-(float)((i * 7) % 194), 0);
            Tiles(c, face, cover, true);
            c->restore();
            const double t2 = Now();
            SkSurface* target = targets[index].get();
            GrBackendSemaphore wait;
            wait.initVulkan(acquired);
            target->wait(1, &wait, false);
            sk_sp<SkImage> frame = layer->makeImageSnapshot();
            target->getCanvas()->drawImage(frame, 0, 0);
            frame.reset();
            const double t3 = Now();
            GrBackendSemaphore signal;
            signal.initVulkan(rendered);
            GrFlushInfo flushInfo;
            flushInfo.fNumSemaphores = 1;
            flushInfo.fSignalSemaphores = &signal;
            ctx->flush(layer.get(), SkSurfaces::BackendSurfaceAccess::kNoAccess, GrFlushInfo());
            ctx->flush(target, SkSurfaces::BackendSurfaceAccess::kPresent, flushInfo);
            ctx->submit();
            const double t4 = Now();
            VkPresentInfoKHR presentInfo = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
            presentInfo.waitSemaphoreCount = 1;
            presentInfo.pWaitSemaphores = &rendered;
            presentInfo.swapchainCount = 1;
            presentInfo.pSwapchains = &swapchain;
            presentInfo.pImageIndices = &index;
            if (VkResult r = vkQueuePresentKHR(queue, &presentInfo); r != VK_SUCCESS) {
                printf("present: vkQueuePresentKHR returned %d\n", r);
                return;
            }
            const double t5 = Now();
            tAcquire += t1 - t0;
            tRecord += t2 - t1;
            tCompose += t3 - t2;
            tFlush += t4 - t3;
            tPresent += t5 - t4;
        }
        const double period = (Now() - start) / frames;
        printf("present %s: %.2f ms a frame (%.1f fps): acquire %.2f, recording %.2f, composing %.2f, flushing %.2f, "
               "presenting %.2f\n", dirty ? "of the shelf's rectangle" : "of whole frames", period, 1000 / period,
               tAcquire / frames, tRecord / frames, tCompose / frames, tFlush / frames, tPresent / frames);
    }
    ctx->flushAndSubmit(GrSyncCpu::kYes);
    // What the display shows, read back.
    SkBitmap shown;
    shown.allocPixels(SkImageInfo::Make(1280, 720, kBGRA_8888_SkColorType, kPremul_SkAlphaType));
    layer->readPixels(shown, 0, 0);
    SkFILEWStream f((gOut + "/gpu_present_layer.png").c_str());
    SkPngEncoder::Encode(&f, shown.pixmap(), {});
}
#endif

// The kinds of draw the scenes make, each on its own so that a refused shader can be told by its number.
static void Scene(SkCanvas* c, sk_sp<SkTypeface> face, sk_sp<SkImage> gpuCover, int step) {
    SkPaint p;
    p.setAntiAlias(true);
    SkFont font(face, 17);
    SkPoint pts[2] = {{0, 0}, {176, 232}};
    SkColor colors[2] = {SK_ColorRED, SK_ColorBLUE};
    SkColor fade[2] = {0x00000000, 0xE0000000};
    switch (step) {
    case 0: c->clear(SK_ColorWHITE); break;
    case 1: p.setColor(SK_ColorGREEN); p.setAntiAlias(false); c->drawRect({10, 10, 300, 200}, p); break;
    case 2: p.setColor(SK_ColorBLUE); c->drawRRect(SkRRect::MakeRectXY({10, 10, 300, 200}, 12, 12), p); break;
    case 3: p.setColor(SK_ColorMAGENTA); c->drawCircle(100, 100, 10, p); break;
    case 4: p.setShader(SkGradientShader::MakeLinear(pts, colors, nullptr, 2, SkTileMode::kClamp));
            c->drawRect({0, 0, 176, 232}, p); break;
    case 5: p.setShader(SkGradientShader::MakeLinear(pts, fade, nullptr, 2, SkTileMode::kClamp));
            c->drawRRect(SkRRect::MakeRectXY({0, 0, 800, 440}, 12, 12), p); break;
    case 6: p.setShader(SkGradientShader::MakeRadial({100, 100}, 80, colors, nullptr, 2, SkTileMode::kClamp));
            c->drawRect({0, 0, 200, 200}, p); break;
    case 7: c->drawImageRect(gpuCover, {10.3f, 10, 186.3f, 251}, SkSamplingOptions(SkFilterMode::kLinear), &p); break;
    case 8: c->drawImageRect(gpuCover, {10, 10, 186, 251}, SkSamplingOptions(SkFilterMode::kNearest), nullptr); break;
    case 9: p.setAlphaf(0.75f); c->drawImage(gpuCover, 20.5f, 20, SkSamplingOptions(SkFilterMode::kLinear), &p); break;
    case 10: c->drawImageRect(gpuCover, {10, 10, 186, 251},
                              SkSamplingOptions(SkFilterMode::kLinear, SkMipmapMode::kLinear), nullptr); break;
    case 11: p.setColor(SK_ColorBLACK); c->drawString("Title 246 (34)", 20, 40, font, p); break;
    case 12: { SkFont big(face, 48); big.setSubpixel(true); big.setEdging(SkFont::Edging::kSubpixelAntiAlias);
               p.setColor(SK_ColorWHITE); c->drawString("Every pixel, every frame", 20, 300, big, p); break; }
    case 13: { SkFont huge(face, 300); p.setColor(SK_ColorBLACK); c->drawString("Ag", 20, 600, huge, p); break; }
    case 14: { SkPaint layer; layer.setAlphaf(0.75f); c->saveLayer(SkRect{0, 0, 176, 232}, &layer);
               p.setColor(SK_ColorRED); c->drawRect({0, 0, 176, 232}, p); c->restore(); break; }
    case 15: p.setMaskFilter(SkMaskFilter::MakeBlur(kNormal_SkBlurStyle, 6)); p.setColor(0x80000000);
             c->drawRRect(SkRRect::MakeRectXY({40, 40, 840, 480}, 12, 12), p); break;
    case 16: { c->save(); c->clipRRect(SkRRect::MakeRectXY({10, 10, 200, 200}, 16, 16), true);
               p.setColor(SK_ColorCYAN); c->drawRect({0, 0, 300, 300}, p); c->restore(); break; }
    case 17: { SkPath star; for (int i = 0; i < 5; i++) { float a = i * 4 * 3.14159f / 5;
               SkPoint pt = {200 + 100 * sinf(a), 200 - 100 * cosf(a)}; i ? star.lineTo(pt) : star.moveTo(pt); }
               star.close(); p.setColor(SK_ColorYELLOW); c->drawPath(star, p); break; }
    case 18: p.setStyle(SkPaint::kStroke_Style); p.setStrokeWidth(4); p.setColor(SK_ColorDKGRAY);
             c->drawRRect(SkRRect::MakeRectXY({10, 10, 186, 242}, 0, 0), p); break;
    case 19: { SkPath curve; curve.moveTo(10, 10); curve.cubicTo(200, 0, 0, 300, 300, 300);
               p.setStyle(SkPaint::kStroke_Style); p.setStrokeWidth(3); c->drawPath(curve, p); break; }
    case 20: c->save(); c->translate(100.4f, 0); c->scale(1.06f, 1.06f);
             c->drawImage(gpuCover, 0, 0, SkSamplingOptions(SkFilterMode::kLinear)); c->restore(); break;
    case 21: p.setBlendMode(SkBlendMode::kSrc); p.setColor(0x80FF0000); c->drawRect({0, 0, 100, 100}, p); break;
    case 22: { SkPaint a; a.setColor(0xFF00FF00); a.setAntiAlias(true);
               for (int i = 0; i < 120; i++) c->drawCircle(120 + i % 12 * 80, 80 + i / 12 * 58, 10, a); break; }
    // A blend that reads the destination (Skia copies it, there being no input attachments).
    case 23: p.setBlendMode(SkBlendMode::kOverlay); p.setColor(0xC0FF8000);
             c->drawRRect(SkRRect::MakeRectXY({200.5f, 100.5f, 500, 400}, 20, 20), p); break;
    case 24: Tiles(c, face, gpuCover); break;
    }
}

int main(int argc, char** argv) {
#ifdef __XSDK__
    gOut = "/game:/out";
    gGetInstanceProc = vkGetInstanceProcAddr;
    const char* fontDir = "/game:/fonts/";
#else
    setvbuf(stdout, nullptr, _IONBF, 0);
    gOut = argc > 1 ? argv[1] : "spv";
    void* lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) { puts("no libvulkan"); return 1; }
    gGetInstanceProc = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr");
    const char* fontDir = "/usr/share/fonts/truetype/dejavu/";
#endif
    auto createInstance = (PFN_vkCreateInstance)gGetInstanceProc(nullptr, "vkCreateInstance");
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "probe", 0, "probe", 0, VK_API_VERSION_1_0};
#ifdef __XSDK__
    // The display's extensions, as xenon_display.c makes its device: Skia draws on the device that presents.
    const char* instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME};
    const char* deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 2,
                                instanceExtensions};
#else
    VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr};
#endif
    VkInstance instance;
    if (createInstance(&ici, nullptr, &instance) != VK_SUCCESS) { puts("no instance"); return 1; }
#define IPROC(n) auto n = (PFN_##n)gGetInstanceProc(instance, #n)
    IPROC(vkEnumeratePhysicalDevices); IPROC(vkCreateDevice); IPROC(vkGetDeviceProcAddr);
    IPROC(vkGetPhysicalDeviceQueueFamilyProperties); IPROC(vkGetPhysicalDeviceMemoryProperties);
    IPROC(vkGetPhysicalDeviceProperties);
    uint32_t count = 1;
    VkPhysicalDevice phys;
    vkEnumeratePhysicalDevices(instance, &count, &phys);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(phys, &props);
    printf("device: %s\n", props.deviceName);
    float priority = 1;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    VkPhysicalDeviceFeatures features = {};
#ifdef __XSDK__
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qci, 0, nullptr, 1, deviceExtensions,
                              &features};
#else
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &qci, 0, nullptr, 0, nullptr, &features};
#endif
    VkDevice device;
    if (vkCreateDevice(phys, &dci, nullptr, &device) != VK_SUCCESS) { puts("no device"); return 1; }
    gRealCreateShaderModule = (PFN_vkCreateShaderModule)vkGetDeviceProcAddr(device, "vkCreateShaderModule");
    auto getDeviceQueue = (PFN_vkGetDeviceQueue)vkGetDeviceProcAddr(device, "vkGetDeviceQueue");
    VkQueue queue;
    getDeviceQueue(device, 0, 0, &queue);

    skgpu::VulkanExtensions extensions;
    GrVkBackendContext backend;
    backend.fInstance = instance;
    backend.fPhysicalDevice = phys;
    backend.fDevice = device;
    backend.fQueue = queue;
    backend.fGraphicsQueueIndex = 0;
    backend.fMaxAPIVersion = VK_API_VERSION_1_0;
    backend.fVkExtensions = &extensions;
    backend.fDeviceFeatures = &features;
    backend.fMemoryAllocator = sk_make_sp<SimpleAllocator>(phys, device, vkGetDeviceProcAddr,
                                                           vkGetPhysicalDeviceMemoryProperties);
#define DPROC(n) gReal##n = (PFN_vk##n)vkGetDeviceProcAddr(device, "vk" #n)
    DPROC(CreateGraphicsPipelines); DPROC(CreateRenderPass); DPROC(CreateImage); DPROC(CreateDescriptorSetLayout);
    DPROC(CreatePipelineLayout); DPROC(CreateBufferView); DPROC(CreateSampler); DPROC(CreateFramebuffer);
    DPROC(CmdBeginRenderPass); DPROC(CmdCopyBufferToImage); DPROC(CmdCopyImageToBuffer); DPROC(CmdCopyImage);
    DPROC(CmdBlitImage); DPROC(CmdResolveImage); DPROC(CmdClearAttachments); DPROC(CmdDraw); DPROC(CmdDrawIndexed);
    DPROC(CmdBindPipeline);
#undef DPROC
    static const struct { const char* name; PFN_vkVoidFunction fn; } kOurs[] = {
        {"vkCreateShaderModule", (PFN_vkVoidFunction)DumpShaderModule},
        {"vkCreateGraphicsPipelines", (PFN_vkVoidFunction)CheckGraphicsPipelines},
        {"vkCreateRenderPass", (PFN_vkVoidFunction)CheckRenderPass},
        {"vkCreateImage", (PFN_vkVoidFunction)CheckImage},
        {"vkCreateDescriptorSetLayout", (PFN_vkVoidFunction)CheckDescriptorSetLayout},
        {"vkCreatePipelineLayout", (PFN_vkVoidFunction)CheckPipelineLayout},
        {"vkCreateBufferView", (PFN_vkVoidFunction)CheckBufferView},
        {"vkCreateSampler", (PFN_vkVoidFunction)CheckSampler},
        {"vkCreateFramebuffer", (PFN_vkVoidFunction)CheckFramebuffer},
        {"vkCmdBeginRenderPass", (PFN_vkVoidFunction)CheckBeginRenderPass},
        {"vkCmdCopyBufferToImage", (PFN_vkVoidFunction)CheckCopyBufferToImage},
        {"vkCmdCopyImageToBuffer", (PFN_vkVoidFunction)CheckCopyImageToBuffer},
        {"vkCmdCopyImage", (PFN_vkVoidFunction)CheckCopyImage},
        {"vkCmdBlitImage", (PFN_vkVoidFunction)CheckBlitImage},
        {"vkCmdResolveImage", (PFN_vkVoidFunction)CheckResolveImage},
        {"vkCmdClearAttachments", (PFN_vkVoidFunction)CountClearAttachments},
        {"vkCmdDraw", (PFN_vkVoidFunction)CountDraw},
        {"vkCmdDrawIndexed", (PFN_vkVoidFunction)CountDrawIndexed},
        {"vkCmdBindPipeline", (PFN_vkVoidFunction)CountBindPipeline},
        {"vkGetPhysicalDeviceProperties", (PFN_vkVoidFunction)v4x_GetPhysicalDeviceProperties},
        {"vkGetPhysicalDeviceFeatures", (PFN_vkVoidFunction)v4x_GetPhysicalDeviceFeatures},
        {"vkGetPhysicalDeviceFormatProperties", (PFN_vkVoidFunction)v4x_GetPhysicalDeviceFormatProperties},
        {"vkGetPhysicalDeviceImageFormatProperties", (PFN_vkVoidFunction)v4x_GetPhysicalDeviceImageFormatProperties},
        {"vkEnumerateDeviceExtensionProperties", (PFN_vkVoidFunction)v4x_EnumerateDeviceExtensionProperties},
    };
    backend.fGetProc = [&](const char* name, VkInstance inst, VkDevice dev) -> PFN_vkVoidFunction {
        gProcNames.insert(name);
        for (const auto& o : kOurs)
            if (!strcmp(name, o.name)) return o.fn;
        if (dev != VK_NULL_HANDLE) return vkGetDeviceProcAddr(dev, name);
        return gGetInstanceProc(inst, name);
    };
    VkPhysicalDeviceProperties v4xProps;
    v4x_GetPhysicalDeviceProperties(phys, &v4xProps);
    backend.fMaxAPIVersion = v4xProps.apiVersion;
    GrContextOptions options;
    SkSLDump sksl;
    options.fPersistentCache = &sksl;
    options.fShaderCacheStrategy = GrContextOptions::ShaderCacheStrategy::kSkSL;
    options.fDisableTessellationPathRenderer = true;  // its shaders don't go through xost (CONSOLE.md)
    sk_sp<GrDirectContext> ctx = GrDirectContext::MakeVulkan(backend, options);
    if (!ctx) { puts("no Skia context"); return 1; }
    sk_sp<SkFontMgr> fonts = SkFontMgr_New_Custom_Directory(fontDir);
    sk_sp<SkTypeface> face = fonts->legacyMakeTypeface("DejaVu Sans", SkFontStyle());
    sk_sp<SkSurface> surface = SkSurfaces::RenderTarget(ctx.get(), skgpu::Budgeted::kNo,
                                                        SkImageInfo::MakeN32Premul(1280, 720));
    if (!surface) { puts("no surface"); return 1; }
    // The same steps drawn on the CPU, to compare the GPU's pixels with.
    const SkImageInfo info = SkImageInfo::MakeN32Premul(1280, 720);
    sk_sp<SkSurface> raster = SkSurfaces::Raster(info);
    sk_sp<SkImage> cover = Cover(219, 300);
    sk_sp<SkImage> gpuCover = SkImages::TextureFromImage(ctx.get(), cover);
    SkBitmap gpuPixels, cpuPixels;
    gpuPixels.allocPixels(info);
    cpuPixels.allocPixels(info);
    auto png = [&](const SkBitmap& b, const char* name) {
        SkFILEWStream f((gOut + "/" + name).c_str());
        SkPngEncoder::Encode(&f, b.pixmap(), {});
    };
    for (int step = 0; step <= 24; step++) {
        int before = gModules;
        gCounts = {};
        if (step > 0 && step < 24) {
            surface->getCanvas()->clear(SK_ColorWHITE);
            raster->getCanvas()->clear(SK_ColorWHITE);
        }
        Scene(surface->getCanvas(), face, gpuCover, step);
        ctx->flushAndSubmit(surface.get(), GrSyncCpu::kYes);
        const Counts n = gCounts;
        Scene(raster->getCanvas(), face, cover, step);
        surface->readPixels(gpuPixels, 0, 0);
        raster->readPixels(cpuPixels, 0, 0);
        int off = 0, worst = 0;
        for (int y = 0; y < 720; y++)
            for (int x = 0; x < 1280; x++) {
                const uint32_t a = *gpuPixels.getAddr32(x, y), b = *cpuPixels.getAddr32(x, y);
                int d = 0;
                for (int k = 0; k < 32; k += 8) d = std::max(d, abs(int((a >> k) & 255) - int((b >> k) & 255)));
                worst = std::max(worst, d);
                off += d > 24;
            }
        printf("step %d: modules %d..%d; %d pixels off by more than 24 (worst %d); passes %d (%d part), draws %d, "
               "binds %d, uploads %d (%d KB), downloads %d, copies %d, blits %d, resolves %d, clears %d\n",
               step, before, gModules - 1, off, worst, n.passes, n.smallAreas, n.draws, n.binds, n.uploads,
               n.uploadBytes / 1024, n.downloads, n.copies, n.blits, n.resolves, n.clears);
        if (step > 0) {
            char name[64];
            snprintf(name, sizeof name, "gpu_%02d.png", step);
            png(gpuPixels, name);
            snprintf(name, sizeof name, "cpu_%02d.png", step);
            png(cpuPixels, name);
        }
    }
    printf("%d shader modules made in %.1f ms, %d pipelines in %.1f ms\n", gModules, gModuleMs, gPipelines,
           gPipelineMs);

    // A frame like the tiles scene's, over and over: with its opacity layers and without, on the GPU (what recording
    // and flushing take the CPU; the frame with the GPU waited for) and on the CPU.
    for (int layered = 1; layered >= 0; layered--) {
        const int frames = 60;
        Tiles(surface->getCanvas(), face, gpuCover, layered);  // pipelines made, glyphs uploaded
        ctx->flushAndSubmit(surface.get(), GrSyncCpu::kYes);
        double record = 0, flush = 0;
        const double start = Now();
        for (int i = 0; i < frames; i++) {
            const double t0 = Now();
            Tiles(surface->getCanvas(), face, gpuCover, layered);
            const double t1 = Now();
            ctx->flushAndSubmit(surface.get(), GrSyncCpu::kNo);
            record += t1 - t0;
            flush += Now() - t1;
        }
        ctx->flushAndSubmit(surface.get(), GrSyncCpu::kYes);
        const double unsynced = (Now() - start) / frames;
        const double startSync = Now();
        for (int i = 0; i < frames; i++) {
            Tiles(surface->getCanvas(), face, gpuCover, layered);
            ctx->flushAndSubmit(surface.get(), GrSyncCpu::kYes);
        }
        const double synced = (Now() - startSync) / frames;
        Tiles(raster->getCanvas(), face, cover, layered);
        const double startCpu = Now();
        for (int i = 0; i < frames / 4; i++) Tiles(raster->getCanvas(), face, cover, layered);
        const double cpu = (Now() - startCpu) / (frames / 4);
        printf("tiles %s: GPU %.2f ms a frame (recording %.2f, flushing %.2f), %.2f ms waiting for each; CPU %.2f ms\n",
               layered ? "with layers" : "without layers", unsynced, record / frames, flush / frames, synced, cpu);
    }
#ifdef __XSDK__
    Present(ctx.get(), instance, phys, device, queue, face, gpuCover);
#endif
    surface->readPixels(gpuPixels, 0, 0);
    raster->readPixels(cpuPixels, 0, 0);
    png(gpuPixels, "gpu_tiles.png");
    png(cpuPixels, "cpu_tiles.png");

    if (FILE* f = fopen((gOut + "/procs.txt").c_str(), "w")) {
        for (const std::string& n : gProcNames) fprintf(f, "%s\n", n.c_str());
        fclose(f);
    }
    printf("%d modules, %d refusals\n", gModules, gRefused);
    return 0;
}
