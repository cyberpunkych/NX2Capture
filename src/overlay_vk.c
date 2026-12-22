#include <vulkan/vulkan.h>
#include "nx2/overlay_vk.h"
#include "overlay_vk_spv.h"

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

static int create_buffer(nx2_overlay_vk *vk, VkDeviceSize size, VkBufferUsageFlags usage,
                         VkMemoryPropertyFlags mem_flags, VkBuffer *buffer,
                         VkDeviceMemory *memory)
{
    VkBufferCreateInfo info;
    VkMemoryRequirements req;
    VkMemoryAllocateInfo alloc;
    uint32_t type;

    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(vk->device, &info, NULL, buffer) != VK_SUCCESS)
        return -1;

    vkGetBufferMemoryRequirements(vk->device, *buffer, &req);
    type = find_memory_type(vk->physical, req.memoryTypeBits, mem_flags);
    if (type == UINT32_MAX)
        return -1;

    memset(&alloc, 0, sizeof(alloc));
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = type;
    if (vkAllocateMemory(vk->device, &alloc, NULL, memory) != VK_SUCCESS)
        return -1;
    if (vkBindBufferMemory(vk->device, *buffer, *memory, 0) != VK_SUCCESS)
        return -1;
    return 0;
}

static VkShaderModule load_shader(VkDevice device, const uint32_t *code, uint32_t bytes)
{
    VkShaderModuleCreateInfo info;
    VkShaderModule module = VK_NULL_HANDLE;

    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes;
    info.pCode = code;
    if (vkCreateShaderModule(device, &info, NULL, &module) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    return module;
}

static int submit_once(nx2_overlay_vk *vk, void (*record)(VkCommandBuffer, nx2_overlay_vk *))
{
    VkCommandBufferAllocateInfo alloc;
    VkCommandBufferBeginInfo begin;
    VkSubmitInfo submit;
    VkCommandBuffer cmd = VK_NULL_HANDLE;

    memset(&alloc, 0, sizeof(alloc));
    alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    alloc.commandPool = vk->command_pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(vk->device, &alloc, &cmd) != VK_SUCCESS)
        return -1;

    memset(&begin, 0, sizeof(begin));
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &begin) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk->device, vk->command_pool, 1, &cmd);
        return -1;
    }
    record(cmd, vk);
    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk->device, vk->command_pool, 1, &cmd);
        return -1;
    }

    memset(&submit, 0, sizeof(submit));
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    if (vkQueueSubmit(vk->queue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS) {
        vkFreeCommandBuffers(vk->device, vk->command_pool, 1, &cmd);
        return -1;
    }
    vkQueueWaitIdle(vk->queue);
    vkFreeCommandBuffers(vk->device, vk->command_pool, 1, &cmd);
    return 0;
}

static void record_font_barrier(VkCommandBuffer cmd, nx2_overlay_vk *vk)
{
    VkImageMemoryBarrier barrier;

    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_PREINITIALIZED;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = vk->font_image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_HOST_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                         0, NULL, 0, NULL, 1, &barrier);
}

static int create_font(nx2_overlay_vk *vk, const nx2_overlay *ovl)
{
    VkFormatProperties fp;
    VkImageCreateInfo info;
    VkMemoryRequirements req;
    VkMemoryAllocateInfo alloc;
    VkImageViewCreateInfo view;
    VkSamplerCreateInfo samp;
    VkImageSubresource sub;
    VkSubresourceLayout layout;
    void *mapped;
    uint32_t type;
    uint32_t y;
    int linear = 0;

    vkGetPhysicalDeviceFormatProperties(vk->physical, VK_FORMAT_R8_UNORM, &fp);
    if (fp.linearTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)
        linear = 1;

    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_R8_UNORM;
    info.extent.width = NX2_OVL_ATLAS_W;
    info.extent.height = NX2_OVL_ATLAS_H;
    info.extent.depth = 1;
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = linear ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!linear)
        info.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = linear ? VK_IMAGE_LAYOUT_PREINITIALIZED : VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(vk->device, &info, NULL, &vk->font_image) != VK_SUCCESS)
        return -1;

    vkGetImageMemoryRequirements(vk->device, vk->font_image, &req);
    if (linear)
        type = find_memory_type(vk->physical, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                    VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    else
        type = find_memory_type(vk->physical, req.memoryTypeBits,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == UINT32_MAX)
        return -1;

    memset(&alloc, 0, sizeof(alloc));
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = type;
    if (vkAllocateMemory(vk->device, &alloc, NULL, &vk->font_memory) != VK_SUCCESS)
        return -1;
    if (vkBindImageMemory(vk->device, vk->font_image, vk->font_memory, 0) != VK_SUCCESS)
        return -1;

    if (linear) {
        memset(&sub, 0, sizeof(sub));
        sub.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vkGetImageSubresourceLayout(vk->device, vk->font_image, &sub, &layout);
        if (vkMapMemory(vk->device, vk->font_memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS)
            return -1;
        for (y = 0; y < NX2_OVL_ATLAS_H; y++) {
            memcpy((uint8_t *)mapped + layout.offset + (VkDeviceSize)y * layout.rowPitch,
                   ovl->atlas + y * NX2_OVL_ATLAS_W, NX2_OVL_ATLAS_W);
        }
        vkUnmapMemory(vk->device, vk->font_memory);
        if (submit_once(vk, record_font_barrier) != 0)
            return -1;
    } else {
        /* OPTIMAL fallback is not used by the probe path on Switch 2 NVK;
         * linear R8 sampling is expected. Fail closed rather than skip upload. */
        return -1;
    }

    memset(&view, 0, sizeof(view));
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = vk->font_image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8_UNORM;
    view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view.subresourceRange.levelCount = 1;
    view.subresourceRange.layerCount = 1;
    if (vkCreateImageView(vk->device, &view, NULL, &vk->font_view) != VK_SUCCESS)
        return -1;

    memset(&samp, 0, sizeof(samp));
    samp.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samp.magFilter = VK_FILTER_NEAREST;
    samp.minFilter = VK_FILTER_NEAREST;
    samp.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samp.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samp.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samp.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samp.maxLod = 1.0f;
    if (vkCreateSampler(vk->device, &samp, NULL, &vk->font_sampler) != VK_SUCCESS)
        return -1;
    return 0;
}

static int create_pipeline(nx2_overlay_vk *vk)
{
    VkShaderModule vs, fs;
    VkDescriptorSetLayoutBinding bind;
    VkDescriptorSetLayoutCreateInfo set_info;
    VkPushConstantRange push;
    VkPipelineLayoutCreateInfo pl;
    VkDescriptorPoolSize pool_size;
    VkDescriptorPoolCreateInfo pool;
    VkDescriptorSetAllocateInfo set_alloc;
    VkDescriptorImageInfo image;
    VkWriteDescriptorSet write;
    VkPipelineShaderStageCreateInfo stages[2];
    VkVertexInputBindingDescription vbind;
    VkVertexInputAttributeDescription attrs[3];
    VkPipelineVertexInputStateCreateInfo vi;
    VkPipelineInputAssemblyStateCreateInfo ia;
    VkPipelineViewportStateCreateInfo vp;
    VkPipelineRasterizationStateCreateInfo rs;
    VkPipelineMultisampleStateCreateInfo ms;
    VkPipelineDepthStencilStateCreateInfo ds;
    VkPipelineColorBlendAttachmentState blend_att;
    VkPipelineColorBlendStateCreateInfo cb;
    VkDynamicState dyn_states[2];
    VkPipelineDynamicStateCreateInfo dyn;
    VkGraphicsPipelineCreateInfo gp;

    vs = load_shader(vk->device, overlay_vert_spv, overlay_vert_spv_bytes);
    fs = load_shader(vk->device, overlay_frag_spv, overlay_frag_spv_bytes);
    if (!vs || !fs)
        return -1;

    memset(&bind, 0, sizeof(bind));
    bind.binding = 0;
    bind.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bind.descriptorCount = 1;
    bind.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    memset(&set_info, 0, sizeof(set_info));
    set_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    set_info.bindingCount = 1;
    set_info.pBindings = &bind;
    if (vkCreateDescriptorSetLayout(vk->device, &set_info, NULL, &vk->set_layout) != VK_SUCCESS)
        return -1;

    memset(&push, 0, sizeof(push));
    push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    push.offset = 0;
    push.size = sizeof(float) * 2;
    memset(&pl, 0, sizeof(pl));
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &vk->set_layout;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(vk->device, &pl, NULL, &vk->pipeline_layout) != VK_SUCCESS)
        return -1;

    memset(&pool_size, 0, sizeof(pool_size));
    pool_size.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    pool_size.descriptorCount = 1;
    memset(&pool, 0, sizeof(pool));
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = 1;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &pool_size;
    if (vkCreateDescriptorPool(vk->device, &pool, NULL, &vk->descriptor_pool) != VK_SUCCESS)
        return -1;

    memset(&set_alloc, 0, sizeof(set_alloc));
    set_alloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    set_alloc.descriptorPool = vk->descriptor_pool;
    set_alloc.descriptorSetCount = 1;
    set_alloc.pSetLayouts = &vk->set_layout;
    if (vkAllocateDescriptorSets(vk->device, &set_alloc, &vk->descriptor_set) != VK_SUCCESS)
        return -1;

    memset(&image, 0, sizeof(image));
    image.sampler = vk->font_sampler;
    image.imageView = vk->font_view;
    image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    memset(&write, 0, sizeof(write));
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = vk->descriptor_set;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(vk->device, 1, &write, 0, NULL);

    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs;
    stages[1].pName = "main";

    memset(&vbind, 0, sizeof(vbind));
    vbind.binding = 0;
    vbind.stride = sizeof(nx2_ovl_vertex);
    vbind.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    memset(attrs, 0, sizeof(attrs));
    attrs[0].location = 0;
    attrs[0].binding = 0;
    attrs[0].format = VK_FORMAT_R32G32_SFLOAT;
    attrs[0].offset = 0;
    attrs[1].location = 1;
    attrs[1].binding = 0;
    attrs[1].format = VK_FORMAT_R32G32_SFLOAT;
    attrs[1].offset = sizeof(float) * 2;
    attrs[2].location = 2;
    attrs[2].binding = 0;
    attrs[2].format = VK_FORMAT_R32G32B32A32_SFLOAT;
    attrs[2].offset = sizeof(float) * 4;

    memset(&vi, 0, sizeof(vi));
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vbind;
    vi.vertexAttributeDescriptionCount = 3;
    vi.pVertexAttributeDescriptions = attrs;

    memset(&ia, 0, sizeof(ia));
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    memset(&vp, 0, sizeof(vp));
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    memset(&rs, 0, sizeof(rs));
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;

    memset(&ms, 0, sizeof(ms));
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    memset(&ds, 0, sizeof(ds));
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;

    memset(&blend_att, 0, sizeof(blend_att));
    blend_att.blendEnable = VK_TRUE;
    blend_att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend_att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend_att.colorBlendOp = VK_BLEND_OP_ADD;
    blend_att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend_att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend_att.alphaBlendOp = VK_BLEND_OP_ADD;
    blend_att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    memset(&cb, 0, sizeof(cb));
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &blend_att;

    dyn_states[0] = VK_DYNAMIC_STATE_VIEWPORT;
    dyn_states[1] = VK_DYNAMIC_STATE_SCISSOR;
    memset(&dyn, 0, sizeof(dyn));
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    memset(&gp, 0, sizeof(gp));
    gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp.stageCount = 2;
    gp.pStages = stages;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &dyn;
    gp.layout = vk->pipeline_layout;
    gp.renderPass = vk->render_pass;
    gp.subpass = 0;
    if (vkCreateGraphicsPipelines(vk->device, VK_NULL_HANDLE, 1, &gp, NULL, &vk->pipeline) !=
        VK_SUCCESS) {
        vkDestroyShaderModule(vk->device, vs, NULL);
        vkDestroyShaderModule(vk->device, fs, NULL);
        return -1;
    }

    vkDestroyShaderModule(vk->device, vs, NULL);
    vkDestroyShaderModule(vk->device, fs, NULL);
    return 0;
}

int nx2_overlay_vk_init(nx2_overlay_vk *vk, VkPhysicalDevice physical, VkDevice device,
                        VkQueue queue, uint32_t queue_family, VkRenderPass render_pass,
                        const nx2_overlay *ovl)
{
    VkCommandPoolCreateInfo pool;
    VkDeviceSize vb_size;

    if (!vk || !physical || !device || !queue || !render_pass || !ovl)
        return -1;

    memset(vk, 0, sizeof(*vk));
    vk->physical = physical;
    vk->device = device;
    vk->queue = queue;
    vk->queue_family = queue_family;
    vk->render_pass = render_pass;

    memset(&pool, 0, sizeof(pool));
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = queue_family;
    if (vkCreateCommandPool(device, &pool, NULL, &vk->command_pool) != VK_SUCCESS)
        return -1;

    if (create_font(vk, ovl) != 0)
        return -1;

    vb_size = (VkDeviceSize)sizeof(nx2_ovl_vertex) * NX2_OVL_MAX_VERTS;
    if (create_buffer(vk, vb_size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                      &vk->vertex_buffer, &vk->vertex_memory) != 0)
        return -1;
    if (vkMapMemory(device, vk->vertex_memory, 0, vb_size, 0, &vk->vertex_mapped) != VK_SUCCESS)
        return -1;

    if (create_pipeline(vk) != 0)
        return -1;
    return 0;
}

void nx2_overlay_vk_shutdown(nx2_overlay_vk *vk)
{
    if (!vk || !vk->device)
        return;
    if (vk->pipeline)
        vkDestroyPipeline(vk->device, vk->pipeline, NULL);
    if (vk->pipeline_layout)
        vkDestroyPipelineLayout(vk->device, vk->pipeline_layout, NULL);
    if (vk->descriptor_pool)
        vkDestroyDescriptorPool(vk->device, vk->descriptor_pool, NULL);
    if (vk->set_layout)
        vkDestroyDescriptorSetLayout(vk->device, vk->set_layout, NULL);
    if (vk->font_sampler)
        vkDestroySampler(vk->device, vk->font_sampler, NULL);
    if (vk->font_view)
        vkDestroyImageView(vk->device, vk->font_view, NULL);
    if (vk->font_image)
        vkDestroyImage(vk->device, vk->font_image, NULL);
    if (vk->font_memory)
        vkFreeMemory(vk->device, vk->font_memory, NULL);
    if (vk->vertex_mapped)
        vkUnmapMemory(vk->device, vk->vertex_memory);
    if (vk->vertex_buffer)
        vkDestroyBuffer(vk->device, vk->vertex_buffer, NULL);
    if (vk->vertex_memory)
        vkFreeMemory(vk->device, vk->vertex_memory, NULL);
    if (vk->command_pool)
        vkDestroyCommandPool(vk->device, vk->command_pool, NULL);
    memset(vk, 0, sizeof(*vk));
}

void nx2_overlay_vk_draw(nx2_overlay_vk *vk, nx2_overlay *ovl, VkCommandBuffer cmd,
                         VkExtent2D extent, const nx2_tel_stats *stats,
                         const nx2_overlay_vk_restore *restore)
{
    VkViewport viewport;
    VkRect2D scissor;
    VkDeviceSize offset = 0;
    float screen[2];
    VkDeviceSize bytes;

    if (!vk || !ovl || !cmd || extent.width == 0 || extent.height == 0)
        return;

    nx2_overlay_format(ovl, stats);
    nx2_overlay_tessellate(ovl, extent.width, extent.height);

    if (ovl->vert_count > 0 && vk->vertex_mapped) {
        bytes = (VkDeviceSize)ovl->vert_count * sizeof(nx2_ovl_vertex);
        memcpy(vk->vertex_mapped, ovl->verts, (size_t)bytes);

        memset(&viewport, 0, sizeof(viewport));
        viewport.width = (float)extent.width;
        viewport.height = (float)extent.height;
        viewport.maxDepth = 1.0f;
        scissor.offset.x = 0;
        scissor.offset.y = 0;
        scissor.extent = extent;
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);

        screen[0] = (float)extent.width;
        screen[1] = (float)extent.height;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->pipeline);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk->pipeline_layout, 0, 1,
                                &vk->descriptor_set, 0, NULL);
        vkCmdPushConstants(cmd, vk->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                           sizeof(screen), screen);
        vkCmdBindVertexBuffers(cmd, 0, 1, &vk->vertex_buffer, &offset);
        vkCmdDraw(cmd, ovl->vert_count, 1, 0, 0);
    }

    if (restore) {
        if (restore->restore_viewport) {
            vkCmdSetViewport(cmd, 0, 1, &restore->viewport);
            vkCmdSetScissor(cmd, 0, 1, &restore->scissor);
        }
        if (restore->pipeline) {
            vkCmdBindPipeline(cmd,
                              restore->bind_point ? restore->bind_point
                                                  : VK_PIPELINE_BIND_POINT_GRAPHICS,
                              restore->pipeline);
        }
        (void)restore->pipeline_layout;
    }
}
