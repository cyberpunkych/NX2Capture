/**
 * @file overlay_vk.h
 * @brief Vulkan drawer for the in-process overlay.
 *
 * Draw records overlay commands into an already-open render pass, then
 * restores viewport, scissor, and an optional caller pipeline so the
 * overlay does not leave the application's graphics state changed.
 *
 * Include a Vulkan header before this file.
 */
#ifndef NX2_OVERLAY_VK_H
#define NX2_OVERLAY_VK_H

#include "nx2/overlay.h"

#ifndef VK_DEFINE_HANDLE
#error "Include a Vulkan header before nx2/overlay_vk.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nx2_overlay_vk_restore {
    int32_t restore_viewport;
    VkViewport viewport;
    VkRect2D scissor;
    VkPipeline pipeline;
    VkPipelineLayout pipeline_layout;
    VkPipelineBindPoint bind_point;
} nx2_overlay_vk_restore;

typedef struct nx2_overlay_vk {
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    VkRenderPass render_pass;
    VkCommandPool command_pool;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout pipeline_layout;
    VkPipeline pipeline;
    VkDescriptorPool descriptor_pool;
    VkDescriptorSet descriptor_set;
    VkImage font_image;
    VkDeviceMemory font_memory;
    VkImageView font_view;
    VkSampler font_sampler;
    VkBuffer vertex_buffer;
    VkDeviceMemory vertex_memory;
    void *vertex_mapped;
    uint32_t queue_family;
} nx2_overlay_vk;

/**
 * Create overlay pipeline, font atlas, and vertex buffer.
 * `queue` is used once to transition the font image.
 * Returns 0 on success, -1 on a Vulkan or argument error.
 */
int nx2_overlay_vk_init(nx2_overlay_vk *vk, VkPhysicalDevice physical, VkDevice device,
                        VkQueue queue, uint32_t queue_family, VkRenderPass render_pass,
                        const nx2_overlay *ovl);

void nx2_overlay_vk_shutdown(nx2_overlay_vk *vk);

/**
 * Format, tessellate, upload vertices, and draw. If `restore` is non-NULL,
 * viewport and scissor are restored afterwards, and `restore->pipeline` is
 * rebound when it is not VK_NULL_HANDLE.
 */
void nx2_overlay_vk_draw(nx2_overlay_vk *vk, nx2_overlay *ovl, VkCommandBuffer cmd,
                         VkExtent2D extent, const nx2_tel_stats *stats,
                         const nx2_overlay_vk_restore *restore);

#ifdef __cplusplus
}
#endif

#endif /* NX2_OVERLAY_VK_H */
