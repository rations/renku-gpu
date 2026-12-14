/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * M5 probe (ARCHITECTURE §10.2): one offscreen render on a chosen Vulkan
 * device, written as a PPM, to compare with lavapipe's.
 *
 *   m5_render list
 *   m5_render render <device name part> <out.ppm>
 *   m5_render compare <a.ppm> <b.ppm>
 *
 * Every command prints the driver's warnings and errors to stderr, through a
 * VK_EXT_debug_utils messenger, when the instance offers that extension:
 * Mesa's drivers report where an error came from that way, and return only a
 * VkResult otherwise.
 *
 * render prints the device, whether it offers timelineSemaphore, then draws
 * m5.vert's square and triangle into a 256x256 R8G8B8A8_UNORM image, copies
 * it to a host-visible buffer, and waits for the copy on a timeline
 * semaphore and a fence, each for at most WAIT_NS.
 *
 * compare passes when no channel of any pixel differs by more than 1. The
 * corners are on whole pixels, so which pixels are covered should match
 * exactly; a difference of 1 allows rounding in the interpolated triangle.
 * (A choice of this probe.)
 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vulkan/vulkan.h>

#include "m5_frag.h"
#include "m5_vert.h"

#define SIZE 256
#define WAIT_NS 5000000000ull

static int failed;

#define CHECK(call) do { \
	VkResult r_ = (call); \
	if (r_ != VK_SUCCESS) { \
		fprintf(stderr, "%s: %d\n", #call, (int)r_); \
		failed = 1; \
		goto out; \
	} \
} while (0)

static const char *
driver_name(VkDriverId id)
{
	switch (id) {
	case VK_DRIVER_ID_MESA_RADV: return "RADV";
	case VK_DRIVER_ID_MESA_LLVMPIPE: return "llvmpipe (lavapipe)";
	default: return "other";
	}
}

static int
contains(const char *haystack, const char *needle)
{
	for (; *haystack; haystack++) {
		size_t i = 0;
		while (needle[i] && haystack[i]
			&& tolower((unsigned char)haystack[i])
				== tolower((unsigned char)needle[i]))
			i++;
		if (!needle[i])
			return 1;
	}
	return 0;
}

static VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;

static VKAPI_ATTR VkBool32 VKAPI_CALL
print_message(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
	VkDebugUtilsMessageTypeFlagsEXT types,
	const VkDebugUtilsMessengerCallbackDataEXT *data, void *user)
{
	(void)types;
	(void)user;
	fprintf(stderr, "vulkan %s: %s\n",
		severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT
			? "error" : "warning",
		data->pMessage != NULL ? data->pMessage : "(no message)");
	return VK_FALSE;
}

static int
has_debug_utils(void)
{
	VkExtensionProperties exts[64];
	uint32_t n = 64;
	VkResult r = vkEnumerateInstanceExtensionProperties(NULL, &n, exts);
	if (r != VK_SUCCESS && r != VK_INCOMPLETE)
		return 0;
	for (uint32_t i = 0; i < n; i++)
		if (strcmp(exts[i].extensionName,
				VK_EXT_DEBUG_UTILS_EXTENSION_NAME) == 0)
			return 1;
	return 0;
}

static VkInstance
make_instance(void)
{
	VkApplicationInfo app = {
		.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
		.pApplicationName = "m5_render",
		.apiVersion = VK_API_VERSION_1_2,
	};
	const char *ext = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
	/* Chained into the instance's creation, it also reports what happens
	 * while the instance is made and destroyed. */
	VkDebugUtilsMessengerCreateInfoEXT messages = {
		.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
		.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT
			| VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
		.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT
			| VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT
			| VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
		.pfnUserCallback = print_message,
	};
	int debug = has_debug_utils();
	VkInstanceCreateInfo info = {
		.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
		.pNext = debug ? &messages : NULL,
		.pApplicationInfo = &app,
		.enabledExtensionCount = debug ? 1 : 0,
		.ppEnabledExtensionNames = debug ? &ext : NULL,
	};
	VkInstance instance = VK_NULL_HANDLE;
	VkResult r = vkCreateInstance(&info, NULL, &instance);
	if (r != VK_SUCCESS) {
		fprintf(stderr, "vkCreateInstance: %d\n", (int)r);
		return VK_NULL_HANDLE;
	}
	if (debug) {
		PFN_vkCreateDebugUtilsMessengerEXT create
			= (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
				instance, "vkCreateDebugUtilsMessengerEXT");
		if (create == NULL
			|| create(instance, &messages, NULL, &messenger) != VK_SUCCESS) {
			fprintf(stderr, "no debug messenger: driver messages not shown\n");
			messenger = VK_NULL_HANDLE;
		}
	}
	return instance;
}

static void
destroy_instance(VkInstance instance)
{
	if (messenger != VK_NULL_HANDLE) {
		PFN_vkDestroyDebugUtilsMessengerEXT destroy
			= (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(
				instance, "vkDestroyDebugUtilsMessengerEXT");
		if (destroy != NULL)
			destroy(instance, messenger, NULL);
		messenger = VK_NULL_HANDLE;
	}
	vkDestroyInstance(instance, NULL);
}

/* Prints one device; returns whether it offers timelineSemaphore. */
static int
describe(VkPhysicalDevice pd)
{
	VkPhysicalDeviceDriverProperties driver = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
	};
	VkPhysicalDeviceProperties2 props = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
		.pNext = &driver,
	};
	VkPhysicalDeviceVulkan12Features f12 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
	};
	VkPhysicalDeviceFeatures2 features = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
		.pNext = &f12,
	};
	vkGetPhysicalDeviceProperties2(pd, &props);
	vkGetPhysicalDeviceFeatures2(pd, &features);
	uint32_t v = props.properties.apiVersion;
	printf("  %s, %04x:%04x, Vulkan %u.%u.%u, driver %s (%s %s), "
		"timelineSemaphore %s\n",
		props.properties.deviceName, props.properties.vendorID,
		props.properties.deviceID, VK_API_VERSION_MAJOR(v),
		VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v),
		driver_name(driver.driverID), driver.driverName,
		driver.driverInfo, f12.timelineSemaphore ? "yes" : "no");
	return f12.timelineSemaphore != 0;
}

static int
list(void)
{
	VkInstance instance = make_instance();
	if (!instance)
		return 1;
	VkPhysicalDevice pds[16];
	uint32_t n = 16;
	VkResult r = vkEnumeratePhysicalDevices(instance, &n, pds);
	if (r != VK_SUCCESS && r != VK_INCOMPLETE) {
		fprintf(stderr, "vkEnumeratePhysicalDevices: %d\n", (int)r);
		destroy_instance(instance);
		return 1;
	}
	printf("%u device(s)\n", n);
	for (uint32_t i = 0; i < n; i++)
		describe(pds[i]);
	destroy_instance(instance);
	return 0;
}

static int
find_memory(VkPhysicalDevice pd, uint32_t bits, VkMemoryPropertyFlags want)
{
	VkPhysicalDeviceMemoryProperties m;
	vkGetPhysicalDeviceMemoryProperties(pd, &m);
	for (uint32_t i = 0; i < m.memoryTypeCount; i++) {
		if ((bits & (1u << i))
			&& (m.memoryTypes[i].propertyFlags & want) == want)
			return (int)i;
	}
	return -1;
}

static int
write_ppm(const char *path, const uint8_t *rgba)
{
	FILE *f = fopen(path, "wb");
	if (!f) {
		perror(path);
		return 1;
	}
	fprintf(f, "P6\n%d %d\n255\n", SIZE, SIZE);
	for (int i = 0; i < SIZE * SIZE; i++)
		fwrite(rgba + 4 * i, 1, 3, f);
	return fclose(f) != 0;
}

static int
render(const char *want, const char *path)
{
	VkInstance instance = make_instance();
	VkDevice dev = VK_NULL_HANDLE;
	VkImage image = VK_NULL_HANDLE;
	VkDeviceMemory image_mem = VK_NULL_HANDLE, buf_mem = VK_NULL_HANDLE;
	VkBuffer buf = VK_NULL_HANDLE;
	VkImageView view = VK_NULL_HANDLE;
	VkRenderPass pass = VK_NULL_HANDLE;
	VkFramebuffer fb = VK_NULL_HANDLE;
	VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
	VkPipelineLayout layout = VK_NULL_HANDLE;
	VkPipeline pipe = VK_NULL_HANDLE;
	VkCommandPool pool = VK_NULL_HANDLE;
	VkSemaphore timeline = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	void *map = NULL;

	if (!instance)
		return 1;

	VkPhysicalDevice pds[16], pd = VK_NULL_HANDLE;
	uint32_t n = 16;
	VkResult er = vkEnumeratePhysicalDevices(instance, &n, pds);
	if (er != VK_SUCCESS && er != VK_INCOMPLETE) {
		fprintf(stderr, "vkEnumeratePhysicalDevices: %d\n", (int)er);
		failed = 1;
		goto out;
	}
	for (uint32_t i = 0; i < n && !pd; i++) {
		VkPhysicalDeviceProperties p;
		vkGetPhysicalDeviceProperties(pds[i], &p);
		if (contains(p.deviceName, want))
			pd = pds[i];
	}
	if (!pd) {
		fprintf(stderr, "no device whose name contains \"%s\" (of %u)\n",
			want, n);
		failed = 1;
		goto out;
	}
	printf("device:\n");
	if (!describe(pd)) {
		fprintf(stderr, "timelineSemaphore not offered\n");
		failed = 1;
		goto out;
	}

	uint32_t qcount = 8, family = UINT32_MAX;
	VkQueueFamilyProperties qf[8];
	vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, qf);
	for (uint32_t i = 0; i < qcount && family == UINT32_MAX; i++) {
		if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
			family = i;
	}
	if (family == UINT32_MAX) {
		fprintf(stderr, "no graphics queue\n");
		failed = 1;
		goto out;
	}

	float priority = 1.0f;
	VkDeviceQueueCreateInfo qinfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = family,
		.queueCount = 1,
		.pQueuePriorities = &priority,
	};
	VkPhysicalDeviceVulkan12Features enable12 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
		.timelineSemaphore = VK_TRUE,
	};
	VkDeviceCreateInfo dinfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.pNext = &enable12,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &qinfo,
	};
	CHECK(vkCreateDevice(pd, &dinfo, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue(dev, family, 0, &queue);

	/* The image, in device memory. */
	VkImageCreateInfo iinfo = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
		.imageType = VK_IMAGE_TYPE_2D,
		.format = VK_FORMAT_R8G8B8A8_UNORM,
		.extent = { SIZE, SIZE, 1 },
		.mipLevels = 1,
		.arrayLayers = 1,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.tiling = VK_IMAGE_TILING_OPTIMAL,
		.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
			| VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
	};
	CHECK(vkCreateImage(dev, &iinfo, NULL, &image));
	VkMemoryRequirements req;
	vkGetImageMemoryRequirements(dev, image, &req);
	int type = find_memory(pd, req.memoryTypeBits,
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
	if (type < 0)
		type = find_memory(pd, req.memoryTypeBits, 0);
	VkMemoryAllocateInfo ainfo = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.allocationSize = req.size,
		.memoryTypeIndex = (uint32_t)type,
	};
	CHECK(vkAllocateMemory(dev, &ainfo, NULL, &image_mem));
	CHECK(vkBindImageMemory(dev, image, image_mem, 0));

	/* The buffer it is copied to, which the CPU reads. */
	VkBufferCreateInfo binfo = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.size = SIZE * SIZE * 4,
		.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
	};
	CHECK(vkCreateBuffer(dev, &binfo, NULL, &buf));
	vkGetBufferMemoryRequirements(dev, buf, &req);
	type = find_memory(pd, req.memoryTypeBits,
		VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT
			| VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	if (type < 0) {
		fprintf(stderr, "no host-visible coherent memory\n");
		failed = 1;
		goto out;
	}
	ainfo.allocationSize = req.size;
	ainfo.memoryTypeIndex = (uint32_t)type;
	CHECK(vkAllocateMemory(dev, &ainfo, NULL, &buf_mem));
	CHECK(vkBindBufferMemory(dev, buf, buf_mem, 0));

	VkImageViewCreateInfo vinfo = {
		.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
		.image = image,
		.viewType = VK_IMAGE_VIEW_TYPE_2D,
		.format = VK_FORMAT_R8G8B8A8_UNORM,
		.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 },
	};
	CHECK(vkCreateImageView(dev, &vinfo, NULL, &view));

	VkAttachmentDescription att = {
		.format = VK_FORMAT_R8G8B8A8_UNORM,
		.samples = VK_SAMPLE_COUNT_1_BIT,
		.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
		.storeOp = VK_ATTACHMENT_STORE_OP_STORE,
		.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
		.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
		.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
		.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
	};
	VkAttachmentReference ref = {
		0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL
	};
	VkSubpassDescription sub = {
		.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
		.colorAttachmentCount = 1,
		.pColorAttachments = &ref,
	};
	/* The render's writes, before the copy reads them. */
	VkSubpassDependency dep = {
		.srcSubpass = 0,
		.dstSubpass = VK_SUBPASS_EXTERNAL,
		.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
		.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT,
		.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
	};
	VkRenderPassCreateInfo rinfo = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
		.attachmentCount = 1,
		.pAttachments = &att,
		.subpassCount = 1,
		.pSubpasses = &sub,
		.dependencyCount = 1,
		.pDependencies = &dep,
	};
	CHECK(vkCreateRenderPass(dev, &rinfo, NULL, &pass));

	VkFramebufferCreateInfo finfo = {
		.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
		.renderPass = pass,
		.attachmentCount = 1,
		.pAttachments = &view,
		.width = SIZE,
		.height = SIZE,
		.layers = 1,
	};
	CHECK(vkCreateFramebuffer(dev, &finfo, NULL, &fb));

	VkShaderModuleCreateInfo sinfo = {
		.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
		.codeSize = sizeof(m5_vert),
		.pCode = m5_vert,
	};
	CHECK(vkCreateShaderModule(dev, &sinfo, NULL, &vs));
	sinfo.codeSize = sizeof(m5_frag);
	sinfo.pCode = m5_frag;
	CHECK(vkCreateShaderModule(dev, &sinfo, NULL, &fs));

	VkPipelineLayoutCreateInfo linfo = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
	};
	CHECK(vkCreatePipelineLayout(dev, &linfo, NULL, &layout));

	VkPipelineShaderStageCreateInfo stages[2] = {
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_VERTEX_BIT, .module = vs,
		  .pName = "main" },
		{ .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
		  .stage = VK_SHADER_STAGE_FRAGMENT_BIT, .module = fs,
		  .pName = "main" },
	};
	VkPipelineVertexInputStateCreateInfo vertex_in = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
	};
	VkPipelineInputAssemblyStateCreateInfo assembly = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
		.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
	};
	VkViewport viewport = { 0, 0, SIZE, SIZE, 0, 1 };
	VkRect2D scissor = { { 0, 0 }, { SIZE, SIZE } };
	VkPipelineViewportStateCreateInfo vp = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
		.viewportCount = 1,
		.pViewports = &viewport,
		.scissorCount = 1,
		.pScissors = &scissor,
	};
	VkPipelineRasterizationStateCreateInfo raster = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
		.polygonMode = VK_POLYGON_MODE_FILL,
		.cullMode = VK_CULL_MODE_NONE,
		.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
		.lineWidth = 1.0f,
	};
	VkPipelineMultisampleStateCreateInfo ms = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
		.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
	};
	VkPipelineColorBlendAttachmentState blend_att = {
		.colorWriteMask = VK_COLOR_COMPONENT_R_BIT
			| VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT
			| VK_COLOR_COMPONENT_A_BIT,
	};
	VkPipelineColorBlendStateCreateInfo blend = {
		.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
		.attachmentCount = 1,
		.pAttachments = &blend_att,
	};
	VkGraphicsPipelineCreateInfo pinfo = {
		.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
		.stageCount = 2,
		.pStages = stages,
		.pVertexInputState = &vertex_in,
		.pInputAssemblyState = &assembly,
		.pViewportState = &vp,
		.pRasterizationState = &raster,
		.pMultisampleState = &ms,
		.pColorBlendState = &blend,
		.layout = layout,
		.renderPass = pass,
		.subpass = 0,
	};
	CHECK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &pinfo, NULL,
		&pipe));

	VkCommandPoolCreateInfo cinfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.queueFamilyIndex = family,
	};
	CHECK(vkCreateCommandPool(dev, &cinfo, NULL, &pool));
	VkCommandBufferAllocateInfo cbinfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};
	VkCommandBuffer cb;
	CHECK(vkAllocateCommandBuffers(dev, &cbinfo, &cb));

	VkCommandBufferBeginInfo begin = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};
	CHECK(vkBeginCommandBuffer(cb, &begin));
	VkClearValue clear = { .color = { { 0.0f, 0.0f, 0.0f, 1.0f } } };
	VkRenderPassBeginInfo rbegin = {
		.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
		.renderPass = pass,
		.framebuffer = fb,
		.renderArea = { { 0, 0 }, { SIZE, SIZE } },
		.clearValueCount = 1,
		.pClearValues = &clear,
	};
	vkCmdBeginRenderPass(cb, &rbegin, VK_SUBPASS_CONTENTS_INLINE);
	vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
	vkCmdDraw(cb, 9, 1, 0, 0);
	vkCmdEndRenderPass(cb);
	VkBufferImageCopy region = {
		.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 },
		.imageExtent = { SIZE, SIZE, 1 },
	};
	vkCmdCopyImageToBuffer(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
		buf, 1, &region);
	VkBufferMemoryBarrier to_host = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_HOST_READ_BIT,
		.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
		.buffer = buf,
		.size = VK_WHOLE_SIZE,
	};
	vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &to_host, 0, NULL);
	CHECK(vkEndCommandBuffer(cb));

	VkSemaphoreTypeCreateInfo tinfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
		.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
		.initialValue = 0,
	};
	VkSemaphoreCreateInfo seminfo = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
		.pNext = &tinfo,
	};
	CHECK(vkCreateSemaphore(dev, &seminfo, NULL, &timeline));
	VkFenceCreateInfo fenceinfo = {
		.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
	};
	CHECK(vkCreateFence(dev, &fenceinfo, NULL, &fence));

	uint64_t signal = 1;
	VkTimelineSemaphoreSubmitInfo tsubmit = {
		.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
		.signalSemaphoreValueCount = 1,
		.pSignalSemaphoreValues = &signal,
	};
	VkSubmitInfo submit = {
		.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
		.pNext = &tsubmit,
		.commandBufferCount = 1,
		.pCommandBuffers = &cb,
		.signalSemaphoreCount = 1,
		.pSignalSemaphores = &timeline,
	};
	CHECK(vkQueueSubmit(queue, 1, &submit, fence));

	VkSemaphoreWaitInfo wait = {
		.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
		.semaphoreCount = 1,
		.pSemaphores = &timeline,
		.pValues = &signal,
	};
	CHECK(vkWaitSemaphores(dev, &wait, WAIT_NS));
	uint64_t value = 0;
	CHECK(vkGetSemaphoreCounterValue(dev, timeline, &value));
	printf("timeline semaphore reached %llu\n", (unsigned long long)value);
	CHECK(vkWaitForFences(dev, 1, &fence, VK_TRUE, WAIT_NS));

	CHECK(vkMapMemory(dev, buf_mem, 0, VK_WHOLE_SIZE, 0, &map));
	if (write_ppm(path, map))
		failed = 1;
	else
		printf("wrote %s\n", path);

out:
	if (map)
		vkUnmapMemory(dev, buf_mem);
	if (dev) {
		vkDeviceWaitIdle(dev);
		vkDestroyFence(dev, fence, NULL);
		vkDestroySemaphore(dev, timeline, NULL);
		vkDestroyCommandPool(dev, pool, NULL);
		vkDestroyPipeline(dev, pipe, NULL);
		vkDestroyPipelineLayout(dev, layout, NULL);
		vkDestroyShaderModule(dev, fs, NULL);
		vkDestroyShaderModule(dev, vs, NULL);
		vkDestroyFramebuffer(dev, fb, NULL);
		vkDestroyRenderPass(dev, pass, NULL);
		vkDestroyImageView(dev, view, NULL);
		vkDestroyBuffer(dev, buf, NULL);
		vkFreeMemory(dev, buf_mem, NULL);
		vkDestroyImage(dev, image, NULL);
		vkFreeMemory(dev, image_mem, NULL);
		vkDestroyDevice(dev, NULL);
	}
	destroy_instance(instance);
	return failed;
}

static uint8_t *
read_ppm(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		perror(path);
		return NULL;
	}
	int w = 0, h = 0, max = 0;
	uint8_t *rgb = NULL;
	if (fscanf(f, "P6 %d %d %d", &w, &h, &max) == 3 && w == SIZE
		&& h == SIZE && max == 255 && fgetc(f) != EOF) {
		rgb = malloc(SIZE * SIZE * 3);
		if (rgb && fread(rgb, 1, SIZE * SIZE * 3, f) != SIZE * SIZE * 3) {
			free(rgb);
			rgb = NULL;
		}
	}
	if (!rgb)
		fprintf(stderr, "%s: not a %dx%d PPM from this probe\n", path,
			SIZE, SIZE);
	fclose(f);
	return rgb;
}

static int
compare(const char *a_path, const char *b_path)
{
	uint8_t *a = read_ppm(a_path), *b = read_ppm(b_path);
	int result = 1;
	if (a && b) {
		int max_diff = 0, differ = 0, covered_a = 0, covered_b = 0;
		for (int i = 0; i < SIZE * SIZE; i++) {
			int pixel_differs = 0;
			if (a[3 * i] | a[3 * i + 1] | a[3 * i + 2])
				covered_a++;
			if (b[3 * i] | b[3 * i + 1] | b[3 * i + 2])
				covered_b++;
			for (int c = 0; c < 3; c++) {
				int d = abs(a[3 * i + c] - b[3 * i + c]);
				if (d > max_diff)
					max_diff = d;
				if (d)
					pixel_differs = 1;
			}
			differ += pixel_differs;
		}
		printf("pixels drawn: %d and %d; pixels that differ: %d; "
			"largest difference in a channel: %d\n", covered_a,
			covered_b, differ, max_diff);
		result = max_diff > 1;
		printf("%s\n", result ? "DIFFERENT" : "MATCH");
	}
	free(a);
	free(b);
	return result;
}

int
main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "list"))
		return list();
	if (argc == 4 && !strcmp(argv[1], "render"))
		return render(argv[2], argv[3]);
	if (argc == 4 && !strcmp(argv[1], "compare"))
		return compare(argv[2], argv[3]);
	fprintf(stderr, "usage: %s list | render <device> <out.ppm> | "
		"compare <a.ppm> <b.ppm>\n", argv[0]);
	return 2;
}
