/* SPDX-License-Identifier: GPL-3.0-or-later */
/* hle_vulkan_host.h on the Switch: ScarletNX's GLES library as a Vulkan app on NVK (nxvk), drawing to the
   console's one window (nwindowGetDefault()) through VK_NN_vi_surface.

   nxvk exports no vk* command, only the ICD's vk_icdGetInstanceProcAddr, which Mesa answers for every command (a
   device command from an instance too: the dispatch is the object's own). So this file resolves what it needs
   through that, and defines vkGetInstanceProcAddr for gles_vk.c, which calls it directly (volk's shim has nothing
   to load). It is a wrapper that answers vkDestroySurfaceKHR with ours: the window is one surface, shared. */
#ifndef VK_USE_PLATFORM_VI_NN
#define VK_USE_PLATFORM_VI_NN 1
#endif
#include "android/bridge/hle_vulkan_host.h"
#include <switch.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char* name);

#define HOST_LOG(...) fprintf(stderr, "gles_nx vk: " __VA_ARGS__)

/* every command this file calls, resolved by hle_vulkan_create_instance (the same for any instance) */
static struct {
    PFN_vkCreateInstance CreateInstance;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkEnumerateDeviceExtensionProperties EnumerateDeviceExtensionProperties;
    PFN_vkCreateDevice CreateDevice;
    PFN_vkCreateViSurfaceNN CreateViSurfaceNN;
    PFN_vkDestroySurfaceKHR DestroySurfaceKHR;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR GetPhysicalDeviceSurfaceCapabilitiesKHR;
    PFN_vkDestroyDevice DestroyDevice;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkCreateSwapchainKHR CreateSwapchainKHR;
    PFN_vkDestroySwapchainKHR DestroySwapchainKHR;
    PFN_vkGetSwapchainImagesKHR GetSwapchainImagesKHR;
    PFN_vkQueuePresentKHR QueuePresentKHR;
} nx;

/* the window's surface: one VkSurfaceKHR for the one NWindow, handed to every create/probe and destroyed with its
   last user. A second vkCreateViSurfaceNN on the window is never made, whatever mix of probe and real surfaces
   (and EGL window surfaces) the GLES library asks for */
static struct {
    pthread_mutex_t lock;
    VkInstance instance;
    VkSurfaceKHR surface;
    unsigned users;
} win = {.lock = PTHREAD_MUTEX_INITIALIZER};

static bool resolve(VkInstance instance) {
#define LOAD(field, name)                                                                                 \
    if (!(nx.field = (PFN_##name)vk_icdGetInstanceProcAddr(instance, #name))) {                           \
        HOST_LOG("no entry point %s\n", #name);                                                           \
        return false;                                                                                     \
    }
    LOAD(CreateInstance, vkCreateInstance)
    LOAD(EnumerateInstanceExtensionProperties, vkEnumerateInstanceExtensionProperties)
    if (!instance) return true;
    LOAD(DestroyInstance, vkDestroyInstance)
    LOAD(EnumerateDeviceExtensionProperties, vkEnumerateDeviceExtensionProperties)
    LOAD(CreateDevice, vkCreateDevice)
    LOAD(CreateViSurfaceNN, vkCreateViSurfaceNN)
    LOAD(DestroySurfaceKHR, vkDestroySurfaceKHR)
    LOAD(GetPhysicalDeviceSurfaceCapabilitiesKHR, vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
    LOAD(DestroyDevice, vkDestroyDevice)
    LOAD(GetDeviceQueue, vkGetDeviceQueue)
    LOAD(CreateSwapchainKHR, vkCreateSwapchainKHR)
    LOAD(DestroySwapchainKHR, vkDestroySwapchainKHR)
    LOAD(GetSwapchainImagesKHR, vkGetSwapchainImagesKHR)
    LOAD(QueuePresentKHR, vkQueuePresentKHR)
#undef LOAD
    return true;
}

/* vkDestroySurfaceKHR as the GLES library sees it: the window's surface goes with its last user */
static VKAPI_ATTR void VKAPI_CALL host_destroy_surface(VkInstance instance, VkSurfaceKHR surface,
                                                       const VkAllocationCallbacks* alloc) {
    if (!surface) return;
    pthread_mutex_lock(&win.lock);
    if (surface == win.surface && instance == win.instance) {
        if (win.users && --win.users) {
            pthread_mutex_unlock(&win.lock);
            return;
        }
        win.surface = VK_NULL_HANDLE;
        win.instance = VK_NULL_HANDLE;
    }
    pthread_mutex_unlock(&win.lock);
    if (nx.DestroySurfaceKHR) nx.DestroySurfaceKHR(instance, surface, alloc);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (name && !strcmp(name, "vkDestroySurfaceKHR") && instance) return (PFN_vkVoidFunction)host_destroy_surface;
    if (name && !strcmp(name, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)vkGetInstanceProcAddr;
    return vk_icdGetInstanceProcAddr(instance, name);
}

static bool instance_has(const VkExtensionProperties* list, uint32_t n, const char* name) {
    for (uint32_t i = 0; i < n; ++i)
        if (!strcmp(list[i].extensionName, name)) return true;
    return false;
}

VkResult hle_vulkan_create_instance(const VkInstanceCreateInfo* in, VkInstance* out) {
    /* nxvk refuses a device on the (non-conformant) Tegra X1 without this: set before the first instance */
    setenv("NVK_I_WANT_A_BROKEN_VULKAN_DRIVER", "1", 1);
    if (!resolve(VK_NULL_HANDLE)) return VK_ERROR_INITIALIZATION_FAILED;
    uint32_t have = 0;
    nx.EnumerateInstanceExtensionProperties(NULL, &have, NULL);
    VkExtensionProperties* list = calloc(have ? have : 1, sizeof *list);
    const char** names = calloc(in->enabledExtensionCount + 3, sizeof *names);
    if (!list || !names) {
        free(list);
        free(names);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    nx.EnumerateInstanceExtensionProperties(NULL, &have, list);
    uint32_t n = 0;
    bool surface = false;
    for (uint32_t i = 0; i < in->enabledExtensionCount; ++i) {
        const char* e = in->ppEnabledExtensionNames[i];
        if (!strcmp(e, "VK_KHR_android_surface")) {
            surface = true;
            continue;
        }
        if (instance_has(list, have, e)) names[n++] = e;
        else HOST_LOG("the instance extension %s is not NVK's: left out\n", e);
    }
    if (surface) {
        static const char* const window[] = {"VK_KHR_surface", "VK_NN_vi_surface"};
        for (unsigned w = 0; w < 2; ++w) {
            bool dup = false;
            for (uint32_t k = 0; k < n && !dup; ++k) dup = !strcmp(names[k], window[w]);
            if (!dup) names[n++] = window[w];
        }
    }
    free(list);
    VkInstanceCreateInfo info = *in;
    info.enabledExtensionCount = n;
    info.ppEnabledExtensionNames = names;
    VkResult r = nx.CreateInstance(&info, NULL, out);
    free(names);
    if (r == VK_SUCCESS && !resolve(*out)) {
        r = VK_ERROR_INITIALIZATION_FAILED;
        /* the commands are partial: the instance is no use */
        PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)vk_icdGetInstanceProcAddr(*out, "vkDestroyInstance");
        if (destroy) destroy(*out, NULL);
        *out = VK_NULL_HANDLE;
    }
    return r;
}

/* create and probe are one: the window has a single surface here (see win) */
static VkResult window_surface(VkInstance instance, VkSurfaceKHR* out) {
    pthread_mutex_lock(&win.lock);
    if (win.surface && win.instance == instance) {
        ++win.users;
        *out = win.surface;
        pthread_mutex_unlock(&win.lock);
        return VK_SUCCESS;
    }
    VkViSurfaceCreateInfoNN vi = {.sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN,
                                  .window = nwindowGetDefault()};
    VkSurfaceKHR made = VK_NULL_HANDLE;
    VkResult r = nx.CreateViSurfaceNN ? nx.CreateViSurfaceNN(instance, &vi, NULL, &made)
                                      : VK_ERROR_EXTENSION_NOT_PRESENT;
    if (r == VK_SUCCESS) {
        if (!win.surface) { /* another instance's surface, if any, stays untracked: the caller destroys it */
            win.instance = instance;
            win.surface = made;
            win.users = 1;
        }
        *out = made;
    }
    pthread_mutex_unlock(&win.lock);
    return r;
}
VkResult hle_vulkan_create_surface(VkInstance instance, VkSurfaceKHR* out) { return window_surface(instance, out); }
VkResult hle_vulkan_probe_surface(VkInstance instance, VkSurfaceKHR* out) { return window_surface(instance, out); }

VkResult hle_vulkan_surface_capabilities(VkPhysicalDevice physical, VkSurfaceKHR surface,
                                         VkSurfaceCapabilitiesKHR* caps) {
    if (!nx.GetPhysicalDeviceSurfaceCapabilitiesKHR) return VK_ERROR_EXTENSION_NOT_PRESENT;
    VkResult r = nx.GetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, caps);
    /* the VI surface leaves the size to the swapchain: say the handheld screen's, in the surface's bounds, as the
       ScarletNX desktop host does with the guest window's */
    if (r == VK_SUCCESS && caps->currentExtent.width == UINT32_MAX) {
        uint32_t w = 1280, h = 720;
        if (w < caps->minImageExtent.width) w = caps->minImageExtent.width;
        if (w > caps->maxImageExtent.width) w = caps->maxImageExtent.width;
        if (h < caps->minImageExtent.height) h = caps->minImageExtent.height;
        if (h > caps->maxImageExtent.height) h = caps->maxImageExtent.height;
        caps->currentExtent = (VkExtent2D){w, h};
    }
    return r;
}

VkResult hle_vulkan_create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo* in, VkDevice* out) {
    if (!nx.CreateDevice) return VK_ERROR_INITIALIZATION_FAILED;
    /* the extensions NVK has, as for the instance */
    uint32_t have = 0;
    nx.EnumerateDeviceExtensionProperties(physical, NULL, &have, NULL);
    VkExtensionProperties* list = calloc(have ? have : 1, sizeof *list);
    const char** names = calloc(in->enabledExtensionCount + 1, sizeof *names);
    if (!list || !names) {
        free(list);
        free(names);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    nx.EnumerateDeviceExtensionProperties(physical, NULL, &have, list);
    uint32_t n = 0;
    for (uint32_t i = 0; i < in->enabledExtensionCount; ++i) {
        const char* e = in->ppEnabledExtensionNames[i];
        if (instance_has(list, have, e)) names[n++] = e;
        else HOST_LOG("the device extension %s is not NVK's: left out\n", e);
    }
    VkDeviceCreateInfo info = *in;
    info.enabledExtensionCount = n;
    info.ppEnabledExtensionNames = names;
    VkResult r = nx.CreateDevice(physical, &info, NULL, out);
    free(list);
    free(names);
    return r;
}

void hle_vulkan_get_queue(VkDevice device, uint32_t family, uint32_t index, VkQueue* out) {
    if (nx.GetDeviceQueue) nx.GetDeviceQueue(device, family, index, out);
}

VkResult hle_vulkan_create_swapchain(VkDevice device, const VkSwapchainCreateInfoKHR* in, VkSwapchainKHR* out) {
    if (!nx.CreateSwapchainKHR) return VK_ERROR_INITIALIZATION_FAILED;
    VkSwapchainCreateInfoKHR info = *in;
    info.imageUsage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; /* every surface supports it */
    return nx.CreateSwapchainKHR(device, &info, NULL, out);
}

VkResult hle_vulkan_swapchain_images(VkDevice device, VkSwapchainKHR swapchain, uint32_t* count, VkImage* images) {
    if (!nx.GetSwapchainImagesKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return nx.GetSwapchainImagesKHR(device, swapchain, count, images);
}

void hle_vulkan_destroy_swapchain(VkDevice device, VkSwapchainKHR swapchain) {
    if (swapchain && nx.DestroySwapchainKHR) nx.DestroySwapchainKHR(device, swapchain, NULL);
}

void hle_vulkan_destroy_device(VkDevice device) {
    if (device && nx.DestroyDevice) nx.DestroyDevice(device, NULL);
}

void hle_vulkan_destroy_instance(VkInstance instance) {
    if (!instance || !nx.DestroyInstance) return;
    /* the window's surface a caller left: before its instance */
    pthread_mutex_lock(&win.lock);
    VkSurfaceKHR left = win.instance == instance ? win.surface : VK_NULL_HANDLE;
    if (left) {
        win.surface = VK_NULL_HANDLE;
        win.instance = VK_NULL_HANDLE;
    }
    win.users = 0;
    pthread_mutex_unlock(&win.lock);
    if (left && nx.DestroySurfaceKHR) nx.DestroySurfaceKHR(instance, left, NULL);
    nx.DestroyInstance(instance, NULL);
}

VkResult hle_vulkan_present(VkQueue queue, const VkPresentInfoKHR* info) {
    if (!nx.QueuePresentKHR) return VK_ERROR_INITIALIZATION_FAILED;
    return nx.QueuePresentKHR(queue, info);
}
