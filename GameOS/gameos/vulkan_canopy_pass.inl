// Included after the prop pipeline builders. Set 3 is private to these
// pipelines. The ordinary set layouts, push range and warm-up stay intact.
struct CanopyPass {
    static constexpr uint32_t frames = mc2vk::kMaxFramesInFlight;
    struct Slot {
        uint32_t first, base, mode, split;
        int32_t off, on;
        float scaleX, scaleY;
        uint32_t object, triangles;
        float jitter[2];
    };
    static_assert(sizeof(Slot)==48 && offsetof(Slot,object)==32);
    struct Geometry {
        mc2::canopy::Fit fit{};
        bool leaves{};
        bool solidBlade{}, needles{};
        uint32_t base{}, first{}, count{};
        struct Wood { uint32_t first, count; } coarse[mc2::canopy::woodSteps]{};   // TreeCanopy.h woodStep
    };
    std::vector<Geometry> types;
    mc2vk::OwnedBuffer stream;
    mc2vk::ResidentTextureRef scans;
    std::shared_ptr<const mc2::canopy::Chain> atlasChain;   // kept to reacquire a dropped atlas upload
    unsigned atlasWaited=0, atlasRetryAt=1800;
    mc2vk::OwnedSampler sampler;
    struct Frame {
        mc2vk::OwnedBuffer slots;
        mc2vk::OwnedImageView sceneDepth;   // the depth aspect of the shared scene depth, made anew each frame: a resize replaces the image
        VkDescriptorSet set{};
    } frame[frames];
    VkImageResource ids, depth, perTree;   // one set for all frames in flight: the queue works on one frame after the other
    ~CanopyPass() { vkImageResourceDestroy(&ids,VK_NULL_HANDLE); vkImageResourceDestroy(&depth,VK_NULL_HANDLE); vkImageResourceDestroy(&perTree,VK_NULL_HANDLE); }   // keeps the live-image count right at exit
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    mc2vk::OwnedPipelineLayout layout;
    mc2vk::OwnedPipeline solid[2], masked[2], seed, resolve, edge, tree;
    // Two looks per pixel keep the crowns calmer when the camera moves. Lean devices and settings, and cards that cannot do it, take one.
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
    static VkSampleCountFlagBits samplesFor(VkPhysicalDevice phys,VkFormat depthFormat) {
        if (mc2::options::leanGround()) return VK_SAMPLE_COUNT_1_BIT;
        VkPhysicalDeviceDepthStencilResolveProperties resolves{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
        VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&resolves};
        vkGetPhysicalDeviceProperties2(phys,&props);
        auto two=[&](VkFormat f,VkImageUsageFlags usage) {
            VkImageFormatProperties p{};
            return vkGetPhysicalDeviceImageFormatProperties(phys,f,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0,&p)==VK_SUCCESS &&
                (p.sampleCounts&VK_SAMPLE_COUNT_2_BIT);
        };
        return props.properties.limits.standardSampleLocations && (resolves.supportedDepthResolveModes&VK_RESOLVE_MODE_MIN_BIT) &&
            two(format,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT) &&
            two(depthFormat,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ? VK_SAMPLE_COUNT_2_BIT : VK_SAMPLE_COUNT_1_BIT;
    }
    bool pictures(ColorPropIsland* s) {
        const VkImageUsageFlags color=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        samples=samplesFor(s->phys,s->t1_depthFmt);
        if (!vkImageResourceCreate(&perTree,s->device,s->phys,treeLine,treeLine,treeFormat,color,"canopy.trees")) return false;
        if (samples!=VK_SAMPLE_COUNT_1_BIT) {
            if (vkImageResourceCreate(&ids,s->device,s->phys,s->w,s->h,format,color,"canopy.ids",samples) &&
                vkImageResourceCreate(&depth,s->device,s->phys,s->w,s->h,s->t1_depthFmt,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,"canopy.depth",samples)) return true;
            vkImageResourceDestroy(&ids,s->device);   // no room on the card: one look per pixel still draws the trees
            vkImageResourceDestroy(&depth,s->device);
            samples=VK_SAMPLE_COUNT_1_BIT;
        }
        return vkImageResourceCreate(&ids,s->device,s->phys,s->w,s->h,format,color,"canopy.ids");
    }
    // Far solid leaves are drawn by a compute shader where the card has 64-bit atomics (canopy_leaf.comp).
    static constexpr uint32_t largeCap = 1u<<18;
    bool leafCompute{};
    mc2vk::OwnedBuffer winners, large, largeLeaf;
    mc2vk::OwnedDescriptorSetLayout leafDsl;
    mc2vk::OwnedPipelineLayout leafLayout;
    mc2vk::OwnedPipeline leafDraw, largeDraw, merge[2];
    VkDescriptorSet leafSet{};
    static constexpr VkFormat format = VK_FORMAT_R32_UINT;
    static constexpr VkFormat treeFormat = VK_FORMAT_R32G32_SFLOAT;   // canopy_tree.frag: what all leaves of a tree share
    static constexpr uint32_t treeLine = 128;
    static_assert(treeLine*treeLine==mc2::canopy::maxRows);
    static constexpr VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    static constexpr unsigned bindingCount = 9;

    bool descriptors(ColorPropIsland* s) {
        VkDescriptorSetLayoutBinding bindings[bindingCount]{};
        for (unsigned i=0; i<bindingCount; ++i) {
            const auto kind = i<5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER :
                i==5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            bindings[i] = {i,kind,1,i<3 ? stages|VK_SHADER_STAGE_COMPUTE_BIT : i<4 ? stages : VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        }
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount=bindingCount; ci.pBindings=bindings;
        auto dev=s->device;
        if (!mc2vk::create(dsl,dev,[&](auto* out){return vkCreateDescriptorSetLayout(dev,&ci,nullptr,out);})) return false;
        const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,5*frames+3},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,frames},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,3*frames}};
        VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pc.maxSets=frames+1; pc.poolSizeCount=3; pc.pPoolSizes=sizes;
        if (!mc2vk::create(pool,dev,[&](auto* out){return vkCreateDescriptorPool(dev,&pc,nullptr,out);})) return false;
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(s->phys,&props);
        leafCompute=mc2vk::getOrCreateEngineVulkanContext().leafAtomicsEnabled() && props.limits.maxBoundDescriptorSets>=5 &&
            props.limits.maxPerStageDescriptorStorageBuffers>=18 && props.limits.maxDescriptorSetStorageBuffers>=22 &&
            props.limits.maxStorageBufferRange>=16ull*s->w*s->h;
        VkDescriptorSetLayoutBinding leaf[3]{};
        for (unsigned i=0;i<3;++i) leaf[i]={i,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,stages|VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        ci.bindingCount=3; ci.pBindings=leaf;
        if (leafCompute && !mc2vk::create(leafDsl,dev,[&](auto* out){return vkCreateDescriptorSetLayout(dev,&ci,nullptr,out);})) return false;
        const VkDescriptorSetLayout layouts[]={s->dsl.get(),s->groundLighting.layout(),s->sunSets[0].setLayout(),dsl.get(),leafDsl.get()};
        const VkPushConstantRange push{stages,0,sizeof(PropPacketPush)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount=leafCompute ? 5 : 4; pl.pSetLayouts=layouts; pl.pushConstantRangeCount=1; pl.pPushConstantRanges=&push;
        if (!mc2vk::create(layout,dev,[&](auto* out){return vkCreatePipelineLayout(dev,&pl,nullptr,out);})) return false;
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool=pool.get(); alloc.descriptorSetCount=1; alloc.pSetLayouts=&layouts[3];
        for (auto& f : frame) {
            if (MC2_VK_ALLOC_SETS(dev,&alloc,&f.set)!=VK_SUCCESS ||
                !make_buffer(s,f.slots,sizeof(Slot)*mc2::canopy::maxRows,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,true,"canopy.slots")) return false;
        }
        if (!pictures(s)) return false;   // first: it decides how many looks a pixel gets, and the winners' size depends on that
        if (leafCompute && !leafBuffers(s,pl,alloc)) noCompute("memory");
        return true;
    }

    // Compute only saves time: without it the same leaves go through the ordinary pipeline.
    void noCompute(const char* why) {
        std::fprintf(stderr,"[CANOPY_PASS v1] WARN no compute drawing of leaves (%s): ordinary pipeline\n",why);
        leafCompute=false;
        winners.reset(); large.reset(); largeLeaf.reset();
    }

    bool leafBuffers(ColorPropIsland* s,VkPipelineLayoutCreateInfo pl,VkDescriptorSetAllocateInfo alloc) {
        const auto dev=s->device;
        const VkPushConstantRange own{VK_SHADER_STAGE_COMPUTE_BIT,0,16};
        pl.pPushConstantRanges=&own;
        const VkDescriptorSetLayout one=leafDsl.get();
        alloc.pSetLayouts=&one;
        constexpr VkBufferUsageFlags use=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if (!mc2vk::create(leafLayout,dev,[&](auto* out){return vkCreatePipelineLayout(dev,&pl,nullptr,out);}) ||
            MC2_VK_ALLOC_SETS(dev,&alloc,&leafSet)!=VK_SUCCESS ||
            // Aligned: 64-bit atomics need an address divisible by 8, and storage buffers may be placed at any multiple of 4. At an odd one
            // the card swaps depth and number without a word.
            !winners.createDeviceLocal(s->allocator,dev,8ull*samples*s->w*s->h,use,"canopy.winners",-1,-1,256) ||
            !large.createDeviceLocal(s->allocator,dev,16,use|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,"canopy.large") ||
            !largeLeaf.createDeviceLocal(s->allocator,dev,8ull*largeCap,use,"canopy.largeLeaf")) return false;
        const VkDescriptorBufferInfo info[]={{winners.get(),0,VK_WHOLE_SIZE},{large.get(),0,VK_WHOLE_SIZE},{largeLeaf.get(),0,VK_WHOLE_SIZE}};
        VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        wr.dstSet=leafSet; wr.descriptorCount=3; wr.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; wr.pBufferInfo=info;
        vkUpdateDescriptorSets(dev,1,&wr,0,nullptr);
        return true;
    }

    bool pipelines(ColorPropIsland* s) {
        const bool several=samples!=VK_SAMPLE_COUNT_1_BIT;
        auto load=[&](const char* name){return mc2vk::OwnedShaderModule(s->device,load_spv(s->device,spv_dir()+name));};
        auto vs=load("canopy_id.vert.spv"), fs=load("canopy_id.frag.spv");
        auto screen=load("canopy_resolve.vert.spv"), fill=load("canopy_seed.frag.spv"), each=load("canopy_tree.frag.spv"), shade=load(several ? "canopy_resolve.frag.spv" : "canopy_resolve_one.frag.spv");
        if (!vs || !fs || !screen || !fill || !each || !shade) return false;
        auto bake=[&](mc2vk::OwnedPipeline& pipe, bool color, bool cut, bool twoSided, bool first=false, bool rim=false, VkShaderModule vert={}, VkShaderModule frag={}, uint32_t look=0) {
            PropPipelineRecipe recipe{};
            recipe.layout=layout.get(); recipe.depthFmt=s->t1_depthFmt;
            recipe.texSlots=s->propTexSlots; recipe.haveId=s->t1_haveId;
            std::memcpy(recipe.fmts,s->t1_fmts,sizeof recipe.fmts);
            recipe.vert=color || first ? screen.get() : vs.get();
            recipe.frag=color ? shade.get() : first ? fill.get() : fs.get();
            if (frag) { recipe.vert=vert; recipe.frag=frag; }
            PropPipelineBuild b;
            prop_fill_pipeline(b,recipe,twoSided ? PropVariant::DepthDbl : PropVariant::Depth);
            b.vin.vertexBindingDescriptionCount=b.vin.vertexAttributeDescriptionCount=0;
            b.stages[0].pSpecializationInfo=nullptr;
            if (color) {
                // With several looks the leaf numbers have a depth of their own, so the mark for the waiting ground (MC2_GROUND_LAST) is
                // made here: the shader discards every pixel that is not full of leaves. With one look the numbers pass marks.
                if (!several) b.ds.stencilTestEnable=VK_FALSE;
                b.ds.front.passOp=b.ds.back.passOp=b.ds.front.depthFailOp=b.ds.back.depthFailOp=VK_STENCIL_OP_REPLACE;
                b.ds.depthTestEnable=b.ds.depthWriteEnable=VK_FALSE;
                b.cba[0].colorWriteMask=b.cba[1].colorWriteMask=15;
                b.cba[2].colorWriteMask=s->t1_haveId ? 1 : 0;
                if (rim) {   // the pixels leaves cover in part: their share over the finished ground and sky, nothing else
                    b.ds.stencilTestEnable=VK_FALSE;
                    b.cba[0].blendEnable=VK_TRUE;
                    b.cba[0].srcColorBlendFactor=VK_BLEND_FACTOR_SRC_ALPHA; b.cba[0].dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                    b.cba[0].srcAlphaBlendFactor=VK_BLEND_FACTOR_ZERO; b.cba[0].dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
                    b.cba[1].colorWriteMask=b.cba[2].colorWriteMask=0;
                    b.entries[5].constantID=30; b.specData[5]=1;   // canopy_resolve.frag: rim
                }
            } else {
                b.rendering=mc2vk::dynrender::pipelineInfo(1,&format,recipe.depthFmt);
                if (several) {
                    b.rendering.stencilAttachmentFormat=VK_FORMAT_UNDEFINED;
                    b.ds.stencilTestEnable=VK_FALSE;
                }
                b.ms.rasterizationSamples=samples;
                if (first) b.ds.depthCompareOp=VK_COMPARE_OP_ALWAYS;
                b.cb.attachmentCount=1; b.cba[0].colorWriteMask=first ? 0 : VK_COLOR_COMPONENT_R_BIT;
                b.spec.mapEntryCount=1; b.specData[0]=look ? int(samples) : cut ? 1 : 0;
                if (look) b.ms.pSampleMask=&look;
            }
            if (frag && frag==each.get()) {
                b.rendering=mc2vk::dynrender::pipelineInfo(1,&treeFormat,VK_FORMAT_UNDEFINED);
                b.ds.depthTestEnable=b.ds.depthWriteEnable=b.ds.stencilTestEnable=VK_FALSE;
                b.ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
                b.cba[0].colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT;
            }
            return mc2vk::create(pipe,s->device,[&](VkPipeline* out){
                return mc2vk::infra::graphics(s->device,VK_NULL_HANDLE,1,&b.gp,nullptr,out);
            });
        };
        for (unsigned i=0;i<2;++i)
            if (!bake(solid[i],false,false,i!=0) || !bake(masked[i],false,true,i!=0)) return false;
        const auto compute=[&] {
            auto cs=load("canopy_leaf.comp.spv"), largeVs=load("canopy_large.vert.spv"), largeFs=load("canopy_large.frag.spv"), mergeFs=load("canopy_merge.frag.spv");
            if (!cs || !largeVs || !largeFs || !mergeFs) return false;
            const int looks=int(samples);
            const VkSpecializationMapEntry entry{0,0,sizeof(int)};
            const VkSpecializationInfo spec{1,&entry,sizeof looks,&looks};
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_COMPUTE_BIT,cs.get(),"main",&spec};
            ci.layout=leafLayout.get();
            if (!mc2vk::create(leafDraw,s->device,[&](VkPipeline* out){return mc2vk::infra::compute(s->device,VK_NULL_HANDLE,1,&ci,nullptr,out);}) ||
                !bake(largeDraw,false,false,true,false,false,largeVs.get(),largeFs.get())) return false;
            for (uint32_t i=0;i<uint32_t(looks);++i)
                if (!bake(merge[i],false,false,true,false,false,screen.get(),mergeFs.get(),1u<<i)) return false;
            return true;
        };
        if (leafCompute && !compute()) noCompute("pipelines");
        return bake(tree,false,false,true,false,false,screen.get(),each.get()) && bake(resolve,true,false,true) && (!several || (bake(seed,false,false,true,true) && bake(edge,true,false,true,false,true)));
    }

    bool atlas(ColorPropIsland* s, const mc2::canopy::Chain& chain) {
        RenderCore::KtxImage image;
        image.width=128; image.height=256; image.mipCount=9;
        image.vkFormat=VK_FORMAT_R8G8B8A8_UNORM; image.isCompressed=false; image.blockSizeBytes=0;
        size_t bytes=0;
        for (unsigned mip=0;mip<9;++mip) {
            image.mipByteOffsets.push_back(bytes);
            bytes+=4u*128u*(std::max)(1u,128u>>mip)*(256u>>mip);
        }
        image.pixels.resize(bytes);
        auto file=mc2::platform::OpenDataStream(chain.directory+"/pictures.bin",std::ios::binary);
        if (!file.read(reinterpret_cast<char*>(image.pixels.data()),static_cast<std::streamsize>(bytes)) ||
            file.peek()!=EOF || mc2::content::fastHash(image.pixels)!=chain.pictures) return false;
        uint32_t layers=0;
        AlbedoTarget dest{&scans,&sampler,&layers,nullptr,nullptr,"canopy"};
        return cp_make_albedo_sampler(s,&sampler,9) &&
            cp_upload_albedo_array(s,dest,VK_FORMAT_R8G8B8A8_UNORM,128,256,128,9,std::move(image));
    }

    // Each set is rewritten only after this frame slot retires. The instance
    // buffer can grow independently of geometry and recycle a Vulkan handle.
    bool bind(ColorPropIsland* s,uint32_t par,std::span<const Slot> rows) {
        auto& f=frame[par];
        if (!f.slots.upload(rows.data(),rows.size_bytes(),0)) return false;
        auto* scene=reinterpret_cast<VkImageResource*>(s->t1_depthRes);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image=scene->image.get(); view.viewType=VK_IMAGE_VIEW_TYPE_2D; view.format=scene->format;
        view.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1};
        f.sceneDepth.reset();
        if (!mc2vk::create(f.sceneDepth,s->device,[&](auto* out){return vkCreateImageView(s->device,&view,nullptr,out);})) return false;
        VkDescriptorBufferInfo buffers[]={{f.slots.get(),0,rows.size_bytes()},
            {s->gpu[par].instances.get(),0,rows.size()*sizeof(GpuStaticPropInstance)},
            {stream.get(),0,VK_WHOLE_SIZE},{s->vbo.get(),0,VK_WHOLE_SIZE},{s->ibo.get(),0,VK_WHOLE_SIZE}};
        VkDescriptorImageInfo images[4]={{sampler.get(),scans.view(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {VK_NULL_HANDLE,ids.view.get(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {VK_NULL_HANDLE,f.sceneDepth.get(),VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
            {VK_NULL_HANDLE,perTree.view.get(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet wr[bindingCount]{};
        for (unsigned i=0;i<bindingCount;++i) {
            auto& w=wr[i];
            w.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet=f.set; w.dstBinding=i; w.descriptorCount=1;
            w.descriptorType=i<5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER :
                i==5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            if (i<5) w.pBufferInfo=&buffers[i];
            else w.pImageInfo=&images[i-5];
        }
        vkUpdateDescriptorSets(s->device,bindingCount,wr,0,nullptr);
        return true;
    }
};

static bool canDrawCanopy(ColorPropIsland* s, const Mc2ShadowGeomFeed& feed, bool ignoreSunShadows=false) {
    const auto& options=mc2::options::current();
    // The pass draws only with a sun TLAS, which exists only while ray traced sun shadows are on: without them the
    // ID images, slot buffers and atlas would hold graphics memory for a pass that never runs.
    // Which trees a mission has is decided at its load (canopyTypes below), not by the tree options of the moment: those wait for the next one.
    if (s->imageSource || !s->sunReady ||
        (!ignoreSunShadows && !options.rtSunShadows) || !mc2vk::getOrCreateEngineVulkanContext().canopyEnabled() || s->triFilterPipe ||
        feed.vertexStride!=40 || s->debugViewBuilt || s->w<=0 || s->h<=0) return false;
    const auto types=canopyTypes();
    if (types.size()!=feed.typeCount || std::none_of(types.begin(),types.end(),[](auto& t){return t.canopyLeaves;})) return false;
    auto* depth=reinterpret_cast<VkImageResource*>(s->t1_depthRes);
    if (!depth || !(depth->usage&VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ||
        depth->w!=uint32_t(s->w) || depth->h!=uint32_t(s->h)) return false;
    VkImageFormatProperties ids{};
    if (vkGetPhysicalDeviceImageFormatProperties(s->phys,CanopyPass::format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,0,&ids)!=VK_SUCCESS ||
        !(ids.sampleCounts&VK_SAMPLE_COUNT_1_BIT) || ids.maxExtent.width<depth->w || ids.maxExtent.height<depth->h) return false;
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(s->phys,&props);
    auto& l=props.limits;
    const auto textures=s->propTexSlots+28u; // prop buckets, ground, sun cutouts, scans, IDs, scene depth and the values per tree
    return l.maxBoundDescriptorSets>=4 && l.maxPushConstantsSize>=sizeof(PropPacketPush) &&
        l.maxStorageBufferRange>=feed.vboBytes && l.maxStorageBufferRange>=feed.iboBytes &&
        l.maxStorageBufferRange>=mc2::canopy::maxRows*sizeof(GpuStaticPropInstance) && l.maxImageArrayLayers>=128 &&
        l.maxPerStageDescriptorStorageBuffers>=15 && l.maxDescriptorSetStorageBuffers>=19 &&
        l.maxPerStageDescriptorSampledImages>=textures && l.maxDescriptorSetSampledImages>=textures &&
        l.maxPerStageDescriptorSamplers>=textures && l.maxDescriptorSetSamplers>=textures &&
        l.maxPerStageResources>=textures+24 && l.maxDrawIndirectCount>0;
}

static std::unique_ptr<CanopyPass> makeCanopy(ColorPropIsland* s,const Mc2ShadowGeomFeed& feed,
                                              const void* vb,const void* ib) try {
    auto pass=std::make_unique<CanopyPass>();
    pass->types.resize(feed.typeCount);
    const auto types=canopyTypes();
    const mc2::canopy::Chain* atlas=nullptr;
    uint32_t largest=0;
    for (const auto& type : types)
        if (type.canopyLeaves)
            largest=(std::max)(largest,type.canopy->fits[type.canopyLevel].count);
    auto words=mc2::canopy::kiteIndices(largest);
    if (words.empty()) return {};
    for (uint32_t i=0;i<feed.typeCount;++i) {
        const auto& type=types[i];
        if (!type.canopyLeaves && !type.canopyWood) continue;
        const auto& chain=*type.canopy;
        if (type.firstPacket>=feed.packetCount || feed.typeFirstPacket[i]!=type.firstPacket ||
            feed.typePacketCount[i]!=1) return {};
        const auto& packet=feed.packets[type.firstPacket];
        if (packet.baseVertex<0 || uint64_t(packet.baseVertex)*40>=feed.vboBytes ||
            uint64_t(packet.firstIndex)+packet.indexCount>feed.iboBytes/4) return {};
        auto& geo=pass->types[i];
        geo.fit=chain.fits[type.canopyLevel];
        geo.leaves=type.canopyLeaves;
        geo.solidBlade=geo.leaves && mc2::canopy::species[chain.kind].solidBudget;
        geo.needles=geo.solidBlade && mc2::canopy::hasNeedles(mc2::canopy::species[chain.kind]);
        geo.base=static_cast<uint32_t>(words.size());
        if (geo.leaves) {
            // One descriptor is shared by all species, even across mod mounts.
            if (atlas && atlas->pictures!=chain.pictures) return {};
            atlas=&chain;
            pass->atlasChain=type.canopy;
            const auto& data=chain.words[type.canopyLevel];
            words.insert(words.end(),data.begin(),data.end());
            geo.first=0;
            geo.count=6*geo.fit.count;
        } else {
            geo.first=geo.base;
            if (!mc2::canopy::appendWood(
                std::span(static_cast<const uint8_t*>(vb),feed.vboBytes).subspan(40ull*packet.baseVertex),
                std::span(static_cast<const uint32_t*>(ib),feed.iboBytes/4).subspan(packet.firstIndex,packet.indexCount),
                words)) return {};
            geo.count=static_cast<uint32_t>(words.size())-geo.first;
        }
        if (words.size()>32u*1024*1024) return {};
    }
    {
        // Far trunks and branches: the same vertices, fewer triangles.
        const auto begun=std::chrono::steady_clock::now();
        std::vector<uint32_t> wood;
        for (uint32_t i=0;i<feed.typeCount;++i) if (pass->types[i].fit.count && !pass->types[i].leaves && pass->types[i].count) wood.push_back(i);
        const auto vertexOf=[&](uint32_t type) {
            return reinterpret_cast<const float*>(static_cast<const uint8_t*>(vb)+40ull*feed.packets[types[type].firstPacket].baseVertex);
        };
        std::vector<size_t> vertexCounts(wood.size());
        std::vector<uint64_t> models(wood.size());
        mc2::jobs::parallel_for(mc2::jobs::Domain::Render,int(wood.size()),1,1000000,[&](int from,int to) {
            for (int j=from;j<to;++j) {
                const auto& geo=pass->types[wood[j]];
                const uint32_t* index=words.data()+geo.first;
                vertexCounts[j]=*std::max_element(index,index+geo.count)+size_t{1};
                models[j]=mc2::content::fastHash({reinterpret_cast<const uint8_t*>(index),4ull*geo.count},
                    mc2::content::fastHash({reinterpret_cast<const uint8_t*>(vertexOf(wood[j])),40*vertexCounts[j]}));
            }
        });
        const uint64_t key=mc2::canopy::woodCacheKey(models);
        const mc2cache::CacheKind woodKind{"wood-",".cwd",8,64ull<<20};
        std::vector<mc2::canopy::WoodLists> made;
        bool cached=false;
        if (!wood.empty())
            if (const auto file=mc2cache::readEntry("cache/canopy",woodKind,key))
                cached=mc2::canopy::woodCacheRead(*file,key,vertexCounts,made);
        std::atomic<bool> complete{true};
        if (!cached) {
        made.assign(wood.size(),{});
        mc2::jobs::parallel_for(mc2::jobs::Domain::Render,int(wood.size()),1,20000000,[&](int from,int to) {
            for (int j=from;j<to;++j) try {
                const auto& geo=pass->types[wood[j]];
                const auto* vertex=vertexOf(wood[j]);
                const uint32_t* index=words.data()+geo.first;
                const size_t vertices=vertexCounts[j];
                size_t count=geo.count;
                for (unsigned k=0;k<mc2::canopy::woodSteps;++k) {
                    auto& out=made[j][k];
                    out.resize(count);
                    out.resize(meshopt_simplify(out.data(),index,count,vertex,vertices,40,0,mc2::canopy::woodError(k+1)-(k ? mc2::canopy::woodError(k) : 0.f),   // on top of the step before
                        meshopt_SimplifyErrorAbsolute|meshopt_SimplifyPrune|meshopt_SimplifySparse,nullptr));
                    if (out.empty()) break;
                    index=out.data(); count=out.size();
                }
            } catch (const std::bad_alloc&) {   // no memory: this kind keeps its full wood
                for (auto& out : made[j]) out.clear();
                complete=false;
            }
        });
        // A run that fell back for lack of memory is not worth keeping.
        if (complete && !wood.empty()) mc2cache::writeEntry("cache/canopy",woodKind,key,mc2::canopy::woodCachePack(key,made));
        }
        size_t full=0, coarse[mc2::canopy::woodSteps]{};
        for (size_t j=0;j<wood.size();++j) {
            auto& geo=pass->types[wood[j]];
            full+=geo.count/3;
            CanopyPass::Geometry::Wood last{geo.first,geo.count};
            for (unsigned k=0;k<mc2::canopy::woodSteps;++k) {
                const auto& out=made[j][k];
                // A step that saves less than a fifth, or that no longer fits, uses the one before it.
                if (!out.empty() && out.size()*5<=size_t{last.count}*4 && words.size()+out.size()<=32u*1024*1024) {
                    last={uint32_t(words.size()),uint32_t(out.size())};
                    words.insert(words.end(),out.begin(),out.end());
                }
                geo.coarse[k]=last;
                coarse[k]+=last.count/3;
            }
        }
        std::fprintf(stderr,"[CANOPY_PASS v1] wood kinds=%zu triangles=%zu coarse=%zu %zu %zu %zu %zu words=%zu ms=%.0f\n",wood.size(),full,
            coarse[0],coarse[1],coarse[2],coarse[3],coarse[4],words.size(),std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begun).count());
    }
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(s->phys,&props);
    const VkDeviceSize bytes=words.size()*4;
    if (!atlas || bytes>props.limits.maxStorageBufferRange || !pass->descriptors(s) ||
        !pass->pipelines(s) || !pass->atlas(s,*atlas)) return {};
    mc2vk::OwnedBuffer staging;
    if (!staging.createFilled(s->allocator,s->device,words.data(),bytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,"canopy.stage") ||
        !pass->stream.createDeviceLocal(s->allocator,s->device,bytes,
            VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,"canopy.geometry")) return {};
    auto& ctx=mc2vk::getOrCreateEngineVulkanContext();
    if (!mc2vk::submitOneShot(ctx,[&](VkCommandBuffer cb) {
        VkBufferCopy copy{0,0,bytes};
        vkCmdCopyBuffer(cb,staging.get(),pass->stream.get(),1,&copy);
        mc2vk::sync::cmdMemoryBarrier(ctx,cb,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT|VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_INDEX_READ_BIT|VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    },"canopy_upload")) return {};
    return pass;
} catch (const std::bad_alloc&) {
    return {};
}

struct CanopyDraw {
    PropDrawCmd command;
    VkPipeline pipeline;
    VkBuffer indices;
    bool leaves{}, twoSided{};   // drawn by compute
};
struct CanopyPlan {
    VkPipelineLayout layout{};
    VkPipeline resolve{}, edge{}, tree{};
    VkImage treeImage{};
    VkImageView treeView{};
    uint32_t treeLines{};
    VkDescriptorSet set{};
    VkImage image{};
    VkImageView view{}, depth{};
    VkImage depthImage{}, sceneDepth{};
    VkPipeline seed{};
    uint32_t first{};
    std::vector<CanopyDraw> draws;
    const CanopyPass* leaves{};   // set while compute draws the far leaves
    uint32_t width{}, height{};
    float jitter[2]{};
};

// A queued or dropped upload binds the one-texel placeholder: the leaf atlas would draw opaque blue cards, and a
// material bucket would give wrong albedo. Until every texture the split reads is resident the ordinary trees draw.
static bool canopyTexturesResident(ColorPropIsland* s) {
    auto& textures=mc2vk::getOrCreateEngineVulkanContext().textures();
    auto& pass=*s->canopy;
    if (!textures.ready(pass.scans.get())) {
        // A dropped upload leaves no entry and the placeholder for good: ask again, backing off (the read and hash are costly).
        if (++pass.atlasWaited>=pass.atlasRetryAt && pass.atlasChain && !textures.contains(pass.scans.get())) {
            pass.atlasWaited=0;
            pass.atlasRetryAt*=2;
            pass.scans={};
            pass.atlas(s,*pass.atlasChain);
        }
        return false;
    }
    pass.atlasWaited=0;
    for (uint32_t b=0; s->materialReady && b<s->albedoOffBuckets; ++b)
        if (s->albedoTexture[b] && !textures.ready(s->albedoTexture[b].get())) return false;
    for (uint32_t b=0; s->materialReadyOn && b<s->albedoOnBuckets; ++b)
        if (s->albedoOnTexture[b] && !textures.ready(s->albedoOnTexture[b].get())) return false;
    return true;
}

// Build the complete alternate command list before touching ordinary metadata.
// A change in camera alone can change the split even for a frozen population.
static bool splitCanopy(ColorPropIsland* s, uint32_t par, const float* clip, uint32_t count,
                        std::span<const PropInstanceRun> runs, CanopyPlan& plan,
                        std::vector<PropInstanceRun>& ordinary, std::vector<PropRunRow>& extra) try {
    using namespace mc2::canopy;
    auto& pass=*s->canopy;
    const auto& snapshot=s->gpu[par].instanceSnapshot;
    static uint32_t peak=0;   // how near the busiest view comes to the row limit, one line per 1000 rows
    if (count>=peak+1000) { peak=count; std::fprintf(stderr,"[CANOPY_PASS v1] rows=%u of %u\n",count,mc2::canopy::maxRows); }
    if (!clip || !count || !room(count,0,1) || snapshot.size()!=count*sizeof(GpuStaticPropInstance)) return false;
    if (!canopyTexturesResident(s)) return false;
    std::vector<CanopyPass::Slot> rows(count);
    float jitter[2];
    RenderCore::temporal::sceneJitterPixels(g_mc2RenderFrame,jitter);
    uint64_t commands=0;
    for (auto [tid,first,n] : runs) {
        if (!n || tid>=s->typeRuns.size() || tid>=pass.types.size() || first>=count || n>count-first) return false;
        auto& tr=s->typeRuns[tid];
        if (uint64_t(tr.firstPacket)+tr.packetCount>s->packets.size()) return false;
        auto& geo=pass.types[tid];
        if (!geo.fit.count) {
            ordinary.push_back({tid,first,n});
            commands+=tr.packetCount;
            for (uint32_t j=0; j<tr.packetCount; ++j)
                if (mc2_static_prop_packet_alpha_test(tr.firstPacket+j)) ++commands;
            continue;
        }
        const auto pk=tr.firstPacket;
        const auto& packet=s->packets[pk];
        const int off=pk<s->packetLayerOff.size() ? s->packetLayerOff[pk] : -1;
        const int on=pk<s->packetLayerOn.size() ? s->packetLayerOn[pk] : -1;
        if ((off<0 || !s->materialReady) && (on<0 || !s->materialReadyOn)) return false;
        const auto object=RenderWorld::objectIdRawForStaticPropRecipe(GpuStaticPropRegistry::getRecipeIndexForType(tid));
        unsigned last=~0u;
        for (uint32_t i=first;i<first+n;++i) {
            GpuStaticPropInstance inst;
            std::memcpy(&inst,snapshot.data()+i*sizeof(inst),sizeof inst);
            if (inst.typeID!=tid) return false;
            const bool nearView=sourceCard(geo.fit,inst.modelMatrix,clip,float(s->w));
            // A folded blade has no source rectangle, even at macro distance.
            const unsigned mode=inst.fogRGB[3]!=staticRow ? 4 : geo.solidBlade ? (geo.needles && needlesOpen(geo.fit,inst.modelMatrix,clip,float(s->w))?6:5) :
                                geo.leaves ? (nearView?1:2) : (nearView?0:3);
            if (mode==4) {
                if (last==4) ++ordinary.back().count;
                else { ordinary.push_back({tid,i,1}); commands+=2; }
                last=4;
            } else {
                auto& row=rows[i];
                row.first=mode==0 ? packet.firstIndex : geo.first;
                row.base=geo.leaves ? geo.base : packet.baseVertex;
                row.mode=mode;
                row.split=geo.base+10*geo.fit.count;
                row.off=off; row.on=s->materialReadyOn ? on : -1;
                row.scaleX=pk<s->packetUvScaleX.size() ? s->packetUvScaleX[pk] : 1.f;
                row.scaleY=pk<s->packetUvScaleY.size() ? s->packetUvScaleY[pk] : 1.f;
                if (mode==6) row.scaleX=.5f*float(s->w)*std::sqrt(clip[0]*clip[0]+clip[4]*clip[4]+clip[8]*clip[8]);
                row.object=object; row.jitter[0]=jitter[0]; row.jitter[1]=jitter[1];
                row.triangles=(mode==0 ? packet.indexCount : geo.count)/3;
                unsigned key=mode;
                if (const unsigned step=mode==3 ? woodStep(geo.fit,inst.modelMatrix,clip,float(s->w)) : 0u) {
                    row.first=geo.coarse[step-1].first; row.triangles=geo.coarse[step-1].count/3;
                    key+=64*step;
                }
                if (geo.leaves) {
                    const float halved=mode==6 ? 0.f : leavesHalved(geo.fit,inst.modelMatrix,clip,float(s->w));
                    row.scaleY=halved;
                    if (halved>0) {
                        row.scaleX=leafGrowth(halved);
                        row.triangles=2*canopyDrawn(geo.fit.count,halved);
                        key+=8+8*unsigned(halved);   // another number of leaves is another draw
                    }
                }
                if (last==key) {
                    ++plan.draws.back().command.instanceCount;
                    ++extra.back().count;
                } else {
                    ++commands;
                    if (!room(count,commands,row.triangles)) {
                        static bool told=false;
                        if (!std::exchange(told,true)) std::fprintf(stderr,"[CANOPY_PASS v1] WARN too many draws (%llu) for the leaf pass: ordinary drawing\n",static_cast<unsigned long long>(commands));
                        return false;
                    }
                    PropRunRow rr{i,1,{},{}};
                    rr.metadata={tid,1};
                    rr.range[kListCount-1][0]=static_cast<uint32_t>(plan.draws.size());
                    rr.range[kListCount-1][1]=1;
                    extra.push_back(rr);
                    PropDrawCmd cmd{3*row.triangles,1,row.first,geo.leaves ? 0 : int32_t(packet.baseVertex),i};
                    const bool byCompute=pass.leafCompute && (mode==2 || mode==5);
                    // The compaction writes instanceCount of every command: read as a dispatch this is {groups per tree, visible trees, 1}.
                    if (byCompute) { cmd={(row.triangles/2+63)/64,1,1,0,i}; plan.leaves=&pass; }
                    const bool dbl=s->authoredReady && pk<s->packetDoubleSided.size() && s->packetDoubleSided[pk];
                    plan.draws.push_back({cmd,mode==1 || mode==6 ? pass.masked[dbl].get() : pass.solid[dbl].get(),
                        mode==0 ? s->ibo.get() : pass.stream.get(),byCompute,dbl});
                }
                last=key;
            }
        }
    }
    if (plan.draws.empty() || !room(count,commands,1) || !pass.bind(s,par,rows)) return false;
    static uint64_t busiest=0;
    if (commands>=busiest+500) { busiest=commands; std::fprintf(stderr,"[CANOPY_PASS v1] commands=%llu of %llu\n",static_cast<unsigned long long>(commands),static_cast<unsigned long long>(maxCommands)); }
    plan.layout=pass.layout.get(); plan.resolve=pass.resolve.get(); plan.edge=pass.edge.get();
    plan.tree=pass.tree.get(); plan.treeImage=pass.perTree.image.get(); plan.treeView=pass.perTree.view.get();
    plan.treeLines=(count+CanopyPass::treeLine-1)/CanopyPass::treeLine;
    {
        // One line per mission start: trees and leaves the canopy pass draws in its first frame.
        static const ColorPropIsland* logged=nullptr;
        if (logged!=s) {
            logged=s;
            uint32_t trees=0;
            for (auto& d : plan.draws) trees+=d.command.instanceCount;
            std::fprintf(stderr,"[CANOPY_PASS v1] active=1 trees=%u draws=%zu bound=1 looks=%d leaves=%s\n",trees,plan.draws.size(),int(pass.samples),pass.leafCompute ? "compute" : "raster");
        }
    }
    plan.set=pass.frame[par].set; plan.width=uint32_t(s->w); plan.height=uint32_t(s->h); plan.jitter[0]=jitter[0]; plan.jitter[1]=jitter[1];
    plan.image=pass.ids.image.get(); plan.view=pass.ids.view.get();
    plan.depthImage=pass.depth.image.get(); plan.depth=pass.depth.view.get();
    plan.seed=pass.seed.get(); plan.sceneDepth=reinterpret_cast<VkImageResource*>(s->t1_depthRes)->image.get();
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

static void drawCanopy(VkCommandBuffer cb,const CanopyPlan& p,VkBuffer commands,VkImageView depth,
                       VkFormat fmt,VkRect2D area,bool direct,VkDescriptorSet frameSet,uint32_t nDyn,const uint32_t* dyn) {
    using namespace mc2vk::dynrender;
    auto& ctx=mc2vk::engineVulkanContextNoWait();
    if (p.leaves) {
        const auto& t=*p.leaves;
        auto order=[&](VkPipelineStageFlags2 a,VkAccessFlags2 aa,VkPipelineStageFlags2 b,VkAccessFlags2 bb) { mc2vk::sync::cmdMemoryBarrier(ctx,cb,a,aa,b,bb); };
        constexpr auto read=VK_ACCESS_2_SHADER_STORAGE_READ_BIT, write=VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
        constexpr auto compute=VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, indirect=VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
        {
            MC2_VK_GPU_SCOPE(clearScope,cb,"VKIsl.Canopy.Clear");
            order(VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT|indirect|compute,write,VK_PIPELINE_STAGE_2_TRANSFER_BIT|compute|indirect,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT|read|VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
            vkCmdFillBuffer(cb,t.winners.get(),0,VK_WHOLE_SIZE,0);
            const VkDrawIndirectCommand none{0,1,0,0};
            vkCmdUpdateBuffer(cb,t.large.get(),0,sizeof none,&none);
            order(VK_PIPELINE_STAGE_2_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,compute,read|write);
        }
        MC2_VK_GPU_SCOPE(leafScope,cb,"VKIsl.Canopy.Leaf");
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,t.leafLayout.get(),0,1,&frameSet,nDyn,dyn);
        const VkDescriptorSet own[]={p.set,t.leafSet};
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_COMPUTE,t.leafLayout.get(),3,2,own,0,nullptr);
        mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_COMPUTE,t.leafDraw.get());
        for (const auto& draw : p.draws) if (draw.leaves) {
            const uint32_t push[4]={draw.command.firstInstance,direct ? 1u : 0u,p.width|(p.height<<16),draw.twoSided ? 1u : 0u};
            vkCmdPushConstants(cb,t.leafLayout.get(),VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof push,push);
            vkCmdDispatchIndirect(cb,commands,kPropCmdHeader+sizeof(PropDrawCmd)*(p.first+(&draw-p.draws.data())));
        }
        order(compute,write,indirect|VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,read|VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    }
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,p.layout,3,1,&p.set,0,nullptr);
    const VkViewport moved{p.jitter[0],p.jitter[1],float(p.width),float(p.height),0,1};
    {
        MC2_VK_GPU_SCOPE(treeScope,cb,"VKIsl.Canopy.Tree");
        constexpr auto color=VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, read=VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        colorImageBarrier(ctx,cb,p.treeImage,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            read|color,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,color,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        const VkRect2D all{{0,0},{CanopyPass::treeLine,p.treeLines}};
        Pass values{};
        values.area=all; values.colorCount=1;
        values.color[0]=attachment(p.treeView,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_STORE);
        begin(ctx,cb,values);
        const VkViewport lines{0,0,float(all.extent.width),float(all.extent.height),0,1};
        vkCmdSetViewport(cb,0,1,&lines);
        vkCmdSetScissor(cb,0,1,&all);
        mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,p.tree);
        vkCmdDraw(cb,3,1,0,0);
        end(ctx,cb);
        vkCmdSetViewport(cb,0,1,&moved);
        vkCmdSetScissor(cb,0,1,&area);
        colorImageBarrier(ctx,cb,p.treeImage,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            color,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,read,VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
    sceneLoadBarrier(ctx,cb);
    colorImageBarrier(ctx,cb,p.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    const bool several=p.depthImage!=VK_NULL_HANDLE;
    // The scene depth so far goes into every sample of the pass's own depth; the farthest sample goes back at the end, so a pixel
    // that leaves cover only in part keeps what is behind it.
    constexpr auto tests=VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    constexpr auto both=VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    auto move=[&](VkImage image,VkImageLayout from,VkImageLayout to,VkPipelineStageFlags2 s0,VkAccessFlags2 a0,VkPipelineStageFlags2 s1,VkAccessFlags2 a1) {
        VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.srcStageMask=s0; b.srcAccessMask=a0; b.dstStageMask=s1; b.dstAccessMask=a1; b.oldLayout=from; b.newLayout=to;
        b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        b.image=image; b.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT,0,1,0,1};
        VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dep.imageMemoryBarrierCount=1; dep.pImageMemoryBarriers=&b;
        ctx.cmdPipelineBarrier2(cb,dep);
    };
    constexpr auto asDepth=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, asPicture=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    if (several) {
        move(p.sceneDepth,asDepth,asPicture,tests,VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        move(p.depthImage,VK_IMAGE_LAYOUT_UNDEFINED,asDepth,tests,VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,tests,both);
    }
    VkClearValue zero{};
    zero.color.uint32[0]=0;
    Pass pass{};
    pass.area=area; pass.colorCount=1;
    pass.color[0]=attachment(p.view,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_ATTACHMENT_LOAD_OP_CLEAR,VK_ATTACHMENT_STORE_OP_STORE,&zero);
    if (several) {
        pass.hasDepth=true;
        pass.depth=attachment(p.depth,asDepth,VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_STORE);
    } else pass.setDepth(attachment(depth,asDepth,VK_ATTACHMENT_LOAD_OP_LOAD,VK_ATTACHMENT_STORE_OP_STORE),fmt);
    begin(ctx,cb,pass);
    const VkViewport full{0,0,float(p.width),float(p.height),0,1};
    if (several) {
        vkCmdSetViewport(cb,0,1,&full);   // every sample gets the scene depth, also at the border of a jittered picture
        {
            MC2_VK_GPU_SCOPE(seedScope,cb,"VKIsl.Canopy.Seed");
            mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,p.seed);
            vkCmdDraw(cb,3,1,0,0);
        }
        end(ctx,cb);
        // Back to an attachment before the second half, which writes the farthest sample into it.
        move(p.sceneDepth,asPicture,asDepth,VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            tests|VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,both|VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        sceneLoadBarrier(ctx,cb);
        pass.color[0].loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;
        pass.depth.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD; pass.depth.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        pass.depth.resolveMode=VK_RESOLVE_MODE_MIN_BIT;
        pass.depth.resolveImageView=depth; pass.depth.resolveImageLayout=asDepth;
        begin(ctx,cb,pass);
        vkCmdSetViewport(cb,0,1,&moved);
    }
    const PropPacketPush push{0,0,direct ? 1u : 0u};
    vkCmdPushConstants(cb,p.layout,CanopyPass::stages,0,sizeof(push),&push);
    {
        MC2_VK_GPU_SCOPE(numbersScope,cb,"VKIsl.Canopy.Numbers");
        for (const auto& draw : p.draws) if (!draw.leaves) {
            mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,draw.pipeline);
            vkCmdBindIndexBuffer(cb,draw.indices,0,VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexedIndirect(cb,commands,kPropCmdHeader+sizeof(PropDrawCmd)*(p.first+(&draw-p.draws.data())),1,sizeof(PropDrawCmd));
        }
    }
    if (p.leaves) {
        const auto& t=*p.leaves;
        MC2_VK_GPU_SCOPE(mergeScope,cb,"VKIsl.Canopy.Merge");
        vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,p.layout,4,1,&t.leafSet,0,nullptr);
        mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,t.largeDraw.get());
        vkCmdDrawIndirect(cb,t.large.get(),0,1,sizeof(VkDrawIndirectCommand));
        vkCmdSetViewport(cb,0,1,&full);   // the leaves are in place already, no jitter
        for (uint32_t i=0;i<uint32_t(t.samples);++i) {
            const PropPacketPush look{0,p.width,i};
            vkCmdPushConstants(cb,p.layout,CanopyPass::stages,0,sizeof look,&look);
            mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,t.merge[i].get());
            vkCmdDraw(cb,3,1,0,0);
        }
    }
    end(ctx,cb);
    colorImageBarrier(ctx,cb,p.image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}
