// The shadows of the ground plants, collected before they reach the picture: where they overlap the darkest one counts (MIN), and the picture is
// multiplied once. Drawn straight onto it, two overlapping blades would go below the floor that every sun shadow keeps.
#pragma once
#include "vk_dynamic_rendering.h"
#include "vk_island_util.h"
#include "vk_owned.h"
#include "vk_render_infra.h"

namespace mc2vk {
struct GrassShadowMask {
    static constexpr VkFormat kFormats[2]{VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_UNDEFINED};   // the shadow's fragment stage also declares a normal: unused

    OwnedImage image;
    OwnedImageView view;
    OwnedDescriptorSetLayout setLayout;
    OwnedDescriptorPool pool;
    OwnedPipelineLayout layout;
    OwnedPipeline apply;
    VkDescriptorSet set = VK_NULL_HANDLE;

    bool create(VulkanContext& ctx, uint32_t w, uint32_t h, const VkFormat* sceneFormats, VkFormat depthFormat) {
        const VkDevice dev = ctx.device();
        VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ii.imageType = VK_IMAGE_TYPE_2D; ii.format = kFormats[0]; ii.extent = {w, h, 1};
        ii.mipLevels = ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL;
        ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        VmaAllocationCreateInfo ai{}; ai.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        if (!image.create(ctx.allocator(), dev, ii, ai, "grassShadow.mask")) return false;
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = image.get(); vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = kFormats[0]; vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (!mc2vk::create(view, dev, [&](auto* o) { return vkCreateImageView(dev, &vi, nullptr, o); })) return false;

        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; di.bindingCount = 1; di.pBindings = &binding;
        if (!mc2vk::create(setLayout, dev, [&](auto* o) { return vkCreateDescriptorSetLayout(dev, &di, nullptr, o); })) return false;
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; pi.maxSets = pi.poolSizeCount = 1; pi.pPoolSizes = &size;
        if (!mc2vk::create(pool, dev, [&](auto* o) { return vkCreateDescriptorPool(dev, &pi, nullptr, o); })) return false;
        const VkDescriptorSetLayout sl = setLayout.get();
        VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        sa.descriptorPool = pool.get(); sa.descriptorSetCount = 1; sa.pSetLayouts = &sl;
        if (MC2_VK_ALLOC_SETS(dev, &sa, &set) != VK_SUCCESS) return false;
        const VkDescriptorImageInfo info{VK_NULL_HANDLE, view.get(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; write.pImageInfo = &info;
        vkUpdateDescriptorSets(dev, 1, &write, 0, nullptr);
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; li.setLayoutCount = 1; li.pSetLayouts = &sl;
        if (!mc2vk::create(layout, dev, [&](auto* o) { return vkCreatePipelineLayout(dev, &li, nullptr, o); })) return false;

        const auto load = [&](const char* file) { return OwnedShaderModule(dev, vk_island_util::loadSpv(dev, vk_island_util::spvDir() + file, nullptr)); };
        const OwnedShaderModule vert = load("fullscreen_tri.vert.spv"), frag = load("grass_shadow_apply.frag.spv");
        if (!vert || !frag) return false;
        VkPipelineShaderStageCreateInfo stages[2]{{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = vert.get();
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = frag.get();
        stages[0].pName = stages[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO}; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        const VkRect2D scissor{{0, 0}, {w, h}};
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO}; vp.viewportCount = vp.scissorCount = 1; vp.pScissors = &scissor;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO}; rs.polygonMode = VK_POLYGON_MODE_FILL; rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO}; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState blend[2]{};
        blend[0].blendEnable = VK_TRUE;
        blend[0].srcColorBlendFactor = blend[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        blend[0].dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR; blend[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend[0].colorWriteMask = 15;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO}; cb.attachmentCount = 2; cb.pAttachments = blend;
        const VkDynamicState viewport = VK_DYNAMIC_STATE_VIEWPORT;
        VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO}; dyn.dynamicStateCount = 1; dyn.pDynamicStates = &viewport;
        const VkPipelineRenderingCreateInfo rendering = dynrender::pipelineInfo(2, sceneFormats, depthFormat);
        VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO}; gp.pNext = &rendering;
        gp.stageCount = 2; gp.pStages = stages; gp.pVertexInputState = &vin; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
        gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cb; gp.pDynamicState = &dyn;
        gp.layout = layout.get();
        return mc2vk::create(apply, dev, [&](auto* o) { return infra::graphics(dev, VK_NULL_HANDLE, 1, &gp, nullptr, o); });
    }

    // The pass the shadows draw in, against the scene's depth; end() leaves the mask ready for applyTo().
    void begin(VulkanContext& ctx, VkCommandBuffer cb, uint32_t w, uint32_t h, VkImageView depth, VkFormat depthFormat) const {
        dynrender::sceneLoadBarrier(ctx, cb);
        dynrender::colorImageBarrier(ctx, cb, image.get(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                     VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        VkClearValue white{}; for (float& c : white.color.float32) c = 1.0f;
        dynrender::Pass p;
        p.area = {{0, 0}, {w, h}}; p.colorCount = 2;
        p.color[0] = dynrender::attachment(view.get(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, &white);
        p.color[1].sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;   // unused slot
        p.setDepth(dynrender::attachment(depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE), depthFormat);
        dynrender::begin(ctx, cb, p);
    }
    void end(VulkanContext& ctx, VkCommandBuffer cb) const {
        dynrender::end(ctx, cb);
        dynrender::colorImageBarrier(ctx, cb, image.get(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    // Inside the scene pass. Its layout is not the plants': their sets are bound afterwards.
    void applyTo(VkCommandBuffer cb) const {
        infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, apply.get());
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout.get(), 0, 1, &set, 0, nullptr);
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
};
}  // namespace mc2vk
