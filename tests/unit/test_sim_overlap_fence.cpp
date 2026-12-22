// Astra HIGH #26: the audit >= 2 render fence must be armed for every kicked job, even one that finishes before
// beginFrameDraw() checks g_inFlight; otherwise live-sim reads on Main escape the timing-independent audit.
#include "doctest.h"
#include "../../mclib/sim_overlap.h"
#include "mission_warmup.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include <atomic>
#include <chrono>
#include <thread>

namespace {
void kickFastJob() {
    mc2::overlap::runOnWorker([] {});
    // The worker finishes before the kick returns: the window the old in-flight check lost.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (mc2::overlap::jobInFlight() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
}
void joinJob() { mc2::overlap::waitWorker(); }
}

TEST_CASE("sim_overlap/fence_armed_for_job_finished_before_beginFrameDraw") {
    mc2::gate::ScopedOverride<"MC2_SIM_OVERLAP_AUDIT"> audit("2");
    mc2::warmup::reset();   // an earlier case may leave a warm-up open: a warm-up frame kicks nothing
    mc2::overlap::installHooks({kickFastJob, joinJob});
    mc2::overlap::beginFrameDraw();
    REQUIRE_FALSE(mc2::overlap::jobInFlight());
    CHECK(mc2::overlap::g_renderFence.load());
    mc2::overlap::joinTail();
    CHECK_FALSE(mc2::overlap::g_renderFence.load());
    // No job kicked: the fence stays down.
    mc2::overlap::installHooks({[] {}, joinJob});
    mc2::overlap::beginFrameDraw();
    CHECK_FALSE(mc2::overlap::g_renderFence.load());
    mc2::overlap::joinTail();
    mc2::overlap::installHooks({});
}
