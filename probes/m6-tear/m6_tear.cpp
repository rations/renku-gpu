/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * m6_tear: the tearing half of M6's gate (ARCHITECTURE §10.2). A window shows white vertical
 * bars moving sideways over black, presented through VK_RENKU_surface in FIFO mode on the
 * first Vulkan device. A person watches the window: a torn frame shows as a bar broken
 * sideways along a horizontal line. The program also prints how many frames it presented and
 * the longest gap between two presents.
 *
 * m6_tear [seconds]   seconds: 1 to 30, 10 if not given.
 *
 * Transfer commands only: each frame is a clear and three buffer copies. Exit status 0 when
 * every frame was presented, 1 otherwise.
 */

#include <Application.h>
#include <OS.h>
#include <View.h>
#include <Window.h>

#define VK_USE_PLATFORM_RENKU 1
#include <vulkan/vulkan.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t kWidth = 960, kHeight = 540;
static const uint32_t kBarWidth = 24, kBars = 3, kStep = 8; /* pixels moved per frame */
static const uint32_t kMaxImages = 8;

static int seconds = 10;
static int status = 1;

struct vk {
	VkInstance instance;
	VkSurfaceKHR surface;
	VkPhysicalDevice pdev;
	VkDevice device;
	VkQueue queue;
	VkCommandPool pool;
	VkCommandBuffer cmd;
	VkFence fence;
	VkSemaphore acquired;
	VkSemaphore rendered[kMaxImages];
	VkBuffer white;
	VkDeviceMemory white_mem;
	VkSwapchainKHR swapchain;
	VkExtent2D extent;
	uint32_t image_count;
	VkImage images[kMaxImages];
};

static bool ok(VkResult r, const char *what)
{
	if (r == VK_SUCCESS)
		return true;
	fprintf(stderr, "m6_tear: %s: %d\n", what, r);
	return false;
}

static bool make_white_buffer(struct vk *vk)
{
	const VkDeviceSize size = (VkDeviceSize)kBarWidth * kHeight * 4;
	VkBufferCreateInfo info = {};
	info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
	info.size = size;
	info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	if (!ok(vkCreateBuffer(vk->device, &info, NULL, &vk->white), "vkCreateBuffer"))
		return false;

	VkMemoryRequirements reqs;
	vkGetBufferMemoryRequirements(vk->device, vk->white, &reqs);
	VkPhysicalDeviceMemoryProperties props;
	vkGetPhysicalDeviceMemoryProperties(vk->pdev, &props);
	const VkMemoryPropertyFlags want
		= VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
	uint32_t type = UINT32_MAX;
	for (uint32_t i = 0; i < props.memoryTypeCount && type == UINT32_MAX; i++) {
		if ((reqs.memoryTypeBits & (1u << i)) != 0
			&& (props.memoryTypes[i].propertyFlags & want) == want)
			type = i;
	}
	if (type == UINT32_MAX) {
		fprintf(stderr, "m6_tear: no host-visible memory for the bar\n");
		return false;
	}

	VkMemoryAllocateInfo alloc = {};

	alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	alloc.allocationSize = reqs.size;
	alloc.memoryTypeIndex = type;
	if (!ok(vkAllocateMemory(vk->device, &alloc, NULL, &vk->white_mem), "vkAllocateMemory")
		|| !ok(vkBindBufferMemory(vk->device, vk->white, vk->white_mem, 0), "vkBindBufferMemory"))
		return false;

	void *p;
	if (!ok(vkMapMemory(vk->device, vk->white_mem, 0, size, 0, &p), "vkMapMemory"))
		return false;
	memset(p, 0xff, size);
	vkUnmapMemory(vk->device, vk->white_mem);
	return true;
}

static bool make_swapchain(struct vk *vk)
{
	VkSurfaceCapabilitiesKHR caps;
	if (!ok(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->pdev, vk->surface, &caps),
			"surface capabilities"))
		return false;
	if (caps.currentExtent.width != kWidth || caps.currentExtent.height != kHeight) {
		fprintf(stderr, "m6_tear: the surface is %ux%u, not %ux%u\n", caps.currentExtent.width,
			caps.currentExtent.height, kWidth, kHeight);
		return false;
	}

	VkSwapchainCreateInfoKHR info = {};

	info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
	info.surface = vk->surface;
	info.minImageCount = caps.minImageCount + 1;
	if (caps.maxImageCount != 0 && info.minImageCount > caps.maxImageCount)
		info.minImageCount = caps.maxImageCount;
	info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
	info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
	info.imageExtent = caps.currentExtent;
	info.imageArrayLayers = 1;
	info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
	info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
	info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
	info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
	info.clipped = VK_TRUE;
	if (!ok(vkCreateSwapchainKHR(vk->device, &info, NULL, &vk->swapchain), "vkCreateSwapchainKHR"))
		return false;
	vk->extent = caps.currentExtent;
	vk->image_count = kMaxImages;
	return ok(vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->image_count, vk->images),
		"vkGetSwapchainImagesKHR");
}

static void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to)
{
	VkImageMemoryBarrier b = {};
	b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	b.srcAccessMask = from == VK_IMAGE_LAYOUT_UNDEFINED ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT;
	b.dstAccessMask = to == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR ? 0 : VK_ACCESS_TRANSFER_WRITE_BIT;
	b.oldLayout = from;
	b.newLayout = to;
	b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	b.image = image;
	b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
	b.subresourceRange.levelCount = 1;
	b.subresourceRange.layerCount = 1;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
		VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL,
		1, &b);
}

/* One frame, with the bars moved `n` steps from the left. */
static VkResult frame(struct vk *vk, uint32_t n)
{
	VkResult r = vkWaitForFences(vk->device, 1, &vk->fence, VK_TRUE, 5000000000ull);
	if (r != VK_SUCCESS)
		return r;

	uint32_t index;
	r = vkAcquireNextImageKHR(vk->device, vk->swapchain, 5000000000ull, vk->acquired,
		VK_NULL_HANDLE, &index);
	if (r != VK_SUCCESS)
		return r;
	vkResetFences(vk->device, 1, &vk->fence);
	vkResetCommandBuffer(vk->cmd, 0);

	VkCommandBufferBeginInfo begin = {};

	begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	vkBeginCommandBuffer(vk->cmd, &begin);
	VkImage image = vk->images[index];
	barrier(vk->cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	VkClearColorValue black = { { 0.0f, 0.0f, 0.0f, 1.0f } };
	VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
	vkCmdClearColorImage(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
	barrier(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	const uint32_t travel = vk->extent.width - kBarWidth;
	VkBufferImageCopy copies[kBars] = {};
	for (uint32_t i = 0; i < kBars; i++) {
		copies[i].imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		copies[i].imageSubresource.layerCount = 1;
		copies[i].imageOffset.x = (int32_t)((n * kStep + i * travel / kBars) % travel);
		copies[i].imageExtent.width = kBarWidth;
		copies[i].imageExtent.height = vk->extent.height;
		copies[i].imageExtent.depth = 1;
	}
	vkCmdCopyBufferToImage(vk->cmd, vk->white, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kBars,
		copies);
	barrier(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	vkEndCommandBuffer(vk->cmd);

	VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	VkSubmitInfo submit = {};
	submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submit.waitSemaphoreCount = 1;
	submit.pWaitSemaphores = &vk->acquired;
	submit.pWaitDstStageMask = &stage;
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &vk->cmd;
	submit.signalSemaphoreCount = 1;
	submit.pSignalSemaphores = &vk->rendered[index];
	r = vkQueueSubmit(vk->queue, 1, &submit, vk->fence);
	if (r != VK_SUCCESS)
		return r;

	VkPresentInfoKHR present = {};

	present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	present.waitSemaphoreCount = 1;
	present.pWaitSemaphores = &vk->rendered[index];
	present.swapchainCount = 1;
	present.pSwapchains = &vk->swapchain;
	present.pImageIndices = &index;
	return vkQueuePresentKHR(vk->queue, &present);
}

static bool setup(struct vk *vk, BView *view)
{
	const char *inst_exts[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_RENKU_SURFACE_EXTENSION_NAME };
	VkApplicationInfo app = {};
	app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	app.pApplicationName = "m6_tear";
	app.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo inst_info = {};
	inst_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	inst_info.pApplicationInfo = &app;
	inst_info.enabledExtensionCount = 2;
	inst_info.ppEnabledExtensionNames = inst_exts;
	if (!ok(vkCreateInstance(&inst_info, NULL, &vk->instance), "vkCreateInstance"))
		return false;

	VkSurfaceCreateInfoRENKU surface_info = {};

	surface_info.sType = VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_RENKU;
	surface_info.pView = view;
	if (!ok(vkCreateSurfaceRENKU(vk->instance, &surface_info, NULL, &vk->surface),
			"vkCreateSurfaceRENKU"))
		return false;

	uint32_t count = 1;
	VkResult r = vkEnumeratePhysicalDevices(vk->instance, &count, &vk->pdev);
	if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || count == 0) {
		fprintf(stderr, "m6_tear: no Vulkan device\n");
		return false;
	}
	VkPhysicalDeviceProperties props;
	vkGetPhysicalDeviceProperties(vk->pdev, &props);
	printf("device: %s\n", props.deviceName);

	VkBool32 supported = VK_FALSE;
	vkGetPhysicalDeviceSurfaceSupportKHR(vk->pdev, 0, vk->surface, &supported);
	if (!supported) {
		fprintf(stderr, "m6_tear: queue family 0 cannot present to the window\n");
		return false;
	}

	float priority = 1.0f;
	VkDeviceQueueCreateInfo queue = {};
	queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
	queue.queueFamilyIndex = 0;
	queue.queueCount = 1;
	queue.pQueuePriorities = &priority;
	const char *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
	VkDeviceCreateInfo dev_info = {};
	dev_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
	dev_info.queueCreateInfoCount = 1;
	dev_info.pQueueCreateInfos = &queue;
	dev_info.enabledExtensionCount = 1;
	dev_info.ppEnabledExtensionNames = dev_exts;
	if (!ok(vkCreateDevice(vk->pdev, &dev_info, NULL, &vk->device), "vkCreateDevice"))
		return false;
	vkGetDeviceQueue(vk->device, 0, 0, &vk->queue);

	VkCommandPoolCreateInfo pool = {};

	pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
	pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
	pool.queueFamilyIndex = 0;
	if (!ok(vkCreateCommandPool(vk->device, &pool, NULL, &vk->pool), "vkCreateCommandPool"))
		return false;
	VkCommandBufferAllocateInfo alloc = {};
	alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
	alloc.commandPool = vk->pool;
	alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	alloc.commandBufferCount = 1;
	if (!ok(vkAllocateCommandBuffers(vk->device, &alloc, &vk->cmd), "vkAllocateCommandBuffers"))
		return false;

	VkFenceCreateInfo fence = {};

	fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	VkSemaphoreCreateInfo sem = {};
	sem.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	if (!ok(vkCreateFence(vk->device, &fence, NULL, &vk->fence), "vkCreateFence")
		|| !ok(vkCreateSemaphore(vk->device, &sem, NULL, &vk->acquired), "vkCreateSemaphore"))
		return false;
	for (uint32_t i = 0; i < kMaxImages; i++) {
		if (!ok(vkCreateSemaphore(vk->device, &sem, NULL, &vk->rendered[i]), "vkCreateSemaphore"))
			return false;
	}

	return make_white_buffer(vk) && make_swapchain(vk);
}

static void teardown(struct vk *vk)
{
	if (vk->device) {
		vkDeviceWaitIdle(vk->device);
		if (vk->swapchain)
			vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
		if (vk->white)
			vkDestroyBuffer(vk->device, vk->white, NULL);
		if (vk->white_mem)
			vkFreeMemory(vk->device, vk->white_mem, NULL);
		for (uint32_t i = 0; i < kMaxImages; i++) {
			if (vk->rendered[i])
				vkDestroySemaphore(vk->device, vk->rendered[i], NULL);
		}
		if (vk->acquired)
			vkDestroySemaphore(vk->device, vk->acquired, NULL);
		if (vk->fence)
			vkDestroyFence(vk->device, vk->fence, NULL);
		if (vk->pool)
			vkDestroyCommandPool(vk->device, vk->pool, NULL);
		vkDestroyDevice(vk->device, NULL);
	}
	if (vk->instance) {
		if (vk->surface)
			vkDestroySurfaceKHR(vk->instance, vk->surface, NULL);
		vkDestroyInstance(vk->instance, NULL);
	}
}

static int32 run(void *arg)
{
	BWindow *window = (BWindow *)arg;
	BView *view = window->ChildAt(0);
	struct vk vkd = {};
	struct vk *vk = &vkd;

	if (setup(vk, view)) {
		uint32_t presented = 0, frames = 0;
		bigtime_t start = system_time(), last = start, longest = 0;
		const bigtime_t end = start + (bigtime_t)seconds * 1000000;
		VkResult r = VK_SUCCESS;
		while (system_time() < end) {
			frames++;
			r = frame(vk, frames);
			if (r != VK_SUCCESS)
				break;
			presented++;
			bigtime_t now = system_time();
			if (now - last > longest)
				longest = now - last;
			last = now;
		}
		double elapsed = (system_time() - start) / 1e6;
		printf("presented %u of %u frames in %.2f s, %.1f per second; longest gap %.1f ms\n",
			presented, frames, elapsed, presented / elapsed, longest / 1000.0);
		if (r != VK_SUCCESS)
			printf("stopped: present or wait returned %d\n", r);
		else
			status = 0;
	}
	teardown(vk);

	window->Lock();
	window->Quit();
	be_app->PostMessage(B_QUIT_REQUESTED);
	return 0;
}

class App : public BApplication {
public:
	App() : BApplication("application/x-vnd.renku-m6-tear") {}

	void ReadyToRun()
	{
		BWindow *window = new BWindow(BRect(60, 60, 60 + kWidth - 1, 60 + kHeight - 1),
			"m6_tear: watch for broken bars", B_TITLED_WINDOW,
			B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS);
		window->AddChild(new BView(window->Bounds(), "vulkan", B_FOLLOW_ALL_SIDES, 0));
		window->Show();
		snooze(300000);
		resume_thread(spawn_thread(run, "m6_tear", B_NORMAL_PRIORITY, window));
	}
};

int main(int argc, char **argv)
{
	if (argc > 2 || (argc == 2 && (atoi(argv[1]) < 1 || atoi(argv[1]) > 30))) {
		fprintf(stderr, "usage: m6_tear [seconds, 1 to 30]\n");
		return 2;
	}
	if (argc == 2)
		seconds = atoi(argv[1]);

	App app;
	app.Run();
	return status;
}
