/**
 * @file capture_vk.h
 * @brief Asynchronous Vulkan screenshot of a TRANSFER_SRC image.
 *
 * Records layout transitions and a staging copy into the caller's command
 * buffer. Completion is a fence poll. The normal path does not call
 * vkDeviceWaitIdle. Include a Vulkan header before this file.
 */
#ifndef NX2_CAPTURE_VK_H
#define NX2_CAPTURE_VK_H

#include "nx2/capture.h"

#ifndef VK_DEFINE_HANDLE
#error "Include a Vulkan header before nx2/capture_vk.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nx2_cap_vk {
    VkPhysicalDevice physical;
    VkDevice device;
    VkBuffer staging;
    VkDeviceMemory staging_memory;
    void *mapped;
    VkFence fence;
    VkExtent2D extent;
    VkFormat format;
    VkDeviceSize staging_size;
    uint32_t pitch;
    int32_t coherent;
    int32_t recorded;
    int32_t in_flight;
    int32_t ready;
} nx2_cap_vk;

int nx2_cap_vk_init(nx2_cap_vk *cap, VkPhysicalDevice physical, VkDevice device,
                    VkExtent2D extent, VkFormat format);

void nx2_cap_vk_shutdown(nx2_cap_vk *cap);

/**
 * Recreate staging storage after a swapchain resize. If a copy is in
 * flight, wait that fence only. Does not call vkDeviceWaitIdle.
 */
int nx2_cap_vk_resize(nx2_cap_vk *cap, VkExtent2D extent, VkFormat format);

int nx2_cap_vk_busy(const nx2_cap_vk *cap);

/** Reset the capture fence. Call before submitting a recorded copy. */
int nx2_cap_vk_reset_fence(nx2_cap_vk *cap);

/**
 * Record PRESENT/COLOR -> TRANSFER_SRC, copy, then restore `restore_layout`.
 * No-op unless a request is pending and the previous copy has completed.
 */
int nx2_cap_vk_record(nx2_cap_vk *cap, VkCommandBuffer cmd, VkImage image,
                      VkImageLayout current_layout, VkImageLayout restore_layout);

/** Call after the command buffer that recorded the copy is submitted. */
void nx2_cap_vk_mark_submitted(nx2_cap_vk *cap);

/** Drop a completed mapping so a later capture can record again. */
void nx2_cap_vk_release(nx2_cap_vk *cap);

/**
 * Non-blocking completion. NX2_CAP_OK fills `frame` with mapped staging
 * pixels (valid until the next record). NX2_CAP_PENDING if the fence is
 * not signaled. Does not wait and does not call vkDeviceWaitIdle.
 */
nx2_cap_status nx2_cap_vk_poll(nx2_cap_vk *cap, nx2_cap_frame *frame);

#ifdef __cplusplus
}
#endif

#endif /* NX2_CAPTURE_VK_H */
