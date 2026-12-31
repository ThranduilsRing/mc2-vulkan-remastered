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
    };
    std::vector<Geometry> types;
    mc2vk::OwnedBuffer stream;
    mc2vk::ResidentTextureRef scans;
    std::shared_ptr<const mc2::canopy::Chain> atlasChain;   // kept to reacquire a dropped atlas upload
    unsigned atlasWaited=0, atlasRetryAt=1800;
    mc2vk::OwnedSampler sampler;
    struct Frame {
        VkImageResource ids;
        mc2vk::OwnedBuffer slots;
        VkDescriptorSet set{};
    } frame[frames];
    ~CanopyPass() { for (auto& f : frame) vkImageResourceDestroy(&f.ids,VK_NULL_HANDLE); }   // keeps the live-image count right at exit
    mc2vk::OwnedDescriptorSetLayout dsl;
    mc2vk::OwnedDescriptorPool pool;
    mc2vk::OwnedPipelineLayout layout;
    mc2vk::OwnedPipeline solid[2], masked[2], resolve;
    static constexpr VkFormat format = VK_FORMAT_R32_UINT;
    static constexpr VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    static constexpr unsigned bindingCount = 7;

    bool descriptors(ColorPropIsland* s) {
        VkDescriptorSetLayoutBinding bindings[bindingCount]{};
        for (unsigned i=0; i<bindingCount; ++i) {
            const auto kind = i<5 ? VK_DESCRIPTOR_TYPE_STORAGE_BUFFER :
                i==5 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            bindings[i] = {i,kind,1,i<4 ? stages : VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        }
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount=bindingCount; ci.pBindings=bindings;
        auto dev=s->device;
        if (!mc2vk::create(dsl,dev,[&](auto* out){return vkCreateDescriptorSetLayout(dev,&ci,nullptr,out);})) return false;
        const VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,5*frames},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,frames},{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,frames}};
        VkDescriptorPoolCreateInfo pc{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pc.maxSets=frames; pc.poolSizeCount=3; pc.pPoolSizes=sizes;
        if (!mc2vk::create(pool,dev,[&](auto* out){return vkCreateDescriptorPool(dev,&pc,nullptr,out);})) return false;
        const VkDescriptorSetLayout layouts[]={s->dsl.get(),s->groundLighting.layout(),s->sunSets[0].setLayout(),dsl.get()};
        const VkPushConstantRange push{stages,0,sizeof(PropPacketPush)};
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pl.setLayoutCount=4; pl.pSetLayouts=layouts; pl.pushConstantRangeCount=1; pl.pPushConstantRanges=&push;
        if (!mc2vk::create(layout,dev,[&](auto* out){return vkCreatePipelineLayout(dev,&pl,nullptr,out);})) return false;
        VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        alloc.descriptorPool=pool.get(); alloc.descriptorSetCount=1; alloc.pSetLayouts=&layouts[3];
        for (auto& f : frame) {
            if (MC2_VK_ALLOC_SETS(dev,&alloc,&f.set)!=VK_SUCCESS ||
                !vkImageResourceCreate(&f.ids,dev,s->phys,s->w,s->h,format,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,"canopy.ids") ||
                !make_buffer(s,f.slots,sizeof(Slot)*mc2::canopy::maxRows,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,true,"canopy.slots")) return false;
        }
        return true;
    }

    bool pipelines(ColorPropIsland* s) {
        auto load=[&](const char* name){return mc2vk::OwnedShaderModule(s->device,load_spv(s->device,spv_dir()+name));};
        auto vs=load("canopy_id.vert.spv"), fs=load("canopy_id.frag.spv");
        auto screen=load("canopy_resolve.vert.spv"), shade=load("canopy_resolve.frag.spv");
        if (!vs || !fs || !screen || !shade) return false;
        auto bake=[&](mc2vk::OwnedPipeline& pipe, bool color, bool cut, bool twoSided) {
            PropPipelineRecipe recipe{};
            recipe.layout=layout.get(); recipe.depthFmt=s->t1_depthFmt;
            recipe.texSlots=s->propTexSlots; recipe.haveId=s->t1_haveId;
            std::memcpy(recipe.fmts,s->t1_fmts,sizeof recipe.fmts);
            recipe.vert=color ? screen.get() : vs.get();
            recipe.frag=color ? shade.get() : fs.get();
            PropPipelineBuild b;
            prop_fill_pipeline(b,recipe,twoSided ? PropVariant::DepthDbl : PropVariant::Depth);
            b.vin.vertexBindingDescriptionCount=b.vin.vertexAttributeDescriptionCount=0;
            b.stages[0].pSpecializationInfo=nullptr;
            if (color) {
                b.ds.stencilTestEnable=VK_FALSE;   // the base state may mark (MC2_GROUND_LAST); a full-screen resolve must not
                b.ds.depthTestEnable=b.ds.depthWriteEnable=VK_FALSE;
                b.cba[0].colorWriteMask=b.cba[1].colorWriteMask=15;
                b.cba[2].colorWriteMask=s->t1_haveId ? 1 : 0;
            } else {
                b.rendering=mc2vk::dynrender::pipelineInfo(1,&format,recipe.depthFmt);
                b.cb.attachmentCount=1; b.cba[0].colorWriteMask=VK_COLOR_COMPONENT_R_BIT;
                b.spec.mapEntryCount=1; b.specData[0]=cut ? 1 : 0;
            }
            return mc2vk::create(pipe,s->device,[&](VkPipeline* out){
                return mc2vk::infra::graphics(s->device,VK_NULL_HANDLE,1,&b.gp,nullptr,out);
            });
        };
        for (unsigned i=0;i<2;++i)
            if (!bake(solid[i],false,false,i!=0) || !bake(masked[i],false,true,i!=0)) return false;
        return bake(resolve,true,false,true);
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
        VkDescriptorBufferInfo buffers[]={{f.slots.get(),0,rows.size_bytes()},
            {s->gpu[par].instances.get(),0,rows.size()*sizeof(GpuStaticPropInstance)},
            {stream.get(),0,VK_WHOLE_SIZE},{s->vbo.get(),0,VK_WHOLE_SIZE},{s->ibo.get(),0,VK_WHOLE_SIZE}};
        VkDescriptorImageInfo images[2]={{sampler.get(),scans.view(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {VK_NULL_HANDLE,f.ids.view.get(),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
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
    const auto textures=s->propTexSlots+26u; // prop buckets, ground, sun cutouts, scans and IDs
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
            VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT|VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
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
};
struct CanopyPlan {
    VkPipelineLayout layout{};
    VkPipeline resolve{};
    VkDescriptorSet set{};
    VkImage image{};
    VkImageView view{};
    uint32_t first{};
    std::vector<CanopyDraw> draws;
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
                if (last==mode) {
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
                    const bool dbl=s->authoredReady && pk<s->packetDoubleSided.size() && s->packetDoubleSided[pk];
                    plan.draws.push_back({cmd,mode==1 || mode==6 ? pass.masked[dbl].get() : pass.solid[dbl].get(),
                        mode==0 ? s->ibo.get() : pass.stream.get()});
                }
            }
            last=mode;
        }
    }
    if (plan.draws.empty() || !room(count,commands,1) || !pass.bind(s,par,rows)) return false;
    static uint64_t busiest=0;
    if (commands>=busiest+500) { busiest=commands; std::fprintf(stderr,"[CANOPY_PASS v1] commands=%llu of %llu\n",static_cast<unsigned long long>(commands),static_cast<unsigned long long>(maxCommands)); }
    plan.layout=pass.layout.get(); plan.resolve=pass.resolve.get();
    {
        // One line per mission start: trees and leaves the canopy pass draws in its first frame.
        static const ColorPropIsland* logged=nullptr;
        if (logged!=s) {
            logged=s;
            uint32_t trees=0;
            for (auto& d : plan.draws) trees+=d.command.instanceCount;
            std::fprintf(stderr,"[CANOPY_PASS v1] active=1 trees=%u draws=%zu bound=1\n",trees,plan.draws.size());
        }
    }
    plan.set=pass.frame[par].set;
    plan.image=pass.frame[par].ids.image.get(); plan.view=pass.frame[par].ids.view.get();
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

static void drawCanopy(VkCommandBuffer cb,const CanopyPlan& p,VkBuffer commands,VkImageView depth,
                       VkFormat fmt,VkRect2D area,bool direct) {
    using namespace mc2vk::dynrender;
    auto& ctx=mc2vk::engineVulkanContextNoWait();
    sceneLoadBarrier(ctx,cb);
    colorImageBarrier(ctx,cb,p.image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_NONE,0,VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkClearValue zero{};
    zero.color.uint32[0]=0;
    Pass pass{};
    pass.area=area; pass.colorCount=1;
    pass.color[0]=attachment(p.view,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_ATTACHMENT_LOAD_OP_CLEAR,VK_ATTACHMENT_STORE_OP_STORE,&zero);
    pass.setDepth(attachment(depth,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,VK_ATTACHMENT_LOAD_OP_LOAD,VK_ATTACHMENT_STORE_OP_STORE),fmt);
    begin(ctx,cb,pass);
    vkCmdBindDescriptorSets(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,p.layout,3,1,&p.set,0,nullptr);
    const PropPacketPush push{0,0,direct ? 1u : 0u};
    vkCmdPushConstants(cb,p.layout,CanopyPass::stages,0,sizeof(push),&push);
    for (size_t i=0;i<p.draws.size();++i) {
        const auto& draw=p.draws[i];
        mc2vk::infra::bind(cb,VK_PIPELINE_BIND_POINT_GRAPHICS,draw.pipeline);
        vkCmdBindIndexBuffer(cb,draw.indices,0,VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexedIndirect(cb,commands,kPropCmdHeader+sizeof(PropDrawCmd)*(p.first+i),1,sizeof(PropDrawCmd));
    }
    end(ctx,cb);
    colorImageBarrier(ctx,cb,p.image,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}
