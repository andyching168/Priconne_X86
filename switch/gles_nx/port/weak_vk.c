// SPDX-License-Identifier: GPL-3.0-or-later
// Weak stand-ins for hle_vulkan_host.h (vk/vk_host_nx.c), linked only while vk/ has no sources (gles_nx.mk): each
// fails with VK_ERROR_INITIALIZATION_FAILED, so the GLES library never gets a device.
#include "android/bridge/hle_vulkan_host.h"

#define WEAK __attribute__((weak))
#define FAIL VK_ERROR_INITIALIZATION_FAILED

WEAK VkResult hle_vulkan_create_instance(const VkInstanceCreateInfo* info, VkInstance* out) { (void)info; (void)out; return FAIL; }
WEAK VkResult hle_vulkan_create_surface(VkInstance instance, VkSurfaceKHR* out) { (void)instance; (void)out; return FAIL; }
WEAK VkResult hle_vulkan_probe_surface(VkInstance instance, VkSurfaceKHR* out) { (void)instance; (void)out; return FAIL; }
WEAK VkResult hle_vulkan_surface_capabilities(VkPhysicalDevice physical, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* caps) {
    (void)physical; (void)surface; (void)caps; return FAIL;
}
WEAK VkResult hle_vulkan_create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, VkDevice* out) {
    (void)physical; (void)info; (void)out; return FAIL;
}
WEAK void hle_vulkan_get_queue(VkDevice device, uint32_t family, uint32_t index, VkQueue* out) {
    (void)device; (void)family; (void)index; *out = VK_NULL_HANDLE;
}
WEAK VkResult hle_vulkan_create_swapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info, VkSwapchainKHR* out) {
    (void)device; (void)info; (void)out; return FAIL;
}
WEAK VkResult hle_vulkan_swapchain_images(VkDevice device, VkSwapchainKHR swapchain, uint32_t* count, VkImage* images) {
    (void)device; (void)swapchain; (void)count; (void)images; return FAIL;
}
WEAK void hle_vulkan_destroy_swapchain(VkDevice device, VkSwapchainKHR swapchain) { (void)device; (void)swapchain; }
WEAK void hle_vulkan_destroy_device(VkDevice device) { (void)device; }
WEAK void hle_vulkan_destroy_instance(VkInstance instance) { (void)instance; }
WEAK VkResult hle_vulkan_present(VkQueue queue, const VkPresentInfoKHR* info) { (void)queue; (void)info; return FAIL; }
