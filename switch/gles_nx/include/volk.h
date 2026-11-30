/* SPDX-License-Identifier: MIT */
/* volk on the Switch: there is no loader to open. nxvk's libnvk.a exports no vk* command, only the ICD's
   vk_icdGetInstanceProcAddr; ScarletNX's GLES code loads every command into its own table (gles_vk.c's GLES_LOAD)
   through vkGetInstanceProcAddr, which gles_nx/vk/vk_host_nx.c defines over the ICD entry. Calling any other vk*
   prototype directly links to nothing. ScarletNX's calls to volk's own functions get these no-ops */
#pragma once
#include <vulkan/vulkan.h>

static inline VkResult volkInitialize(void) { return VK_SUCCESS; }
static inline void volkLoadInstance(VkInstance instance) { (void)instance; }
static inline void volkLoadInstanceOnly(VkInstance instance) { (void)instance; }
static inline void volkLoadDevice(VkDevice device) { (void)device; }
static inline uint32_t volkGetInstanceVersion(void) { return VK_API_VERSION_1_3; }
