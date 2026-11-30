// SPDX-License-Identifier: MIT
// M0: NVK smoke test for the Priconne_X86 Switch port (docs/SWITCH_HOMEBREW_FEASIBILITY.md).
//
// 1. Report the device, and the features / extensions / formats ScarletNX's gles_vk.c asks for.
// 2. Compute: buffer -> rgba8 storage image via imageStore (gles_rgb.comp's path), read back and verify.
// 3. Compute: buffer -> buffer (gles_expand.comp's path), read back and verify.
// 4. Graphics: Vulkan 1.3 dynamic rendering into a VK_NN_vi_surface swapchain. The background is green when
//    every check passed, red otherwise. Press + to exit.
//
// The log goes to stdout (nxlink) and to sdmc:/switch/nvk_smoke/log.txt.
#include <switch.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define VK_NO_PROTOTYPES 1
#ifndef VK_USE_PLATFORM_VI_NN
#define VK_USE_PLATFORM_VI_NN 1
#endif
#include <vulkan/vulkan.h>

#include "expand_comp_spv.h"
#include "rgb_comp_spv.h"
#include "tri_frag_spv.h"
#include "tri_vert_spv.h"

// The ICD entry point of Mesa's NVK, linked statically (nxvk: -Wl,-u,vk_icdGetInstanceProcAddr).
// Calling the ICD directly needs no loader: Mesa dispatches through its own tables.
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance instance, const char* name);

// ---- logging ----

static FILE* g_log;
static int g_failures;

static void log_line(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    if (g_log) {
        va_start(a, fmt);
        vfprintf(g_log, fmt, a);
        va_end(a);
        fflush(g_log);
    }
}
#define LOG(...) log_line(__VA_ARGS__)

#define CHECK(expr)                                                                \
    do {                                                                           \
        VkResult r_ = (expr);                                                      \
        if (r_ != VK_SUCCESS) {                                                    \
            LOG("FAIL %s:%d: %s -> VkResult %d\n", __FILE__, __LINE__, #expr, r_); \
            g_failures++;                                                          \
            return false;                                                          \
        }                                                                          \
    } while (0)

static u64 now_us(void) { return armTicksToNs(armGetSystemTick()) / 1000; }

// ---- Vulkan entry points ----

#define GLOBAL_FNS(X) X(vkCreateInstance) X(vkEnumerateInstanceExtensionProperties)

#define INSTANCE_FNS(X)                                                                                        \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties)                        \
    X(vkGetPhysicalDeviceFeatures2) X(vkGetPhysicalDeviceFormatProperties)                                     \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties)                         \
    X(vkEnumerateDeviceExtensionProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkCreateViSurfaceNN)    \
    X(vkDestroySurfaceKHR) X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR)

#define DEVICE_FNS(X)                                                                                            \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkQueueSubmit) X(vkQueueWaitIdle)                \
    X(vkQueuePresentKHR) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR)              \
    X(vkAcquireNextImageKHR) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkCreateImage) X(vkDestroyImage)              \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkGetBufferMemoryRequirements) X(vkGetImageMemoryRequirements)   \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkBindImageMemory) X(vkMapMemory)                 \
    X(vkUnmapMemory) X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout)              \
    X(vkDestroyDescriptorSetLayout) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout)                          \
    X(vkCreateComputePipelines) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateDescriptorPool)       \
    X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreateCommandPool)       \
    X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer)             \
    X(vkResetCommandBuffer) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants)                 \
    X(vkCmdDispatch) X(vkCmdPipelineBarrier) X(vkCmdCopyImageToBuffer) X(vkCmdBeginRendering)                     \
    X(vkCmdEndRendering) X(vkCmdDraw) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCreateFence) X(vkDestroyFence)   \
    X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) X(vkDestroySemaphore)

#define DECLARE(name) static PFN_##name name;
GLOBAL_FNS(DECLARE)
INSTANCE_FNS(DECLARE)
DEVICE_FNS(DECLARE)
#undef DECLARE

static bool load_global(void) {
#define LOAD(name)                                                    \
    name = (PFN_##name)vk_icdGetInstanceProcAddr(VK_NULL_HANDLE, #name); \
    if (!name) {                                                      \
        LOG("FAIL: no global entry point %s\n", #name);               \
        g_failures++;                                                 \
        return false;                                                 \
    }
    GLOBAL_FNS(LOAD)
#undef LOAD
    return true;
}

static bool load_instance(VkInstance inst) {
#define LOAD(name)                                                 \
    name = (PFN_##name)vk_icdGetInstanceProcAddr(inst, #name);     \
    if (!name) {                                                   \
        LOG("FAIL: no instance entry point %s\n", #name);          \
        g_failures++;                                              \
        return false;                                              \
    }
    INSTANCE_FNS(LOAD)
#undef LOAD
    return true;
}

static bool load_device(VkDevice dev) {
#define LOAD(name)                                            \
    name = (PFN_##name)vkGetDeviceProcAddr(dev, #name);       \
    if (!name) {                                              \
        LOG("FAIL: no device entry point %s\n", #name);       \
        g_failures++;                                         \
        return false;                                         \
    }
    DEVICE_FNS(LOAD)
#undef LOAD
    return true;
}

// ---- state ----

static VkInstance g_inst;
static VkPhysicalDevice g_phys;
static VkPhysicalDeviceMemoryProperties g_mem;
static VkDevice g_dev;
static VkQueue g_queue;
static uint32_t g_qfam;
static VkSurfaceKHR g_surface;
static VkCommandPool g_pool;
static VkCommandBuffer g_cmd;
static VkFence g_fence;

typedef struct {
    VkBuffer buf;
    VkDeviceMemory mem;
    void* map;
    VkDeviceSize size;
} Buffer;

static int find_memory(uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < g_mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (g_mem.memoryTypes[i].propertyFlags & want) == want) return (int)i;
    return -1;
}

static bool make_host_buffer(Buffer* b, VkDeviceSize size, VkBufferUsageFlags usage) {
    memset(b, 0, sizeof *b);
    b->size = size;
    VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage};
    CHECK(vkCreateBuffer(g_dev, &bi, NULL, &b->buf));
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(g_dev, b->buf, &req);
    int type = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (type < 0) {
        LOG("FAIL: no host-visible coherent memory for a buffer\n");
        g_failures++;
        return false;
    }
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                               .memoryTypeIndex = (uint32_t)type};
    CHECK(vkAllocateMemory(g_dev, &ai, NULL, &b->mem));
    CHECK(vkBindBufferMemory(g_dev, b->buf, b->mem, 0));
    CHECK(vkMapMemory(g_dev, b->mem, 0, VK_WHOLE_SIZE, 0, &b->map));
    return true;
}

static void free_buffer(Buffer* b) {
    if (b->map) vkUnmapMemory(g_dev, b->mem);
    if (b->buf) vkDestroyBuffer(g_dev, b->buf, NULL);
    if (b->mem) vkFreeMemory(g_dev, b->mem, NULL);
    memset(b, 0, sizeof *b);
}

static VkShaderModule make_shader(const u8* code, u32 size) {
    VkShaderModuleCreateInfo si = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size,
                                   .pCode = (const uint32_t*)code};
    VkShaderModule m = VK_NULL_HANDLE;
    VkResult r = vkCreateShaderModule(g_dev, &si, NULL, &m);
    if (r != VK_SUCCESS) {
        LOG("FAIL: vkCreateShaderModule -> %d\n", r);
        g_failures++;
    }
    return m;
}

static bool begin_cmd(void) {
    CHECK(vkResetCommandBuffer(g_cmd, 0));
    VkCommandBufferBeginInfo bi = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    CHECK(vkBeginCommandBuffer(g_cmd, &bi));
    return true;
}

static bool submit_and_wait(void) {
    CHECK(vkEndCommandBuffer(g_cmd));
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &g_cmd};
    CHECK(vkResetFences(g_dev, 1, &g_fence));
    CHECK(vkQueueSubmit(g_queue, 1, &si, g_fence));
    CHECK(vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, 5ull * 1000 * 1000 * 1000));
    return true;
}

static void barrier_image(VkImage img, VkImageLayout from, VkImageLayout to, VkAccessFlags src_access,
                          VkAccessFlags dst_access, VkPipelineStageFlags src_stage, VkPipelineStageFlags dst_stage) {
    VkImageMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                              .srcAccessMask = src_access,
                              .dstAccessMask = dst_access,
                              .oldLayout = from,
                              .newLayout = to,
                              .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                              .image = img,
                              .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(g_cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &b);
}

static void barrier_memory(VkAccessFlags src_access, VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                           VkPipelineStageFlags dst_stage) {
    VkMemoryBarrier b = {.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = src_access,
                         .dstAccessMask = dst_access};
    vkCmdPipelineBarrier(g_cmd, src_stage, dst_stage, 0, 1, &b, 0, NULL, 0, NULL);
}

// ---- step 1: instance, device, report ----

static bool has_ext(const VkExtensionProperties* list, uint32_t n, const char* name) {
    for (uint32_t i = 0; i < n; i++)
        if (!strcmp(list[i].extensionName, name)) return true;
    return false;
}

static void report_format(const char* label, VkFormat f) {
    VkFormatProperties p;
    vkGetPhysicalDeviceFormatProperties(g_phys, f, &p);
    LOG("  format %-28s optimal=0x%08x %s%s%s\n", label, p.optimalTilingFeatures,
        (p.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) ? "sampled " : "",
        (p.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) ? "storage " : "",
        (p.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) ? "attachment" : "");
}

static bool init_vulkan(void) {
    if (!load_global()) return false;

    static const char* const inst_exts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_NN_VI_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "nvk_smoke",
                             .apiVersion = VK_API_VERSION_1_3};
    VkInstanceCreateInfo ii = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
                               .enabledExtensionCount = 2, .ppEnabledExtensionNames = inst_exts};
    u64 t0 = now_us();
    CHECK(vkCreateInstance(&ii, NULL, &g_inst));
    LOG("vkCreateInstance: %llu us\n", (unsigned long long)(now_us() - t0));
    if (!load_instance(g_inst)) return false;

    uint32_t n = 1;
    VkResult r = vkEnumeratePhysicalDevices(g_inst, &n, &g_phys);
    if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || n == 0) {
        LOG("FAIL: no physical device (%d, n=%u). Is NVK_I_WANT_A_BROKEN_VULKAN_DRIVER=1 set?\n", r, n);
        g_failures++;
        return false;
    }

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(g_phys, &props);
    LOG("device: %s, Vulkan %u.%u.%u, driver 0x%08x, vendor 0x%04x device 0x%04x\n", props.deviceName,
        VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
        VK_API_VERSION_PATCH(props.apiVersion), props.driverVersion, props.vendorID, props.deviceID);
    LOG("  maxImageDimension2D=%u maxComputeSharedMemorySize=%u maxPushConstantsSize=%u maxBoundDescriptorSets=%u\n",
        props.limits.maxImageDimension2D, props.limits.maxComputeSharedMemorySize, props.limits.maxPushConstantsSize,
        props.limits.maxBoundDescriptorSets);
    LOG("  maxPerStageDescriptorSamplers=%u maxPerStageDescriptorSampledImages=%u maxSamplerAnisotropy=%.1f\n",
        props.limits.maxPerStageDescriptorSamplers, props.limits.maxPerStageDescriptorSampledImages,
        props.limits.maxSamplerAnisotropy);
    if (props.apiVersion < VK_API_VERSION_1_3) {
        LOG("FAIL: ScarletNX's gles_vk wants Vulkan 1.3 for dynamic rendering\n");
        g_failures++;
    }

    vkGetPhysicalDeviceMemoryProperties(g_phys, &g_mem);
    for (uint32_t i = 0; i < g_mem.memoryHeapCount; i++)
        LOG("  heap %u: %llu MiB flags=0x%x\n", i, (unsigned long long)(g_mem.memoryHeaps[i].size >> 20),
            g_mem.memoryHeaps[i].flags);
    for (uint32_t i = 0; i < g_mem.memoryTypeCount; i++)
        LOG("  memtype %u: heap %u flags=0x%x\n", i, g_mem.memoryTypes[i].heapIndex,
            g_mem.memoryTypes[i].propertyFlags);

    // the features gles_vk.c turns on when the device has them
    VkPhysicalDeviceVulkan13Features v13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    VkPhysicalDeviceFeatures2 all = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &v13};
    vkGetPhysicalDeviceFeatures2(g_phys, &all);
    const VkPhysicalDeviceFeatures* f = &all.features;
    LOG("features: dynamicRendering=%u synchronization2=%u ETC2=%u ASTC_LDR=%u BC=%u wideLines=%u largePoints=%u\n",
        v13.dynamicRendering, v13.synchronization2, f->textureCompressionETC2, f->textureCompressionASTC_LDR,
        f->textureCompressionBC, f->wideLines, f->largePoints);
    LOG("  samplerAnisotropy=%u independentBlend=%u imageCubeArray=%u fragmentStoresAndAtomics=%u "
        "vertexPipelineStoresAndAtomics=%u shaderClipDistance=%u depthBiasClamp=%u geometryShader=%u "
        "tessellationShader=%u\n",
        f->samplerAnisotropy, f->independentBlend, f->imageCubeArray, f->fragmentStoresAndAtomics,
        f->vertexPipelineStoresAndAtomics, f->shaderClipDistance, f->depthBiasClamp, f->geometryShader,
        f->tessellationShader);
    if (!v13.dynamicRendering) {
        LOG("FAIL: no dynamicRendering\n");
        g_failures++;
        return false;
    }

    uint32_t next = 0;
    vkEnumerateDeviceExtensionProperties(g_phys, NULL, &next, NULL);
    VkExtensionProperties* exts = calloc(next ? next : 1, sizeof *exts);
    vkEnumerateDeviceExtensionProperties(g_phys, NULL, &next, exts);
    LOG("device extensions: %u\n", next);
    static const char* const wanted[] = {
        "VK_KHR_swapchain", "VK_EXT_depth_clip_control", "VK_EXT_index_type_uint8", "VK_EXT_extended_dynamic_state3",
        "VK_EXT_vertex_input_dynamic_state", "VK_EXT_custom_border_color", "VK_EXT_robustness2",
        "VK_EXT_fragment_shader_interlock", "VK_EXT_graphics_pipeline_library", "VK_EXT_shader_object",
        "VK_EXT_depth_clamp_control", "VK_KHR_present_wait"};
    for (size_t i = 0; i < sizeof wanted / sizeof *wanted; i++)
        LOG("  %-36s %s\n", wanted[i], has_ext(exts, next, wanted[i]) ? "yes" : "no");
    bool has_swapchain = has_ext(exts, next, "VK_KHR_swapchain");
    free(exts);
    if (!has_swapchain) {
        LOG("FAIL: no VK_KHR_swapchain\n");
        g_failures++;
        return false;
    }

    // the formats Unity's Android build ships textures in, and the 3-byte format gles_rgb.comp exists for
    report_format("R8G8B8A8_UNORM", VK_FORMAT_R8G8B8A8_UNORM);
    report_format("R8G8B8_UNORM", VK_FORMAT_R8G8B8_UNORM);
    report_format("ETC2_R8G8B8A8_UNORM_BLOCK", VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK);
    report_format("ASTC_4x4_UNORM_BLOCK", VK_FORMAT_ASTC_4x4_UNORM_BLOCK);
    report_format("ASTC_6x6_UNORM_BLOCK", VK_FORMAT_ASTC_6x6_UNORM_BLOCK);
    report_format("BC7_UNORM_BLOCK", VK_FORMAT_BC7_UNORM_BLOCK);
    report_format("D24_UNORM_S8_UINT", VK_FORMAT_D24_UNORM_S8_UINT);
    report_format("D32_SFLOAT_S8_UINT", VK_FORMAT_D32_SFLOAT_S8_UINT);

    VkViSurfaceCreateInfoNN vi = {.sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN, .window = nwindowGetDefault()};
    CHECK(vkCreateViSurfaceNN(g_inst, &vi, NULL, &g_surface));

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, NULL);
    VkQueueFamilyProperties qf[8];
    if (nq > 8) nq = 8;
    vkGetPhysicalDeviceQueueFamilyProperties(g_phys, &nq, qf);
    g_qfam = UINT32_MAX;
    for (uint32_t i = 0; i < nq; i++) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(g_phys, i, g_surface, &present);
        LOG("  queue family %u: flags=0x%x count=%u present=%u\n", i, qf[i].queueFlags, qf[i].queueCount, present);
        if (g_qfam == UINT32_MAX && present &&
            (qf[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))
            g_qfam = i;
    }
    if (g_qfam == UINT32_MAX) {
        LOG("FAIL: no graphics+compute queue that can present\n");
        g_failures++;
        return false;
    }

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qi = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = g_qfam,
                                  .queueCount = 1, .pQueuePriorities = &prio};
    VkPhysicalDeviceVulkan13Features v13_on = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                               .dynamicRendering = VK_TRUE};
    static const char* const dev_exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo di = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &v13_on,
                             .queueCreateInfoCount = 1, .pQueueCreateInfos = &qi, .enabledExtensionCount = 1,
                             .ppEnabledExtensionNames = dev_exts};
    t0 = now_us();
    CHECK(vkCreateDevice(g_phys, &di, NULL, &g_dev));
    LOG("vkCreateDevice: %llu us\n", (unsigned long long)(now_us() - t0));
    if (!load_device(g_dev)) return false;
    vkGetDeviceQueue(g_dev, g_qfam, 0, &g_queue);

    VkCommandPoolCreateInfo pi = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                  .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
                                  .queueFamilyIndex = g_qfam};
    CHECK(vkCreateCommandPool(g_dev, &pi, NULL, &g_pool));
    VkCommandBufferAllocateInfo ci = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = g_pool,
                                      .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1};
    CHECK(vkAllocateCommandBuffers(g_dev, &ci, &g_cmd));
    VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    CHECK(vkCreateFence(g_dev, &fi, NULL, &g_fence));
    return true;
}

// ---- steps 2 and 3: compute ----

typedef struct {
    VkDescriptorSetLayout layout;
    VkPipelineLayout pipe_layout;
    VkPipeline pipe;
} Compute;

static bool make_compute(Compute* c, const u8* spv, u32 spv_size, VkDescriptorType second, uint32_t push_size,
                         const char* label) {
    memset(c, 0, sizeof *c);
    VkDescriptorSetLayoutBinding b[2] = {
        {.binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .descriptorCount = 1,
         .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT},
        {.binding = 1, .descriptorType = second, .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT}};
    VkDescriptorSetLayoutCreateInfo li = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                          .bindingCount = 2, .pBindings = b};
    CHECK(vkCreateDescriptorSetLayout(g_dev, &li, NULL, &c->layout));
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, push_size};
    VkPipelineLayoutCreateInfo pli = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                      .pSetLayouts = &c->layout, .pushConstantRangeCount = 1,
                                      .pPushConstantRanges = &range};
    CHECK(vkCreatePipelineLayout(g_dev, &pli, NULL, &c->pipe_layout));
    VkShaderModule m = make_shader(spv, spv_size);
    if (!m) return false;
    VkComputePipelineCreateInfo cpi = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                  .module = m, .pName = "main"},
        .layout = c->pipe_layout};
    u64 t0 = now_us();
    VkResult r = vkCreateComputePipelines(g_dev, VK_NULL_HANDLE, 1, &cpi, NULL, &c->pipe);
    LOG("%s: compute pipeline compile %llu us\n", label, (unsigned long long)(now_us() - t0));
    vkDestroyShaderModule(g_dev, m, NULL);
    CHECK(r);
    return true;
}

static void free_compute(Compute* c) {
    if (c->pipe) vkDestroyPipeline(g_dev, c->pipe, NULL);
    if (c->pipe_layout) vkDestroyPipelineLayout(g_dev, c->pipe_layout, NULL);
    if (c->layout) vkDestroyDescriptorSetLayout(g_dev, c->layout, NULL);
}

enum { RGB_W = 64, RGB_H = 64, EXPAND_N = 4096 };

static u8 rgb_expected(uint32_t x, uint32_t y, int ch) {
    switch (ch) {
    case 0: return (u8)(x * 4);
    case 1: return (u8)(y * 4);
    default: return (u8)((x ^ y) * 3 + 7);
    }
}

static bool test_rgb_storage_image(void) {
    LOG("== test: buffer -> rgba8 storage image (gles_rgb.comp path)\n");
    bool ok = false;
    Compute c;
    Buffer src = {0}, readback = {0};
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory img_mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorPool dpool = VK_NULL_HANDLE;

    if (!make_compute(&c, rgb_comp_spv, rgb_comp_spv_size, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8, "rgb")) goto out;
    if (!make_host_buffer(&src, (RGB_W * RGB_H * 3 + 3) & ~3u, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) goto out;
    if (!make_host_buffer(&readback, RGB_W * RGB_H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT)) goto out;
    u8* s = src.map;
    for (uint32_t y = 0; y < RGB_H; y++)
        for (uint32_t x = 0; x < RGB_W; x++)
            for (int ch = 0; ch < 3; ch++) s[(y * RGB_W + x) * 3 + ch] = rgb_expected(x, y, ch);
    memset(readback.map, 0xCD, readback.size);

    VkImageCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
                             .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {RGB_W, RGB_H, 1}, .mipLevels = 1,
                             .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
                             .usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                             .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED};
    if (vkCreateImage(g_dev, &ici, NULL, &img) != VK_SUCCESS) goto fail;
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(g_dev, img, &req);
    int type = find_memory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type < 0) type = find_memory(req.memoryTypeBits, 0);
    VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size,
                               .memoryTypeIndex = (uint32_t)type};
    if (type < 0 || vkAllocateMemory(g_dev, &ai, NULL, &img_mem) != VK_SUCCESS) goto fail;
    if (vkBindImageMemory(g_dev, img, img_mem, 0) != VK_SUCCESS) goto fail;
    VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
                                 .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = VK_FORMAT_R8G8B8A8_UNORM,
                                 .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    if (vkCreateImageView(g_dev, &vci, NULL, &view) != VK_SUCCESS) goto fail;

    VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1}};
    VkDescriptorPoolCreateInfo dpi = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
                                      .poolSizeCount = 2, .pPoolSizes = sizes};
    if (vkCreateDescriptorPool(g_dev, &dpi, NULL, &dpool) != VK_SUCCESS) goto fail;
    VkDescriptorSet set;
    VkDescriptorSetAllocateInfo dsai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &c.layout};
    if (vkAllocateDescriptorSets(g_dev, &dsai, &set) != VK_SUCCESS) goto fail;
    VkDescriptorBufferInfo dbi = {src.buf, 0, VK_WHOLE_SIZE};
    VkDescriptorImageInfo dii = {.imageView = view, .imageLayout = VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, .pImageInfo = &dii}};
    vkUpdateDescriptorSets(g_dev, 2, w, 0, NULL);

    if (!begin_cmd()) goto out;
    barrier_image(img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, 0, VK_ACCESS_SHADER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipe);
    vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipe_layout, 0, 1, &set, 0, NULL);
    int32_t size[2] = {RGB_W, RGB_H};
    vkCmdPushConstants(g_cmd, c.pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof size, size);
    vkCmdDispatch(g_cmd, RGB_W / 8, RGB_H / 8, 1);
    barrier_image(img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_SHADER_WRITE_BIT,
                  VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy region = {.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                .imageExtent = {RGB_W, RGB_H, 1}};
    vkCmdCopyImageToBuffer(g_cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buf, 1, &region);
    barrier_memory(VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                   VK_PIPELINE_STAGE_HOST_BIT);
    u64 t0 = now_us();
    if (!submit_and_wait()) goto out;
    LOG("rgb: submit+wait %llu us\n", (unsigned long long)(now_us() - t0));

    const u8* d = readback.map;
    int bad = 0;
    for (uint32_t y = 0; y < RGB_H; y++)
        for (uint32_t x = 0; x < RGB_W; x++) {
            const u8* px = d + (y * RGB_W + x) * 4;
            bool good = px[0] == rgb_expected(x, y, 0) && px[1] == rgb_expected(x, y, 1) &&
                        px[2] == rgb_expected(x, y, 2) && px[3] == 255;
            if (!good && bad++ < 4)
                LOG("  mismatch at (%u,%u): got %02x %02x %02x %02x want %02x %02x %02x ff\n", x, y, px[0], px[1],
                    px[2], px[3], rgb_expected(x, y, 0), rgb_expected(x, y, 1), rgb_expected(x, y, 2));
        }
    ok = bad == 0;
    LOG("rgb: %s (%d of %d texels wrong)\n", ok ? "PASS" : "FAIL", bad, RGB_W * RGB_H);
    if (!ok) g_failures++;
    goto out;
fail:
    LOG("FAIL: rgb setup\n");
    g_failures++;
out:
    if (dpool) vkDestroyDescriptorPool(g_dev, dpool, NULL);
    if (view) vkDestroyImageView(g_dev, view, NULL);
    if (img) vkDestroyImage(g_dev, img, NULL);
    if (img_mem) vkFreeMemory(g_dev, img_mem, NULL);
    free_buffer(&src);
    free_buffer(&readback);
    free_compute(&c);
    return ok;
}

static bool test_buffer_expand(void) {
    LOG("== test: buffer -> buffer (gles_expand.comp path)\n");
    bool ok = false;
    Compute c;
    Buffer src = {0}, dst = {0};
    VkDescriptorPool dpool = VK_NULL_HANDLE;

    if (!make_compute(&c, expand_comp_spv, expand_comp_spv_size, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4, "expand"))
        goto out;
    if (!make_host_buffer(&src, EXPAND_N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) goto out;
    if (!make_host_buffer(&dst, EXPAND_N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)) goto out;
    uint32_t* s = src.map;
    for (uint32_t i = 0; i < EXPAND_N; i++) s[i] = i * 0x01010101u ^ 0x5A5A5A5Au;
    memset(dst.map, 0, dst.size);

    VkDescriptorPoolSize sizes[1] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2}};
    VkDescriptorPoolCreateInfo dpi = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
                                      .poolSizeCount = 1, .pPoolSizes = sizes};
    if (vkCreateDescriptorPool(g_dev, &dpi, NULL, &dpool) != VK_SUCCESS) goto fail;
    VkDescriptorSet set;
    VkDescriptorSetAllocateInfo dsai = {.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = dpool, .descriptorSetCount = 1, .pSetLayouts = &c.layout};
    if (vkAllocateDescriptorSets(g_dev, &dsai, &set) != VK_SUCCESS) goto fail;
    VkDescriptorBufferInfo bi[2] = {{src.buf, 0, VK_WHOLE_SIZE}, {dst.buf, 0, VK_WHOLE_SIZE}};
    VkWriteDescriptorSet w[2] = {
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[0]},
        {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
         .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &bi[1]}};
    vkUpdateDescriptorSets(g_dev, 2, w, 0, NULL);

    if (!begin_cmd()) goto out;
    vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipe);
    vkCmdBindDescriptorSets(g_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, c.pipe_layout, 0, 1, &set, 0, NULL);
    uint32_t count = EXPAND_N;
    vkCmdPushConstants(g_cmd, c.pipe_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof count, &count);
    vkCmdDispatch(g_cmd, EXPAND_N / 64, 1, 1);
    barrier_memory(VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                   VK_PIPELINE_STAGE_HOST_BIT);
    if (!submit_and_wait()) goto out;

    const uint32_t* d = dst.map;
    int bad = 0;
    for (uint32_t i = 0; i < EXPAND_N; i++) {
        uint32_t want = s[i] * 2654435761u + i;
        if (d[i] != want && bad++ < 4) LOG("  mismatch at %u: got %08x want %08x\n", i, d[i], want);
    }
    ok = bad == 0;
    LOG("expand: %s (%d of %d words wrong)\n", ok ? "PASS" : "FAIL", bad, EXPAND_N);
    if (!ok) g_failures++;
    goto out;
fail:
    LOG("FAIL: expand setup\n");
    g_failures++;
out:
    if (dpool) vkDestroyDescriptorPool(g_dev, dpool, NULL);
    free_buffer(&src);
    free_buffer(&dst);
    free_compute(&c);
    return ok;
}

// ---- step 4: swapchain + dynamic rendering ----

enum { MAX_IMAGES = 8 };

static VkSwapchainKHR g_swap;
static VkFormat g_swap_format;
static VkExtent2D g_extent;
static uint32_t g_image_count;
static VkImage g_images[MAX_IMAGES];
static VkImageView g_views[MAX_IMAGES];
static VkSemaphore g_acquired, g_rendered[MAX_IMAGES];
static VkPipelineLayout g_tri_layout;
static VkPipeline g_tri;

static bool make_swapchain(void) {
    VkSurfaceCapabilitiesKHR caps;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_phys, g_surface, &caps));
    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, g_surface, &nf, NULL);
    VkSurfaceFormatKHR formats[16];
    if (nf > 16) nf = 16;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_phys, g_surface, &nf, formats);
    if (nf == 0) {
        LOG("FAIL: surface has no formats\n");
        g_failures++;
        return false;
    }
    VkSurfaceFormatKHR fmt = formats[0];
    for (uint32_t i = 0; i < nf; i++)
        if (formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) fmt = formats[i];
    g_swap_format = fmt.format;
    g_extent = caps.currentExtent;
    if (g_extent.width == UINT32_MAX) g_extent = (VkExtent2D){1280, 720};
    uint32_t want = caps.minImageCount < 3 ? 3 : caps.minImageCount;
    if (caps.maxImageCount && want > caps.maxImageCount) want = caps.maxImageCount;
    LOG("swapchain: %ux%u format %d, images min %u max %u, using %u\n", g_extent.width, g_extent.height, fmt.format,
        caps.minImageCount, caps.maxImageCount, want);

    VkSwapchainCreateInfoKHR sci = {.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
                                    .surface = g_surface,
                                    .minImageCount = want,
                                    .imageFormat = fmt.format,
                                    .imageColorSpace = fmt.colorSpace,
                                    .imageExtent = g_extent,
                                    .imageArrayLayers = 1,
                                    .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                                    .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
                                    .preTransform = caps.currentTransform,
                                    .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                                    .presentMode = VK_PRESENT_MODE_FIFO_KHR,
                                    .clipped = VK_TRUE};
    CHECK(vkCreateSwapchainKHR(g_dev, &sci, NULL, &g_swap));
    g_image_count = MAX_IMAGES;
    CHECK(vkGetSwapchainImagesKHR(g_dev, g_swap, &g_image_count, g_images));
    VkSemaphoreCreateInfo semi = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    CHECK(vkCreateSemaphore(g_dev, &semi, NULL, &g_acquired));
    for (uint32_t i = 0; i < g_image_count; i++) {
        VkImageViewCreateInfo vci = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = g_images[i],
                                     .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = g_swap_format,
                                     .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        CHECK(vkCreateImageView(g_dev, &vci, NULL, &g_views[i]));
        CHECK(vkCreateSemaphore(g_dev, &semi, NULL, &g_rendered[i]));
    }
    return true;
}

static bool make_triangle_pipeline(void) {
    VkPushConstantRange range = {VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float)};
    VkPipelineLayoutCreateInfo pli = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                      .pushConstantRangeCount = 1, .pPushConstantRanges = &range};
    CHECK(vkCreatePipelineLayout(g_dev, &pli, NULL, &g_tri_layout));
    VkShaderModule vs = make_shader(tri_vert_spv, tri_vert_spv_size);
    VkShaderModule fs = make_shader(tri_frag_spv, tri_frag_spv_size);
    if (!vs || !fs) return false;
    VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vs, .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fs, .pName = "main"}};
    VkPipelineVertexInputStateCreateInfo vin = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                 .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                            .viewportCount = 1, .scissorCount = 1};
    VkPipelineRasterizationStateCreateInfo rs = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                                                 .polygonMode = VK_POLYGON_MODE_FILL,
                                                 .cullMode = VK_CULL_MODE_NONE,
                                                 .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
                                                 .lineWidth = 1.0f};
    VkPipelineMultisampleStateCreateInfo ms = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                               .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
    VkPipelineColorBlendAttachmentState att = {.colorWriteMask = 0xF};
    VkPipelineColorBlendStateCreateInfo cb = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                              .attachmentCount = 1, .pAttachments = &att};
    VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn = {.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                            .dynamicStateCount = 2, .pDynamicStates = dyn_states};
    VkPipelineRenderingCreateInfo rend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                          .colorAttachmentCount = 1, .pColorAttachmentFormats = &g_swap_format};
    VkGraphicsPipelineCreateInfo gpi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                        .pNext = &rend,
                                        .stageCount = 2,
                                        .pStages = stages,
                                        .pVertexInputState = &vin,
                                        .pInputAssemblyState = &ia,
                                        .pViewportState = &vp,
                                        .pRasterizationState = &rs,
                                        .pMultisampleState = &ms,
                                        .pColorBlendState = &cb,
                                        .pDynamicState = &dyn,
                                        .layout = g_tri_layout};
    u64 t0 = now_us();
    VkResult r = vkCreateGraphicsPipelines(g_dev, VK_NULL_HANDLE, 1, &gpi, NULL, &g_tri);
    LOG("triangle: graphics pipeline compile %llu us\n", (unsigned long long)(now_us() - t0));
    vkDestroyShaderModule(g_dev, vs, NULL);
    vkDestroyShaderModule(g_dev, fs, NULL);
    CHECK(r);
    return true;
}

static bool draw_frame(float t, bool all_passed) {
    CHECK(vkWaitForFences(g_dev, 1, &g_fence, VK_TRUE, UINT64_MAX));
    uint32_t idx;
    CHECK(vkAcquireNextImageKHR(g_dev, g_swap, UINT64_MAX, g_acquired, VK_NULL_HANDLE, &idx));
    if (!begin_cmd()) return false;
    barrier_image(g_images[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkClearValue clear = {.color = {.float32 = {all_passed ? 0.05f : 0.6f, all_passed ? 0.45f : 0.05f, 0.08f, 1.0f}}};
    VkRenderingAttachmentInfo color = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                       .imageView = g_views[idx],
                                       .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                       .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                       .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
                                       .clearValue = clear};
    VkRenderingInfo ri = {.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = {{0, 0}, g_extent},
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color};
    vkCmdBeginRendering(g_cmd, &ri);
    VkViewport viewport = {0, 0, (float)g_extent.width, (float)g_extent.height, 0, 1};
    VkRect2D scissor = {{0, 0}, g_extent};
    vkCmdSetViewport(g_cmd, 0, 1, &viewport);
    vkCmdSetScissor(g_cmd, 0, 1, &scissor);
    vkCmdBindPipeline(g_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_tri);
    vkCmdPushConstants(g_cmd, g_tri_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof t, &t);
    vkCmdDraw(g_cmd, 3, 1, 0, 0);
    vkCmdEndRendering(g_cmd);
    barrier_image(g_images[idx], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    CHECK(vkEndCommandBuffer(g_cmd));
    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = {.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &g_acquired,
                       .pWaitDstStageMask = &wait_stage, .commandBufferCount = 1, .pCommandBuffers = &g_cmd,
                       .signalSemaphoreCount = 1, .pSignalSemaphores = &g_rendered[idx]};
    CHECK(vkResetFences(g_dev, 1, &g_fence));
    CHECK(vkQueueSubmit(g_queue, 1, &si, g_fence));
    VkPresentInfoKHR pi = {.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
                           .pWaitSemaphores = &g_rendered[idx], .swapchainCount = 1, .pSwapchains = &g_swap,
                           .pImageIndices = &idx};
    CHECK(vkQueuePresentKHR(g_queue, &pi));
    return true;
}

static void shutdown_vulkan(void) {
    if (!g_dev) goto instance;
    vkDeviceWaitIdle(g_dev);
    if (g_tri) vkDestroyPipeline(g_dev, g_tri, NULL);
    if (g_tri_layout) vkDestroyPipelineLayout(g_dev, g_tri_layout, NULL);
    for (uint32_t i = 0; i < g_image_count; i++) {
        if (g_views[i]) vkDestroyImageView(g_dev, g_views[i], NULL);
        if (g_rendered[i]) vkDestroySemaphore(g_dev, g_rendered[i], NULL);
    }
    if (g_acquired) vkDestroySemaphore(g_dev, g_acquired, NULL);
    if (g_swap) vkDestroySwapchainKHR(g_dev, g_swap, NULL);
    if (g_fence) vkDestroyFence(g_dev, g_fence, NULL);
    if (g_pool) vkDestroyCommandPool(g_dev, g_pool, NULL);
    vkDestroyDevice(g_dev, NULL);
instance:
    if (g_surface && vkDestroySurfaceKHR) vkDestroySurfaceKHR(g_inst, g_surface, NULL);
    if (g_inst && vkDestroyInstance) vkDestroyInstance(g_inst, NULL);
}

// ---- main ----

static void report_system(void) {
    AppletType type = appletGetAppletType();
    LOG("applet type: %d (%s)\n", type,
        type == AppletType_Application || type == AppletType_SystemApplication ? "application: full memory"
                                                                                 : "applet mode: limited memory");
    u64 total = 0, used = 0;
    svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
    svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
    LOG("process memory: total %llu MiB, used %llu MiB\n", (unsigned long long)(total >> 20),
        (unsigned long long)(used >> 20));
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    socketInitializeDefault();
    int nxlink = nxlinkStdio();
    mkdir("sdmc:/switch/nvk_smoke", 0777);
    g_log = fopen("sdmc:/switch/nvk_smoke/log.txt", "w");
    LOG("nvk_smoke (Priconne_X86 M0), nxlink %s\n", nxlink >= 0 ? "on" : "off");
    report_system();

    // nxvk refuses to create a device for the (non-conformant) Tegra X1 without this
    setenv("NVK_I_WANT_A_BROKEN_VULKAN_DRIVER", "1", 1);

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    bool ready = init_vulkan();
    if (ready) {
        test_rgb_storage_image();
        test_buffer_expand();
        ready = make_swapchain() && make_triangle_pipeline();
    }
    bool all_passed = ready && g_failures == 0;
    LOG("== result: %s (%d failure%s)\n", all_passed ? "ALL PASS" : "FAILED", g_failures, g_failures == 1 ? "" : "s");

    if (ready) {
        LOG("presenting: green = pass, red = fail. Press + to exit.\n");
        u64 start = now_us(), last = start;
        unsigned frames = 0;
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
            float t = (float)((now_us() - start) / 1e6);
            if (!draw_frame(t, all_passed)) break;
            if (++frames % 300 == 0) {
                u64 now = now_us();
                LOG("  %u frames, %.1f fps\n", frames, 300.0 * 1e6 / (double)(now - last));
                last = now;
            }
        }
    } else {
        // nothing to present on: wait for + so the log can be read over nxlink
        while (appletMainLoop()) {
            padUpdate(&pad);
            if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
            svcSleepThread(16 * 1000 * 1000);
        }
    }

    shutdown_vulkan();
    LOG("bye\n");
    if (g_log) fclose(g_log);
    socketExit();
    return 0;
}
