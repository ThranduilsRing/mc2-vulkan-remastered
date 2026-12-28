// Pipeline warm-up manifest checks: a malformed SPIR-V header never reads past the module, and a compute recipe must carry exactly one compute stage.
#include "doctest.h"

#include "vk_pipeline_warm_checks.h"

using namespace mc2vk::warm;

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

TEST_CASE("stage shape: a graphics recipe needs a stage and no compute stage") {
    CHECK(stageShapeProblem(false, {}) != nullptr);
    CHECK(stageShapeProblem(false, {kStageVertexBit, kStageComputeBit}) != nullptr);
    CHECK(stageShapeProblem(false, {kStageVertexBit, kStageFragmentBit}) == nullptr);
}
