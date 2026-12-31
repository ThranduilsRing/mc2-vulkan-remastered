#include "../../mclib/terrain_depth_bias.h"
#include "hitch_stats.h"
// GpuStaticPropBatcher: the VK shadow-island geometry feed and the colour-prop island feeds (the GL prop shadow draws are gone).
// Declared in the class headers; shared names in gos_static_prop_batcher_internal.h.
#include "gos_static_prop_batcher_internal.h"
#include "mc2fmt.h"
#include "diagnostic_trace.h"
#include "view_registry.h"
#include "visual_tuning_profile.h"
#include "../../RenderCore/FramePackets.h"
#include "shadow_mover_feed.h"
#include "../../RenderCore/StaticPropOrigin.h"
#include "../../RenderCore/PropListRoute.h"
#include "../../RenderCore/TreeCanopy.h"
#include "../../RenderCore/PropRecordCache.h"
#include "gos_static_prop_tier_slots.h"

extern uint32_t g_mc2RenderFrame;

void GpuStaticPropBatcher::captureMoverShadowShape(const void* owner, TG_MultiShape* multi) {
    if (!multi || !multi->listOfShapes || !s_geometryFinalized || g_mechPreviewRenderDepth>0) return;
    auto& feed=mc2shadow::moverPropFeed();
    if (feed.paused()) return;
    if (feed.contains(owner,g_mc2RenderFrame)) return;
    static std::vector<GpuStaticPropInstance> leaves;
    leaves.clear();
    for (int i=0;i<multi->numTG_Shapes;++i) {
        const auto& rec=multi->listOfShapes[i];
        TG_Shape* shape=rec.node.get();
        if (!rec.processMe || !shape || shape->noShadow || !shape->myType || shape->myType->GetNodeType()!=SHAPE_NODE || shape->GetIsSpotlight()) continue;
        GpuStaticPropInstance leaf{};
        const uint32_t flags=shape->GetIsAlphaTest()?(1u<<2):0;
        if (GpuStaticPropBatcher::instance().buildRecipeFromShape(shape,glm::mat4(rec.shapeToWorld),0,0,flags,&leaf)) leaves.push_back(leaf);
    }
    feed.record(owner,leaves,g_mc2RenderFrame);
}

void GpuStaticPropBatcher::setDebugAddrMode(int mode) { debugAddrMode_ = mode; }

// VK-P8a SHADOW-INTEROP: caster-geometry feed for the Vulkan shadow island. Exposes
// the finalized shared VBO/IBO staging bytes + per-type packet ranges so the island
// can copy them ONCE per map into VK-owned buffers (STEP 0 feed decision, fallback
// (B): VK owns a copy). Read-only; buffers persist until onMapUnload() clears the
// staging vectors. Returns false if geometry is not yet finalized.
#include "vulkan_color_prop_island.h"   // mc2_static_prop_geometry_generation
#include "vulkan_shadow_island_live.h"
extern "C" int mc2_shadow_island_get_geometry_feed(Mc2ShadowGeomFeed* out) {
    if (!out) return 0;
    if (!s_geometryFinalized || s_fatalRegistrationFailure) return 0;
    if (s_sharedVboBytes == 0 || s_sharedIboBytes == 0 || s_packets.empty()) return 0;

    // Per-packet ranges (subset of GpuStaticPropPacket) + per-type packet spans.
    // Rebuilt for every finalized geometry (once per map), told apart by its number: the next map can have as many packets and types.
    static std::vector<Mc2ShadowPacket> s_feedPackets;
    static std::vector<uint32_t>        s_feedTypeFirstPacket;
    static std::vector<uint32_t>        s_feedTypePacketCount;
    static uint64_t s_feedGeneration = 0;   // 0 = none yet
    if (const uint64_t generation = mc2_static_prop_geometry_generation(); s_feedGeneration != generation) {
        s_feedPackets.resize(s_packets.size());
        for (size_t i = 0; i < s_packets.size(); ++i) {
            s_feedPackets[i].firstIndex = s_packets[i].firstIndex;
            s_feedPackets[i].indexCount = s_packets[i].indexCount;
            s_feedPackets[i].baseVertex = static_cast<uint32_t>(s_packets[i].baseVertex);
        }
        s_feedTypeFirstPacket.resize(s_types.size());
        s_feedTypePacketCount.resize(s_types.size());
        for (size_t t = 0; t < s_types.size(); ++t) {
            s_feedTypeFirstPacket[t] = s_types[t].firstPacket;
            s_feedTypePacketCount[t] = s_types[t].packetCount;
        }
        s_feedGeneration = generation;
    }

    out->vboBytes        = s_sharedVboBytes;
    out->iboBytes        = s_sharedIboBytes;
    out->vertexStride    = static_cast<uint32_t>(kVertexStride);
    out->packets         = s_feedPackets.data();
    out->packetCount     = static_cast<uint32_t>(s_feedPackets.size());
    out->typeFirstPacket = s_feedTypeFirstPacket.data();
    out->typePacketCount = s_feedTypePacketCount.data();
    out->typeCount       = static_cast<uint32_t>(s_types.size());
    return 1;
}

// VK-P11 STATIC-PROP COLOR — flatten the full static-prop instance set into a single
// GpuStaticPropInstance array grouped by typeID, and hand out the world->clip matrix
// + reverse-Z depth bias. Called by the color island ONLY when its gate is ON (the
// GL flush() is skipped in that case).
extern "C" uint32_t mc2_static_prop_vertex_stride(void) { return static_cast<uint32_t>(kVertexStride); }

// Called by txmmgr once per frame at the point where the GL flush() is skipped because
// the VK color island handled the frame (flush() owns the clear on the GL path).
extern "C" void mc2_color_prop_island_end_frame() {
    // Mirror flush()'s end-of-frame bookkeeping (see flush(): s_bucketsByType.clear
    // + s_lastUploadedSlot reset + prev-frame per-type instance count snapshot).
    s_bucketsByType.clear();
    s_lastUploadedSlot = 0xFFFFFFFFu;
    s_typeInstanceCountPrevFrame.clear();
    for (const auto& [rangeType, range] : s_typeRanges)
        s_typeInstanceCountPrevFrame[rangeType] = range.instanceCount;
}

static uint64_t propLodKey(const GpuStaticPropInstance& inst) {
    const StaticPropOrigin o = staticPropOriginStuff(inst.modelMatrix);
    uint32_t px, py, pz;
    std::memcpy(&px, &o.x, 4);
    std::memcpy(&py, &o.y, 4);
    std::memcpy(&pz, &o.z, 4);
    return (((static_cast<uint64_t>(px) * 0x9E3779B1ull) ^ (static_cast<uint64_t>(py) * 0x85EBCA77ull) ^ (static_cast<uint64_t>(pz) * 0xC2B2AE3Dull)) << 8) ^ inst.typeID;
}

void GpuStaticPropBatcher::forgetLodState(const GpuStaticPropInstance& inst) {
    s_lodState.erase(propLodKey(inst));
}

void mc2_static_prop_retype_far_tier(std::span<GpuStaticPropInstance> instances, bool resort) {
    if (s_lodMembers.empty()) return;
    bool any = false;
    for (GpuStaticPropInstance& inst : instances) {
        const auto it = s_lodMembers.find(inst.typeID);
        if (it == s_lodMembers.end()) continue;
        const auto& [key, m] = *it;
        if (m.farType != inst.typeID) { inst.typeID = m.farType; any = true; }
    }
    if (any && resort) std::sort(instances.begin(), instances.end(), [](const GpuStaticPropInstance& a, const GpuStaticPropInstance& b) { return a.typeID < b.typeID; });
}

void mc2_static_prop_retype_shadow_tier(std::span<GpuStaticPropInstance> instances) {
    if (s_lodMembers.empty()) return;
    for (GpuStaticPropInstance& inst : instances) {
        const auto it = s_lodMembers.find(inst.typeID);
        if (it != s_lodMembers.end()) { const auto& [key, m] = *it; inst.typeID = m.shadowType; }
    }
}

// MC2_TREE_HIDE diagnostic: erase hidden-species instances from out[from..), keeping order. The shadow and RT feeds call this so a
// hidden species is drawn nowhere, as the colour routing already does. Returns the instances left in out[from..).
size_t mc2_static_prop_drop_hidden(std::vector<GpuStaticPropInstance>& out, size_t from) {
    const auto hidden = [](const GpuStaticPropInstance& inst) {
        const auto it = s_lodGroups.find(inst.typeID);
        if (it == s_lodGroups.end()) return false;
        const auto& [key, g] = *it;
        return g.hidden;
    };
    if (s_lodGroups.empty()) return out.size() - from;
    out.erase(std::remove_if(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(), hidden), out.end());
    return out.size() - from;
}

int mc2_static_prop_lod_skips_late(uint32_t typeID) {
    const auto it = s_lodMembers.find(typeID);
    if (it == s_lodMembers.end()) return 0;
    const auto& [key, m] = *it;
    return PropList::tierSkipsFringe(m.tier) ? 1 : 0;
}

// PERF-TREES S5: the tier (0 = LOD0, 1 = LOD1, ...) of a registered tree LOD chain's type; empty for any other type.
std::optional<uint32_t> mc2_static_prop_tree_lod_tier(uint32_t typeID) {
    const auto it = s_lodMembers.find(typeID);
    if (it == s_lodMembers.end()) return std::nullopt;
    const auto& [key, member] = *it;
    return member.tier;
}

bool mc2_static_prop_has_gpu_tree_lods() {
    if (!mc2::gate::get<"MC2_VK_PROP_LOD">()) return false;
    for (const auto& [lodKey, group] : s_lodGroups) {
        (void)lodKey;
        if (group.tree) return true;
    }
    return false;
}

extern "C" int mc2_color_prop_island_get_frame_feed(Mc2ColorPropFeed* out) {
    ZoneScopedN("VKIsl.Props.MainFeed");
    if (!out) return 0;
    if (!s_geometryFinalized || s_fatalRegistrationFailure) return 0;
    static std::vector<GpuStaticPropInstance> s_colorFeedFlat;
    static std::vector<PropInstanceRun> colorRuns;
    static uint64_t instanceGeneration = 1;
    colorRuns.clear();
    size_t feedCursor = 0;
    bool feedChanged = false;

    // Grouped by typeID for correct per-type geometry addressing (the island issues
    // one type-run per contiguous typeID block via firstInstance). Deterministic
    // ordering (ascending typeID) so the flattening is stable frame-to-frame.
    // Per type: persistent-store block first, then this frame's DYNAMIC submits
    // (buildings failing isStaticEligible etc.) from s_bucketsByType.
    // Read point: inside the island run, which txmmgr calls after renderLists() has
    // issued all submits for the frame.
    // Distance LOD (model-override statics only; MC2_VK_PROP_LOD=0 disables): each instance of a LOD-capable
    // type is re-typed to the LOD its camera distance selects, with a +-8% band so it never flickers at a
    // boundary. Re-typed instances are collected per target type and appended in that type's slot below, so
    // every (type, LOD) is still one contiguous run (one instanced draw) and the HZB pass sees the same feed.
    static const bool s_lodOn = mc2::gate::get<"MC2_VK_PROP_LOD">();
    static std::unordered_map<uint32_t, std::vector<GpuStaticPropInstance>> s_lodOut;
    struct PersistentLodRoute {
        PropLodTierCache<GpuStaticPropInstance, kMaxPropLods> exact;
        std::array<std::vector<GpuStaticPropInstance>, kMaxPropLods> blend;
        std::array<float, 6> projection{};
        float maxDistance = 0.0f;
        bool reusable = false;
    };
    static std::unordered_map<uint32_t, PersistentLodRoute> s_lodCache;
    static PropTierSlots<std::vector<GpuStaticPropInstance>, std::vector<GpuStaticPropInstance>> persistentTiers;
    persistentTiers.reset();
    static const bool s_statsOn = mc2_diag::tagRequested("TREE_LOD_STATS");
    const bool lodActive = s_lodOn && !s_lodGroups.empty();
    { ZoneScopedN("VKIsl.Props.MainFeed.LODRoute"); MC2_HITCH_CAUSE("VKIsl.Props.MainFeed.LODRoute");
    { ZoneScopedN("MainFeed.LODRoute.Clear"); for (auto& [lodTid, lodVec] : s_lodOut) lodVec.clear(); }
    if (lodActive) {
        // Overlapping targets retain the original interleaved group routing.
        const RenderCore::ViewPacket mainView = RenderCore::framePackets().copyMainView();
        const RenderCore::ViewUniforms& vu = mainView.uniforms;
        const float cx = vu.cameraWorldPos[0], cy = vu.cameraWorldPos[1], cz = vu.cameraWorldPos[2];
        constexpr float kBand = 0.08f;
        // Tree chains switch on projected size: d = clip w / (clip-y row length) is the distance a 90 degree lens would
        // need for the same pixels per world unit (zoom-independent), scaled so a 2160p view is the reference.
        const float* m = vu.worldToClipGL;   // row-major storage, row-vector transform
        const float rowY = std::sqrt(m[1] * m[1] + m[5] * m[5] + m[9] * m[9]);
        const float vpScale = mainView.viewport[3] > 0 ? 2160.0f / static_cast<float>(mainView.viewport[3]) : 1.0f;
        const std::array<float, 6> projection{m[3], m[7], m[11], m[15], rowY, vpScale};
        float maxTreeD = 0.0f;
        auto route = [&](const GpuStaticPropInstance* b, const GpuStaticPropInstance* e, const PropLodGroup& g,
                         const size_t* slots, const auto& outputs, float& maxDistance,
                         uint8_t* snapshots = nullptr, bool staticOnly = false) {
            std::array<float, kMaxPropLods> lower{}, upper{};
            const auto& nearType = s_types[g.target[0]];
            const bool authored = g.tree && nearType.canopy;
            // Solid blades have no alpha to fade: both crowns would draw in full. They share the pixels between the two levels instead.
            const bool sharePixels = !authored || (nearType.canopyLeaves && mc2::canopy::species[nearType.canopy->kind].solidBudget);
            if (staticOnly) for (int tier = 1; tier < g.count; ++tier) {
                lower[tier] = g.dist[tier] * (authored ? 1.f : 1.0f - kBand);
                upper[tier] = g.dist[tier] * (authored ? 1.06f : 1.0f + kBand);
                if (authored && tier+1 < g.count) upper[tier] = (std::min)(upper[tier],g.dist[tier+1]);
            }
            const bool useProjectedDistance = g.tree && rowY > 1e-6f;
            for (; b != e; ++b) {
                const StaticPropOrigin o = staticPropOriginRender(b->modelMatrix);
                float d;
                if (useProjectedDistance) {
                    d = propLodProjectedDistance(m, o, rowY, vpScale);
                } else {
                    const float dx = o.x - cx, dy = o.y - cy, dz = o.z - cz;
                    d = std::sqrt(dx * dx + dy * dy + dz * dz);
                }
                // Undergrowth (tree_undergrowth.h) is a tree at a fraction of its size: the same detail per pixel comes that much nearer,
                // and a plant a few pixels high is not drawn at all.
                // Size, not height: a felled tree lies flat at full size.
                const float* up = b->modelMatrix;
                const float size = authored && staticOnly ? std::sqrt(up[1] * up[1] + up[5] * up[5] + up[9] * up[9]) : 1.0f;
                const bool plant = size < 0.4f;   // steps from one level to the next: only the leaf pass knows its own leaf size and gaps
                if (plant) {
                    d *= 1.5f / (std::max)(size, 0.02f);   // coarser by half: nobody counts the leaves of a bush
                    if (d > 13500.0f) {
                        if (slots) ++slots;
                        if (snapshots) *snapshots++ = uint8_t{255};
                        continue;
                    }
                }
                if (s_statsOn && g.tree) maxDistance = (std::max)(maxDistance, d);
                uint8_t& lod = slots ? s_lodState.dense(*slots++) : s_lodState[propLodKey(*b)];
                int blendTier = -1;
                float blend = 0.0f;
                uint8_t exactTier = 0;
                if (staticOnly) {
                    for (int tier = 1; tier < g.count; ++tier) {
                        const float lo = lower[tier], hi = upper[tier];
                        if (!plant && (authored ? d >= lo : d > lo) && d < hi) {
                            blendTier = tier;
                            blend = (d - lo) / (hi - lo);
                            break;
                        }
                        if (exactTier + 1 == tier && d >= g.dist[tier]) ++exactTier;
                    }
                }
                if (staticOnly && blendTier < 0) lod = exactTier;
                else propLodAdvance(lod, d, std::span<const float>(g.dist, static_cast<size_t>(g.count)), kBand);
                if (snapshots) {
                    *snapshots++ = blendTier >= 0 ? uint8_t{255} : lod;
                    if (blendTier < 0) continue;
                }
                GpuStaticPropInstance inst = *b;
                if (blendTier >= 0) {
                    // fogRGB.w is unused by Vulkan props. Values outside [0,1] encode
                    // complementary spatial coverage; dynamic submissions never get it.
                    inst.typeID = g.target[blendTier - 1]; inst.fogRGB[3] = sharePixels ? -2.0f - blend : 5.f-blend;
                    outputs[blendTier - 1]->push_back(inst);
                    inst.typeID = g.target[blendTier]; inst.fogRGB[3] = sharePixels ? 2.0f + blend : 4.f+blend;
                    outputs[blendTier]->push_back(inst);
                    continue;
                }
                if (authored && staticOnly) inst.fogRGB[3] = mc2::canopy::staticRow;
                inst.typeID = g.target[lod];
                outputs[lod]->push_back(inst);
            }
        };
        { ZoneScopedN("MainFeed.LODRoute.Groups"); MC2_HITCH_CAUSE("MainFeed.LODRoute.Groups");
        for (const auto& [src, g] : s_lodGroups) {
            if (g.hidden) continue;   // MC2_TREE_HIDE diagnostic: this species is drawn nowhere
            const auto bt = s_bucketsByType.find(src);
            const bool hasDynamic = bt != s_bucketsByType.end() && !std::get<1>(*bt).instances.empty();
            bool overlapping = false;
            for (int tier = 0; tier < g.count; ++tier) overlapping |= s_lodTargetUses.at(g.target[tier]) > 1;
            std::array<std::vector<GpuStaticPropInstance>*, kMaxPropLods> outputs{};
            for (int tier = 0; tier < g.count; ++tier) outputs[tier] = &s_lodOut[g.target[tier]];
            if (auto it = s_persistentStaticStore.find(src); it != s_persistentStaticStore.end()) {
                const auto& [stTid, stVec] = *it;
                auto& slots = s_persistentLodSlots[src];
                const bool rebound = slots.revision != s_lodState.revision() || slots.indices.size() != stVec.size();
                slots.bind(s_lodState, std::span<const GpuStaticPropInstance>(stVec), propLodKey);
                if (rebound) {
                    std::erase_if(s_lodCache, [](const auto& cached) {
                        const auto& [cachedKey, route] = cached;
                        (void)route;
                        return !s_lodGroups.count(cachedKey);
                    });
                }
                if (overlapping) route(stVec.data(), stVec.data() + stVec.size(), g, slots.indices.data(), outputs, maxTreeD, nullptr, true);
                else {
                    auto& cache = s_lodCache[src];
                    // A dynamic submit can share a hysteresis key with the store.
                    // Route both together whenever the source has dynamic instances.
                    const bool reusable = g.tree && rowY > 1e-6f && !hasDynamic;
                    if (rebound || !reusable || !cache.reusable || cache.projection != projection) {
                        static std::vector<uint8_t> snapshots;
                        snapshots.resize(stVec.size());
                        std::array<std::vector<GpuStaticPropInstance>*, kMaxPropLods> blendOutputs{};
                        for (int tier = 0; tier < g.count; ++tier) {
                            cache.blend[tier].clear();
                            blendOutputs[tier] = &cache.blend[tier];
                        }
                        cache.maxDistance = 0.0f;
                        route(stVec.data(), stVec.data() + stVec.size(), g, slots.indices.data(),
                              blendOutputs, cache.maxDistance, snapshots.data(), true);
                        cache.exact.refresh(std::span<const GpuStaticPropInstance>(stVec), rebound,
                            [&](size_t i) { return snapshots[i]; },
                            [&](GpuStaticPropInstance inst, uint8_t tier) {
                                inst.typeID = g.target[tier];
                                if (s_types[inst.typeID].canopy) inst.fogRGB[3] = mc2::canopy::staticRow;
                                return inst;
                            });
                        cache.projection = projection;
                        cache.reusable = reusable;
                    }
                    maxTreeD = (std::max)(maxTreeD, cache.maxDistance);
                    for (int tier = 0; tier < g.count; ++tier) {
                        persistentTiers.set(g.target[tier], &cache.exact.tiers[tier], &cache.blend[tier]);
                    }
                }
            }
            if (hasDynamic) {
                const auto& [bkTid, pb] = *bt;
                const GpuStaticPropInstance* d0 = pb.instances.data();
                const uint32_t n  = static_cast<uint32_t>(pb.instances.size());
                route(d0, d0 + n, g, nullptr, outputs, maxTreeD);
            }
        }
        }
        static uint32_t s_statsTick = 0;
        if (s_statsOn && (++s_statsTick <= 3u || s_statsTick % 120u == 0)) {
            uint64_t inst[kMaxPropLods] = {}, tris[kMaxPropLods] = {};
            struct TidCount { uint64_t inst = 0, tris = 0; };
            std::unordered_map<uint32_t, TidCount> perTid;   // tid -> instances, triangles (the per-group line below)
            auto countTier = [&](uint32_t tid, const auto& vec) {
                if (!s_lodMembers.contains(tid) || tid >= s_types.size() || !s_types[tid].source) return;
                const size_t tier = s_lodMembers.at(tid).tier;
                inst[tier] += vec.size(); tris[tier] += vec.size() * static_cast<uint64_t>(s_types[tid].source->GetNumTypeTriangles());
                auto& pt = perTid[tid];
                pt.inst += vec.size(); pt.tris += vec.size() * static_cast<uint64_t>(s_types[tid].source->GetNumTypeTriangles());
            };
            for (const auto& [tid, vec] : s_lodOut) countTier(tid, vec);
            uint64_t blendInst = 0;   // instances in the +-8% dither band (submitted at two LODs)
            persistentTiers.forEach([&](uint32_t tid, const auto& tier) {
                countTier(tid, *tier.exact);
                countTier(tid, *tier.blend);
                blendInst += tier.blend->size();
            });
            if (mc2_diag::tagRequested("TREE_LOD_STATS")) for (const auto& [gsrc, g] : s_lodGroups) {   // per LOD group (one species chain): instances and triangles per tier
                if (!g.tree) continue;
                uint64_t gi[kMaxPropLods] = {}, gt[kMaxPropLods] = {};
                for (int tier = 0; tier < g.count && tier < kMaxPropLods; ++tier)
                    if (const auto it = perTid.find(g.target[tier]); it != perTid.end()) { const auto& [tidKey, cnt] = *it; (void)tidKey; gi[tier] = cnt.inst; gt[tier] = cnt.tris; }
                mc2::fmt::print_err("[TREE_LOD_GROUP v1] frame={} base={} inst={} {} {} {} {} tris={} {} {} {} {}\n", mainView.frame, mc2::fmt::as_u64(g.target[0]),
                    mc2::fmt::as_u64(gi[0]), mc2::fmt::as_u64(gi[1]), mc2::fmt::as_u64(gi[2]), mc2::fmt::as_u64(gi[3]), mc2::fmt::as_u64(gi[4]),
                    mc2::fmt::as_u64(gt[0]), mc2::fmt::as_u64(gt[1]), mc2::fmt::as_u64(gt[2]), mc2::fmt::as_u64(gt[3]), mc2::fmt::as_u64(gt[4]));
            }
            if (mc2_diag::tagRequested("TREE_LOD_STATS")) mc2::fmt::print_err("[TREE_LOD_BAND v1] frame={} blend_inst={}\n", mainView.frame, mc2::fmt::as_u64(blendInst));
            mc2::fmt::print_err("[TREE_LOD_STATS] frame={} lodActive={} d={} rowY={} viewport={}x{} inst={} {} {} {} {} tris={} {} {} {} {}\n", mainView.frame, lodActive, maxTreeD, rowY, mainView.viewport[2], mainView.viewport[3], mc2::fmt::as_u64(inst[0]), mc2::fmt::as_u64(inst[1]), mc2::fmt::as_u64(inst[2]), mc2::fmt::as_u64(inst[3]), mc2::fmt::as_u64(inst[4]),
                mc2::fmt::as_u64(tris[0]), mc2::fmt::as_u64(tris[1]), mc2::fmt::as_u64(tris[2]), mc2::fmt::as_u64(tris[3]), mc2::fmt::as_u64(tris[4]));
        }
    }
    }
    static std::vector<uint32_t> typeIds;
    typeIds.clear();
    { ZoneScopedN("VKIsl.Props.MainFeed.TypeOrder");
    typeIds.reserve(s_persistentStaticStore.size() + s_bucketsByType.size());
    for (const auto& [storeType, storeInsts] : s_persistentStaticStore) typeIds.push_back(storeType);
    for (const auto& [bucketType, bucketRef] : s_bucketsByType) typeIds.push_back(bucketType);
    if (lodActive) for (const auto& [lodTid, lodVec] : s_lodOut) if (!lodVec.empty()) typeIds.push_back(lodTid);
    if (lodActive) persistentTiers.forEach([&](uint32_t tid, const auto& tier) {
        if (!tier.exact->empty() || !tier.blend->empty()) typeIds.push_back(tid);
    });
    std::sort(typeIds.begin(), typeIds.end());
    typeIds.erase(std::unique(typeIds.begin(), typeIds.end()), typeIds.end());
    }
    { ZoneScopedN("VKIsl.Props.MainFeed.Flatten"); MC2_HITCH_CAUSE("VKIsl.Props.MainFeed.Flatten");
    for (uint32_t tid : typeIds) {
        const auto first = static_cast<uint32_t>(feedCursor);
        if (lodActive) if (const auto* tier = persistentTiers.find(tid)) {
            feedChanged |= appendPropFeed(s_colorFeedFlat, feedCursor, std::span<const GpuStaticPropInstance>(*tier->exact));
            feedChanged |= appendPropFeed(s_colorFeedFlat, feedCursor, std::span<const GpuStaticPropInstance>(*tier->blend));
        }
        if (lodActive) if (auto lo = s_lodOut.find(tid); lo != s_lodOut.end()) {
            const auto& [loTid, loVec] = *lo;
            feedChanged |= appendPropFeed(s_colorFeedFlat, feedCursor, std::span<const GpuStaticPropInstance>(loVec));
        }
        if (!lodActive || !s_lodGroups.count(tid)) {
            if (auto it = s_persistentStaticStore.find(tid); it != s_persistentStaticStore.end()) {
                const auto& [storeType, instances] = *it;
                feedChanged |= appendPropFeed(s_colorFeedFlat, feedCursor, std::span<const GpuStaticPropInstance>(instances));
            }
            if (auto it = s_bucketsByType.find(tid); it != s_bucketsByType.end()) {
                const auto& [bucketType, bucket] = *it;
                feedChanged |= appendPropFeed(s_colorFeedFlat, feedCursor, std::span<const GpuStaticPropInstance>(bucket.instances));
            }
        }
        if (feedCursor != first) colorRuns.push_back({tid, first, static_cast<uint32_t>(feedCursor) - first});
    }
    }
    if (feedChanged || s_colorFeedFlat.size() != feedCursor) ++instanceGeneration;
    s_colorFeedFlat.resize(feedCursor);
    if (s_colorFeedFlat.empty()) return 0;

    out->instances112 = s_colorFeedFlat.data();
    out->count        = static_cast<uint32_t>(s_colorFeedFlat.size());
    out->runs         = colorRuns.data();
    out->runCount     = static_cast<uint32_t>(colorRuns.size());
    out->instanceGeneration = instanceGeneration;
    const float* mvp = gos_GetObjectFixBMVPMat4();
    if (mvp) std::memcpy(out->worldToClipGL, mvp, sizeof(out->worldToClipGL));
    else     std::memset(out->worldToClipGL, 0, sizeof(out->worldToClipGL));
    // OBJECT_DEPTH_BIAS mirror (shaders/include/terrain_depth_bias.hglsl:62).
    out->objectDepthBias = mc2depth::OBJECT_DEPTH_BIAS_REL;

    // VK-OFFLINE-PROOFS-1: golden feed dump. Fires once per process (see
    // vk_feed_dump.h). No-op unless MC2_VK_FEED_DUMP is set.
    if (mc2vkfeeddump::enabled() && mc2vkfeeddump::readyToDump() && !mc2vkfeeddump::latch("prop")) {
        if (FILE* f = mc2vkfeeddump::openAppend(/*truncateFirst=*/false)) {
            mc2::fmt::print(f, "{{\"island\":\"prop\",\"count\":{:d},\"objectDepthBias\":{:.6f},\"instances\":[", mc2::fmt::as_u32(out->count), out->objectDepthBias);
            const GpuStaticPropInstance* insts =
                reinterpret_cast<const GpuStaticPropInstance*>(out->instances112);
            for (uint32_t i = 0; i < out->count; ++i) {
                const GpuStaticPropInstance& gi = insts[i];
                const StaticPropOrigin go = staticPropOriginRender(gi.modelMatrix);
                mc2::fmt::print(f, "{}{{\"typeID\":{:d},\"posX\":{:.4f},\"posY\":{:.4f},\"posZ\":{:.4f},\"flags\":{:d}}}",
                    mc2::fmt::safe(i ? "," : ""), mc2::fmt::as_u32(gi.typeID),
                    go.x, go.y, go.z,
                    mc2::fmt::as_u32(gi.flags));
            }
            mc2::fmt::print(f, "]}}\n");
            std::fclose(f);
        }
        mc2vkfeeddump::latch("prop") = true;
    }
    return 1;
}

// VK-P11 STATIC-PROP MATERIAL — expose the alpha-OFF albedo 2D_ARRAY + per-type
// layer table so the color island can copy-once import it and sample real textures.
// Read-only; buffers persist until onMapUnload(). Returns 0 (fail soft -> island
// keeps flat teal) when geometry is not finalized, the alpha-OFF array is unbuilt,
// or the group was BC7-bucketed (bucket-relative layers invalidate the single-array
// import — materials for BC7 are a follow-on).
extern "C" int mc2_color_prop_island_get_material_feed(Mc2ColorPropMaterialFeed* out) {
    if (!out) return 0;
    if (!s_geometryFinalized || s_fatalRegistrationFailure) return 0;
    if (GpuStaticPropBatcher::instance().albedoKey(0) == 0) return 0;   // alpha-OFF array not built
    if (s_typeAlbedoLayer.empty() ||
        s_typeAlbedoLayer.size() != s_types.size()) return 0;

    out->arrayKeyOff     = GpuStaticPropBatcher::instance().albedoKey(0);
    const auto& authored = GpuStaticPropBatcher::instance().materialSources();
    out->normal = &authored.normal; out->orm = &authored.orm; out->textures = authored.textures.data(); out->textureCount = static_cast<uint32_t>(authored.textures.size());
    out->materials = authored.table.data();
    out->materialCount = static_cast<uint32_t>(authored.table.size());
    out->packetMaterialIds = authored.packetIds.size() == s_packetTexArrayLayer.size()
        ? authored.packetIds.data() : nullptr;
    // VK-P11 STATIC-PROP MATERIAL alpha-ON: expose the alpha-ON group array (0 if not
    // built). typeAlbedoLayer[] already carries the group-relative layer for class-1
    // types, so the island routes them into this array with the same layer table.
    out->arrayKeyOn      = GpuStaticPropBatcher::instance().albedoKey(1);
    {
        const auto& batcher = GpuStaticPropBatcher::instance();
        // PROP-ARRAY-BUCKETS: each group is albedoOffCount / albedoOnCount size buckets.
        const auto& off = batcher.albedoArrays(0);
        const auto& on = batcher.albedoArrays(1);
        out->albedoOff = off.empty() || off[0].levels.empty() ? nullptr : off.data();
        out->albedoOffCount = out->albedoOff ? static_cast<uint32_t>(off.size()) : 0u;
        out->albedoOn  = on.empty() || on[0].levels.empty() ? nullptr : on.data();
        out->albedoOnCount = out->albedoOn ? static_cast<uint32_t>(on.size()) : 0u;
    }
    // BC7-bucketed: per-bucket sibling arrays with bucket-relative layers. The
    // single-array (group-relative) import + layer table below do not describe that
    // layout, so signal the island to fail soft (keep teal) rather than mis-sample.
    out->bucketed        = 0u;
    out->typeAlbedoLayer = s_typeAlbedoLayer.data();
    out->typeAlphaClass  = s_typeAlphaClass.data();
    out->typeCount       = static_cast<uint32_t>(s_typeAlbedoLayer.size());
    // VK-FLIP-FIELD-REPORT-2 BLACK-FENCE FIX: per-packet layer (see header comment).
    // s_packetTexArrayLayer is populated in finalizeGeometry() from the SAME
    // per-packet, group-relative layerForPacket[] GL's coalesce PerDrawEntry table
    // uses — it is the correct source, unlike the per-type "first-valid-wins" table.
    out->packetAlbedoLayer = s_packetTexArrayLayer.empty() ? nullptr : s_packetTexArrayLayer.data();
    out->packetCount       = static_cast<uint32_t>(s_packetTexArrayLayer.size());
    // FENCE-UVSCALE-1: same per-packet indexing as packetAlbedoLayer, populated
    // in finalizeGeometry() from uvScaleXByPacket/uvScaleYByPacket (the same
    // source PerDrawEntry.uvScaleX/Y draws from on the GL side). nullptr if the
    // sidecar size mismatches packetAlbedoLayer's -- island falls back to 1.0.
    out->packetUvScaleX = (s_packetUvScaleX.size() == s_packetTexArrayLayer.size())
                              ? s_packetUvScaleX.data() : nullptr;
    out->packetUvScaleY = (s_packetUvScaleY.size() == s_packetTexArrayLayer.size())
                              ? s_packetUvScaleY.data() : nullptr;

    out->typeHotColors = (s_typeHotColors.size() == s_types.size() * 12) ? s_typeHotColors.data() : nullptr;

    return 1;
}

// VK-PROP-AMBIENT-IBL-1: real ObjectLights ambient + IBL-SH feed. GL-owner accessors
// (this runs in GL context, mirrors mc2_mech_island_get_frame_feed's setup at
// gos_mech_batcher.cpp:2910-2915).
// Light contract (prop_light_contract.h): camera S/A/F and the sun direction as the row carried it,
// published once per frame by GameCamera::renderTerrainSceneState.
static struct { float S[3], A[3], D[3]; float F; bool published; } g_propContract{};
void gos_SetPropLightContract(const float* S, const float* A, float F, const float* D) {
    std::copy_n(S, 3, g_propContract.S); std::copy_n(A, 3, g_propContract.A);
    std::copy_n(D, 3, g_propContract.D); g_propContract.F = F; g_propContract.published = true;
}

extern "C" int mc2_color_prop_island_get_light_feed(Mc2ColorPropLightFeed* out) {
    if (!out) return 0;
    // VK-PROP-LIGHTFEED-NATIVE-1: native CPU feed (mech item-9 pattern, mirrors
    // mc2_mech_island_get_frame_feed's lightDataCpu export) — the byte source of
    // the GL SSBO upload. VK-PERF-2 cleanup deleted the GL SSBO name/size export
    // with the audit-gated readback it existed for (clean audit banked).
    out->lights = mc2::vkLights::captureFeed();
    // The L1 record owns day/night coefficients; night strength is already resolved there.
    const auto& environment = visualTuning_environment();
    std::copy_n(g_propContract.S, 3, out->sunColor);
    out->sunColor[3] = g_propContract.published ? 1.0f : 0.0f;
    std::copy_n(g_propContract.A, 3, out->ambientColor);
    out->ambientColor[3] = g_propContract.F;
    std::copy_n(g_propContract.D, 3, out->specDir);
    out->specDir[3] = 0.0f;
    // The SH coefficients themselves ride the EnvironmentUBO (mission_environment_gpu.cpp); only the class strength is fed here.
    // Retain the existing option and profile strength, applied once.
    out->iblShStrength = iblShEnabled() ? g_iblShStrength * environment.unitAmbientScale : 0.0f;
    bool isNight = false;
    float nightFactor = 0.0f;
    gos_GetNightState(&isNight, &nightFactor);
    out->isNight      = isNight ? 1 : 0;
    out->nightFactor  = nightFactor;
    out->ambientV1Strength = 0.0f; // ABI slot retained; the duplicate fill is retired.
    // The GL upload zeroes the strength when the view-uniform block is off; the island always has the eye position.
    out->pbrV1Strength = pbrV1Enabled() ? g_pbrV1Strength : 0.0f;
    out->pbrV1RoughnessOverride = g_pbrV1RoughnessOverrideEnabled ? g_pbrV1RoughnessOverrideValue : -1.0f;
    const RenderCore::ViewUniforms vu = RenderCore::framePackets().copyMainView().uniforms;   // by value: readers copy synchronously (FramePackets.h)
    for (int k = 0; k < 4; ++k) out->cameraWorldPos[k] = vu.cameraWorldPos[k];
    // The same pool set and knobs GL static_prop.frag receives (UploadObjectLightPoolUniforms).
    gos_terrain_lighting::ObjectLightPoolParams pp{};
    gos_terrain_lighting::GetObjectLightPoolParams(&pp);
    out->poolLights48   = pp.pool;
    out->numPoolLights  = pp.pool ? pp.count : 0;
    out->poolSoft       = pp.soft;
    out->poolMoverDim   = pp.moverDim;
    out->poolMoverScale = pp.moverScale;
    out->poolMoverMax   = pp.moverMax;
    out->poolCompress   = pp.compress;
    out->poolObjScale   = pp.objScale;
    return 1;
}
