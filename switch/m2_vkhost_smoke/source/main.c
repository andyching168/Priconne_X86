/* SPDX-License-Identifier: GPL-3.0-or-later */
/* M2b: the hle_vulkan_host.h layer (gles_nx/vk/vk_host_nx.c) on NVK, driven the way ScarletNX's gles_vk.c does:
   instance (with VK_KHR_android_surface, which the layer turns into VK_NN_vi_surface) -> surface -> device that
   presents -> device + queue -> swapchain -> clear each image to a cycling colour for about 5 s -> teardown, and
   the whole cycle twice. Only the hle_vulkan_* commands create/destroy those objects; the rest are ordinary vk*
   commands resolved through vkGetInstanceProcAddr / vkGetDeviceProcAddr. stdout (nxlink) gets one line per step
   and a final "M2B: PASS" or "M2B: FAIL". */
#include "android/bridge/hle_vulkan_host.h"
#include <switch.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CYCLES 2
#define SECONDS 5
#define MAX_IMAGES 8

static int g_failures;

static void say(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    fflush(stdout);
}

#define STEP(name, expr)                                                         \
    do {                                                                         \
        VkResult r_ = (expr);                                                    \
        say("  %-28s %s (%d)\n", name, r_ == VK_SUCCESS ? "ok" : "FAIL", (int)r_); \
        if (r_ != VK_SUCCESS) {                                                  \
            g_failures++;                                                        \
            goto done;                                                           \
        }                                                                        \
    } while (0)

static u64 now_us(void) { return armTicksToNs(armGetSystemTick()) / 1000; }

/* the ordinary commands the cycle uses, resolved per instance and per device */
#define INSTANCE_FNS(X)                                                                                          \
    X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkDestroySurfaceKHR)     \
    X(vkGetDeviceProcAddr)
#define DEVICE_FNS(X)                                                                                            \
    X(vkDeviceWaitIdle) X(vkQueueSubmit) X(vkAcquireNextImageKHR) X(vkCreateCommandPool) X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier)            \
    X(vkCmdClearColorImage) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateFence) X(vkDestroyFence)         \
    X(vkWaitForFences) X(vkResetFences) X(vkResetCommandBuffer)

static struct {
#define D(n) PFN_##n n;
    INSTANCE_FNS(D)
    DEVICE_FNS(D)
#undef D
} vk;

static bool load_instance(VkInstance inst) {
#define L(n) if (!(vk.n = (PFN_##n)vkGetInstanceProcAddr(inst, #n))) { say("no %s\n", #n); return false; }
    INSTANCE_FNS(L)
#undef L
    return true;
}
static bool load_device(VkDevice dev) {
#define L(n) if (!(vk.n = (PFN_##n)vk.vkGetDeviceProcAddr(dev, #n))) { say("no %s\n", #n); return false; }
    DEVICE_FNS(L)
#undef L
    return true;
}

static bool cycle(int number) {
    say("cycle %d\n", number);
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE, probe = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cbs[MAX_IMAGES] = {0};
    VkSemaphore acquired = VK_NULL_HANDLE, rendered[MAX_IMAGES] = {0};
    VkFence fences[MAX_IMAGES] = {0};
    VkImage images[MAX_IMAGES];
    uint32_t image_count = 0, family = 0;
    unsigned frames = 0;
    int start_failures = g_failures;

    static const char* const iext[] = {"VK_KHR_android_surface"};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                             .pApplicationName = "m2_vkhost_smoke",
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
                                .pApplicationInfo = &app,
                                .enabledExtensionCount = 1,
                                .ppEnabledExtensionNames = iext};
    STEP("create_instance", hle_vulkan_create_instance(&ici, &instance));
    if (!load_instance(instance)) { g_failures++; goto done; }

    /* gles_vk's order: the real surface, then the device that presents to it, then (the probe) a second surface of the
       same window that is let go at once */
    STEP("create_surface", hle_vulkan_create_surface(instance, &surface));
    STEP("probe_surface", hle_vulkan_probe_surface(instance, &probe));
    say("  surfaces: %p %p (%s)\n", (void*)surface, (void*)probe, surface == probe ? "shared" : "separate");

    uint32_t n = 0;
    VkPhysicalDevice physicals[8];
    vk.vkEnumeratePhysicalDevices(instance, &n, NULL);
    if (n > 8) n = 8;
    vk.vkEnumeratePhysicalDevices(instance, &n, physicals);
    bool found = false;
    for (uint32_t i = 0; i < n && !found; ++i) {
        uint32_t nq = 0;
        VkQueueFamilyProperties props[16];
        vk.vkGetPhysicalDeviceQueueFamilyProperties(physicals[i], &nq, NULL);
        if (nq > 16) nq = 16;
        vk.vkGetPhysicalDeviceQueueFamilyProperties(physicals[i], &nq, props);
        for (uint32_t f = 0; f < nq && !found; ++f) {
            VkBool32 present = VK_FALSE;
            vk.vkGetPhysicalDeviceSurfaceSupportKHR(physicals[i], f, surface, &present);
            if ((props[f].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                physical = physicals[i];
                family = f;
                found = true;
            }
        }
    }
    say("  pick_device                  %s\n", found ? "ok" : "FAIL");
    if (!found) { g_failures++; goto done; }
    VkPhysicalDeviceProperties dp;
    vk.vkGetPhysicalDeviceProperties(physical, &dp);
    say("  device %s, Vulkan %u.%u, queue family %u\n", dp.deviceName, VK_VERSION_MAJOR(dp.apiVersion),
        VK_VERSION_MINOR(dp.apiVersion), family);
    /* the probe is let go, as gles_vk does */
    vk.vkDestroySurfaceKHR(instance, probe, NULL);
    probe = VK_NULL_HANDLE;

    VkSurfaceCapabilitiesKHR caps;
    STEP("surface_capabilities", hle_vulkan_surface_capabilities(physical, surface, &caps));
    say("  caps: extent %ux%u, images %u..%u, usage 0x%x\n", caps.currentExtent.width, caps.currentExtent.height,
        caps.minImageCount, caps.maxImageCount, caps.supportedUsageFlags);

    float priority = 1;
    VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
                                   .queueFamilyIndex = family,
                                   .queueCount = 1,
                                   .pQueuePriorities = &priority};
    static const char* const dext[] = {"VK_KHR_swapchain"};
    VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
                              .queueCreateInfoCount = 1,
                              .pQueueCreateInfos = &qci,
                              .enabledExtensionCount = 1,
                              .ppEnabledExtensionNames = dext};
    STEP("create_device", hle_vulkan_create_device(physical, &dci, &device));
    if (!load_device(device)) { g_failures++; goto done; }
    hle_vulkan_get_queue(device, family, 0, &queue);
    say("  get_queue                    %s\n", queue ? "ok" : "FAIL");
    if (!queue) { g_failures++; goto done; }

    uint32_t nf = 0;
    VkSurfaceFormatKHR formats[16];
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &nf, NULL);
    if (nf > 16) nf = 16;
    vk.vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &nf, formats);
    if (!nf) { say("  no surface formats\n"); g_failures++; goto done; }
    VkSurfaceFormatKHR format = formats[0];
    for (uint32_t i = 0; i < nf; ++i)
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM || formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) format = formats[i];
    VkExtent2D extent = caps.currentExtent;
    uint32_t want = caps.minImageCount < 3 ? 3 : caps.minImageCount;
    if (caps.maxImageCount && want > caps.maxImageCount) want = caps.maxImageCount;
    if (want > MAX_IMAGES) want = MAX_IMAGES;
    VkSwapchainCreateInfoKHR sci = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                    .surface = surface,
                                    .minImageCount = want,
                                    .imageFormat = format.format,
                                    .imageColorSpace = format.colorSpace,
                                    .imageExtent = extent,
                                    .imageArrayLayers = 1,
                                    .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                    .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                    .preTransform = caps.currentTransform,
                                    .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                    .presentMode = VK_PRESENT_MODE_FIFO_KHR,
                                    .clipped = VK_TRUE};
    STEP("create_swapchain", hle_vulkan_create_swapchain(device, &sci, &swapchain));
    image_count = MAX_IMAGES;
    STEP("swapchain_images", hle_vulkan_swapchain_images(device, swapchain, &image_count, images));
    say("  %u images, %ux%u, format %d\n", image_count, extent.width, extent.height, (int)format.format);

    VkCommandPoolCreateInfo pci = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                   .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                   .queueFamilyIndex = family};
    STEP("command_pool", vk.vkCreateCommandPool(device, &pci, NULL, &pool));
    VkCommandBufferAllocateInfo cai = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                       .commandPool = pool,
                                       .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                       .commandBufferCount = image_count};
    STEP("command_buffers", vk.vkAllocateCommandBuffers(device, &cai, cbs));
    VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkFenceCreateInfo feni = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, .flags = VK_FENCE_CREATE_SIGNALED_BIT};
    STEP("acquire_semaphore", vk.vkCreateSemaphore(device, &semi, NULL, &acquired));
    for (uint32_t i = 0; i < image_count; ++i) {
        STEP("image_sync", vk.vkCreateSemaphore(device, &semi, NULL, &rendered[i]));
        STEP("image_fence", vk.vkCreateFence(device, &feni, NULL, &fences[i]));
    }

    u64 start = now_us();
    u64 last = start;
    bool bad = false;
    while (now_us() - start < (u64)SECONDS * 1000000) {
        uint32_t index = 0;
        VkResult r = vk.vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { say("  acquire failed %d\n", (int)r); bad = true; break; }
        vk.vkWaitForFences(device, 1, &fences[index], VK_TRUE, UINT64_MAX);
        vk.vkResetFences(device, 1, &fences[index]);
        VkCommandBuffer cb = cbs[index];
        vk.vkResetCommandBuffer(cb, 0);
        VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                       .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        vk.vkBeginCommandBuffer(cb, &bi);
        VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier to_dst = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                                       .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
                                       .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                                       .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                       .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                       .image = images[index],
                                       .subresourceRange = range};
        vk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
                                NULL, 1, &to_dst);
        float t = (float)(now_us() - start) / 1e6f;
        VkClearColorValue colour = {.float32 = {0.5f + 0.5f * sinf(t * 2.0f), 0.5f + 0.5f * sinf(t * 2.0f + 2.09f),
                                                0.5f + 0.5f * sinf(t * 2.0f + 4.19f), 1.0f}};
        vk.vkCmdClearColorImage(cb, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &colour, 1, &range);
        VkImageMemoryBarrier to_present = to_dst;
        to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_present.dstAccessMask = 0;
        to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vk.vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL,
                                0, NULL, 1, &to_present);
        vk.vkEndCommandBuffer(cb);
        VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
                           .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &acquired,
                           .pWaitDstStageMask = &wait_stage,
                           .commandBufferCount = 1,
                           .pCommandBuffers = &cb,
                           .signalSemaphoreCount = 1,
                           .pSignalSemaphores = &rendered[index]};
        r = vk.vkQueueSubmit(queue, 1, &si, fences[index]);
        if (r != VK_SUCCESS) { say("  submit failed %d\n", (int)r); bad = true; break; }
        VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                               .waitSemaphoreCount = 1,
                               .pWaitSemaphores = &rendered[index],
                               .swapchainCount = 1,
                               .pSwapchains = &swapchain,
                               .pImageIndices = &index};
        r = hle_vulkan_present(queue, &pi);
        if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) { say("  present failed %d\n", (int)r); bad = true; break; }
        ++frames;
        if (now_us() - last >= 1000000) {
            say("  %u frames\n", frames);
            last = now_us();
        }
        if (!appletMainLoop()) break;
    }
    double secs = (double)(now_us() - start) / 1e6;
    say("  presented %u frames in %.1f s (%.1f fps)%s\n", frames, secs, frames / secs, bad ? " BAD" : "");
    if (bad || frames < 60) g_failures++;

done:
    say("  teardown\n");
    if (device) vk.vkDeviceWaitIdle(device);
    if (device) {
        for (uint32_t i = 0; i < MAX_IMAGES; ++i) {
            if (fences[i]) vk.vkDestroyFence(device, fences[i], NULL);
            if (rendered[i]) vk.vkDestroySemaphore(device, rendered[i], NULL);
        }
        if (acquired) vk.vkDestroySemaphore(device, acquired, NULL);
        if (pool) vk.vkDestroyCommandPool(device, pool, NULL);
    }
    if (swapchain) hle_vulkan_destroy_swapchain(device, swapchain);
    if (probe) vk.vkDestroySurfaceKHR(instance, probe, NULL);
    if (surface) vk.vkDestroySurfaceKHR(instance, surface, NULL);
    if (device) hle_vulkan_destroy_device(device);
    if (instance) hle_vulkan_destroy_instance(instance);
    say("cycle %d: %s\n", number, g_failures == start_failures ? "ok" : "FAILED");
    return g_failures == start_failures;
}

int main(int argc, char** argv) {
    (void)argc, (void)argv;
    socketInitializeDefault();
    int nxlink = nxlinkStdio();
    say("m2_vkhost_smoke (M2b), nxlink %s\n", nxlink >= 0 ? "on" : "off");
    for (int i = 1; i <= CYCLES; ++i) cycle(i);
    say("M2B: %s\n", g_failures ? "FAIL" : "PASS");
    /* leave the log a moment on the host, then exit by itself */
    svcSleepThread(1000ULL * 1000 * 1000);
    socketExit();
    return g_failures ? 1 : 0;
}
