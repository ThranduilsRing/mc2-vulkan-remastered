// TERRAIN-STONES (MC2_TERRAIN_STONES=1, off by default): small stone meshes drawn inside the ground pass, after the
// ground's colour. Included by vulkan_terrain_island_run.cpp. It uses the ground's own pipeline layout and descriptor sets
// (already bound): meshes and instances are read through buffer device addresses. The places of each mesh set
// (mc2::stones::kSets) are built once per height version; each frame the main thread picks the visible ones by level into
// this frame's buffer. First the meshes, then their shadows and thin contacts on the ground (multiplied). Off on the low presets (as ground grass is)
// and on moon-type ground.
#include "terrain_stones.h"
#include "Gates/ground_looks.h"
#include "gos_smoke.h"
#include <atomic>
#include <mutex>
#include <thread>

// The packs are read on a worker started with the mission load (code/terrain_clutter_collect.h), once per start of the game;
// the first island takes them over. Any later island reads them itself.
namespace mc2::stones {
struct PackData {
    bool ok = false;
    std::vector<Vertex> verts;
    std::vector<Mesh> meshes, tiny, feet, feetFar;
    std::vector<uint32_t> atlas;
    double ms = 0;
};
struct PackRead {
    std::atomic<bool> done{false};
    std::array<PackData, kSetCount> set;
};
namespace {
std::mutex g_packMutex;
std::shared_ptr<PackRead> g_packRead;
bool g_packStarted = false, g_packTaken = false;
}
void startRead() {
    std::lock_guard<std::mutex> lock(g_packMutex);
    if (g_packStarted) return;
    g_packStarted = true;
    g_packRead = std::make_shared<PackRead>();
    std::thread([job = g_packRead] {
        for (int k = 0; k < kSetCount; ++k) {
            const auto start = std::chrono::steady_clock::now();
            PackData& p = job->set[size_t(k)];
            p.ok = loadPack(kSets[k].pack, p.verts, p.meshes, p.atlas)
                && (coarse(p.verts, p.meshes, p.tiny), feet(p.verts, p.meshes, p.feet, p.feetFar), true);
            p.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }
        job->done = true;
    }).detach();
}
bool readPending() {
    std::lock_guard<std::mutex> lock(g_packMutex);
    return g_packStarted && !g_packTaken && !g_packRead->done;
}
// The worker's packs, once; null when none was started or they went to an island already.
std::shared_ptr<PackRead> takeRead() {
    std::shared_ptr<PackRead> job;
    {
        std::lock_guard<std::mutex> lock(g_packMutex);
        if (!g_packStarted || g_packTaken) return nullptr;
        g_packTaken = true;
        job = g_packRead;
    }
    while (!job->done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return job;
}
}  // namespace mc2::stones

struct StoneDraws {
    VkPipeline solid = VK_NULL_HANDLE, foot = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    struct PerSet { VkDeviceAddress head = 0, footHead = 0; VkBuffer args = VK_NULL_HANDLE; uint32_t solid = 0, foot = 0; };   // draw counts: meshes, then contacts
    std::array<PerSet, mc2::stones::kSetCount> set;
};
namespace {
struct StoneHead { VkDeviceAddress instances, verts, atlas; float focal, foot, own, pad; };
struct StoneRun { uint32_t mesh, first, count; float largest, least; };   // one mesh's pieces within a region, largest first
struct StonePick {   // the draws of one frame slot and the camera they were chosen for
    uint64_t built = 0;
    float eye[3] = {}, normal[5][3] = {}, focal = 0;
    uint32_t solid = 0, foot = 0;
    size_t pieces = 0, tris = 0;
};
struct StoneSetState {
    bool packed = false;
    uint64_t built = 0;
    mc2vk::OwnedBuffer verts, atlas, all, args[mc2vk::kMaxFramesInFlight], heads[mc2vk::kMaxFramesInFlight];
    std::vector<mc2::stones::Mesh> meshes;
    std::vector<mc2::stones::Mesh> tiny;   // one per mesh: 8 triangles, for a stone of few pixels
    std::vector<mc2::stones::Mesh> feet, feetFar;   // one per mesh: its contact and shadow on the ground
    mc2::stones::Field field;
    std::vector<StoneRun> runs;   // within a run the largest piece is first
    std::vector<uint32_t> runFirst;   // runs of region i: [runFirst[i], runFirst[i+1])
    std::vector<float> sizes;   // the instances' sizes alone, close together for the search
    StonePick pick[mc2vk::kMaxFramesInFlight];
};
// The stones' own CPU time, main thread (prepare) and recording thread (record), reported every 600 frames.
struct StoneCpu {
    std::vector<float> prepare, record;
    int rebuilds = 0;
    static void sample(std::vector<float>& to, std::chrono::steady_clock::time_point began) {
        to.push_back(std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - began).count());
    }
    void report() {
        if (prepare.size() < 600) return;
        const auto at = [](std::vector<float>& v, size_t pct) { if (v.empty()) return 0.0f; std::sort(v.begin(), v.end()); return v[(v.size() - 1) * pct / 100]; };
        fprintf(stderr, "[STONES] cpu n=%zu prepare_ms med=%.4f p95=%.4f record_ms med=%.4f p95=%.4f rebuilds=%d\n", prepare.size(),
                at(prepare, 50), at(prepare, 95), at(record, 50), at(record, 95), rebuilds);
        prepare.clear(); record.clear(); rebuilds = 0;
    }
};
StoneCpu g_stoneCpu;   // record is written between two prepares, never beside one
// One placing, on a worker with its own copies of what it reads. The island holds it by pointer: a worker that outlives the
// island only keeps its own data alive.
struct StonePlaced {
    mc2::stones::Field field;
    std::vector<StoneRun> runs;
    std::vector<uint32_t> runFirst;
    std::vector<float> sizes;
    double ms = 0;
};
struct StoneJob {
    std::atomic<bool> done{false};
    uint64_t version = 0;
    std::vector<float> heights;
    std::vector<uint8_t> weights;
    mc2::clutter::World world;
    mc2::stones::Land land;   // points into heights and weights
    std::array<std::vector<mc2::stones::Mesh>, mc2::stones::kSetCount> meshes;
    std::array<StonePlaced, mc2::stones::kSetCount> out;
};
void stonePlace(const std::shared_ptr<StoneJob>& job) {
    using namespace mc2::stones;
    for (int k = 0; k < kSetCount; ++k) {
        const std::vector<Mesh>& meshes = job->meshes[size_t(k)];
        if (meshes.empty()) continue;
        StonePlaced& o = job->out[size_t(k)];
        const auto start = std::chrono::steady_clock::now();
        o.field = kSets[k].place(job->land, job->world, meshes);
        // Within a region the pieces of one mesh lie together, so a region is a few draws of the whole list.
        o.runFirst.assign(1, 0);
        const uint32_t kinds = uint32_t(meshes.size() / kLods);
        for (const Region& r : o.field.regions) {
            const auto first = o.field.instances.begin() + r.first, last = first + r.count;
            std::stable_sort(first, last, [](const Instance& a, const Instance& b) {
                return (a.pick & 0xffu) != (b.pick & 0xffu) ? (a.pick & 0xffu) < (b.pick & 0xffu) : a.size > b.size; });
            for (uint32_t i = r.first; i < r.first + r.count;) {
                const uint32_t mesh = o.field.instances[i].pick & 0xffu;
                uint32_t end = i + 1;
                while (end < r.first + r.count && (o.field.instances[end].pick & 0xffu) == mesh) ++end;
                if (mesh < kinds) o.runs.push_back({mesh, i, end - i, o.field.instances[i].size, o.field.instances[end - 1].size});
                i = end;
            }
            o.runFirst.push_back(uint32_t(o.runs.size()));
        }
        for (const Instance& i : o.field.instances) o.sizes.push_back(i.size);
        o.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    job->done = true;
}
struct StonePassState {
    std::shared_ptr<StoneJob> job;   // the placing in flight
    double readMs = 0;
    bool tried = false;
    uint64_t heightVersion = ~0ull;
    uint64_t fieldVersion = ~0ull;   // the ground the places in the sets were made for
    mc2vk::OwnedShaderModule vert, frag, sunFrag;   // sunFrag: ray-traced sun (tree, building and mech shadows)
    mc2vk::OwnedPipeline solid, foot, sunSolid;
    std::array<StoneSetState, mc2::stones::kSetCount> set;
};
// Owned by the island: its pipelines fit only that island's layout and formats, and they have to go before the device does.
StonePassState& stonesOf(TerrainIsland* s) {
    if (!s->stones) s->stones = std::make_shared<StonePassState>();
    return *static_cast<StonePassState*>(s->stones.get());
}

bool stoneFill(TerrainIsland* s, mc2vk::OwnedBuffer& buf, const void* data, size_t bytes, size_t capacity, VkBufferUsageFlags usage, std::string_view name) {
    if (!buf && !make_buffer(s, buf, capacity, usage, true, name, 0, 0)) return false;
    void* mapped = nullptr;
    if (vmaMapMemory(s->allocator, buf.allocation(), &mapped) != VK_SUCCESS) return false;
    std::memcpy(mapped, data, bytes);
    vmaUnmapMemory(s->allocator, buf.allocation());
    return true;
}

bool stonePipeline(TerrainIsland* s, mc2vk::OwnedPipeline& out, VkShaderModule frag, bool foot) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    for (auto& st : stages) { st.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO; st.pName = "main"; }
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = stonesOf(s).vert.get();
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = frag;
    VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1; vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.cullMode = VK_CULL_MODE_NONE; rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE; ds.depthWriteEnable = !foot; ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
    VkPipelineColorBlendAttachmentState cba[2]{};
    for (auto& a : cba) a.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (foot) {   // colour times the disc's shade; the normal target stays the ground's
        cba[0].blendEnable = VK_TRUE;
        cba[0].srcColorBlendFactor = VK_BLEND_FACTOR_ZERO; cba[0].dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
        cba[0].srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO; cba[0].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        cba[1].colorWriteMask = 0;
    }
    VkPipelineColorBlendStateCreateInfo cbs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cbs.attachmentCount = 2; cbs.pAttachments = cba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dsci{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dsci.dynamicStateCount = 2; dsci.pDynamicStates = dyn;
    const VkFormat formats[2] = {s->colorRes->format, s->normalRes->format};
    const VkPipelineRenderingCreateInfo rendering = mc2vk::dynrender::pipelineInfo(2, formats, s->depthRes->format);
    VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gp.pNext = &rendering;
    gp.stageCount = 2; gp.pStages = stages;
    gp.pVertexInputState = &vin; gp.pInputAssemblyState = &ia; gp.pViewportState = &vps; gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms; gp.pDepthStencilState = &ds; gp.pColorBlendState = &cbs; gp.pDynamicState = &dsci;
    gp.layout = s->playout.get();
    return mc2vk::create(out, s->device, [&](auto* h) {
        return mc2vk::infra::graphics(s->device, VK_NULL_HANDLE, 1, &gp, nullptr, h, mc2vk::getOrCreateEngineVulkanContext().tracker().frameNo());
    });
}

constexpr VkBufferUsageFlags kStoneAddress = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

// Once: the pipelines and every set's pack (loose files of the install).
void stoneLoad(TerrainIsland* s) {
    StonePassState& c = stonesOf(s);
    c.tried = true;
    c.vert = load_spv(s->device, spv_dir() + "terrain_stones.vert.spv");
    c.frag = load_spv(s->device, spv_dir() + "terrain_stones.frag.spv");
    if (!c.vert || !c.frag || !stonePipeline(s, c.solid, c.frag.get(), false) || !stonePipeline(s, c.foot, c.frag.get(), true)) {
        vlog("[STONES] pipelines failed, off");
        return;
    }
    if (mc2vk::getOrCreateEngineVulkanContext().rt().rayQuery) {
        c.sunFrag = load_spv(s->device, spv_dir() + "terrain_stones_rt.frag.spv");
        if (!c.sunFrag || !stonePipeline(s, c.sunSolid, c.sunFrag.get(), false)) vlog("[STONES] ray-traced shadow pipeline failed, stones take the mapped shadows");
    }
    const std::shared_ptr<mc2::stones::PackRead> read = mc2::stones::takeRead();
    for (int k = 0; k < mc2::stones::kSetCount; ++k) {
        StoneSetState& set = c.set[size_t(k)];
        std::vector<mc2::stones::Vertex> verts;
        std::vector<uint32_t> atlas;
        const auto start = std::chrono::steady_clock::now();
        if (read) {
            mc2::stones::PackData& p = read->set[size_t(k)];
            set.packed = p.ok;
            if (p.ok) { verts = std::move(p.verts); atlas = std::move(p.atlas); set.meshes = std::move(p.meshes); set.tiny = std::move(p.tiny); set.feet = std::move(p.feet); set.feetFar = std::move(p.feetFar); }
            c.readMs += p.ms;
        } else {
            set.packed = mc2::stones::loadPack(mc2::stones::kSets[k].pack, verts, set.meshes, atlas)
                && (mc2::stones::coarse(verts, set.meshes, set.tiny), mc2::stones::feet(verts, set.meshes, set.feet, set.feetFar), true);
            c.readMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        }
        set.packed = set.packed
            && stoneFill(s, set.verts, verts.data(), verts.size() * sizeof(mc2::stones::Vertex), verts.size() * sizeof(mc2::stones::Vertex), kStoneAddress, "stones.verts")
            && stoneFill(s, set.atlas, atlas.data(), atlas.size() * 4, atlas.size() * 4, kStoneAddress, "stones.atlas");
        if (!set.packed) fprintf(stderr, "[STONES] %s is missing or not readable: that set is not drawn\n", mc2::stones::kSets[k].pack);
    }
}

// Main thread, before the recording: (re)build the places when the ground changes, then this frame's visible pieces.
StoneDraws stonePrepare(TerrainIsland* s, const Mc2TerrainTier1Feed& feed, uint32_t par, int width) {
    using namespace mc2::stones;
    StoneDraws d;
    if (!mc2::options::stonesLook() || mc2::options::lowCost() ||g_terrainAuthoredMaterialsOnly || !feed.heightCpu || s->planar) return d;
    StonePassState& c = stonesOf(s);
    // Fixed-clock captures wait for all of the reading and placing, or their pictures would change; a drawn frame never does.
    static const bool exact = SmokeMode::fixedTimestepEnabled() || std::getenv("MC2_VISUAL_CAPTURE_FRAME") || std::getenv("MC2_VISUAL_BOOKMARK_CAPTURE");
    if (!c.tried) {
        if (!exact && mc2::stones::readPending()) return d;   // the packs are still being read: no stones yet
        stoneLoad(s);
    }
    if (!c.solid || !c.foot) return d;
    g_stoneCpu.report();
    const auto began = std::chrono::steady_clock::now();
    const bool fine = feed.visualHeightCpu && feed.visualSide > 1;
    const mc2::clutter::World& world = mc2::clutter::g_world;
    const uint64_t version = ((feed.heightVersion * 1000003ull + (fine ? feed.visualHeightVersion : 0)) * 31ull + world.version) * 31ull
        + s->materialCoverageVersion + s->materialSurfaceVersion * 7ull;
    // A finished placing: taken over when it is for this ground, dropped when the ground has changed since it began.
    const auto take = [&] {
        const std::shared_ptr<StoneJob> job = std::move(c.job);
        c.job.reset();
        if (job->version != version) {
            c.heightVersion = ~0ull;   // placed again below, from the ground as it is now
        } else {
            c.fieldVersion = version;
            for (int k = 0; k < kSetCount; ++k) {
                StoneSetState& set = c.set[size_t(k)];
                if (!set.packed) continue;
                StonePlaced& o = job->out[size_t(k)];
                set.field = std::move(o.field); set.runs = std::move(o.runs); set.runFirst = std::move(o.runFirst); set.sizes = std::move(o.sizes);
                const size_t bytes = set.field.instances.size() * sizeof(Instance);
                if (set.all) { mc2vk::getOrCreateEngineVulkanContext().waitIdle("terrain_stones_rebuild"); set.all = {}; for (auto& a : set.args) a = {}; }
                if (bytes && !stoneFill(s, set.all, set.field.instances.data(), bytes, bytes, kStoneAddress, "stones.all")) set.field = {};
                ++set.built;
                fprintf(stderr, "[STONES] set=%d pieces=%zu regions=%zu runs=%zu sites=%zu cells=%d water=%.1f read_ms=%.0f place_ms=%.0f mb=%.1f\n", k, set.field.instances.size(), set.field.regions.size(), set.runs.size(), job->world.sites.size(), job->world.side, job->land.water, c.readMs, o.ms, double(bytes) / 1048576.0);
            }
        }
    };
    if (c.job && c.job->done) take();
    if (c.fieldVersion != version) {   // the places stand on other ground: none is drawn until the new ones are taken over (the buffers stay for the frames in flight)
        for (StoneSetState& set : c.set) { set.field = {}; set.runs.clear(); set.runFirst.clear(); set.sizes.clear(); }
    }
    if (!c.job && c.heightVersion != version && !s->materialFinal.empty()) {
        c.heightVersion = version;
        const auto job = std::make_shared<StoneJob>();
        job->version = version;
        const size_t cells = size_t(fine ? feed.visualSide : feed.mapSide);
        const float* h = static_cast<const float*>(fine ? static_cast<const void*>(feed.visualHeightCpu) : static_cast<const void*>(feed.heightCpu));
        job->heights.assign(h, h + cells * cells);
        job->weights = s->materialFinal;
        job->world = world;
        Land& g = job->land;
        g.h = job->heights.data();
        g.side = int(cells);
        g.spacing = fine ? 32.0f : 128.0f;
        g.half = feed.halfMap;
        g.water = feed.shorelineWaterElev;
        g.weights = job->weights.data(); g.w = static_cast<int>(s->materialW); g.hgt = static_cast<int>(s->materialH);
        g.left = s->colormapCookParams[0]; g.top = s->colormapCookParams[1]; g.inv = s->colormapCookParams[2];
        for (int k = 0; k < kSetCount; ++k)
            if (c.set[size_t(k)].packed) job->meshes[size_t(k)] = c.set[size_t(k)].meshes;
        c.job = job;
        std::thread([job] { stonePlace(job); }).detach();
        // Until it is ready the frame draws no stones.
        while (exact && !job->done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (job->done) take();
    }

    // Pick whole cells (a region of one size class, bounds made at load): no loop over stones. The list of draws of this
    // frame slot is kept while the camera has moved less than 2 m and has not turned.
    const float* m = feed.worldToClipGL;
    const float eye[3] = {-feed.cameraPosMC2[0], feed.cameraPosMC2[2], feed.cameraPosMC2[1]};
    const float focal = std::sqrt(m[0] * m[0] + m[4] * m[4] + m[8] * m[8]) * 0.5f * static_cast<float>(width);
    float plane[5][4], len[5];
    for (int k = 0; k < 4; ++k)
        for (int j = 0; j < 4; ++j) plane[k][j] = m[j * 4 + 3] + (k & 1 ? -1.0f : 1.0f) * m[j * 4 + (k >> 1)];
    for (int j = 0; j < 4; ++j) plane[4][j] = m[j * 4 + 3];
    for (int p = 0; p < 5; ++p) len[p] = std::sqrt(plane[p][0] * plane[p][0] + plane[p][1] * plane[p][1] + plane[p][2] * plane[p][2]);
    constexpr float kStill = 10.0f;   // wu: the margin the cells are tested with
    for (int k = 0; k < kSetCount; ++k) {
        StoneSetState& set = c.set[size_t(k)];
        if (!set.packed || set.field.instances.empty()) continue;
        StonePick& pick = set.pick[par];
        bool same = pick.built == set.built && std::fabs(pick.focal - focal) < 1.0f
            && std::hypot(std::hypot(eye[0] - pick.eye[0], eye[1] - pick.eye[1]), eye[2] - pick.eye[2]) < kStill;
        for (int p = 0; same && p < 5; ++p)
            same = (plane[p][0] * pick.normal[p][0] + plane[p][1] * pick.normal[p][1] + plane[p][2] * pick.normal[p][2]) > 0.99999f * len[p];
        if (!same) {
            ++g_stoneCpu.rebuilds;
            pick.built = set.built; pick.focal = focal;
            for (int i = 0; i < 3; ++i) pick.eye[i] = eye[i];
            for (int p = 0; p < 5; ++p)
                for (int i = 0; i < 3; ++i) pick.normal[p][i] = plane[p][i] / len[p];
            static std::vector<VkDrawIndirectCommand> solid, foot;
            static std::vector<std::pair<float, uint32_t>> seen;   // distance, region
            solid.clear(); foot.clear(); seen.clear();
            pick.pieces = 0; pick.tris = 0;
            for (size_t ri = 0; ri < set.field.regions.size(); ++ri) {
                const Region& r = set.field.regions[ri];
                bool out = false;
                for (int p = 0; p < 5 && !out; ++p) out = plane[p][0] * r.cx + plane[p][1] * r.cy + plane[p][2] * r.cz + plane[p][3] < -(r.radius + kStill) * len[p];
                if (out) continue;
                const float nearest = std::max(std::hypot(std::hypot(r.cx - eye[0], r.cy - eye[1]), r.cz - eye[2]) - r.radius - kStill, 50.0f);
                if (r.maxSize * focal / nearest < 1.5f) continue;   // its largest piece would be a pixel: the whole cell is left out
                seen.push_back({nearest, uint32_t(ri)});
            }
            std::sort(seen.begin(), seen.end());   // near cells first: what they cover is not shaded again
            for (const auto& [nearest, ri] : seen) {
                for (uint32_t n = set.runFirst[ri]; n < set.runFirst[ri + 1]; ++n) {
                    const StoneRun& run = set.runs[n];
                    const float* from = set.sizes.data() + run.first;
                    const auto atLeast = [&](float pixels) -> uint32_t {   // the run is sorted by size: how many are that large on screen
                        const float size = pixels * nearest / focal;
                        if (run.least >= size) return run.count;
                        if (run.largest < size) return 0;
                        return uint32_t(std::partition_point(from, from + run.count, [size](float s) { return s >= size; }) - from);
                    };
                    const float big = run.largest, px = big * focal / nearest;
                    const uint32_t count = atLeast(big < 0.95f ? 2.0f : 1.5f);
                    if (!count) continue;
                    // An average triangle of about 6 to 8 pixels: 260, 90, 28 and 8 triangles.
                    const Mesh& mesh = px > 46.0f ? set.meshes[run.mesh * kLods] : px > 27.0f ? set.meshes[run.mesh * kLods + 1]
                        : px > 14.0f ? set.meshes[run.mesh * kLods + 2] : set.tiny[run.mesh];
                    solid.push_back({mesh.count, count, mesh.first, run.first});
                    pick.tris += size_t(mesh.count / 3) * count;
                    pick.pieces += count;
                    const Mesh& disc = px > 24.0f ? set.feet[run.mesh] : set.feetFar[run.mesh];
                    if (const uint32_t contacts = atLeast(3.0f)) foot.push_back({disc.count, contacts, disc.first, run.first});   // a smaller one has none
                }
            }
            pick.solid = static_cast<uint32_t>(solid.size()); pick.foot = static_cast<uint32_t>(foot.size());
            solid.insert(solid.end(), foot.begin(), foot.end());
            const size_t capacity = set.runs.size() * 2 * sizeof(VkDrawIndirectCommand);
            const VkDeviceAddress inst = set.all.deviceAddress(), verts = set.verts.deviceAddress(), atlas = set.atlas.deviceAddress();
            const float own = kSets[k].own;
            const StoneHead heads[2] = {{inst, verts, atlas, focal, 0.0f, own, 0.0f}, {inst, verts, atlas, focal, 1.0f, own, 0.0f}};
            if ((!solid.empty() && !stoneFill(s, set.args[par], solid.data(), solid.size() * sizeof(VkDrawIndirectCommand), capacity, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, "stones.args"))
                || !stoneFill(s, set.heads[par], heads, sizeof(heads), sizeof(heads), kStoneAddress, "stones.heads")) { pick = {}; continue; }
            static int said = 0;
            if (pick.pieces && said++ % 200 == 0) vlog("[STONES] set=%d drawn=%zu draws=%u tris=%zu focal=%.0f", k, pick.pieces, pick.solid, pick.tris, focal);
        }
        if (!pick.solid) continue;
        StoneDraws::PerSet& out = d.set[size_t(k)];
        out.head = set.heads[par].deviceAddress(); out.footHead = out.head + sizeof(StoneHead);
        out.args = set.args[par].get(); out.solid = pick.solid; out.foot = pick.foot;
    }
    d.solid = s->sunSet && c.sunSolid ? c.sunSolid.get() : c.solid.get(); d.foot = c.foot.get(); d.layout = s->playout.get();
    g_stoneCpu.sample(g_stoneCpu.prepare, began);
    return d;
}

void stoneRecord(VkCommandBuffer cb, const StoneDraws& d) {
    if (std::all_of(d.set.begin(), d.set.end(), [](const StoneDraws::PerSet& p) { return !p.solid; })) return;
    const auto began = std::chrono::steady_clock::now();
    MC2_VK_GPU_SCOPE(scope, cb, "VKIsl.Terrain.Stones");
    mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.solid);
    for (const StoneDraws::PerSet& p : d.set) {
        if (!p.solid) continue;
        vkCmdPushConstants(cb, d.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(p.head), &p.head);
        vkCmdDrawIndirect(cb, p.args, 0, p.solid, sizeof(VkDrawIndirectCommand));
    }
    // The contacts after the stones: what a stone covers of its own disc fails the early depth test and is not shaded.
    mc2vk::infra::bind(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, d.foot);
    for (const StoneDraws::PerSet& p : d.set) {
        if (!p.foot) continue;
        vkCmdPushConstants(cb, d.layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(p.footHead), &p.footHead);
        vkCmdDrawIndirect(cb, p.args, p.solid * sizeof(VkDrawIndirectCommand), p.foot, sizeof(VkDrawIndirectCommand));
    }
    g_stoneCpu.sample(g_stoneCpu.record, began);
}
}  // namespace
