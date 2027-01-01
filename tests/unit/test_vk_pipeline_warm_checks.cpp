// Pipeline warm-up manifest checks: a malformed SPIR-V header never reads past the module, and a compute recipe must carry exactly one compute stage.
#include "doctest.h"

#include "vk_pipeline_warm_checks.h"
#include "vk_render_infra.h"
#include "test_repo_root.h"

#include <fstream>
#include <iterator>
#include <string>

using namespace mc2vk::warm;

namespace {
std::string readSource(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + rel, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("late replay (1574 MED 7): a worker's filled cache is marked for the shutdown save") {
    // The worker and the cache owner need Vulkan, so this pins the wiring: infra registers a mark that sets its dirty flag under its mutex,
    // and the worker calls it after a successful replay, outside the pool lock.
    const std::string infra = readSource("/GameOS/gameos/vk_render_infra.cpp");
    const auto hook = infra.find("mc2vk::warm::setCacheFilled([] {");
    REQUIRE(hook != std::string::npos);
    const std::string mark = infra.substr(hook, infra.find('\n', hook) - hook);
    CHECK(mark.find("std::lock_guard l(st.mutex); st.dirty=true;") != std::string::npos);
    const std::string warm = readSource("/GameOS/gameos/vk_pipeline_warm.cpp");
    const auto replay = warm.find("const VkPipeline pipe = replay(p, *job->e);");
    REQUIRE(replay != std::string::npos);
    const auto notify = warm.find("p.cv.notify_all();", replay);
    const auto call = warm.find("ok && mark) mark();", replay);
    REQUIRE(call != std::string::npos);
    CHECK(notify < call);   // after the pool lock's scope closed
    CHECK(call < warm.find("std::optional<uint64_t> loadManifest(", replay));   // still inside the worker loop
}

TEST_CASE("pipeline pool respects affinity, reserves load cores and bounds driver concurrency") {
    CHECK(workerBudget(0) == 0);
    CHECK(workerBudget(1) == 1);   // a small PC still gets one worker, never all compiles on the main thread
    CHECK(workerBudget(2) == 1);
    CHECK(workerBudget(3) == 1);
    CHECK(workerBudget(6) == 4);
    CHECK(workerBudget(10) == 8);
    CHECK(workerBudget(64) == 12);
}
TEST_CASE("main claim cancels pending work but never steals a running compile") {
    ReplaySlot<int> queued, worker;
    CHECK(queued.claimPending());
    CHECK_FALSE(queued.pending());
    CHECK_FALSE(queued.claimPending());
    CHECK(queued.take() == 0);
    worker.begin();
    CHECK_FALSE(worker.claimPending());
    CHECK(worker.running());
    worker.finish(42);
    CHECK_FALSE(worker.running());
    CHECK_FALSE(worker.pending());
    CHECK(worker.take() == 42);
    CHECK(worker.take() == 0);
    ReplaySlot<int> failed;
    failed.begin();
    failed.finish(0);
    CHECK_FALSE(failed.running());
    CHECK(failed.take() == 0);
}

TEST_CASE("an optional shader consumes no worker until requested, even on repeated polls") {
    ReplaySlot<int> slot;
    slot.defer();
    CHECK_FALSE(slot.pending());
    CHECK(slot.request());
    CHECK(slot.pending());
    CHECK_FALSE(slot.request());
    slot.begin();
    CHECK_FALSE(slot.request());
    slot.finish(17);
    CHECK_FALSE(slot.request());
    CHECK(slot.take() == 17);
    CHECK_FALSE(slot.request());
    ReplaySlot<int> synchronous;
    synchronous.defer();
    CHECK(synchronous.claimPending());
    CHECK_FALSE(synchronous.request());
}

static std::vector<uint32_t> header() { return {0x07230203u, 0x00010500u, 0, 100, 0}; }
static uint32_t ins(uint32_t op, uint32_t words) { return (words << 16) | op; }

TEST_CASE("spv scan: capability and extension header of a well-formed module") {
    auto w = header();
    w.push_back(ins(17, 2)); w.push_back(1);
    w.push_back(ins(14, 3)); w.push_back(0); w.push_back(1);
    const SpvReq r = scanSpv(w);
    CHECK(r.ok);
    REQUIRE(r.caps.size() == 1);
    CHECK(r.caps[0] == 1);
}

TEST_CASE("spv scan: a module ending in a one-word OpCapability is malformed and reads nothing past the vector") {
    auto w = header();
    w.push_back(ins(17, 2)); w.push_back(1);
    w.push_back(0x00010011u);   // OpCapability, word count 1: its operand would be w[size]
    w.shrink_to_fit();
    const SpvReq r = scanSpv(w);
    CHECK_FALSE(r.ok);
    CHECK(r.caps.size() == 1);   // only the well-formed capability before it
}

TEST_CASE("spv scan: truncated modules are malformed") {
    CHECK_FALSE(scanSpv({}).ok);
    CHECK_FALSE(scanSpv({0x07230203u, 0, 0}).ok);
    auto w = header();
    w.push_back(ins(17, 4)); w.push_back(1);   // claims four words, only two present
    CHECK_FALSE(scanSpv(w).ok);
    auto z = header();
    z.push_back(0);   // zero word count
    CHECK_FALSE(scanSpv(z).ok);
    auto noModel = header();
    noModel.push_back(ins(17, 2)); noModel.push_back(1);   // never reaches OpMemoryModel
    CHECK_FALSE(scanSpv(noModel).ok);
}

TEST_CASE("stage shape: a compute recipe needs exactly one compute stage") {
    CHECK(stageShapeProblem(true, {}) != nullptr);                                  // zero stages: stages[0] would be out of range
    CHECK(stageShapeProblem(true, {kStageComputeBit, kStageComputeBit}) != nullptr);
    CHECK(stageShapeProblem(true, {kStageVertexBit}) != nullptr);
    CHECK(stageShapeProblem(true, {kStageComputeBit}) == nullptr);
}

TEST_CASE("damaged recipe: a stored pointer or a count past its array is refused") {
    const int live = 0;
    CHECK(recordShapeProblem({nullptr, nullptr}, {{2, 2}, {0, 0}}) == nullptr);
    CHECK(recordShapeProblem({nullptr, &live}, {{2, 2}}) != nullptr);     // a rasterization pNext from the file
    CHECK(recordShapeProblem({nullptr}, {{3, 2}}) != nullptr);           // three vertex attributes, two stored
    CHECK(recordShapeProblem({nullptr}, {{4, 0, true}}) == nullptr);     // a dynamic viewport list: count, no elements
    CHECK(recordShapeProblem({nullptr}, {{4, 1, true}}) != nullptr);
    struct Map { uint32_t constantID, offset; size_t size; };
    CHECK(specializationFits(std::vector<Map>{{0, 0, 4}, {1, 4, 4}}, 8));
    CHECK_FALSE(specializationFits(std::vector<Map>{{0, 6, 4}}, 8));
    CHECK_FALSE(specializationFits(std::vector<Map>{{0, 4, SIZE_MAX}}, 8));
    CHECK(attachmentFits(~0u, 0));
    CHECK(attachmentFits(1, 2));
    CHECK_FALSE(attachmentFits(2, 2));
}

TEST_CASE("damaged recipe: shader bytes must give their id") {
    CHECK(spvId({}) == 14695981039346656037ull);   // FNV-1a 64 offset basis, as vk_render_infra.cpp hashBytes
    const std::vector<uint32_t> code = header();
    auto flipped = code;
    flipped[3] ^= 1u;
    CHECK(spvId(code) == spvId(header()));
    CHECK(spvId(code) != spvId(flipped));
}

TEST_CASE("stage shape: a graphics recipe needs a stage and no compute stage") {
    CHECK(stageShapeProblem(false, {}) != nullptr);
    CHECK(stageShapeProblem(false, {kStageVertexBit, kStageComputeBit}) != nullptr);
    CHECK(stageShapeProblem(false, {kStageVertexBit, kStageFragmentBit}) == nullptr);
}

TEST_CASE("warm recipes: empty binding flags are never chained; a recorded deferred pipeline is woken") {
    const std::string warm = readSource("/GameOS/gameos/vk_pipeline_warm.cpp");
    CHECK(warm.find("desc.hasBf = f->bindingCount ? 1 : 0;") != std::string::npos);
    CHECK(warm.find("if (s.hasBf && s.bf.size() != s.bindings.size())") != std::string::npos);
    CHECK(warm.find("if (sd.hasBf && !sd.bf.empty())") != std::string::npos);
    CHECK(warm.find("if (job.slot.request()) p.work.push_back(&job);") != std::string::npos);
    CHECK(warm.find("origCreateSet = nullptr; origDestroySet = nullptr; origCreateLayout = nullptr; origDestroyLayout = nullptr; origCreatePass = nullptr; origDestroyPass = nullptr;") != std::string::npos);
    CHECK(warm.find("[VK_BG_PIPE v1] hook install skipped: missing Vulkan entry point") != std::string::npos);
}

TEST_CASE("recipe key: a dynamic viewport or scissor value is dropped, a static one stays") {
    // VK_DYNAMIC_STATE_VIEWPORT = 0, VK_DYNAMIC_STATE_SCISSOR = 1. Two window sizes must give one recipe when both states are dynamic.
    struct Rect { int w, h; };
    std::vector<Rect> vpA{{854, 480}}, scA{{854, 480}}, vpB{{1920, 1080}}, scB{{1920, 1080}};
    const std::vector<int> both{0, 1}, viewportOnly{0}, none;
    dropDynamicViewportState(both, vpA, scA);
    dropDynamicViewportState(both, vpB, scB);
    CHECK(vpA.empty()); CHECK(scA.empty()); CHECK(vpB.empty()); CHECK(scB.empty());
    std::vector<Rect> vp{{1, 1}}, sc{{2, 2}};
    dropDynamicViewportState(viewportOnly, vp, sc);
    CHECK(vp.empty()); CHECK(sc.size() == 1);   // a static scissor still makes the window size part of the key
    std::vector<Rect> vp2{{1, 1}}, sc2{{2, 2}};
    dropDynamicViewportState(none, vp2, sc2);
    CHECK(vp2.size() == 1); CHECK(sc2.size() == 1);
}

TEST_CASE("start filter: only a scene pass of the other preset's formats is left out of the queue") {
    constexpr int kRgba16f = 97, kB10g11r11 = 122, kRgba8 = 37, kBgra8 = 44;   // any distinct format values
    const std::initializer_list<int> sceneColour{kRgba16f, kB10g11r11};
    // High run: RGBA16F + RGBA8.
    CHECK_FALSE(otherPresetScene<int>({kRgba16f, kRgba8}, kRgba16f, kRgba8, sceneColour));
    CHECK(otherPresetScene<int>({kB10g11r11, kRgba8}, kRgba16f, kRgba8, sceneColour));
    // Low run: the RGBA16F set is the other preset's.
    CHECK_FALSE(otherPresetScene<int>({kB10g11r11, kRgba8}, kB10g11r11, kRgba8, sceneColour));
    CHECK(otherPresetScene<int>({kRgba16f, kRgba8}, kB10g11r11, kRgba8, sceneColour));
    // A pass that is not a scene pass (one attachment, a swapchain format) is always queued.
    CHECK_FALSE(otherPresetScene<int>({kBgra8}, kB10g11r11, kRgba8, sceneColour));
    CHECK_FALSE(otherPresetScene<int>({kBgra8, kRgba8}, kB10g11r11, kRgba8, sceneColour));
}

TEST_CASE("list use: own list trusted, foreign list skipped, seed validated except on Intel") {
    constexpr uint32_t kIntel = 0x8086, kNvidia = 0x10DE;
    CHECK(listUse(false, false, 7, 7, kNvidia) == ListUse::Trusted);
    CHECK(listUse(false, false, 7, 8, kNvidia) == ListUse::Skip);
    CHECK(listUse(false, false, 7, 8, kIntel) == ListUse::Skip);
    CHECK(listUse(false, true, 8, 8, kNvidia) == ListUse::Validate);   // this device's list of an older build
    CHECK(listUse(false, true, 7, 8, kNvidia) == ListUse::Skip);       // another chip's list of an older build
    CHECK(listUse(false, true, 7, 8, kIntel) == ListUse::Skip);
    CHECK(listUse(true, true, 7, 8, kIntel) == ListUse::Skip);         // the seed, stale or not
    CHECK(listUse(true, false, 7, 8, kNvidia) == ListUse::Validate);
    CHECK(listUse(true, false, 7, 7, kIntel) == ListUse::Skip);
}

TEST_CASE("shader request file: polled only when the hot-reload switch is on") {
    CHECK_FALSE(mc2vk::infra::pollsReloadRequestFile(false));
    CHECK(mc2vk::infra::pollsReloadRequestFile(true));
    // frame() must route reload() through the decision, so a player's build never opens the file.
    const std::string infra = readSource("/GameOS/gameos/vk_render_infra.cpp");
    CHECK(infra.find("if(pollsReloadRequestFile(hotReload)) reload();") != std::string::npos);
    CHECK(infra.find("reload(); applyModuleRequest();") == std::string::npos);
}
