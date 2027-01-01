// Native-resolution cockpit, after MSAA resolve, spatial/temporal upscale and tone mapping.
// The pilot and the frame have the same moving origin. No world depth, motion or history.
#include "engine_present_vk_internal.h"
#include "vk_gpu_profile.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdio>

void mc2::cockpit::queueFrame(Frame frame) {
    mc2vk::getOrCreateEnginePresentVk().setCockpit(std::move(frame));
}

namespace mc2vk {

void EnginePresentVk::setCockpit(mc2::cockpit::Frame frame) {
    if (impl_) impl_->pendingCockpit = std::move(frame);
}

namespace {
using Present = EnginePresentVk::Impl;
using mc2::cockpit::Model;
using mc2::cockpit::Vertex;
constexpr auto stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
struct Push {
    float lens[4], toSun[4], sun[4], sky[4], base[4], emission[4];
};
static_assert(sizeof(Push) == 96);

// One cockpit picture with its full mip chain: without it the bolts, grilles and stencils shimmer.
struct Paint {
    OwnedImage image;
    OwnedImageView view;
    uint32_t w = 1, h = 1, mips = 1;
};

struct Geometry {
    std::shared_ptr<const Model> model;
    OwnedBuffer vertices, indices;
    std::vector<Paint> images;
    OwnedDescriptorPool pool;
    std::vector<VkDescriptorSet> sets;
};
} // namespace

struct CockpitPass {
    VkImageResource depth;
    OwnedRenderPass pass;
    OwnedFramebuffer fb;
    OwnedSampler sampler;
    OwnedDescriptorSetLayout bindings;
    OwnedPipelineLayout layout;
    OwnedPipeline opaque, glass;

    // The slot's tail fence has retired before reuse. Only one copy of the current model
    // is needed, even with multiple frames in flight or when jumping between seats.
    std::shared_ptr<Geometry> inFlight[kMaxFramesInFlight];
    std::vector<OwnedBuffer> staging[kMaxFramesInFlight];
    std::shared_ptr<Geometry> active;
    bool ready = false;

    ~CockpitPass() {
        fb.reset();
        vkImageResourceDestroy(&depth, depth.device);
    }
    bool init(Present& s);
    bool pipelines(VkDevice dev);
    bool upload(Present& s, Geometry& geo);
    void draw(Present& s);
};

bool CockpitPass::init(Present& s) {
    const VkDevice dev = s.dev;
    if (!vkImageResourceCreate(&depth, dev, s.phys, s.imgW, s.imgH, VK_FORMAT_D16_UNORM,
                               VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, "cockpit.depth")) return false;
    VkAttachmentDescription a[2]{};
    for (auto& item : a) {
        item.samples = VK_SAMPLE_COUNT_1_BIT;
        item.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        item.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    }
    a[0].format = VK_FORMAT_R8G8B8A8_UNORM;
    a[0].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a[0].initialLayout = a[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    a[1].format = depth.format;
    a[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    a[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkAttachmentReference colorRef{0, a[0].finalLayout}, depthRef{1, a[1].finalLayout};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &colorRef;
    sub.pDepthStencilAttachment = &depthRef;
    VkSubpassDependency deps[2];
    fillLoadPassDeps(deps);
    constexpr auto tests = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcStageMask |= tests;
    deps[0].dstStageMask |= tests;
    deps[0].srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 2; rp.pAttachments = a;
    rp.subpassCount = 1; rp.pSubpasses = &sub;
    rp.dependencyCount = 2; rp.pDependencies = deps;
    if (!create(pass, dev, [&](auto* h) { return vkCreateRenderPass(dev, &rp, nullptr, h); })) return false;

    const VkImageView views[]{s.hdr ? s.uiLayer.view.get() : s.sharedImg.view.get(), depth.view.get()};
    VkFramebufferCreateInfo f{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    f.renderPass = pass.get(); f.attachmentCount = 2; f.pAttachments = views;
    f.width = s.imgW; f.height = s.imgH; f.layers = 1;
    if (!create(fb, dev, [&](auto* h) { return vkCreateFramebuffer(dev, &f, nullptr, h); })) return false;

    VkSamplerCreateInfo sm{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sm.magFilter = sm.minFilter = VK_FILTER_LINEAR;
    sm.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sm.maxLod = VK_LOD_CLAMP_NONE;
    if (s.ctx->featureEnabled("samplerAnisotropy")) {   // the panels are seen at a flat angle
        sm.anisotropyEnable = VK_TRUE;
        sm.maxAnisotropy = 8.0f;
    }
    if (!create(sampler, dev, [&](auto* h) { return vkCreateSampler(dev, &sm, nullptr, h); })) return false;
    VkDescriptorSetLayoutBinding slots[2]{};
    for (uint32_t i = 0; i < 2; ++i)
        slots[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dsl.bindingCount = 2; dsl.pBindings = slots;
    if (!create(bindings, dev, [&](auto* h) { return vkCreateDescriptorSetLayout(dev, &dsl, nullptr, h); })) return false;
    const auto set = bindings.get();
    VkPushConstantRange pc{stages, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1; pl.pSetLayouts = &set;
    pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pc;
    return create(layout, dev, [&](auto* h) { return vkCreatePipelineLayout(dev, &pl, nullptr, h); }) && pipelines(dev);
}

bool CockpitPass::pipelines(VkDevice dev) {
    const auto path = vk_island_util::spvDir() + "cockpit.";
    OwnedShaderModule vs(dev, vk_island_util::loadSpv(dev, path + "vert.spv", nullptr));
    OwnedShaderModule fs(dev, vk_island_util::loadSpv(dev, path + "frag.spv", nullptr));
    if (!vs || !fs) return false;
    VkPipelineShaderStageCreateInfo shaders[] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs.get(), "main"},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs.get(), "main"}};
    VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription attrs[] = {
        {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, pos)},
        {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, nrm)},
        {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)}};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1; vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = 3; vi.pVertexAttributeDescriptions = attrs;
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkViewport viewport{0, 0, float(depth.w), float(depth.h), 0, 1};
    VkRect2D rect{{0, 0}, {depth.w, depth.h}};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1; vp.pViewports = &viewport; vp.scissorCount = 1; vp.pScissors = &rect;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1; rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_BACK_BIT;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE; // +X left, +Y up into bottom-up image
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = 0xf;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1; cb.pAttachments = &blend;
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.stageCount = 2; gp.pStages = shaders;
    gp.pVertexInputState = &vi; gp.pInputAssemblyState = &ia; gp.pViewportState = &vp;
    gp.pRasterizationState = &rs; gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds;
    gp.pColorBlendState = &cb; gp.layout = layout.get(); gp.renderPass = pass.get();
    auto make = [&](auto* h) { return infra::graphics(dev, VK_NULL_HANDLE, 1, &gp, nullptr, h); };
    if (!create(opaque, dev, make)) return false;
    ds.depthWriteEnable = VK_FALSE;
    rs.cullMode = VK_CULL_MODE_NONE;
    blend.blendEnable = VK_TRUE;
    return create(glass, dev, make);
}

bool CockpitPass::upload(Present& s, Geometry& geo) {
    const auto& m = *geo.model;
    const auto dev = s.dev;
    const auto alloc = s.ctx->allocator();
    if (m.images.size() > 256 || m.materials.empty() || m.materials.size() > 512 || m.draws.empty()) return false;
    if (!geo.vertices.createFilled(alloc, dev, m.vertices.data(), m.vertices.size() * sizeof(Vertex),
                                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, "cockpit.vertices") ||
        !geo.indices.createFilled(alloc, dev, m.indices.data(), m.indices.size() * sizeof(uint32_t),
                                  VK_BUFFER_USAGE_INDEX_BUFFER_BIT, "cockpit.indices")) return false;

    // A white texel handles untextured materials and constant emission. Allocate everything
    // before recording any commands so a failed optional asset can be discarded immediately.
    const uint32_t white = 0xffffffffu;
    geo.images.resize(m.images.size() + 1);
    auto& copies = staging[s.slot()];
    copies.resize(geo.images.size());
    for (size_t i = 0; i < geo.images.size(); ++i) {
        const auto* im = i < m.images.size() ? &m.images[i] : nullptr;
        if (im && (im->w <= 0 || im->h <= 0 || im->rgba.size() != size_t(im->w) * im->h * 4)) return false;
        auto& paint = geo.images[i];
        if (im) { paint.w = uint32_t(im->w); paint.h = uint32_t(im->h); }
        paint.mips = std::bit_width(std::max(paint.w, paint.h));
        if (!paint.image.createSampled2D(alloc, dev, VK_FORMAT_R8G8B8A8_SRGB, paint.w, paint.h, paint.mips,
                                         VK_IMAGE_USAGE_TRANSFER_SRC_BIT, "cockpit.paint")) return false;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = paint.image.get(); view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = VK_FORMAT_R8G8B8A8_SRGB;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, paint.mips, 0, 1};
        if (!create(paint.view, dev, [&](auto* h) { return vkCreateImageView(dev, &view, nullptr, h); }) ||
            !copies[i].createFilled(alloc, dev, im ? static_cast<const void*>(im->rgba.data()) : &white,
                                    im ? im->rgba.size() : sizeof(white), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "cockpit.upload"))
            return false;
    }
    const auto count = static_cast<uint32_t>(m.materials.size());
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * count};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = count; pool.poolSizeCount = 1; pool.pPoolSizes = &size;
    if (!create(geo.pool, dev, [&](auto* h) { return vkCreateDescriptorPool(dev, &pool, nullptr, h); })) return false;
    const auto setLayout = bindings.get();
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = geo.pool.get(); ai.descriptorSetCount = 1; ai.pSetLayouts = &setLayout;
    geo.sets.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (MC2_VK_ALLOC_SETS(dev, &ai, &geo.sets[i]) != VK_SUCCESS) return false;
        const auto& mat = m.materials[i];
        const int image[] = {mat.baseImage, mat.emissiveImage};
        VkDescriptorImageInfo info[2]{};
        VkWriteDescriptorSet writes[2]{};
        for (uint32_t j = 0; j < 2; ++j) {
            const auto& tex = image[j] < 0 ? geo.images.back() : geo.images[image[j]];
            info[j] = {sampler.get(), tex.view.get(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[j] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, geo.sets[i], j, 0, 1,
                         VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &info[j]};
        }
        vkUpdateDescriptorSets(dev, 2, writes, 0, nullptr);
    }
    const auto cb = s.curCbuf();
    for (size_t i = 0; i < geo.images.size(); ++i) {
        const auto& image = geo.images[i];
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image.image.get();
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, image.mips, 0, 1};
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                             0, nullptr, 0, nullptr, 1, &b);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {image.w, image.h, 1};
        vkCmdCopyBufferToImage(cb, copies[i].get(), b.image, b.newLayout, 1, &region);
        // Each level is the linear-light mean of the one above (the format is sRGB); a finished level goes to the shader.
        const auto turn = [&](uint32_t level, VkImageLayout from, VkImageLayout to, VkAccessFlags src, VkAccessFlags dst,
                              VkPipelineStageFlags stage) {
            b.subresourceRange.baseMipLevel = level; b.subresourceRange.levelCount = 1;
            b.oldLayout = from; b.newLayout = to; b.srcAccessMask = src; b.dstAccessMask = dst;
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, stage, 0, 0, nullptr, 0, nullptr, 1, &b);
        };
        constexpr auto DST = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, SRC = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        constexpr auto READ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const auto side = [](uint32_t v, uint32_t level) { return int32_t(std::max(1u, v >> level)); };
        for (uint32_t l = 1; l < image.mips; ++l) {
            turn(l - 1, DST, SRC, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkImageBlit blit{};
            blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l - 1, 0, 1};
            blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
            blit.srcOffsets[1] = {side(image.w, l - 1), side(image.h, l - 1), 1};
            blit.dstOffsets[1] = {side(image.w, l), side(image.h, l), 1};
            vkCmdBlitImage(cb, b.image, SRC, b.image, DST, 1, &blit, VK_FILTER_LINEAR);
            turn(l - 1, SRC, READ, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
        }
        turn(image.mips - 1, DST, READ, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    }
    return true;
}

void CockpitPass::draw(Present& s) {
    const auto& frame = s.pendingCockpit;
    auto& used = inFlight[s.slot()];
    used.reset();
    staging[s.slot()].clear();
    if (!frame.model) {
        active.reset();
        return;
    }
    if (!active || active->model != frame.model) {
        active = std::make_shared<Geometry>();
        active->model = frame.model;
        if (!upload(s, *active)) {
            std::fprintf(stderr, "[COCKPIT] interior upload failed\n");
            active->sets.clear(); // remember failure until the seat changes
        }
    }
    if (active->sets.empty()) return;
    used = active;
    const auto cb = s.curCbuf();
    VkClearValue clear[2]{};
    clear[1].depthStencil.depth = 1.0f;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass.get(); begin.framebuffer = fb.get();
    begin.renderArea.extent = {s.imgW, s.imgH};
    begin.clearValueCount = 2; begin.pClearValues = clear;
    vkCmdBeginRenderPass(cb, &begin, VK_SUBPASS_CONTENTS_INLINE);
    const VkDeviceSize offset = 0;
    const auto vb = used->vertices.get();
    vkCmdBindVertexBuffers(cb, 0, 1, &vb, &offset);
    vkCmdBindIndexBuffer(cb, used->indices.get(), 0, VK_INDEX_TYPE_UINT32);
    Push pc{{frame.focal, frame.focal * float(s.imgW) / float(s.imgH), 0.03f, 32.0f}};
    std::copy_n(frame.toSun, 3, pc.toSun);
    std::copy_n(frame.sun, 3, pc.sun);
    std::copy_n(frame.sky, 3, pc.sky);
    const Model& m = *frame.model;
    for (size_t i = 0; i < m.draws.size(); ++i) {
        if (i == 0 || i == m.firstGlassDraw)
            infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, i < m.firstGlassDraw ? opaque.get() : glass.get());
        const auto& draw = m.draws[i];
        const auto& mat = m.materials[draw.material];
        std::copy_n(mat.baseColor, 4, pc.base);
        std::copy_n(mat.emissive, 3, pc.emission);
        pc.emission[3] = mat.glass ? 1.0f : 0.0f;
        vkCmdPushConstants(cb, layout.get(), stages, 0, sizeof(pc), &pc);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, layout.get(), 0, 1,
                                &used->sets[draw.material], 0, nullptr);
        vkCmdDrawIndexed(cb, draw.indexCount, 1, draw.firstIndex, 0, 0);
    }
    vkCmdEndRenderPass(cb);
}

void recordCockpit(Present& s) {
    if (!s.cockpit) {
        s.cockpit = std::make_shared<CockpitPass>();
        s.cockpit->ready = s.cockpit->init(s);
        if (!s.cockpit->ready) std::fprintf(stderr, "[COCKPIT] pass unavailable\n");
    }
    if (!s.cockpit->ready) return;
    MC2_VK_GPU_SCOPE(gpuScope, s.curCbuf(), "VKIsl.Present.Cockpit");
    s.cockpit->draw(s);
    // Release the private attachment once all slots have retired on leaving the cockpit.
    if (!s.pendingCockpit.model && std::none_of(std::begin(s.cockpit->inFlight), std::end(s.cockpit->inFlight),
                                                [](const auto& item) { return bool(item); }))
        s.cockpit.reset();
}

} // namespace mc2vk
