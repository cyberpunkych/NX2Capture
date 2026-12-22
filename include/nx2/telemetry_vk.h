/**
 * @file telemetry_vk.h
 * @brief Optional Vulkan timestamp helpers for nx2 telemetry.
 *
 * The helper translation unit includes `<vulkan/vulkan.h>`. Callers of the
 * header must include a Vulkan header first. If timestamps are unsupported,
 * GPU time stays unavailable. Resolve is non-blocking: a missing result
 * does not wait and does not invent a duration.
 */
#ifndef NX2_TELEMETRY_VK_H
#define NX2_TELEMETRY_VK_H

#include "telemetry.h"

#ifndef VK_DEFINE_HANDLE
#error "Include a Vulkan header before nx2/telemetry_vk.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nx2_tel_vk {
    VkDevice device;
    VkQueryPool query_pool;
    float timestamp_period_ns;
    uint32_t timestamp_valid_bits;
    int32_t supported;
    int32_t query_open;
} nx2_tel_vk;

/**
 * Create a two-slot timestamp query pool when the queue family supports
 * timestamps. Returns 0 on success or when timestamps are unsupported
 * (`supported` is then 0). Returns -1 on a Vulkan error.
 */
int nx2_tel_vk_init(nx2_tel_vk *vk, VkPhysicalDevice physical, VkDevice device,
                    uint32_t queue_family);

void nx2_tel_vk_shutdown(nx2_tel_vk *vk);

void nx2_tel_vk_cmd_begin(nx2_tel_vk *vk, VkCommandBuffer cmd);
void nx2_tel_vk_cmd_end(nx2_tel_vk *vk, VkCommandBuffer cmd);

/**
 * Non-blocking read of the last completed pair. Updates `tel` GPU time
 * when both timestamps are available. Leaves GPU time unchanged if the
 * query is not ready. Clears GPU time when timestamps are unsupported.
 */
void nx2_tel_vk_resolve(nx2_tel_vk *vk, nx2_tel *tel);

#ifdef __cplusplus
}
#endif

#endif /* NX2_TELEMETRY_VK_H */
