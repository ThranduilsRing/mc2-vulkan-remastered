// ACCESS-07 Reduce flashes: the pure brightness helpers the explosion lights and the VFX bridge read (code/access_flash.h).
#include "doctest.h"
#include "../../code/access_flash.h"
#include "particles/spec.h"
#include "particles/batcher.h"

namespace ma = mc2::access;
using mc2::particles::GpuParticle;
using mc2::particles::GroupInfo;

namespace {
GpuParticle white() {
    GpuParticle p{};
    p.color[0] = p.color[1] = p.color[2] = 1.0f;
    p.color[3] = 0.8f;
    return p;
}
GroupInfo group(unsigned start, unsigned count, int blend) {
    GroupInfo g{};
    g.start = start; g.count = count; g.blendMode = blend;
    return g;
}
}  // namespace

TEST_CASE("access flash/off is exactly 1: the default game draws the same light") {
    CHECK(ma::flashScale(false) == 1.0f);
    CHECK(ma::flashScale(true) == ma::kReducedFlash);
    CHECK(ma::kReducedFlash > 0.0f);   // the effect still shows
    CHECK(ma::kReducedFlash < 0.5f);
}

TEST_CASE("access flash/only additive groups dim; alpha smoke, alpha channel and out-of-range groups are untouched") {
    GpuParticle recs[6] = {white(), white(), white(), white(), white(), white()};
    const GroupInfo groups[] = {group(0, 2, 0), group(2, 2, 1), group(4, 9, 2)};   // last group overruns count: clipped
    const unsigned dimmed = ma::dimFlashes(recs, 6u, groups, 3u, 0.5f);
    CHECK(dimmed == 4u);
    for (int i = 0; i < 2; ++i) CHECK(recs[i].color[0] == 1.0f);
    for (int i = 2; i < 6; ++i) {
        CHECK(recs[i].color[0] == 0.5f);
        CHECK(recs[i].color[1] == 0.5f);
        CHECK(recs[i].color[2] == 0.5f);
    }
    for (const auto& r : recs) CHECK(r.color[3] == 0.8f);
    const GroupInfo past[] = {group(10, 3, 1)};
    CHECK(ma::dimFlashes(recs, 6u, past, 1u, 0.5f) == 0u);
    CHECK(ma::dimFlashes(recs, 6u, static_cast<const GroupInfo*>(nullptr), 1u, 0.5f) == 0u);
}
