#include "doctest.h"
#include "water_chunk_frustum.h"
#include <random>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace wf = mc2::waterfrustum;

namespace {
// water_cull_pack.comp.slang triangleVisible: the rule the GPU cull admits a triangle by.
bool triangleVisible(const glm::vec4& a, const glm::vec4& b, const glm::vec4& c) {
    if (a.w <= 1e-4f && b.w <= 1e-4f && c.w <= 1e-4f) return false;
    if (a.w <= 1e-4f || b.w <= 1e-4f || c.w <= 1e-4f) return true;   // crosses the camera plane: the rasterizer clips
    if (a.x < -a.w && b.x < -b.w && c.x < -c.w) return false;
    if (a.x >  a.w && b.x >  b.w && c.x >  c.w) return false;
    if (a.y < -a.w && b.y < -b.w && c.y < -c.w) return false;
    if (a.y >  a.w && b.y >  b.w && c.y >  c.w) return false;
    return true;
}
glm::mat4 camera(const glm::vec3& eye, const glm::vec3& at) {
    return glm::perspective(glm::radians(40.0f), 16.0f / 9.0f, 1.0f, 8000.0f) * glm::lookAt(eye, at, glm::vec3(0, 0, 1));
}
// The rule before 0327316de: wholly outside one common plane, with no special case for a box that crosses the eye plane.
bool oldBoxOutside(const float* m, float minX, float minY, float maxX, float maxY, float elevation, float amplitude) {
    uint32_t outside = 31;
    for (uint32_t i = 0; i < 8; ++i)
        outside &= wf::outsideMask(m, (i & 1) ? maxX : minX, (i & 2) ? maxY : minY, elevation + ((i & 4) ? amplitude : -amplitude));
    return outside != 0;
}
}  // namespace

TEST_CASE("water chunk frustum: whenever the cull admits a quad, the box test of a box containing it does not reject it") {
    std::mt19937 rng(12345);
    std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
    int admitted = 0, oldWrong = 0;
    for (int trial = 0; trial < 3000; ++trial) {
        const glm::vec3 eye(unit(rng) * 2000, unit(rng) * 2000, 200 + 400 * (unit(rng) + 1));
        const glm::vec3 at(unit(rng) * 1500, unit(rng) * 1500, 0);
        if (glm::length(at - eye) < 1.0f) continue;
        const glm::mat4 m = camera(eye, at);
        const float elevation = unit(rng) * 20, amplitude = std::abs(unit(rng)) * 3;
        const float cx = unit(rng) * 1500, cy = unit(rng) * 1500, size = 8 + 600 * std::abs(unit(rng));
        glm::vec3 v[4];
        float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
        for (int i = 0; i < 4; ++i) {
            v[i] = glm::vec3(cx + ((i & 1) ? size : 0) * (1 + 0.2f * unit(rng)), cy + ((i & 2) ? size : 0) * (1 + 0.2f * unit(rng)),
                             elevation + (i & 1 ? amplitude : -amplitude));
            lo[0] = std::min(lo[0], v[i].x); hi[0] = std::max(hi[0], v[i].x);
            lo[1] = std::min(lo[1], v[i].y); hi[1] = std::max(hi[1], v[i].y);
        }
        const glm::vec4 c[4] = {m * glm::vec4(v[0], 1), m * glm::vec4(v[1], 1), m * glm::vec4(v[2], 1), m * glm::vec4(v[3], 1)};
        const bool gpu = triangleVisible(c[0], c[1], c[2]) || triangleVisible(c[0], c[2], c[3]);
        if (!gpu) continue;
        ++admitted;
        CHECK_FALSE(wf::boxOutside(glm::value_ptr(m), lo[0], lo[1], hi[0], hi[1], elevation, amplitude));
        oldWrong += oldBoxOutside(glm::value_ptr(m), lo[0], lo[1], hi[0], hi[1], elevation, amplitude);
    }
    CHECK(admitted > 200);
    CHECK(oldWrong > 0);   // the sweep reaches boxes the old rule wrongly rejected, so it fails if the eye-plane rule is lost
}

TEST_CASE("water chunk frustum: behind the camera is outside, across the near plane is not") {
    const glm::mat4 m = camera(glm::vec3(0, 0, 100), glm::vec3(0, 500, 0));
    CHECK(wf::boxOutside(glm::value_ptr(m), -50, -900, 50, -600, 0, 2));      // wholly behind the eye
    CHECK_FALSE(wf::boxOutside(glm::value_ptr(m), -50, -300, 50, 300, 0, 2));  // straddles the eye plane
    CHECK_FALSE(wf::boxOutside(glm::value_ptr(m), -20, 300, 20, 360, 0, 2));   // straight ahead
    CHECK(wf::boxOutside(glm::value_ptr(m), 5000, 300, 5100, 360, 0, 2));      // far off to the side
    // Off to the right and straddling the eye plane: every corner is right of its own w, but the corners behind the eye
    // have a flipped sign, so the old common-plane rule rejected a box the GPU cull admits.
    CHECK(oldBoxOutside(glm::value_ptr(m), 300, -50, 400, 50, 0, 2));
    CHECK_FALSE(wf::boxOutside(glm::value_ptr(m), 300, -50, 400, 50, 0, 2));
}

TEST_CASE("water cull: a triangle crossing the camera plane is admitted, one wholly behind is not") {
    const glm::vec4 front(0.0f, 0.0f, 0.5f, 1.0f), behindLeft(-9.0f, 0.0f, 0.5f, -1.0f), behindRight(9.0f, 0.0f, 0.5f, -2.0f);
    CHECK(triangleVisible(front, behindLeft, behindRight));        // x < -w would flip for w < 0 and drop it
    CHECK(triangleVisible(front, front, behindLeft));
    CHECK_FALSE(triangleVisible(behindLeft, behindRight, behindLeft));
}

TEST_CASE("water chunk frustum: any-chunk walk ignores empty chunks and an empty list") {
    struct Chunk { float minX, minY, maxX, maxY; std::vector<int> recipes; };
    const glm::mat4 m = camera(glm::vec3(0, 0, 100), glm::vec3(0, 500, 0));
    CHECK_FALSE(wf::anyChunkInView(glm::value_ptr(m), std::vector<Chunk>{}, 0, 2));
    CHECK_FALSE(wf::anyChunkInView(glm::value_ptr(m), std::vector<Chunk>{{-20, 300, 20, 360, {}}}, 0, 2));        // in view but empty
    CHECK_FALSE(wf::anyChunkInView(glm::value_ptr(m), std::vector<Chunk>{{-50, -900, 50, -600, {1}}}, 0, 2));      // behind
    CHECK(wf::anyChunkInView(glm::value_ptr(m), std::vector<Chunk>{{-50, -900, 50, -600, {1}}, {-20, 300, 20, 360, {1}}}, 0, 2));
}

TEST_CASE("water: a map whose water level is below all its terrain is dry (DarkRain torrin)") {
    struct V { unsigned char water; };
    const V dry[] = {{0x00}, {0x40}, {0x80}, {0xC0}};      // anim markers only, no underwater bit
    const V wet[] = {{0x40}, {0x81}, {0x00}};
    CHECK_FALSE(wf::anyWaterVertex(dry));
    CHECK(wf::anyWaterVertex(wet));
    CHECK_FALSE(wf::anyWaterVertex(std::span{wet, size_t{0}}));
}

TEST_CASE("water counts: a tile wet by its own heights is Wet, a neighbour-only one is Low or High by its ground") {
    const float dryAbove = 1.25f * (0.9f + 0.5f);
    CHECK(wf::tileKind(false, 17.65f, dryAbove) == wf::TileKind::Wet);
    CHECK(wf::tileKind(true, 17.65f, dryAbove) == wf::TileKind::NeighbourHigh);
    CHECK(wf::tileKind(true, 2.0f, dryAbove) == wf::TileKind::NeighbourLow);
}
