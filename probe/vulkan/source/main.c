/* NX2Capture-Vulkan — in-process overlay probe for Switch 2 / kaiHEN.
 * Vulkan init follows a previously hardware-verified Switch 2 pattern:
 * vkCreateInstance, vkCreateViSurfaceNN(nwindowGetDefault), graphics+present
 * queue, FIFO swapchain, present. Scene geometry is original (hexagonal
 * bipyramid), not the VulkanHello cube.
 *
 * Y toggle overlay, X cycle Minimal/Compact/Full, D-pad nudge, L/R opacity,
 * A PNG screenshot, B PNG plus raw RGBA, ZR reports USB-only video,
 * Plus exit (held-at-launch Plus ignored).
 * Screenshots are manual. PNG/SD writes and video encode run off the frame path.
 * Log: sdmc:/switch/nx2-capture/NX2Capture-Vulkan.log
 */
#include <errno.h>
#include <malloc.h>
#include <math.h>
#include <time.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <switch.h>

#define VK_USE_PLATFORM_VI_NN 1
#include <vulkan/vulkan.h>

#include "nx2/capture.h"
#include "nx2/capture_vk.h"
#include "nx2/overlay.h"
#include "nx2/overlay_vk.h"
#include "nx2/telemetry.h"
#include "nx2/telemetry_vk.h"
#include "nx2/usb_device.h"
#include "nx2/usb_proto.h"
#include "nx2/video.h"

#include "shaders_spv.h"

#define MAX_IMAGES 8
#define LOG_DIR "sdmc:/switch/nx2-capture"
#define LOG_PATH "sdmc:/switch/nx2-capture/NX2Capture-Vulkan.log"
#define STATS_PATH "sdmc:/switch/nx2-capture/NX2Capture-Vulkan-stats.log"

typedef struct {
    float x, y, z;
    float r, g, b;
} Vertex;

typedef struct {
    float mvp[16];
} SceneUBO;

typedef struct {
    VkInstance instance;
    VkSurfaceKHR surface;
    VkPhysicalDevice physical_device;
    VkPhysicalDeviceMemoryProperties mem_props;
    uint32_t queue_family;
    VkDevice device;
    VkQueue queue;

    VkSwapchainKHR swapchain;
    VkFormat swap_format;
    VkExtent2D extent;
    uint32_t image_count;
    VkImage images[MAX_IMAGES];
    VkImageView views[MAX_IMAGES];
    VkFramebuffer framebuffers[MAX_IMAGES];

    VkFormat depth_format;
    VkImage depth_image;
    VkDeviceMemory depth_memory;
    VkImageView depth_view;

    VkRenderPass render_pass;
    VkDescriptorSetLayout scene_set_layout;
    VkPipelineLayout scene_layout;
    VkPipeline scene_pipeline;

    VkBuffer vertex_buffer;
    VkDeviceMemory vertex_memory;
    VkBuffer index_buffer;
    VkDeviceMemory index_memory;
    VkBuffer ubo_buffer;
    VkDeviceMemory ubo_memory;
    void *ubo_mapped;

    VkDescriptorPool descriptor_pool;
    VkDescriptorSet scene_set;

    VkCommandPool command_pool;
    VkCommandBuffer command_buffer;
    VkSemaphore acquired;
    VkSemaphore rendered;
    VkFence frame_done;
    VkFence last_fence;

    uint32_t index_count;
    int swap_transfer_src;
    int swap_transfer_dst;
    int use_offscreen;

    VkImage offscreen_image;
    VkDeviceMemory offscreen_memory;
    VkImageView offscreen_view;
    VkFramebuffer offscreen_fb;
} Renderer;

static FILE *g_log;
static FILE *g_stats_log;

static void log_line(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (g_log) {
        fputs(buf, g_log);
        fputc('\n', g_log);
        fflush(g_log);
    }
    fputs(buf, stderr);
    fputc('\n', stderr);
    fflush(stderr);
    nx2_usb_device_publish_log(buf);
}

static void ensure_log_dir(void)
{
    if (mkdir("sdmc:/switch", 0777) != 0 && errno != EEXIST)
        fprintf(stderr, "mkdir sdmc:/switch failed errno=%d\n", errno);
    if (mkdir(LOG_DIR, 0777) != 0 && errno != EEXIST)
        fprintf(stderr, "mkdir %s failed errno=%d\n", LOG_DIR, errno);
}

static void log_open(void)
{
    ensure_log_dir();
    g_log = fopen(LOG_PATH, "w");
    if (g_log) {
        setvbuf(g_log, NULL, _IOLBF, 0);
        log_line("NX2Capture-Vulkan: log opened at %s", LOG_PATH);
    } else {
        fprintf(stderr, "NX2Capture-Vulkan: could not open %s\n", LOG_PATH);
        fflush(stderr);
    }
    g_stats_log = fopen(STATS_PATH, "w");
    if (g_stats_log)
        setvbuf(g_stats_log, NULL, _IOLBF, 0);
}

static void log_close(void)
{
    if (g_stats_log) {
        fclose(g_stats_log);
        g_stats_log = NULL;
    }
    if (g_log) {
        log_line("NX2Capture-Vulkan: log closing");
        fclose(g_log);
        g_log = NULL;
    }
}

static void vk_check(VkResult result, const char *what)
{
    if (result != VK_SUCCESS) {
        log_line("%s failed: %d", what, (int)result);
        exit(1);
    }
}

static void mat4_identity(float *m)
{
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

static void mat4_mul(float *o, const float *a, const float *b)
{
    float t[16];
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            t[c * 4 + r] = a[0 * 4 + r] * b[c * 4 + 0] + a[1 * 4 + r] * b[c * 4 + 1] +
                           a[2 * 4 + r] * b[c * 4 + 2] + a[3 * 4 + r] * b[c * 4 + 3];
        }
    }
    memcpy(o, t, sizeof(t));
}

static void mat4_perspective(float *m, float fovy, float aspect, float zn, float zf)
{
    float f = 1.0f / tanf(fovy * 0.5f);
    memset(m, 0, 16 * sizeof(float));
    m[0] = f / aspect;
    m[5] = -f;
    m[10] = zf / (zn - zf);
    m[11] = -1.0f;
    m[14] = (zn * zf) / (zn - zf);
}

static void mat4_look_at(float *m, float ex, float ey, float ez, float cx, float cy, float cz)
{
    float fx = cx - ex, fy = cy - ey, fz = cz - ez;
    float fl = sqrtf(fx * fx + fy * fy + fz * fz);
    fx /= fl;
    fy /= fl;
    fz /= fl;
    float ux = 0.0f, uy = 1.0f, uz = 0.0f;
    float sx = fy * uz - fz * uy;
    float sy = fz * ux - fx * uz;
    float sz = fx * uy - fy * ux;
    float sl = sqrtf(sx * sx + sy * sy + sz * sz);
    sx /= sl;
    sy /= sl;
    sz /= sl;
    ux = sy * fz - sz * fy;
    uy = sz * fx - sx * fz;
    uz = sx * fy - sy * fx;
    mat4_identity(m);
    m[0] = sx;
    m[4] = sy;
    m[8] = sz;
    m[1] = ux;
    m[5] = uy;
    m[9] = uz;
    m[2] = -fx;
    m[6] = -fy;
    m[10] = -fz;
    m[12] = -(sx * ex + sy * ey + sz * ez);
    m[13] = -(ux * ex + uy * ey + uz * ez);
    m[14] = fx * ex + fy * ey + fz * ez;
}

static void mat4_rotate_xy(float *m, float ax, float ay)
{
    float cx = cosf(ax), sx = sinf(ax);
    float cy = cosf(ay), sy = sinf(ay);
    float rx[16], ry[16];
    mat4_identity(rx);
    rx[5] = cx;
    rx[6] = sx;
    rx[9] = -sx;
    rx[10] = cx;
    mat4_identity(ry);
    ry[0] = cy;
    ry[2] = -sy;
    ry[8] = sy;
    ry[10] = cy;
    mat4_mul(m, ry, rx);
}

static uint32_t find_memory_type(Renderer *r, uint32_t type_bits, VkMemoryPropertyFlags flags)
{
    for (uint32_t i = 0; i < r->mem_props.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (r->mem_props.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    }
    log_line("No memory type for bits=0x%x flags=0x%x", type_bits, flags);
    exit(1);
}

static void create_buffer(Renderer *r, VkDeviceSize size, VkBufferUsageFlags usage,
                          VkMemoryPropertyFlags mem_flags, VkBuffer *buffer,
                          VkDeviceMemory *memory)
{
    const VkBufferCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    vk_check(vkCreateBuffer(r->device, &info, NULL, buffer), "vkCreateBuffer");
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(r->device, *buffer, &req);
    const VkMemoryAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex = find_memory_type(r, req.memoryTypeBits, mem_flags),
    };
    vk_check(vkAllocateMemory(r->device, &alloc, NULL, memory), "vkAllocateMemory(buffer)");
    vk_check(vkBindBufferMemory(r->device, *buffer, *memory, 0), "vkBindBufferMemory");
}

static void create_image(Renderer *r, uint32_t w, uint32_t h, VkFormat format,
                         VkImageUsageFlags usage, VkImage *image, VkDeviceMemory *memory)
{
    const VkImageCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {w, h, 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    vk_check(vkCreateImage(r->device, &info, NULL, image), "vkCreateImage");
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(r->device, *image, &req);
    const VkMemoryAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = req.size,
        .memoryTypeIndex =
            find_memory_type(r, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),
    };
    vk_check(vkAllocateMemory(r->device, &alloc, NULL, memory), "vkAllocateMemory(image)");
    vk_check(vkBindImageMemory(r->device, *image, *memory, 0), "vkBindImageMemory");
}

static VkImageView create_view(Renderer *r, VkImage image, VkFormat format, VkImageAspectFlags aspect)
{
    const VkImageViewCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image,
        .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .format = format,
        .subresourceRange = {aspect, 0, 1, 0, 1},
    };
    VkImageView view;
    vk_check(vkCreateImageView(r->device, &info, NULL, &view), "vkCreateImageView");
    return view;
}

static VkCommandBuffer begin_once(Renderer *r)
{
    const VkCommandBufferAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = r->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkCommandBuffer cmd;
    vk_check(vkAllocateCommandBuffers(r->device, &alloc, &cmd), "vkAllocateCommandBuffers(once)");
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vk_check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer(once)");
    return cmd;
}

static void end_once(Renderer *r, VkCommandBuffer cmd)
{
    vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer(once)");
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
    };
    vk_check(vkQueueSubmit(r->queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit(once)");
    vk_check(vkQueueWaitIdle(r->queue), "vkQueueWaitIdle(once)");
    vkFreeCommandBuffers(r->device, r->command_pool, 1, &cmd);
}

static void upload_buffer_device_local(Renderer *r, VkBuffer dst, const void *data, VkDeviceSize bytes)
{
    VkBuffer staging;
    VkDeviceMemory staging_mem;
    create_buffer(r, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  &staging, &staging_mem);
    void *mapped;
    vk_check(vkMapMemory(r->device, staging_mem, 0, bytes, 0, &mapped), "vkMapMemory(vb staging)");
    memcpy(mapped, data, (size_t)bytes);
    vkUnmapMemory(r->device, staging_mem);

    VkCommandBuffer cmd = begin_once(r);
    const VkBufferCopy copy = {.size = bytes};
    vkCmdCopyBuffer(cmd, staging, dst, 1, &copy);
    end_once(r, cmd);

    vkDestroyBuffer(r->device, staging, NULL);
    vkFreeMemory(r->device, staging_mem, NULL);
}

static VkShaderModule load_shader(Renderer *r, const uint32_t *code, uint32_t bytes)
{
    const VkShaderModuleCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = bytes,
        .pCode = code,
    };
    VkShaderModule module;
    vk_check(vkCreateShaderModule(r->device, &info, NULL, &module), "vkCreateShaderModule");
    return module;
}

static VkFormat pick_depth_format(Renderer *r)
{
    const VkFormat candidates[] = {
        VK_FORMAT_D32_SFLOAT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D16_UNORM,
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(r->physical_device, candidates[i], &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
            return candidates[i];
    }
    log_line("No depth format");
    exit(1);
}

static void create_instance(Renderer *r)
{
    const char *extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_NN_VI_SURFACE_EXTENSION_NAME,
    };
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "NX2Capture-Vulkan",
        .apiVersion = VK_API_VERSION_1_1,
    };
    const VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
        .enabledExtensionCount = 2,
        .ppEnabledExtensionNames = extensions,
    };
    vk_check(vkCreateInstance(&info, NULL, &r->instance), "vkCreateInstance");
    log_line("vkCreateInstance OK");

    const VkViSurfaceCreateInfoNN surface = {
        .sType = VK_STRUCTURE_TYPE_VI_SURFACE_CREATE_INFO_NN,
        .window = nwindowGetDefault(),
    };
    vk_check(vkCreateViSurfaceNN(r->instance, &surface, NULL, &r->surface), "vkCreateViSurfaceNN");
    log_line("vkCreateViSurfaceNN OK");
}

static void create_device(Renderer *r)
{
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(r->instance, &count, NULL);
    if (count == 0) {
        log_line("No GPU");
        exit(1);
    }
    VkPhysicalDevice devices[4];
    if (count > 4)
        count = 4;
    vkEnumeratePhysicalDevices(r->instance, &count, devices);

    r->physical_device = VK_NULL_HANDLE;
    r->queue_family = UINT32_MAX;
    for (uint32_t d = 0; d < count && r->physical_device == VK_NULL_HANDLE; d++) {
        uint32_t qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &qcount, NULL);
        VkQueueFamilyProperties qprops[8];
        if (qcount > 8)
            qcount = 8;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[d], &qcount, qprops);
        for (uint32_t q = 0; q < qcount; q++) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(devices[d], q, r->surface, &present);
            if ((qprops[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                r->physical_device = devices[d];
                r->queue_family = q;
                break;
            }
        }
    }
    if (r->physical_device == VK_NULL_HANDLE) {
        log_line("No graphics+present queue");
        exit(1);
    }

    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(r->physical_device, &props);
    log_line("GPU: %s api=%u.%u.%u vendor=0x%x device=0x%x queue_family=%u", props.deviceName,
             VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion),
             VK_VERSION_PATCH(props.apiVersion), props.vendorID, props.deviceID, r->queue_family);

    vkGetPhysicalDeviceMemoryProperties(r->physical_device, &r->mem_props);

    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo queue = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = r->queue_family,
        .queueCount = 1,
        .pQueuePriorities = &priority,
    };
    const char *extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    const VkDeviceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &queue,
        .enabledExtensionCount = 1,
        .ppEnabledExtensionNames = extensions,
    };
    vk_check(vkCreateDevice(r->physical_device, &info, NULL, &r->device), "vkCreateDevice");
    vkGetDeviceQueue(r->device, r->queue_family, 0, &r->queue);
    log_line("vkCreateDevice / vkGetDeviceQueue OK");
}

static void destroy_swapchain_views(Renderer *r)
{
    for (uint32_t i = 0; i < r->image_count; i++) {
        if (r->framebuffers[i])
            vkDestroyFramebuffer(r->device, r->framebuffers[i], NULL);
        if (r->views[i])
            vkDestroyImageView(r->device, r->views[i], NULL);
        r->framebuffers[i] = VK_NULL_HANDLE;
        r->views[i] = VK_NULL_HANDLE;
    }
    if (r->depth_view) {
        vkDestroyImageView(r->device, r->depth_view, NULL);
        r->depth_view = VK_NULL_HANDLE;
    }
    if (r->depth_image) {
        vkDestroyImage(r->device, r->depth_image, NULL);
        r->depth_image = VK_NULL_HANDLE;
    }
    if (r->depth_memory) {
        vkFreeMemory(r->device, r->depth_memory, NULL);
        r->depth_memory = VK_NULL_HANDLE;
    }
    if (r->offscreen_fb) {
        vkDestroyFramebuffer(r->device, r->offscreen_fb, NULL);
        r->offscreen_fb = VK_NULL_HANDLE;
    }
    if (r->offscreen_view) {
        vkDestroyImageView(r->device, r->offscreen_view, NULL);
        r->offscreen_view = VK_NULL_HANDLE;
    }
    if (r->offscreen_image) {
        vkDestroyImage(r->device, r->offscreen_image, NULL);
        r->offscreen_image = VK_NULL_HANDLE;
    }
    if (r->offscreen_memory) {
        vkFreeMemory(r->device, r->offscreen_memory, NULL);
        r->offscreen_memory = VK_NULL_HANDLE;
    }
}

static void create_swapchain(Renderer *r)
{
    VkSurfaceCapabilitiesKHR caps;
    vk_check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(r->physical_device, r->surface, &caps),
             "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");

    uint32_t format_count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(r->physical_device, r->surface, &format_count, NULL);
    VkSurfaceFormatKHR formats[16];
    if (format_count > 16)
        format_count = 16;
    vkGetPhysicalDeviceSurfaceFormatsKHR(r->physical_device, r->surface, &format_count, formats);
    VkSurfaceFormatKHR chosen = formats[0];
    for (uint32_t i = 0; i < format_count; i++) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM ||
            formats[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
            chosen = formats[i];
            break;
        }
    }

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = 1280;
        extent.height = 720;
    }

    uint32_t image_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && image_count > caps.maxImageCount)
        image_count = caps.maxImageCount;

    VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    r->swap_transfer_dst = 0;
    r->swap_transfer_src = 0;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) {
        usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        r->swap_transfer_dst = 1;
    }
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) {
        usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        r->swap_transfer_src = 1;
    }
    r->use_offscreen = (!r->swap_transfer_src && r->swap_transfer_dst) ? 1 : 0;

    const VkSwapchainCreateInfoKHR info = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = r->surface,
        .minImageCount = image_count,
        .imageFormat = chosen.format,
        .imageColorSpace = chosen.colorSpace,
        .imageExtent = extent,
        .imageArrayLayers = 1,
        .imageUsage = usage,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform = caps.currentTransform,
        .compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        .presentMode = VK_PRESENT_MODE_FIFO_KHR,
        .clipped = VK_TRUE,
        .oldSwapchain = r->swapchain,
    };
    VkSwapchainKHR new_swap = VK_NULL_HANDLE;
    vk_check(vkCreateSwapchainKHR(r->device, &info, NULL, &new_swap), "vkCreateSwapchainKHR");
    if (r->swapchain)
        vkDestroySwapchainKHR(r->device, r->swapchain, NULL);
    r->swapchain = new_swap;
    r->swap_format = chosen.format;
    r->extent = extent;

    r->image_count = MAX_IMAGES;
    vk_check(vkGetSwapchainImagesKHR(r->device, r->swapchain, &r->image_count, r->images),
             "vkGetSwapchainImagesKHR");
    log_line("Swapchain: %ux%u format=%d images=%u transfer_src=%d transfer_dst=%d offscreen=%d",
             extent.width, extent.height, (int)chosen.format, r->image_count, r->swap_transfer_src,
             r->swap_transfer_dst, r->use_offscreen);
}

static void create_render_pass(Renderer *r)
{
    r->depth_format = pick_depth_format(r);
    log_line("Depth format: %d", (int)r->depth_format);

    const VkAttachmentDescription attachments[2] = {
        {
            .format = r->swap_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = r->use_offscreen ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                                            : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        },
        {
            .format = r->depth_format,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
            .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
            .finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        },
    };
    const VkAttachmentReference color_ref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depth_ref = {1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription subpass = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color_ref,
        .pDepthStencilAttachment = &depth_ref,
    };
    const VkSubpassDependency dep = {
        .srcSubpass = VK_SUBPASS_EXTERNAL,
        .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                         VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
    };
    const VkRenderPassCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 2,
        .pAttachments = attachments,
        .subpassCount = 1,
        .pSubpasses = &subpass,
        .dependencyCount = 1,
        .pDependencies = &dep,
    };
    vk_check(vkCreateRenderPass(r->device, &info, NULL, &r->render_pass), "vkCreateRenderPass");
}

static void create_framebuffers(Renderer *r)
{
    create_image(r, r->extent.width, r->extent.height, r->depth_format,
                 VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, &r->depth_image, &r->depth_memory);
    r->depth_view = create_view(r, r->depth_image, r->depth_format, VK_IMAGE_ASPECT_DEPTH_BIT);

    for (uint32_t i = 0; i < r->image_count; i++) {
        r->views[i] = create_view(r, r->images[i], r->swap_format, VK_IMAGE_ASPECT_COLOR_BIT);
        VkImageView attachments[2] = {r->views[i], r->depth_view};
        const VkFramebufferCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = r->render_pass,
            .attachmentCount = 2,
            .pAttachments = attachments,
            .width = r->extent.width,
            .height = r->extent.height,
            .layers = 1,
        };
        vk_check(vkCreateFramebuffer(r->device, &info, NULL, &r->framebuffers[i]),
                 "vkCreateFramebuffer");
    }

    if (r->use_offscreen) {
        create_image(r, r->extent.width, r->extent.height, r->swap_format,
                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                     &r->offscreen_image, &r->offscreen_memory);
        r->offscreen_view = create_view(r, r->offscreen_image, r->swap_format,
                                        VK_IMAGE_ASPECT_COLOR_BIT);
        VkImageView attachments[2] = {r->offscreen_view, r->depth_view};
        const VkFramebufferCreateInfo info = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,
            .renderPass = r->render_pass,
            .attachmentCount = 2,
            .pAttachments = attachments,
            .width = r->extent.width,
            .height = r->extent.height,
            .layers = 1,
        };
        vk_check(vkCreateFramebuffer(r->device, &info, NULL, &r->offscreen_fb),
                 "vkCreateFramebuffer(offscreen)");
        log_line("Offscreen capture target ready");
    }
}

static void create_command_objects(Renderer *r)
{
    const VkCommandPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = r->queue_family,
    };
    vk_check(vkCreateCommandPool(r->device, &pool, NULL, &r->command_pool), "vkCreateCommandPool");

    const VkCommandBufferAllocateInfo buffer = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = r->command_pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    vk_check(vkAllocateCommandBuffers(r->device, &buffer, &r->command_buffer),
             "vkAllocateCommandBuffers");

    const VkSemaphoreCreateInfo semaphore = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vk_check(vkCreateSemaphore(r->device, &semaphore, NULL, &r->acquired), "vkCreateSemaphore");
    vk_check(vkCreateSemaphore(r->device, &semaphore, NULL, &r->rendered), "vkCreateSemaphore");

    const VkFenceCreateInfo fence = {
        .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
        .flags = VK_FENCE_CREATE_SIGNALED_BIT,
    };
    vk_check(vkCreateFence(r->device, &fence, NULL, &r->frame_done), "vkCreateFence");
    r->last_fence = r->frame_done;
}

static void create_prism_geometry(Renderer *r)
{
    Vertex verts[8];
    uint16_t indices[36];
    const float radius = 0.72f;
    const float height = 0.95f;

    verts[0] = (Vertex){0.0f, height, 0.0f, 0.95f, 0.78f, 0.22f};
    verts[7] = (Vertex){0.0f, -height, 0.0f, 0.18f, 0.72f, 0.86f};
    for (int i = 0; i < 6; i++) {
        float a = (float)i * (3.14159265f / 3.0f);
        float hue = (float)i / 6.0f;
        verts[1 + i].x = cosf(a) * radius;
        verts[1 + i].y = 0.0f;
        verts[1 + i].z = sinf(a) * radius;
        verts[1 + i].r = 0.25f + 0.7f * hue;
        verts[1 + i].g = 0.85f - 0.5f * hue;
        verts[1 + i].b = 0.35f + 0.45f * (1.0f - hue);
    }
    for (uint16_t i = 0; i < 6; i++) {
        uint16_t n = (uint16_t)(1 + ((i + 1) % 6));
        indices[i * 6 + 0] = 0;
        indices[i * 6 + 1] = (uint16_t)(1 + i);
        indices[i * 6 + 2] = n;
        indices[i * 6 + 3] = 7;
        indices[i * 6 + 4] = n;
        indices[i * 6 + 5] = (uint16_t)(1 + i);
    }
    r->index_count = 36;

    create_buffer(r, sizeof(verts),
                  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &r->vertex_buffer, &r->vertex_memory);
    upload_buffer_device_local(r, r->vertex_buffer, verts, sizeof(verts));

    create_buffer(r, sizeof(indices),
                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                  VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &r->index_buffer, &r->index_memory);
    upload_buffer_device_local(r, r->index_buffer, indices, sizeof(indices));

    create_buffer(r, sizeof(SceneUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                  &r->ubo_buffer, &r->ubo_memory);
    vk_check(vkMapMemory(r->device, r->ubo_memory, 0, sizeof(SceneUBO), 0, &r->ubo_mapped),
             "vkMapMemory(ubo)");
    log_line("Hexagonal bipyramid geometry ready");
}

static void create_descriptors(Renderer *r)
{
    const VkDescriptorSetLayoutBinding scene_bind = {
        0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, NULL};
    const VkDescriptorSetLayoutCreateInfo scene_layout = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = 1,
        .pBindings = &scene_bind,
    };
    vk_check(vkCreateDescriptorSetLayout(r->device, &scene_layout, NULL, &r->scene_set_layout),
             "vkCreateDescriptorSetLayout(scene)");

    const VkDescriptorPoolSize size = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1};
    const VkDescriptorPoolCreateInfo pool = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets = 1,
        .poolSizeCount = 1,
        .pPoolSizes = &size,
    };
    vk_check(vkCreateDescriptorPool(r->device, &pool, NULL, &r->descriptor_pool),
             "vkCreateDescriptorPool");

    const VkDescriptorSetAllocateInfo alloc = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = r->descriptor_pool,
        .descriptorSetCount = 1,
        .pSetLayouts = &r->scene_set_layout,
    };
    vk_check(vkAllocateDescriptorSets(r->device, &alloc, &r->scene_set), "vkAllocateDescriptorSets");

    const VkDescriptorBufferInfo ubo_info = {r->ubo_buffer, 0, sizeof(SceneUBO)};
    const VkWriteDescriptorSet write = {
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet = r->scene_set,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .pBufferInfo = &ubo_info,
    };
    vkUpdateDescriptorSets(r->device, 1, &write, 0, NULL);
}

static void create_scene_pipeline(Renderer *r)
{
    VkShaderModule vs = load_shader(r, scene_vert_spv, scene_vert_spv_bytes);
    VkShaderModule fs = load_shader(r, scene_frag_spv, scene_frag_spv_bytes);

    const VkPipelineLayoutCreateInfo pl = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &r->scene_set_layout,
    };
    vk_check(vkCreatePipelineLayout(r->device, &pl, NULL, &r->scene_layout),
             "vkCreatePipelineLayout(scene)");

    const VkPipelineShaderStageCreateInfo stages[2] = {
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_VERTEX_BIT,
         .module = vs,
         .pName = "main"},
        {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
         .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
         .module = fs,
         .pName = "main"},
    };
    const VkVertexInputBindingDescription bind = {0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attrs[2] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, sizeof(float) * 3},
    };
    const VkPipelineVertexInputStateCreateInfo vi = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1,
        .pVertexBindingDescriptions = &bind,
        .vertexAttributeDescriptionCount = 2,
        .pVertexAttributeDescriptions = attrs,
    };
    const VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
    };
    const VkPipelineViewportStateCreateInfo vp = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount = 1,
        .scissorCount = 1,
    };
    const VkPipelineRasterizationStateCreateInfo rs = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL,
        .cullMode = VK_CULL_MODE_NONE,
        .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE,
        .lineWidth = 1.0f,
    };
    const VkPipelineMultisampleStateCreateInfo ms = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT,
    };
    const VkPipelineDepthStencilStateCreateInfo ds = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable = VK_TRUE,
        .depthWriteEnable = VK_TRUE,
        .depthCompareOp = VK_COMPARE_OP_LESS,
    };
    const VkPipelineColorBlendAttachmentState blend_att = {
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                          VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
    };
    const VkPipelineColorBlendStateCreateInfo cb = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount = 1,
        .pAttachments = &blend_att,
    };
    const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dyn = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = 2,
        .pDynamicStates = dyn_states,
    };
    const VkGraphicsPipelineCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount = 2,
        .pStages = stages,
        .pVertexInputState = &vi,
        .pInputAssemblyState = &ia,
        .pViewportState = &vp,
        .pRasterizationState = &rs,
        .pMultisampleState = &ms,
        .pDepthStencilState = &ds,
        .pColorBlendState = &cb,
        .pDynamicState = &dyn,
        .layout = r->scene_layout,
        .renderPass = r->render_pass,
        .subpass = 0,
    };
    vk_check(vkCreateGraphicsPipelines(r->device, VK_NULL_HANDLE, 1, &info, NULL, &r->scene_pipeline),
             "vkCreateGraphicsPipelines(scene)");
    vkDestroyShaderModule(r->device, vs, NULL);
    vkDestroyShaderModule(r->device, fs, NULL);
    log_line("Scene pipeline created");
}

static void recreate_swapchain(Renderer *r, nx2_cap_vk *cap)
{
    if (r->last_fence)
        vkWaitForFences(r->device, 1, &r->last_fence, VK_TRUE, UINT64_MAX);
    destroy_swapchain_views(r);
    create_swapchain(r);
    create_framebuffers(r);
    if (cap && cap->device) {
        if (nx2_cap_vk_resize(cap, r->extent, r->swap_format) != 0)
            log_line("capture resize failed");
    }
    {
        nx2_vid_status vst;
        nx2_vid_get_status(&vst);
        if (vst.recording && nx2_vid_record_stop(NULL) == 0)
            log_line("video record stopped for swapchain resize");
        if (vst.streaming)
            nx2_vid_stream_stop();
    }
    if (nx2_vid_init(r->extent.width, r->extent.height) != 0)
        log_line("video resize failed");
    log_line("Swapchain recreated %ux%u", r->extent.width, r->extent.height);
}

static void update_ubo(Renderer *r, float ax, float ay)
{
    float proj[16], view[16], model[16], vp[16], mvp[16];
    float aspect = (float)r->extent.width / (float)r->extent.height;
    mat4_perspective(proj, 55.0f * 3.14159265f / 180.0f, aspect, 0.1f, 20.0f);
    mat4_look_at(view, 0.0f, 0.45f, 2.8f, 0.0f, 0.0f, 0.0f);
    mat4_rotate_xy(model, ax, ay);
    mat4_mul(vp, proj, view);
    mat4_mul(mvp, vp, model);
    memcpy(r->ubo_mapped, mvp, sizeof(mvp));
}

static void blit_offscreen_to_swapchain(Renderer *r, VkCommandBuffer cmd, uint32_t index)
{
    VkImageMemoryBarrier barriers[2];
    VkImageBlit blit;

    memset(barriers, 0, sizeof(barriers));
    barriers[0].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barriers[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barriers[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barriers[0].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barriers[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barriers[0].image = r->offscreen_image;
    barriers[0].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barriers[0].subresourceRange.levelCount = 1;
    barriers[0].subresourceRange.layerCount = 1;

    barriers[1].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barriers[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barriers[1].image = r->images[index];
    barriers[1].subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barriers[1].subresourceRange.levelCount = 1;
    barriers[1].subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         NULL, 0, NULL, 2, barriers);

    memset(&blit, 0, sizeof(blit));
    blit.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.srcSubresource.layerCount = 1;
    blit.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    blit.dstSubresource.layerCount = 1;
    blit.srcOffsets[1].x = (int32_t)r->extent.width;
    blit.srcOffsets[1].y = (int32_t)r->extent.height;
    blit.srcOffsets[1].z = 1;
    blit.dstOffsets[1].x = (int32_t)r->extent.width;
    blit.dstOffsets[1].y = (int32_t)r->extent.height;
    blit.dstOffsets[1].z = 1;
    vkCmdBlitImage(cmd, r->offscreen_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, r->images[index],
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);

    barriers[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barriers[1].dstAccessMask = 0;
    barriers[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barriers[1].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 0, NULL, 1, &barriers[1]);
}

static bool draw_frame(Renderer *r, nx2_overlay_vk *ovk, nx2_overlay *ovl, nx2_tel_vk *tvk,
                       nx2_tel *tel, const nx2_tel_stats *stats, nx2_cap_vk *cap,
                       nx2_cap_request *req)
{
    VkFence wait_fence = r->last_fence ? r->last_fence : r->frame_done;
    vk_check(vkWaitForFences(r->device, 1, &wait_fence, VK_TRUE, UINT64_MAX), "vkWaitForFences");

    uint32_t index = 0;
    VkResult result = vkAcquireNextImageKHR(r->device, r->swapchain, UINT64_MAX, r->acquired,
                                            VK_NULL_HANDLE, &index);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        recreate_swapchain(r, cap);
        return false;
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        vk_check(result, "vkAcquireNextImageKHR");

    /* Mark after the fence/acquire pace point. A mark taken right after
     * present can land in a sub-millisecond gap before the next wait, which
     * made stats instant fps jump above 500 while the overlay average stayed
     * near 60. */
    if (tel)
        nx2_tel_mark_frame(tel, 0);

    int recording_capture = 0;
    if (req && req->pending && cap && cap->device && !nx2_cap_vk_busy(cap) &&
        (r->swap_transfer_src || r->use_offscreen)) {
        if (nx2_cap_vk_reset_fence(cap) == 0)
            recording_capture = 1;
    }
    if (!recording_capture)
        vk_check(vkResetFences(r->device, 1, &r->frame_done), "vkResetFences");

    VkCommandBuffer cmd = r->command_buffer;
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vk_check(vkResetCommandBuffer(cmd, 0), "vkResetCommandBuffer");
    vk_check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");

    nx2_tel_vk_cmd_begin(tvk, cmd);

    const VkClearValue clears[2] = {
        {.color = {{0.05f, 0.07f, 0.11f, 1.0f}}},
        {.depthStencil = {1.0f, 0}},
    };
    const VkRenderPassBeginInfo rp = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = r->render_pass,
        .framebuffer = r->use_offscreen ? r->offscreen_fb : r->framebuffers[index],
        .renderArea = {{0, 0}, r->extent},
        .clearValueCount = 2,
        .pClearValues = clears,
    };
    vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport = {0, 0, (float)r->extent.width, (float)r->extent.height, 0.0f, 1.0f};
    VkRect2D scissor = {{0, 0}, r->extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    VkDeviceSize offset = 0;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->scene_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, r->scene_layout, 0, 1,
                            &r->scene_set, 0, NULL);
    vkCmdBindVertexBuffers(cmd, 0, 1, &r->vertex_buffer, &offset);
    vkCmdBindIndexBuffer(cmd, r->index_buffer, 0, VK_INDEX_TYPE_UINT16);
    vkCmdDrawIndexed(cmd, r->index_count, 1, 0, 0, 0);

    nx2_overlay_vk_restore restore;
    memset(&restore, 0, sizeof(restore));
    restore.restore_viewport = 1;
    restore.viewport = viewport;
    restore.scissor = scissor;
    restore.pipeline = r->scene_pipeline;
    restore.pipeline_layout = r->scene_layout;
    restore.bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    nx2_overlay_vk_draw(ovk, ovl, cmd, r->extent, stats, &restore);

    vkCmdEndRenderPass(cmd);

    if (recording_capture) {
        VkImage image = r->use_offscreen ? r->offscreen_image : r->images[index];
        VkImageLayout layout = r->use_offscreen ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                                                : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkImageLayout restore = layout;
        if (nx2_cap_vk_record(cap, cmd, image, layout, restore) > 0) {
            req->pending = 0;
        } else {
            recording_capture = 0;
            vk_check(vkResetFences(r->device, 1, &r->frame_done), "vkResetFences");
        }
    }
    if (r->use_offscreen)
        blit_offscreen_to_swapchain(r, cmd, index);

    nx2_tel_vk_cmd_end(tvk, cmd);
    vk_check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

    const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &r->acquired,
        .pWaitDstStageMask = &wait_stage,
        .commandBufferCount = 1,
        .pCommandBuffers = &cmd,
        .signalSemaphoreCount = 1,
        .pSignalSemaphores = &r->rendered,
    };
    VkFence submit_fence = recording_capture ? cap->fence : r->frame_done;
    vk_check(vkQueueSubmit(r->queue, 1, &submit, submit_fence), "vkQueueSubmit");
    r->last_fence = submit_fence;
    if (recording_capture)
        nx2_cap_vk_mark_submitted(cap);

    const VkPresentInfoKHR present = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &r->rendered,
        .swapchainCount = 1,
        .pSwapchains = &r->swapchain,
        .pImageIndices = &index,
    };
    result = vkQueuePresentKHR(r->queue, &present);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        recreate_swapchain(r, cap);
        return true;
    }
    if (result != VK_SUCCESS)
        vk_check(result, "vkQueuePresentKHR");
    return true;
}

static void destroy(Renderer *r)
{
    if (r->device)
        vkDeviceWaitIdle(r->device);
    if (r->device) {
        vkDestroyFence(r->device, r->frame_done, NULL);
        vkDestroySemaphore(r->device, r->rendered, NULL);
        vkDestroySemaphore(r->device, r->acquired, NULL);
        vkDestroyCommandPool(r->device, r->command_pool, NULL);
        vkDestroyPipeline(r->device, r->scene_pipeline, NULL);
        vkDestroyPipelineLayout(r->device, r->scene_layout, NULL);
        vkDestroyDescriptorPool(r->device, r->descriptor_pool, NULL);
        vkDestroyDescriptorSetLayout(r->device, r->scene_set_layout, NULL);
        vkDestroyBuffer(r->device, r->ubo_buffer, NULL);
        vkFreeMemory(r->device, r->ubo_memory, NULL);
        vkDestroyBuffer(r->device, r->index_buffer, NULL);
        vkFreeMemory(r->device, r->index_memory, NULL);
        vkDestroyBuffer(r->device, r->vertex_buffer, NULL);
        vkFreeMemory(r->device, r->vertex_memory, NULL);
        destroy_swapchain_views(r);
        vkDestroyRenderPass(r->device, r->render_pass, NULL);
        vkDestroySwapchainKHR(r->device, r->swapchain, NULL);
        vkDestroyDevice(r->device, NULL);
    }
    if (r->instance) {
        vkDestroySurfaceKHR(r->instance, r->surface, NULL);
        vkDestroyInstance(r->instance, NULL);
    }
    log_line("Vulkan objects destroyed");
}

static void save_pattern_png(void)
{
    uint8_t *rgba;
    const uint32_t w = 64, h = 48;
    nx2_cap_ensure_dirs(NX2_CAP_SCREENSHOT_DIR);
    rgba = (uint8_t *)malloc(w * h * 4u);
    if (!rgba)
        return;
    nx2_cap_fill_pattern(rgba, w, h, w * 4u);
    if (nx2_cap_check_pattern(rgba, w, h, w * 4u) == 0 &&
        nx2_cap_write_png("sdmc:/switch/nx2-capture/screenshots/pattern-check.png", w, h, rgba,
                          w * 4u) == NX2_CAP_OK)
        log_line("wrote pattern-check.png");
    else
        log_line("pattern-check.png failed");
    free(rgba);
}

#define SAVE_STACK_SIZE (1024 * 1024)

typedef struct {
    Mutex lock;
    Thread thread;
    void *stack;
    int started;
    int stop;
    int busy;
    int done;
    int save_png;
    int save_raw;
    uint32_t width;
    uint32_t height;
    uint32_t shot_id;
    uint8_t *rgba;
    uint32_t rgba_cap;
    nx2_cap_status status;
    char dir[NX2_CAP_PATH_MAX];
    char png_path[NX2_CAP_PATH_MAX];
    char raw_path[NX2_CAP_PATH_MAX];
} SaveJob;

static void save_worker_main(void *arg)
{
    SaveJob *job = (SaveJob *)arg;

    for (;;) {
        nx2_cap_config cfg;
        nx2_cap_frame frame;
        char stem[64];
        int stop;
        int busy;
        int done;

        mutexLock(&job->lock);
        stop = job->stop;
        busy = job->busy;
        done = job->done;
        if (busy && !done) {
            nx2_cap_config_defaults(&cfg);
            cfg.save_png = job->save_png;
            cfg.save_raw = job->save_raw;
            snprintf(cfg.dir, sizeof(cfg.dir), "%s", job->dir);
            memset(&frame, 0, sizeof(frame));
            frame.width = job->width;
            frame.height = job->height;
            frame.pitch = job->width * 4u;
            frame.format = NX2_CAP_FMT_RGBA8;
            frame.pixels = job->rgba;
            frame.pixels_bytes = job->width * job->height * 4u;
            snprintf(stem, sizeof(stem), "shot-%04u", job->shot_id);
        }
        mutexUnlock(&job->lock);
        if (stop && (!busy || done))
            break;
        if (!busy || done) {
            svcSleepThread(1000000ull);
            continue;
        }

        job->status = nx2_cap_save(&cfg, &frame, stem, job->png_path, job->raw_path);

        mutexLock(&job->lock);
        job->done = 1;
        mutexUnlock(&job->lock);
    }
}

static int save_job_start(SaveJob *job)
{
    Result rc;

    memset(job, 0, sizeof(*job));
    mutexInit(&job->lock);
    job->stack = memalign(0x1000, SAVE_STACK_SIZE);
    if (!job->stack)
        return -1;
    rc = threadCreate(&job->thread, save_worker_main, job, job->stack, SAVE_STACK_SIZE, 0x2C, -2);
    if (R_FAILED(rc)) {
        free(job->stack);
        job->stack = NULL;
        return -1;
    }
    rc = threadStart(&job->thread);
    if (R_FAILED(rc)) {
        threadClose(&job->thread);
        free(job->stack);
        job->stack = NULL;
        return -1;
    }
    job->started = 1;
    return 0;
}

static void save_job_stop(SaveJob *job)
{
    if (!job->started)
        return;
    mutexLock(&job->lock);
    job->stop = 1;
    mutexUnlock(&job->lock);
    threadWaitForExit(&job->thread);
    threadClose(&job->thread);
    job->started = 0;
    free(job->rgba);
    free(job->stack);
    job->rgba = NULL;
    job->stack = NULL;
}

static int save_job_busy(SaveJob *job)
{
    int busy;
    if (!job->started)
        return 0;
    mutexLock(&job->lock);
    busy = job->busy;
    mutexUnlock(&job->lock);
    return busy;
}

static void reap_save_job(SaveJob *job)
{
    nx2_cap_status st;
    char png_path[NX2_CAP_PATH_MAX];
    char raw_path[NX2_CAP_PATH_MAX];

    if (!job->started)
        return;
    mutexLock(&job->lock);
    if (!job->done) {
        mutexUnlock(&job->lock);
        return;
    }
    st = job->status;
    snprintf(png_path, sizeof(png_path), "%s", job->png_path);
    snprintf(raw_path, sizeof(raw_path), "%s", job->raw_path);
    job->done = 0;
    job->busy = 0;
    mutexUnlock(&job->lock);

    if (st == NX2_CAP_OK)
        log_line("screenshot %s %s", png_path, raw_path[0] ? raw_path : "");
    else
        log_line("screenshot save failed %d", (int)st);
}

/* Poll a finished GPU copy and hand pixels to the save worker. No fence wait,
 * no vkDeviceWaitIdle, and no SD write on this path. */
static void collect_capture(nx2_cap_vk *cap, nx2_cap_config *cfg, SaveJob *job, uint32_t *shot_id,
                            int save_raw)
{
    nx2_cap_frame frame;
    nx2_cap_status st;
    uint32_t bytes;

    if (!cap || !cap->device || !job->started)
        return;
    if (save_job_busy(job))
        return;
    st = nx2_cap_vk_poll(cap, &frame);
    if (st != NX2_CAP_OK)
        return;

    bytes = frame.width * frame.height * 4u;
    if (job->rgba_cap < bytes) {
        uint8_t *n = (uint8_t *)realloc(job->rgba, bytes);
        if (!n) {
            log_line("screenshot copy failed");
            nx2_cap_vk_release(cap);
            return;
        }
        job->rgba = n;
        job->rgba_cap = bytes;
    }
    if (nx2_cap_convert_rgba(&frame, job->rgba, bytes) != 0) {
        log_line("screenshot convert failed");
        nx2_cap_vk_release(cap);
        return;
    }
    nx2_cap_vk_release(cap);

    (*shot_id)++;
    mutexLock(&job->lock);
    job->save_png = cfg->save_png;
    job->save_raw = save_raw;
    job->width = frame.width;
    job->height = frame.height;
    job->shot_id = *shot_id;
    snprintf(job->dir, sizeof(job->dir), "%s", cfg->dir);
    job->png_path[0] = '\0';
    job->raw_path[0] = '\0';
    job->status = NX2_CAP_PENDING;
    job->done = 0;
    job->busy = 1;
    mutexUnlock(&job->lock);
}

static void drain_capture_on_exit(nx2_cap_vk *cap, nx2_cap_config *cfg, SaveJob *job,
                                  uint32_t *shot_id, int save_raw)
{
    if (cap && cap->device && cap->in_flight)
        vkWaitForFences(cap->device, 1, &cap->fence, VK_TRUE, UINT64_MAX);
    collect_capture(cap, cfg, job, shot_id, save_raw);
    while (save_job_busy(job)) {
        reap_save_job(job);
        svcSleepThread(1000000ull);
    }
    reap_save_job(job);
}

static void log_stats_periodic(const nx2_tel_stats *stats, const nx2_overlay *ovl)
{
    char line[256];
    snprintf(line, sizeof(line),
             "frames=%llu fps=%.1f avg=%.1f ft=%.2f cpu=%.2f gpu=%s vis=%d mode=%s",
             (unsigned long long)stats->frame_count, stats->instant_fps, stats->average_fps,
             stats->frame_time_ms, stats->cpu_prepare_ms,
             stats->gpu_time_ms.state == NX2_TEL_AVAILABLE ? "ok" : "n/a", ovl->visible,
             nx2_overlay_mode_name(ovl->mode));
    log_line("%s", line);
        if (g_stats_log) {
            fputs(line, g_stats_log);
            fputc('\n', g_stats_log);
            fflush(g_stats_log);
        }
        nx2_usb_device_publish_log(line);
}

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    log_open();
    log_line("NX2Capture-Vulkan start");

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    padUpdate(&pad);
    bool plus_armed = (padGetButtons(&pad) & HidNpadButton_Plus) == 0;
    if (!plus_armed)
        log_line("Plus held at launch; waiting for release before exit is armed");

    Renderer renderer;
    memset(&renderer, 0, sizeof(renderer));
    create_instance(&renderer);
    create_device(&renderer);
    create_command_objects(&renderer);
    create_swapchain(&renderer);
    create_render_pass(&renderer);
    create_framebuffers(&renderer);
    create_prism_geometry(&renderer);
    create_descriptors(&renderer);
    create_scene_pipeline(&renderer);

    nx2_tel tel;
    nx2_tel_vk tvk;
    nx2_overlay ovl;
    nx2_overlay_vk ovk;
    nx2_tel_stats stats;
    nx2_tel_init(&tel, NULL);
    if (nx2_tel_vk_init(&tvk, renderer.physical_device, renderer.device, renderer.queue_family) !=
        0) {
        log_line("timestamp query init failed");
        exit(1);
    }
    log_line("timestamps supported=%d", tvk.supported);
    nx2_overlay_init(&ovl);
    if (nx2_overlay_vk_init(&ovk, renderer.physical_device, renderer.device, renderer.queue,
                            renderer.queue_family, renderer.render_pass, &ovl) != 0) {
        log_line("overlay vulkan init failed");
        exit(1);
    }
    nx2_cap_config cap_cfg;
    nx2_cap_request cap_req;
    nx2_cap_vk cap;
    SaveJob save_job;
    uint32_t shot_id = 0;
    int shot_save_raw = 0;
    int usb_shot_armed = 0;
    int video_armed = 0;
    int video_ready = 0;
    uint32_t video_tick = 0;
    uint8_t *usb_rgba = NULL;
    uint8_t *video_rgba = NULL;
    uint32_t video_rgba_cap = 0;
    nx2_cap_config_defaults(&cap_cfg);
    nx2_cap_request_init(&cap_req);
    memset(&cap, 0, sizeof(cap));
    memset(&save_job, 0, sizeof(save_job));
    if ((renderer.swap_transfer_src || renderer.use_offscreen) &&
        nx2_cap_vk_init(&cap, renderer.physical_device, renderer.device, renderer.extent,
                        renderer.swap_format) != 0) {
        log_line("capture vulkan init failed");
        exit(1);
    }
    log_line("capture ready transfer_src=%d offscreen=%d", renderer.swap_transfer_src,
             renderer.use_offscreen);
    if (save_job_start(&save_job) != 0) {
        log_line("screenshot save worker failed");
        exit(1);
    }
    save_pattern_png();
    if (nx2_vid_init(renderer.extent.width, renderer.extent.height) == 0) {
        video_ready = 1;
        log_line("video ready usb mjpeg %u fps q%d max %u frames; clips are written by nx2cap",
                 NX2_VID_FPS, NX2_VID_QUALITY, NX2_VID_MAX_FRAMES);
    } else {
        log_line("video unavailable");
    }
    if (nx2_usb_device_start((uint16_t)renderer.extent.width, (uint16_t)renderer.extent.height) ==
        0)
        log_line("usb transport ready vid=%04x pid=%04x", NX2_USB_VID, NX2_USB_PID);
    else
        log_line("usb transport unavailable");
    log_line("Renderer ready; overlay compact; Y toggle; L/R opacity; A/B manual screenshot; video is USB-only; + exit");
    log_line("capture auto_on_error=%d", cap_cfg.auto_on_error);
    log_line("overlay opacity=%.2f", ovl.opacity);

    float ax = 0.25f;
    float ay = 0.40f;
    uint64_t last_tick = armGetSystemTick();
    uint64_t stats_tick = last_tick;
    const uint64_t freq = armGetSystemTickFreq();
    memset(&stats, 0, sizeof(stats));

    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);
        u64 held = padGetButtons(&pad);

        if (!plus_armed) {
            if ((held & HidNpadButton_Plus) == 0) {
                plus_armed = true;
                log_line("Plus released; exit armed");
            }
        } else if (down & HidNpadButton_Plus) {
            log_line("Plus pressed; exiting");
            break;
        }

        if (down & HidNpadButton_Y) {
            nx2_overlay_toggle(&ovl);
            log_line("overlay visible=%d", ovl.visible);
        }
        if (down & HidNpadButton_X) {
            nx2_overlay_cycle_mode(&ovl);
            log_line("overlay mode=%s", nx2_overlay_mode_name(ovl.mode));
        }
        if (down & HidNpadButton_Left)
            nx2_overlay_nudge(&ovl, -8, 0);
        if (down & HidNpadButton_Right)
            nx2_overlay_nudge(&ovl, 8, 0);
        if (down & HidNpadButton_Up)
            nx2_overlay_nudge(&ovl, 0, -8);
        if (down & HidNpadButton_Down)
            nx2_overlay_nudge(&ovl, 0, 8);
        if (down & HidNpadButton_L) {
            nx2_overlay_add_opacity(&ovl, -NX2_OVL_OPACITY_STEP);
            log_line("overlay opacity L -> %.2f", ovl.opacity);
        }
        if (down & HidNpadButton_R) {
            nx2_overlay_add_opacity(&ovl, NX2_OVL_OPACITY_STEP);
            log_line("overlay opacity R -> %.2f", ovl.opacity);
        }
        if (down & HidNpadButton_A) {
            nx2_cap_status rst;
            if (usb_shot_armed || video_armed || save_job_busy(&save_job) ||
                nx2_cap_vk_busy(&cap) || cap_req.pending)
                rst = NX2_CAP_BUSY;
            else {
                rst = nx2_cap_request_manual(&cap_req);
                if (rst == NX2_CAP_OK)
                    shot_save_raw = 0;
            }
            log_line("screenshot request A status=%d", (int)rst);
        }
        if (down & HidNpadButton_B) {
            nx2_cap_status rst;
            if (usb_shot_armed || video_armed || save_job_busy(&save_job) ||
                nx2_cap_vk_busy(&cap) || cap_req.pending)
                rst = NX2_CAP_BUSY;
            else {
                rst = nx2_cap_request_manual(&cap_req);
                if (rst == NX2_CAP_OK)
                    shot_save_raw = 1;
            }
            log_line("screenshot+raw request B status=%d", (int)rst);
        }
        if (down & HidNpadButton_ZR)
            log_line("video is USB-only; ZR does not write an SD clip. Use nx2cap record");

        uint64_t now = armGetSystemTick();
        float dt = (float)(now - last_tick) / (float)freq;
        last_tick = now;
        if (dt > 0.1f)
            dt = 0.1f;
        ay += 0.55f * dt;
        ax += 0.22f * dt;

        nx2_tel_cpu_prepare_begin(&tel, 0);
        update_ubo(&renderer, ax, ay);
        nx2_tel_snapshot(&tel, &stats);
        nx2_tel_cpu_prepare_end(&tel, 0);

        reap_save_job(&save_job);
        if (!usb_shot_armed && !video_armed) {
            int want_rgba = 0;
            if (nx2_usb_device_take_shot_request(&want_rgba)) {
                nx2_cap_status rst;
                (void)want_rgba;
                if (save_job_busy(&save_job) || nx2_cap_vk_busy(&cap) || cap_req.pending) {
                    nx2_usb_device_fail_shot(NX2_USB_ERR_BUSY, "capture busy");
                } else {
                    rst = nx2_cap_request_manual(&cap_req);
                    if (rst == NX2_CAP_OK) {
                        usb_shot_armed = 1;
                        log_line("usb screenshot request");
                    } else {
                        nx2_usb_device_fail_shot(NX2_USB_ERR_BUSY, "capture busy");
                    }
                }
            }
        }
        if (video_ready && nx2_vid_active() && !usb_shot_armed && !video_armed &&
            !save_job_busy(&save_job) && !nx2_cap_vk_busy(&cap) && !cap_req.pending) {
            video_tick++;
            if ((video_tick & 1u) == 0u && nx2_cap_request_manual(&cap_req) == NX2_CAP_OK)
                video_armed = 1;
        }
        if (video_armed) {
            nx2_cap_frame frame;
            if (nx2_cap_vk_poll(&cap, &frame) == NX2_CAP_OK) {
                uint32_t bytes = frame.width * frame.height * 4u;
                uint8_t *n = video_rgba;
                if (video_rgba_cap < bytes) {
                    n = (uint8_t *)realloc(video_rgba, bytes);
                    if (n) {
                        video_rgba = n;
                        video_rgba_cap = bytes;
                    }
                }
                if (n && nx2_cap_convert_rgba(&frame, video_rgba, bytes) == 0)
                    nx2_vid_submit_rgba(video_rgba, frame.width, frame.height);
                nx2_cap_vk_release(&cap);
                video_armed = 0;
            }
        } else if (usb_shot_armed) {
            nx2_cap_frame frame;
            if (nx2_cap_vk_poll(&cap, &frame) == NX2_CAP_OK) {
                uint32_t bytes = frame.width * frame.height * 4u;
                uint8_t *n = (uint8_t *)realloc(usb_rgba, bytes);
                if (!n) {
                    nx2_usb_device_fail_shot(NX2_USB_ERR_CAPTURE, "screenshot copy failed");
                    nx2_cap_vk_release(&cap);
                    usb_shot_armed = 0;
                } else {
                    usb_rgba = n;
                    if (nx2_cap_convert_rgba(&frame, usb_rgba, bytes) == 0)
                        nx2_usb_device_submit_shot(usb_rgba, frame.width, frame.height);
                    else
                        nx2_usb_device_fail_shot(NX2_USB_ERR_CAPTURE, "screenshot convert failed");
                    nx2_cap_vk_release(&cap);
                    usb_shot_armed = 0;
                }
            }
        } else {
            collect_capture(&cap, &cap_cfg, &save_job, &shot_id, shot_save_raw);
        }
        if (!draw_frame(&renderer, &ovk, &ovl, &tvk, &tel, &stats, &cap, &cap_req))
            nx2_cap_request_on_error(&cap_req, &cap_cfg);
        if (video_armed) {
            nx2_cap_frame frame;
            if (nx2_cap_vk_poll(&cap, &frame) == NX2_CAP_OK) {
                uint32_t bytes = frame.width * frame.height * 4u;
                uint8_t *n = video_rgba;
                if (video_rgba_cap < bytes) {
                    n = (uint8_t *)realloc(video_rgba, bytes);
                    if (n) {
                        video_rgba = n;
                        video_rgba_cap = bytes;
                    }
                }
                if (n && nx2_cap_convert_rgba(&frame, video_rgba, bytes) == 0)
                    nx2_vid_submit_rgba(video_rgba, frame.width, frame.height);
                nx2_cap_vk_release(&cap);
                video_armed = 0;
            }
        } else if (usb_shot_armed) {
            nx2_cap_frame frame;
            if (nx2_cap_vk_poll(&cap, &frame) == NX2_CAP_OK) {
                uint32_t bytes = frame.width * frame.height * 4u;
                uint8_t *n = (uint8_t *)realloc(usb_rgba, bytes);
                if (!n) {
                    nx2_usb_device_fail_shot(NX2_USB_ERR_CAPTURE, "screenshot copy failed");
                    nx2_cap_vk_release(&cap);
                    usb_shot_armed = 0;
                } else {
                    usb_rgba = n;
                    if (nx2_cap_convert_rgba(&frame, usb_rgba, bytes) == 0)
                        nx2_usb_device_submit_shot(usb_rgba, frame.width, frame.height);
                    else
                        nx2_usb_device_fail_shot(NX2_USB_ERR_CAPTURE, "screenshot convert failed");
                    nx2_cap_vk_release(&cap);
                    usb_shot_armed = 0;
                }
            }
        } else {
            collect_capture(&cap, &cap_cfg, &save_job, &shot_id, shot_save_raw);
        }
        nx2_tel_vk_resolve(&tvk, &tel);

        /* Overlay used `stats` snapshotted before draw. Log that same sample so
         * instant fps and frame time match the overlay. */
        if (armGetSystemTick() - stats_tick >= freq * 2) {
            log_stats_periodic(&stats, &ovl);
            stats_tick = armGetSystemTick();
        }
        {
            nx2_tel_stats usb_stats;
            nx2_tel_snapshot(&tel, &usb_stats);
            nx2_usb_device_publish_stats(&usb_stats);
        }
        reap_save_job(&save_job);
    }

    log_line("exit: drain capture");
    drain_capture_on_exit(&cap, &cap_cfg, &save_job, &shot_id, shot_save_raw);
    save_job_stop(&save_job);
    log_line("exit: stop video");
    nx2_vid_record_stop(NULL);
    nx2_vid_shutdown();
    log_line("exit: stop usb");
    nx2_usb_device_stop();
    log_line("exit: usb stopped");
    free(usb_rgba);
    free(video_rgba);
    nx2_cap_vk_shutdown(&cap);
    nx2_overlay_vk_shutdown(&ovk);
    nx2_tel_vk_shutdown(&tvk);
    destroy(&renderer);
    log_line("NX2Capture-Vulkan clean exit");
    log_close();
    return 0;
}
