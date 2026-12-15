/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * G1 probe (M8 note 6): a program's own memory imported into a Vulkan
 * device with VK_EXT_external_memory_host, as the RenkuOS WSI imports each
 * swapchain image's area.
 *
 *   g1_import <device name part>
 *
 * 1. A B_FULL_LOCK area is imported; the GPU fills it (vkCmdFillBuffer), and
 *    the CPU reads every word back through the area.
 * 2. The program deletes that area while the imported memory exists; the GPU
 *    fills the buffer again. The kernel's clone still holds the pages, so
 *    this must neither fail nor crash; nothing is left to read.
 * 3. Memory the kernel must refuse, each through vkAllocateMemory: heap
 *    memory (B_NO_LOCK), a read-only area, a lazy-lock area, and an area
 *    imported a second time while the first import lives.
 *
 * Prints one line per check, the driver's warnings and errors through a
 * VK_EXT_debug_utils messenger (as m5_render does), and exits 0 only if
 * every check passed. Each wait is bounded by WAIT_NS.
 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <OS.h>

#include <vulkan/vulkan.h>

#define PAGES 16
#define WAIT_NS 5000000000ull
#define PATTERN_1 0x47314131u
#define PATTERN_2 0x47314132u
#define CPU_WORD 0x11111111u

static int checks, failed;

static void
check(int ok, const char *what)
{
	checks++;
	if (!ok)
		failed++;
	printf("%s: %s\n", ok ? "ok" : "FAIL", what);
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
		.pApplicationName = "g1_import",
		.apiVersion = VK_API_VERSION_1_2,
	};
	const char *ext = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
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
			|| create(instance, &messages, NULL, &messenger) != VK_SUCCESS)
			messenger = VK_NULL_HANDLE;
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
	}
	vkDestroyInstance(instance, NULL);
}

static int
has_extension(VkPhysicalDevice pd, const char *name)
{
	uint32_t n = 0;
	if (vkEnumerateDeviceExtensionProperties(pd, NULL, &n, NULL) != VK_SUCCESS)
		return 0;
	VkExtensionProperties *exts = calloc(n, sizeof(*exts));
	if (exts == NULL)
		return 0;
	int found = 0;
	if (vkEnumerateDeviceExtensionProperties(pd, NULL, &n, exts) == VK_SUCCESS)
		for (uint32_t i = 0; i < n && !found; i++)
			found = strcmp(exts[i].extensionName, name) == 0;
	free(exts);
	return found;
}

/* What every step needs. */
struct gpu {
	VkDevice dev;
	VkQueue queue;
	VkCommandPool pool;
	PFN_vkGetMemoryHostPointerPropertiesEXT host_props;
	VkDeviceSize alignment;
};

struct import {
	VkBuffer buffer;
	VkDeviceMemory memory;
};

/* An import of size bytes at address: VK_SUCCESS, or the driver's error. */
static VkResult
import_memory(struct gpu *g, void *address, VkDeviceSize size,
	struct import *im)
{
	im->buffer = VK_NULL_HANDLE;
	im->memory = VK_NULL_HANDLE;

	VkMemoryHostPointerPropertiesEXT props = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT,
	};
	VkResult r = g->host_props(g->dev,
		VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT, address,
		&props);
	if (r != VK_SUCCESS)
		return r;
	if (props.memoryTypeBits == 0)
		return VK_ERROR_INVALID_EXTERNAL_HANDLE;

	VkExternalMemoryBufferCreateInfo external = {
		.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,
		.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
	};
	VkBufferCreateInfo binfo = {
		.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
		.pNext = &external,
		.size = size,
		.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
		.sharingMode = VK_SHARING_MODE_EXCLUSIVE,
	};
	r = vkCreateBuffer(g->dev, &binfo, NULL, &im->buffer);
	if (r != VK_SUCCESS)
		return r;

	VkImportMemoryHostPointerInfoEXT host = {
		.sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,
		.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,
		.pHostPointer = address,
	};
	uint32_t type = 0;
	while (!(props.memoryTypeBits & (1u << type)))
		type++;
	VkMemoryAllocateInfo minfo = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
		.pNext = &host,
		.allocationSize = size,
		.memoryTypeIndex = type,
	};
	r = vkAllocateMemory(g->dev, &minfo, NULL, &im->memory);
	if (r == VK_SUCCESS)
		r = vkBindBufferMemory(g->dev, im->buffer, im->memory, 0);
	return r;
}

static void
import_free(struct gpu *g, struct import *im)
{
	if (im->buffer != VK_NULL_HANDLE)
		vkDestroyBuffer(g->dev, im->buffer, NULL);
	if (im->memory != VK_NULL_HANDLE)
		vkFreeMemory(g->dev, im->memory, NULL);
	im->buffer = VK_NULL_HANDLE;
	im->memory = VK_NULL_HANDLE;
}

/* The GPU fills the buffer with word, and the host may read it after. */
static VkResult
gpu_fill(struct gpu *g, VkBuffer buffer, uint32_t word)
{
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkCommandBufferAllocateInfo ainfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
		.commandPool = g->pool,
		.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
		.commandBufferCount = 1,
	};
	VkResult r = vkAllocateCommandBuffers(g->dev, &ainfo, &cmd);
	if (r != VK_SUCCESS)
		return r;
	VkCommandBufferBeginInfo begin = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
		.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
	};
	vkBeginCommandBuffer(cmd, &begin);
	vkCmdFillBuffer(cmd, buffer, 0, VK_WHOLE_SIZE, word);
	VkMemoryBarrier toHost = {
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
		.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
		.dstAccessMask = VK_ACCESS_HOST_READ_BIT,
	};
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, NULL, 0, NULL);
	r = vkEndCommandBuffer(cmd);
	if (r == VK_SUCCESS) {
		VkFenceCreateInfo finfo = {
			.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
		};
		r = vkCreateFence(g->dev, &finfo, NULL, &fence);
	}
	if (r == VK_SUCCESS) {
		VkSubmitInfo submit = {
			.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
			.commandBufferCount = 1,
			.pCommandBuffers = &cmd,
		};
		r = vkQueueSubmit(g->queue, 1, &submit, fence);
	}
	if (r == VK_SUCCESS)
		r = vkWaitForFences(g->dev, 1, &fence, VK_TRUE, WAIT_NS);
	if (fence != VK_NULL_HANDLE)
		vkDestroyFence(g->dev, fence, NULL);
	vkFreeCommandBuffers(g->dev, g->pool, 1, &cmd);
	return r;
}

static area_id
make_area(const char *name, uint32_t lock, uint32_t protection, void **address)
{
	*address = NULL;
	area_id area = create_area(name, address, B_ANY_ADDRESS,
		PAGES * B_PAGE_SIZE, lock, protection);
	if (area < 0)
		printf("create_area %s: %s\n", name, strerror(area));
	return area;
}

/* Steps 1 and 2: the GPU writes the program's area, then the area goes. */
static void
test_import(struct gpu *g)
{
	const VkDeviceSize size = PAGES * B_PAGE_SIZE;
	void *address;
	area_id area = make_area("g1 import", B_FULL_LOCK,
		B_READ_AREA | B_WRITE_AREA, &address);
	if (area < 0) {
		check(0, "the imported area made");
		return;
	}
	volatile uint32_t *words = address;
	for (size_t i = 0; i < size / 4; i++)
		words[i] = CPU_WORD;

	struct import im;
	VkResult r = import_memory(g, address, size, &im);
	printf("import of a full-lock area: %d\n", (int)r);
	check(r == VK_SUCCESS, "a full-lock area imported");
	if (r != VK_SUCCESS) {
		import_free(g, &im);
		delete_area(area);
		return;
	}

	r = gpu_fill(g, im.buffer, PATTERN_1);
	check(r == VK_SUCCESS, "the GPU filled the imported buffer");
	size_t wrong = 0;
	for (size_t i = 0; i < size / 4; i++)
		wrong += words[i] != PATTERN_1;
	printf("words the GPU did not write: %zu of %zu\n", wrong,
		(size_t)(size / 4));
	check(r == VK_SUCCESS && wrong == 0,
		"the CPU reads the GPU's words through the area");

	check(delete_area(area) == B_OK, "the area deleted while imported");
	r = gpu_fill(g, im.buffer, PATTERN_2);
	printf("fill after the area was deleted: %d\n", (int)r);
	check(r == VK_SUCCESS, "the GPU writes the held pages after the delete");
	import_free(g, &im);
}

/* Step 3: what the kernel refuses comes back as a failed allocation. */
static void
expect_refused(struct gpu *g, const char *what, void *address)
{
	struct import im;
	VkResult r = import_memory(g, address, PAGES * B_PAGE_SIZE, &im);
	char text[128];
	snprintf(text, sizeof(text), "%s refused (%d)", what, (int)r);
	check(r != VK_SUCCESS, text);
	import_free(g, &im);
}

static void
test_refusals(struct gpu *g)
{
	const size_t size = PAGES * B_PAGE_SIZE;
	void *heap = aligned_alloc(B_PAGE_SIZE, size);
	void *readOnly, *lazy, *twice;
	area_id readOnlyArea = make_area("g1 read-only", B_FULL_LOCK, B_READ_AREA,
		&readOnly);
	area_id lazyArea = make_area("g1 lazy", B_LAZY_LOCK,
		B_READ_AREA | B_WRITE_AREA, &lazy);
	area_id twiceArea = make_area("g1 twice", B_FULL_LOCK,
		B_READ_AREA | B_WRITE_AREA, &twice);

	if (heap != NULL) {
		memset(heap, 0, size);
		/* malloc's areas are B_NO_LOCK (libroot's
		 * openbsd/PagesAllocator.cpp:89-91, :358-360). */
		expect_refused(g, "heap memory", heap);
	} else {
		check(0, "heap memory allocated");
	}
	if (readOnlyArea >= 0)
		expect_refused(g, "a read-only area", readOnly);
	if (lazyArea >= 0)
		expect_refused(g, "a lazy-lock area", lazy);
	if (twiceArea >= 0) {
		struct import first;
		VkResult r = import_memory(g, twice, size, &first);
		check(r == VK_SUCCESS, "an area imported once");
		if (r == VK_SUCCESS)
			expect_refused(g, "the same area imported again", twice);
		import_free(g, &first);
	}
	check(readOnlyArea >= 0 && lazyArea >= 0 && twiceArea >= 0,
		"the refusal areas made");

	free(heap);
	if (readOnlyArea >= 0)
		delete_area(readOnlyArea);
	if (lazyArea >= 0)
		delete_area(lazyArea);
	if (twiceArea >= 0)
		delete_area(twiceArea);
}

int
main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage: g1_import <device name part>\n");
		return 2;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);

	VkInstance instance = make_instance();
	if (instance == VK_NULL_HANDLE)
		return 1;

	VkPhysicalDevice pds[8];
	uint32_t n = 8;
	VkResult r = vkEnumeratePhysicalDevices(instance, &n, pds);
	VkPhysicalDevice pd = VK_NULL_HANDLE;
	for (uint32_t i = 0; (r == VK_SUCCESS || r == VK_INCOMPLETE) && i < n; i++) {
		VkPhysicalDeviceProperties p;
		vkGetPhysicalDeviceProperties(pds[i], &p);
		if (contains(p.deviceName, argv[1])) {
			pd = pds[i];
			printf("device: %s\n", p.deviceName);
			break;
		}
	}
	if (pd == VK_NULL_HANDLE) {
		fprintf(stderr, "no device named like %s\n", argv[1]);
		destroy_instance(instance);
		return 1;
	}
	if (!has_extension(pd, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)) {
		printf("FAIL: %s not offered\n", VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME);
		destroy_instance(instance);
		return 1;
	}

	struct gpu g = { 0 };
	VkPhysicalDeviceExternalMemoryHostPropertiesEXT hostProps = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT,
	};
	VkPhysicalDeviceProperties2 props2 = {
		.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
		.pNext = &hostProps,
	};
	vkGetPhysicalDeviceProperties2(pd, &props2);
	g.alignment = hostProps.minImportedHostPointerAlignment;
	printf("minImportedHostPointerAlignment: %llu\n",
		(unsigned long long)g.alignment);
	if (g.alignment == 0 || B_PAGE_SIZE % g.alignment != 0) {
		printf("FAIL: an area's page start is not aligned for an import\n");
		destroy_instance(instance);
		return 1;
	}

	/* A queue that copies: graphics and compute queues do too. */
	VkQueueFamilyProperties families[16];
	uint32_t nf = 16;
	vkGetPhysicalDeviceQueueFamilyProperties(pd, &nf, families);
	uint32_t family = UINT32_MAX;
	for (uint32_t i = 0; i < nf && family == UINT32_MAX; i++)
		if (families[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT
				| VK_QUEUE_COMPUTE_BIT | VK_QUEUE_TRANSFER_BIT))
			family = i;
	float priority = 1.0f;
	VkDeviceQueueCreateInfo qinfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
		.queueFamilyIndex = family,
		.queueCount = 1,
		.pQueuePriorities = &priority,
	};
	const char *ext = VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME;
	VkDeviceCreateInfo dinfo = {
		.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
		.queueCreateInfoCount = 1,
		.pQueueCreateInfos = &qinfo,
		.enabledExtensionCount = 1,
		.ppEnabledExtensionNames = &ext,
	};
	if (family == UINT32_MAX
		|| vkCreateDevice(pd, &dinfo, NULL, &g.dev) != VK_SUCCESS) {
		printf("FAIL: no device made\n");
		destroy_instance(instance);
		return 1;
	}
	vkGetDeviceQueue(g.dev, family, 0, &g.queue);
	g.host_props = (PFN_vkGetMemoryHostPointerPropertiesEXT)
		vkGetDeviceProcAddr(g.dev, "vkGetMemoryHostPointerPropertiesEXT");
	VkCommandPoolCreateInfo pinfo = {
		.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
		.queueFamilyIndex = family,
	};
	if (g.host_props == NULL
		|| vkCreateCommandPool(g.dev, &pinfo, NULL, &g.pool) != VK_SUCCESS) {
		printf("FAIL: no command pool or host pointer query\n");
	} else {
		test_import(&g);
		test_refusals(&g);
		vkDestroyCommandPool(g.dev, g.pool, NULL);
	}

	vkDestroyDevice(g.dev, NULL);
	destroy_instance(instance);
	printf("%d checks, %d failed\n", checks, failed);
	return failed == 0 && checks > 0 ? 0 : 1;
}
