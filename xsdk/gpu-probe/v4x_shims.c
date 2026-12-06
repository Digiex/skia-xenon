// What vulkan4xenon's physical_device.c and format.c need on the PC besides each other (build_v4x_host.sh): image.c's
// attachment, target and sample-count answers, the same as there, and xsdk's log.
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>

#include <vulkan/vulkan.h>

#include "format.h"
#include "image.h"
#include "xsdk/gpu.h"

bool v4x_attachment_format(VkFormat format)
{
	const V4xFormat *const info = v4x_format(format);
	return info && (info->features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
}

uint32_t v4x_target_format(VkFormat format)
{
	const V4xFormat *const info = v4x_format(format);
	return info ? info->target : V4X_NO_TARGET;
}

VkSampleCountFlags v4x_sample_counts(VkFormat format)
{
	const uint32_t target = v4x_target_format(format);
	const bool takes =
		format == VK_FORMAT_D24_UNORM_S8_UINT || target == XSDK_TARGET_8_8_8_8 || target == XSDK_TARGET_2_10_10_10;
	return takes ? V4X_SAMPLE_COUNTS : VK_SAMPLE_COUNT_1_BIT;
}

// For probe.cpp, which can't name XsdkVertexElement: whether vulkan4xenon reads a vertex attribute of this format.
bool v4x_probe_vertex_format(VkFormat format)
{
	XsdkVertexElement element;
	return v4x_format_vertex(format, &element);
}

void xsdk_log_write(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	vfprintf(stderr, format, args);
	va_end(args);
}
