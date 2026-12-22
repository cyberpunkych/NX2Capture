#include <vulkan/vulkan.h>
#include "nx2/capture_vk.h"

#include <string.h>

static uint32_t find_memory_type(VkPhysicalDevice physical, uint32_t type_bits,
                                 VkMemoryPropertyFlags flags)
{
    VkPhysicalDeviceMemoryProperties props;
    uint32_t i;

    vkGetPhysicalDeviceMemoryProperties(physical, &props);
    for (i = 0; i < props.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) &&
            (props.memoryTypes[i].propertyFlags & flags) == flags)
            return i;
    }
    return UINT32_MAX;
}

static nx2_cap_format format_from_vk(VkFormat format)
{
    switch (format) {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
        return NX2_CAP_FMT_RGBA8;
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
        return NX2_CAP_FMT_BGRA8;
    default:
        return 0;
    }
}

static void destroy_staging(nx2_cap_vk *cap)
{
    if (!cap || !cap->device)
        return;
    if (cap->mapped) {
        vkUnmapMemory(cap->device, cap->staging_memory);
        cap->mapped = NULL;
    }
    if (cap->staging) {
        vkDestroyBuffer(cap->device, cap->staging, NULL);
        cap->staging = VK_NULL_HANDLE;
    }
    if (cap->staging_memory) {
        vkFreeMemory(cap->device, cap->staging_memory, NULL);
        cap->staging_memory = VK_NULL_HANDLE;
    }
    cap->staging_size = 0;
}

static int create_staging(nx2_cap_vk *cap)
{
    VkBufferCreateInfo info;
    VkMemoryRequirements req;
    VkMemoryAllocateInfo alloc;
    uint32_t type;
    VkMemoryPropertyFlags flags;

    cap->pitch = cap->extent.width * 4u;
    cap->staging_size = (VkDeviceSize)cap->pitch * cap->extent.height;
    if (cap->staging_size == 0)
        return -1;

    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = cap->staging_size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(cap->device, &info, NULL, &cap->staging) != VK_SUCCESS)
        return -1;

    vkGetBufferMemoryRequirements(cap->device, cap->staging, &req);
    flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    type = find_memory_type(cap->physical, req.memoryTypeBits, flags);
    cap->coherent = 1;
    if (type == UINT32_MAX) {
        flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        type = find_memory_type(cap->physical, req.memoryTypeBits, flags);
        cap->coherent = 0;
    }
    if (type == UINT32_MAX)
        return -1;

    memset(&alloc, 0, sizeof(alloc));
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = type;
    if (vkAllocateMemory(cap->device, &alloc, NULL, &cap->staging_memory) != VK_SUCCESS)
        return -1;
    if (vkBindBufferMemory(cap->device, cap->staging, cap->staging_memory, 0) != VK_SUCCESS)
        return -1;
    if (vkMapMemory(cap->device, cap->staging_memory, 0, cap->staging_size, 0, &cap->mapped) !=
        VK_SUCCESS)
        return -1;
    return 0;
}

int nx2_cap_vk_init(nx2_cap_vk *cap, VkPhysicalDevice physical, VkDevice device,
                    VkExtent2D extent, VkFormat format)
{
    VkFenceCreateInfo fence;

    if (!cap || !physical || !device || extent.width == 0 || extent.height == 0)
        return -1;
    if (!format_from_vk(format))
        return -1;

    memset(cap, 0, sizeof(*cap));
    cap->physical = physical;
    cap->device = device;
    cap->extent = extent;
    cap->format = format;

    memset(&fence, 0, sizeof(fence));
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device, &fence, NULL, &cap->fence) != VK_SUCCESS)
        return -1;
    return create_staging(cap);
}

void nx2_cap_vk_shutdown(nx2_cap_vk *cap)
{
    if (!cap || !cap->device)
        return;
    if (cap->in_flight && cap->fence)
        vkWaitForFences(cap->device, 1, &cap->fence, VK_TRUE, UINT64_MAX);
    destroy_staging(cap);
    if (cap->fence)
        vkDestroyFence(cap->device, cap->fence, NULL);
    memset(cap, 0, sizeof(*cap));
}

int nx2_cap_vk_resize(nx2_cap_vk *cap, VkExtent2D extent, VkFormat format)
{
    if (!cap || !cap->device || extent.width == 0 || extent.height == 0)
        return -1;
    if (!format_from_vk(format))
        return -1;
    if (cap->in_flight)
        vkWaitForFences(cap->device, 1, &cap->fence, VK_TRUE, UINT64_MAX);
    cap->in_flight = 0;
    cap->recorded = 0;
    cap->ready = 0;
    destroy_staging(cap);
    cap->extent = extent;
    cap->format = format;
    return create_staging(cap);
}

int nx2_cap_vk_busy(const nx2_cap_vk *cap)
{
    if (!cap)
        return 0;
    return cap->recorded || cap->in_flight || cap->ready;
}

int nx2_cap_vk_reset_fence(nx2_cap_vk *cap)
{
    if (!cap || !cap->fence)
        return -1;
    return vkResetFences(cap->device, 1, &cap->fence) == VK_SUCCESS ? 0 : -1;
}

static void image_barrier(VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
                          VkImageLayout new_layout, VkAccessFlags src_access,
                          VkAccessFlags dst_access, VkPipelineStageFlags src_stage,
                          VkPipelineStageFlags dst_stage)
{
    VkImageMemoryBarrier barrier;

    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = src_access;
    barrier.dstAccessMask = dst_access;
    barrier.oldLayout = old_layout;
    barrier.newLayout = new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, src_stage, dst_stage, 0, 0, NULL, 0, NULL, 1, &barrier);
}

int nx2_cap_vk_record(nx2_cap_vk *cap, VkCommandBuffer cmd, VkImage image,
                      VkImageLayout current_layout, VkImageLayout restore_layout)
{
    VkBufferImageCopy copy;
    VkAccessFlags src_access = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkPipelineStageFlags src_stage =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;

    if (!cap || !cmd || !image)
        return -1;
    if (cap->recorded || cap->in_flight || cap->ready)
        return 0;

    if (current_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        src_access = VK_ACCESS_TRANSFER_READ_BIT;
        src_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    } else if (current_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        image_barrier(cmd, image, current_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, src_access,
                      VK_ACCESS_TRANSFER_READ_BIT, src_stage, VK_PIPELINE_STAGE_TRANSFER_BIT);
    }

    memset(&copy, 0, sizeof(copy));
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent.width = cap->extent.width;
    copy.imageExtent.height = cap->extent.height;
    copy.imageExtent.depth = 1;
    copy.bufferRowLength = 0; /* tightly packed; pitch = width * 4 */
    copy.bufferImageHeight = 0;
    vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, cap->staging, 1,
                           &copy);

    if (restore_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        VkAccessFlags dst_access = VK_ACCESS_MEMORY_READ_BIT;
        VkPipelineStageFlags dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        if (restore_layout == VK_IMAGE_LAYOUT_PRESENT_SRC_KHR) {
            dst_access = 0;
            dst_stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        } else if (restore_layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL) {
            dst_access = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            dst_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        } else if (restore_layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) {
            dst_access = VK_ACCESS_TRANSFER_WRITE_BIT;
            dst_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        }
        image_barrier(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, restore_layout,
                      VK_ACCESS_TRANSFER_READ_BIT, dst_access, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      dst_stage);
    }

    cap->recorded = 1;
    return 1;
}

void nx2_cap_vk_mark_submitted(nx2_cap_vk *cap)
{
    if (!cap || !cap->recorded)
        return;
    cap->recorded = 0;
    cap->in_flight = 1;
}

nx2_cap_status nx2_cap_vk_poll(nx2_cap_vk *cap, nx2_cap_frame *frame)
{
    VkResult rc;

    if (!cap || !frame)
        return NX2_CAP_BAD_ARG;
    if (cap->ready) {
        memset(frame, 0, sizeof(*frame));
        frame->width = cap->extent.width;
        frame->height = cap->extent.height;
        frame->pitch = cap->pitch;
        frame->format = format_from_vk(cap->format);
        frame->pixels = (const uint8_t *)cap->mapped;
        frame->pixels_bytes = (uint32_t)cap->staging_size;
        return NX2_CAP_OK;
    }
    if (!cap->in_flight)
        return NX2_CAP_PENDING;

    rc = vkGetFenceStatus(cap->device, cap->fence);
    if (rc == VK_NOT_READY)
        return NX2_CAP_PENDING;
    if (rc != VK_SUCCESS)
        return NX2_CAP_DEVICE;

    if (!cap->coherent) {
        VkMappedMemoryRange range;
        memset(&range, 0, sizeof(range));
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = cap->staging_memory;
        range.size = VK_WHOLE_SIZE;
        vkInvalidateMappedMemoryRanges(cap->device, 1, &range);
    }

    cap->in_flight = 0;
    cap->ready = 1;
    memset(frame, 0, sizeof(*frame));
    frame->width = cap->extent.width;
    frame->height = cap->extent.height;
    frame->pitch = cap->pitch;
    frame->format = format_from_vk(cap->format);
    frame->pixels = (const uint8_t *)cap->mapped;
    frame->pixels_bytes = (uint32_t)cap->staging_size;
    return NX2_CAP_OK;
}

void nx2_cap_vk_release(nx2_cap_vk *cap)
{
    if (cap)
        cap->ready = 0;
}
