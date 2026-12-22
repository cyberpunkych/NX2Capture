#include <vulkan/vulkan.h>
#include "nx2/telemetry_vk.h"

#include <string.h>

int nx2_tel_vk_init(nx2_tel_vk *vk, VkPhysicalDevice physical, VkDevice device,
                    uint32_t queue_family)
{
    VkPhysicalDeviceProperties props;
    VkQueueFamilyProperties families[16];
    uint32_t count = 16;
    VkQueryPoolCreateInfo info;
    VkResult rc;

    if (!vk || !physical || !device)
        return -1;

    memset(vk, 0, sizeof(*vk));
    vk->device = device;

    vkGetPhysicalDeviceProperties(physical, &props);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families);

    if (queue_family >= count || families[queue_family].timestampValidBits == 0 ||
        props.limits.timestampPeriod <= 0.0f) {
        vk->supported = 0;
        return 0;
    }

    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = 2;
    rc = vkCreateQueryPool(device, &info, NULL, &vk->query_pool);
    if (rc != VK_SUCCESS)
        return -1;

    vk->timestamp_period_ns = props.limits.timestampPeriod;
    vk->timestamp_valid_bits = families[queue_family].timestampValidBits;
    vk->supported = 1;
    return 0;
}

void nx2_tel_vk_shutdown(nx2_tel_vk *vk)
{
    if (!vk)
        return;
    if (vk->device && vk->query_pool)
        vkDestroyQueryPool(vk->device, vk->query_pool, NULL);
    memset(vk, 0, sizeof(*vk));
}

void nx2_tel_vk_cmd_begin(nx2_tel_vk *vk, VkCommandBuffer cmd)
{
    if (!vk || !vk->supported || !cmd)
        return;
    vkCmdResetQueryPool(cmd, vk->query_pool, 0, 2);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, vk->query_pool, 0);
    vk->query_open = 1;
}

void nx2_tel_vk_cmd_end(nx2_tel_vk *vk, VkCommandBuffer cmd)
{
    if (!vk || !vk->supported || !cmd || !vk->query_open)
        return;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, vk->query_pool, 1);
}

void nx2_tel_vk_resolve(nx2_tel_vk *vk, nx2_tel *tel)
{
    uint64_t stamps[4];
    VkResult rc;
    uint64_t ns;

    if (!vk || !tel)
        return;
    if (!vk->supported) {
        nx2_tel_clear_gpu_time(tel);
        return;
    }

    memset(stamps, 0, sizeof(stamps));
    rc = vkGetQueryPoolResults(vk->device, vk->query_pool, 0, 2, sizeof(stamps),
                               stamps, 2 * sizeof(uint64_t),
                               VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    if (rc == VK_NOT_READY)
        return;
    if (rc != VK_SUCCESS) {
        nx2_tel_clear_gpu_time(tel);
        return;
    }
    if (stamps[1] == 0 || stamps[3] == 0)
        return;

    ns = nx2_tel_vk_timestamp_delta_ns(stamps[0], stamps[2], vk->timestamp_period_ns,
                                       vk->timestamp_valid_bits);
    nx2_tel_set_gpu_time_ns(tel, ns);
}
