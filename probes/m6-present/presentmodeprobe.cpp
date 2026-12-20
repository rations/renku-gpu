/*
 * Copyright 2026, rations.
 * Distributed under the terms of the MIT License.
 * SPDX-License-Identifier: MIT
 *
 * presentmodeprobe: a swapchain changes its present mode at a present, with no new swapchain
 * (VK_KHR_swapchain_maintenance1), on the RenkuOS back end. This is what lets vkd3d-proton
 * switch between vsync on and off without remaking the swapchain (swapchain.c:2290-2299 in
 * vkd3d-proton 3.2). Checks:
 *   - VkSurfacePresentModeCompatibilityKHR lists FIFO, IMMEDIATE and MAILBOX for each of
 *     them, the queried mode first, also when the array holds only one;
 *   - a swapchain made with FIFO, allowed {FIFO, IMMEDIATE}: 60 FIFO presents are paced at
 *     the screen's rate, 60 presents with VkSwapchainPresentModeInfoKHR IMMEDIATE are not,
 *     60 FIFO ones after them are paced again, and the frame shows after each change;
 *   - a swapchain made with IMMEDIATE, allowed {IMMEDIATE, FIFO}: unpaced, then paced once
 *     its presents ask for FIFO.
 * PASS/FAIL per check; exit status = failures. One 200x200 window for about five seconds,
 * about 300 presents of a cleared image, no shaders. The screen must show the desktop.
 */

#include <Application.h>
#include <Bitmap.h>
#include <OS.h>
#include <Screen.h>
#include <View.h>
#include <Window.h>

#define VK_USE_PLATFORM_RENKU 1
#include <vulkan/vulkan.h>

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int failures;

static void check(bool ok, const char *what)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    fflush(stdout);
    if (!ok) failures++;
}

struct vk
{
    VkInstance instance;
    VkPhysicalDevice pdev;
    VkDevice device;
    VkQueue queue;
    VkCommandPool pool;
    VkCommandBuffer cmd;
    VkSemaphore acquired, rendered;
    VkFence fence;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkExtent2D extent;
    uint32_t image_count;
    VkImage images[8];
};

/* The colour of one screen pixel, 0xRRGGBB, or 0xffffffff if it can't be read. */
static unsigned int screen_pixel(BPoint p)
{
    BScreen screen;
    BRect rect(p.x, p.y, p.x, p.y);
    BBitmap *bitmap = NULL;
    unsigned int got = 0xffffffff;

    if (screen.GetBitmap(&bitmap, false, &rect) == B_OK) {
        const unsigned char *b = (const unsigned char *)bitmap->Bits();
        color_space space = bitmap->ColorSpace();
        if (space == B_RGB32 || space == B_RGBA32)
            got = (b[2] << 16) | (b[1] << 8) | b[0];
        delete bitmap;
    }
    return got;
}

static unsigned int view_centre_pixel(BWindow *window, BView *view)
{
    BPoint p(100, 100);
    if (window->Lock()) {
        view->ConvertToScreen(&p);
        window->Unlock();
    }
    return screen_pixel(p);
}

/* The modes VkSurfacePresentModeCompatibilityKHR gives for one, into modes[*count]. */
static void compatible_modes(struct vk *vk, VkPresentModeKHR mode, VkPresentModeKHR *modes,
                             uint32_t *count)
{
    VkSurfacePresentModeKHR present_mode = { VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_KHR };
    present_mode.presentMode = mode;
    VkPhysicalDeviceSurfaceInfo2KHR info = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR };
    info.pNext = &present_mode;
    info.surface = vk->surface;
    VkSurfacePresentModeCompatibilityKHR compat = {
        VK_STRUCTURE_TYPE_SURFACE_PRESENT_MODE_COMPATIBILITY_KHR };
    compat.presentModeCount = *count;
    compat.pPresentModes = modes;
    VkSurfaceCapabilities2KHR caps = { VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR };
    caps.pNext = &compat;
    vkGetPhysicalDeviceSurfaceCapabilities2KHR(vk->pdev, &info, &caps);
    *count = compat.presentModeCount;
}

static bool has_mode(const VkPresentModeKHR *modes, uint32_t count, VkPresentModeKHR mode)
{
    for (uint32_t i = 0; i < count; i++)
        if (modes[i] == mode) return true;
    return false;
}

static VkResult make_swapchain(struct vk *vk, VkPresentModeKHR first, VkPresentModeKHR other)
{
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vk->pdev, vk->surface, &caps);

    VkPresentModeKHR allowed[2] = { first, other };
    VkSwapchainPresentModesCreateInfoKHR modes = {
        VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_KHR };
    modes.presentModeCount = 2;
    modes.pPresentModes = allowed;

    VkSwapchainKHR old = vk->swapchain;
    VkSwapchainCreateInfoKHR info = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    info.pNext = &modes;
    info.surface = vk->surface;
    info.minImageCount = caps.minImageCount + 1;
    info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    info.imageExtent = caps.currentExtent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = first;
    info.clipped = VK_TRUE;
    info.oldSwapchain = old;

    vkDeviceWaitIdle(vk->device);
    VkResult r = vkCreateSwapchainKHR(vk->device, &info, NULL, &vk->swapchain);
    if (old) vkDestroySwapchainKHR(vk->device, old, NULL);
    if (r != VK_SUCCESS) {
        vk->swapchain = VK_NULL_HANDLE;
        return r;
    }
    vk->extent = caps.currentExtent;
    vk->image_count = 8;
    return vkGetSwapchainImagesKHR(vk->device, vk->swapchain, &vk->image_count, vk->images);
}

static void barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                         0, NULL, 0, NULL, 1, &b);
}

/* One frame of one colour, presented in the given mode (VkSwapchainPresentModeInfoKHR). */
static VkResult frame(struct vk *vk, float r, float g, float b, VkPresentModeKHR mode)
{
    uint32_t index;
    VkResult res = vkAcquireNextImageKHR(vk->device, vk->swapchain, 2000000000ull, vk->acquired,
                                         VK_NULL_HANDLE, &index);
    if (res != VK_SUCCESS) return res;

    vkWaitForFences(vk->device, 1, &vk->fence, VK_TRUE, UINT64_MAX);
    vkResetFences(vk->device, 1, &vk->fence);
    vkResetCommandBuffer(vk->cmd, 0);

    VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(vk->cmd, &begin);
    VkImage image = vk->images[index];
    barrier(vk->cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue color = { { r, g, b, 1.0f } };
    VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    vkCmdClearColorImage(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
    barrier(vk->cmd, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vkEndCommandBuffer(vk->cmd);

    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &vk->acquired;
    submit.pWaitDstStageMask = &stage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &vk->cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &vk->rendered;
    vkQueueSubmit(vk->queue, 1, &submit, vk->fence);

    VkSwapchainPresentModeInfoKHR mode_info = { VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_KHR };
    mode_info.swapchainCount = 1;
    mode_info.pPresentModes = &mode;
    VkPresentInfoKHR present = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    present.pNext = &mode_info;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &vk->rendered;
    present.swapchainCount = 1;
    present.pSwapchains = &vk->swapchain;
    present.pImageIndices = &index;
    return vkQueuePresentKHR(vk->queue, &present);
}

static double screen_hz(void)
{
    BScreen screen;
    display_mode mode;
    if (screen.GetMode(&mode) == B_OK && mode.timing.h_total && mode.timing.v_total)
        return mode.timing.pixel_clock * 1000.0 / ((double)mode.timing.h_total * mode.timing.v_total);
    return 0;
}

/* 60 presents in one mode, all on the same swapchain; checks the result and the pacing. */
static void run(struct vk *vk, VkPresentModeKHR mode, float r, float g, float b, const char *what)
{
    char line[200];
    double hz = screen_hz();
    double expect = hz >= 10 && hz <= 1000 ? 60 / hz : 1.0;
    VkSwapchainKHR before = vk->swapchain;
    int presented = 0;
    VkResult last = VK_SUCCESS;

    bigtime_t start = system_time();
    for (int i = 0; i < 60; i++) {
        VkResult res = frame(vk, r, g, b, mode);
        if (res == VK_SUCCESS) presented++;
        else last = res;
    }
    double seconds = (system_time() - start) / 1e6;

    snprintf(line, sizeof(line), "%s: %d/60 presents succeeded (last failure %d), same swapchain",
             what, presented, last);
    check(presented == 60 && vk->swapchain == before, line);
    if (mode == VK_PRESENT_MODE_FIFO_KHR) {
        snprintf(line, sizeof(line), "%s: paced, %.3f s (expected %.3f s at %.2f Hz)", what,
                 seconds, expect, hz);
        check(seconds > 0.8 * expect && seconds < 1.5 * expect, line);
    } else {
        snprintf(line, sizeof(line), "%s: not paced, %.3f s (FIFO would take %.3f s)", what,
                 seconds, expect);
        check(seconds < 0.7 * expect, line);
    }
}

static void expect_colour(BWindow *window, BView *view, unsigned int want, const char *what)
{
    char line[200];
    usleep(200000);
    unsigned int got = view_centre_pixel(window, view);
    snprintf(line, sizeof(line), "%s: the window shows %06x (want %06x)", what, got, want);
    check(got == want, line);
}

static bool has_extension(const VkExtensionProperties *exts, uint32_t count, const char *name)
{
    for (uint32_t i = 0; i < count; i++)
        if (!strcmp(exts[i].extensionName, name)) return true;
    return false;
}

static int32 test_thread(void *)
{
    struct vk vkd = {};
    struct vk *vk = &vkd;
    char line[200];
    VkResult r;

    BWindow *window = new BWindow(BRect(100, 100, 299, 299), "presentmodeprobe", B_TITLED_WINDOW,
                                  B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_ASYNCHRONOUS_CONTROLS);
    BView *view = new BView(window->Bounds(), "vulkan", B_FOLLOW_ALL_SIDES, B_WILL_DRAW);
    window->AddChild(view);
    window->Show();
    usleep(300000);

    /* The instance. */
    {
        uint32_t count = 0;
        vkEnumerateInstanceExtensionProperties(NULL, &count, NULL);
        VkExtensionProperties *exts = new VkExtensionProperties[count];
        vkEnumerateInstanceExtensionProperties(NULL, &count, exts);
        bool all = true;
        const char *need[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_RENKU_SURFACE_EXTENSION_NAME,
                               VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME,
                               VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME };
        for (unsigned i = 0; i < 4; i++) {
            snprintf(line, sizeof(line), "instance offers %s", need[i]);
            bool has = has_extension(exts, count, need[i]);
            check(has, line);
            all = all && has;
        }
        delete[] exts;
        if (!all) goto done;

        VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
        app.pApplicationName = "presentmodeprobe";
        app.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = 4;
        info.ppEnabledExtensionNames = need;
        r = vkCreateInstance(&info, NULL, &vk->instance);
        snprintf(line, sizeof(line), "vkCreateInstance: %d", r);
        check(r == VK_SUCCESS, line);
        if (r != VK_SUCCESS) goto done;
    }

    {
        VkSurfaceCreateInfoRENKU info = { VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_RENKU };
        info.pView = view;
        r = vkCreateSurfaceRENKU(vk->instance, &info, NULL, &vk->surface);
        snprintf(line, sizeof(line), "vkCreateSurfaceRENKU: %d", r);
        check(r == VK_SUCCESS, line);
        if (r != VK_SUCCESS) goto done;

        uint32_t count = 1;
        vkEnumeratePhysicalDevices(vk->instance, &count, &vk->pdev);
        check(count == 1, "a physical device");
        if (count != 1) goto done;
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(vk->pdev, &props);
        printf("      device: %s\n", props.deviceName);
    }

    /* What the surface says about changing modes. */
    {
        const VkPresentModeKHR all[] = { VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,
                                         VK_PRESENT_MODE_MAILBOX_KHR };
        for (unsigned m = 0; m < 3; m++) {
            VkPresentModeKHR modes[8];
            uint32_t count = 8;
            compatible_modes(vk, all[m], modes, &count);
            bool ok = count == 3 && modes[0] == all[m];
            for (unsigned i = 0; i < 3; i++)
                ok = ok && has_mode(modes, count, all[i]);
            snprintf(line, sizeof(line), "mode %d is compatible with %u modes, itself first", all[m],
                     count);
            check(ok, line);
        }
        VkPresentModeKHR one = VK_PRESENT_MODE_MAX_ENUM_KHR;
        uint32_t count = 1;
        compatible_modes(vk, VK_PRESENT_MODE_MAILBOX_KHR, &one, &count);
        snprintf(line, sizeof(line), "a one-entry array gets the queried mode: %u entry, mode %d",
                 count, one);
        check(count == 1 && one == VK_PRESENT_MODE_MAILBOX_KHR, line);
    }

    /* The device, with swapchainMaintenance1. */
    {
        uint32_t count = 0;
        vkEnumerateDeviceExtensionProperties(vk->pdev, NULL, &count, NULL);
        VkExtensionProperties *exts = new VkExtensionProperties[count];
        vkEnumerateDeviceExtensionProperties(vk->pdev, NULL, &count, exts);
        bool has = has_extension(exts, count, VK_KHR_SWAPCHAIN_EXTENSION_NAME) &&
                   has_extension(exts, count, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
        delete[] exts;
        check(has, "device offers VK_KHR_swapchain and VK_KHR_swapchain_maintenance1");
        if (!has) goto done;

        VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR m1 = {
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR };
        VkPhysicalDeviceFeatures2 features = { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
        features.pNext = &m1;
        vkGetPhysicalDeviceFeatures2(vk->pdev, &features);
        check(m1.swapchainMaintenance1, "swapchainMaintenance1 feature");
        if (!m1.swapchainMaintenance1) goto done;

        VkBool32 supported = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(vk->pdev, 0, vk->surface, &supported);
        check(supported, "queue family 0 can present to the surface");
        if (!supported) goto done;

        float priority = 1.0f;
        VkDeviceQueueCreateInfo queue = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
        queue.queueFamilyIndex = 0;
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        const char *dev_exts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME,
                                   VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME };
        VkDeviceCreateInfo info = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
        info.pNext = &m1; /* swapchainMaintenance1 = VK_TRUE, as queried */
        info.queueCreateInfoCount = 1;
        info.pQueueCreateInfos = &queue;
        info.enabledExtensionCount = 2;
        info.ppEnabledExtensionNames = dev_exts;
        m1.pNext = NULL;
        r = vkCreateDevice(vk->pdev, &info, NULL, &vk->device);
        snprintf(line, sizeof(line), "vkCreateDevice: %d", r);
        check(r == VK_SUCCESS, line);
        if (r != VK_SUCCESS) goto done;
        vkGetDeviceQueue(vk->device, 0, 0, &vk->queue);

        VkCommandPoolCreateInfo pool = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = 0;
        vkCreateCommandPool(vk->device, &pool, NULL, &vk->pool);
        VkCommandBufferAllocateInfo alloc = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        alloc.commandPool = vk->pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        vkAllocateCommandBuffers(vk->device, &alloc, &vk->cmd);
        VkSemaphoreCreateInfo sem = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        vkCreateSemaphore(vk->device, &sem, NULL, &vk->acquired);
        vkCreateSemaphore(vk->device, &sem, NULL, &vk->rendered);
        VkFenceCreateInfo fence = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vkCreateFence(vk->device, &fence, NULL, &vk->fence);
    }

    /* Made with FIFO, changed at presents. */
    r = make_swapchain(vk, VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR);
    snprintf(line, sizeof(line), "swapchain FIFO, allowed {FIFO, IMMEDIATE}, %ux%u: %d",
             vk->extent.width, vk->extent.height, r);
    check(r == VK_SUCCESS, line);
    if (r != VK_SUCCESS) goto done;
    run(vk, VK_PRESENT_MODE_FIFO_KHR, 0.0f, 1.0f, 0.0f, "made FIFO, FIFO");
    expect_colour(window, view, 0x00ff00, "after FIFO");
    run(vk, VK_PRESENT_MODE_IMMEDIATE_KHR, 0.0f, 0.0f, 1.0f, "made FIFO, IMMEDIATE");
    expect_colour(window, view, 0x0000ff, "after the change to IMMEDIATE");
    run(vk, VK_PRESENT_MODE_FIFO_KHR, 1.0f, 0.0f, 0.0f, "made FIFO, FIFO again");
    expect_colour(window, view, 0xff0000, "after the change back to FIFO");

    /* Made with IMMEDIATE: FIFO presents later are paced by the retrace too. */
    r = make_swapchain(vk, VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR);
    snprintf(line, sizeof(line), "swapchain IMMEDIATE, allowed {IMMEDIATE, FIFO}: %d", r);
    check(r == VK_SUCCESS, line);
    if (r != VK_SUCCESS) goto done;
    run(vk, VK_PRESENT_MODE_IMMEDIATE_KHR, 0.0f, 1.0f, 0.0f, "made IMMEDIATE, IMMEDIATE");
    run(vk, VK_PRESENT_MODE_FIFO_KHR, 0.0f, 0.0f, 1.0f, "made IMMEDIATE, FIFO");
    expect_colour(window, view, 0x0000ff, "after the change to FIFO");

done:
    if (vk->device) {
        vkDeviceWaitIdle(vk->device);
        if (vk->swapchain) vkDestroySwapchainKHR(vk->device, vk->swapchain, NULL);
        if (vk->fence) vkDestroyFence(vk->device, vk->fence, NULL);
        if (vk->acquired) vkDestroySemaphore(vk->device, vk->acquired, NULL);
        if (vk->rendered) vkDestroySemaphore(vk->device, vk->rendered, NULL);
        if (vk->pool) vkDestroyCommandPool(vk->device, vk->pool, NULL);
        vkDestroyDevice(vk->device, NULL);
    }
    if (vk->instance) {
        if (vk->surface) vkDestroySurfaceKHR(vk->instance, vk->surface, NULL);
        vkDestroyInstance(vk->instance, NULL);
    }

    window->Lock();
    window->Quit();
    be_app->PostMessage(B_QUIT_REQUESTED);
    return 0;
}

class App : public BApplication
{
public:
    App() : BApplication("application/x-vnd.renku-presentmodeprobe") {}
    void ReadyToRun()
    {
        resume_thread(spawn_thread(test_thread, "presentmodeprobe test", B_NORMAL_PRIORITY, NULL));
    }
};

int main(void)
{
    App app;
    app.Run();
    printf("presentmodeprobe: %d failure(s)\n", failures);
    return failures;
}
