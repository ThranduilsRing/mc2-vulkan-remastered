#include "doctest.h"
#include "water_planar_view.h"
#include "water_planar_terrain.h"
#include "water_planar_props.h"
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace wp = mc2::waterplanar;

TEST_CASE("water planar: weather ratio includes terrain rain multiplier") {
    const float baked = wp::weatherLight(60, 20, 0.6f);
    const float current = wp::weatherLight(45, 15, 0.8f);
    CHECK(current / baked == doctest::Approx(1.0f));
    CHECK(wp::weatherLight(60, 20, 1.5f) == 80);
    CHECK(wp::weatherLight(60, 20, 0) == 0);
    CHECK(wp::weatherLight(0, 0, 0.8f) == 0);
}

TEST_CASE("water planar: padded scissor covers ripple and bilinear lookup bounds") {
    const float bounds[4]{-0.5f,-0.25f,0.25f,0.5f};
    for (const auto size : {std::array<int,2>{1280,720}, std::array<int,2>{1920,1080}, std::array<int,2>{3840,2160},
                            std::array<int,2>{1,1}, std::array<int,2>{1279,719}}) {
        const auto pixels=wp::paddedPixels(bounds,size[0],size[1]);
        for (int axis=0;axis<2;++axis) {
            const float reach = axis == 0 ? 0.03f + 0.20f * 0.16f : 0.03f + 0.20f * 0.352f + 3.5f * 0.0125f;
            for (const float offset : {-reach, reach}) {
                const float lo=(bounds[axis]*0.5f+0.5f+offset)*size[axis];
                const float hi=(bounds[axis+2]*0.5f+0.5f+offset)*size[axis];
                CHECK(pixels[axis]<=std::max(0,static_cast<int>(std::floor(lo-0.5f))));
                CHECK(pixels[axis+2]>=std::min(size[axis],static_cast<int>(std::ceil(hi+0.5f))));
            }
        }
    }
    const float full[4]{-10,-10,10,10};
    CHECK(wp::paddedPixels(full,3840,2160)==std::array<int,4>{0,0,3840,2160});
}

namespace {
// These adapters describe the old screen-sized path when this test file alone
// is applied to origin/main. RED must be an assertion, not a missing-symbol error.
int mirrorSize(int size, int axis, int mode) {
#ifdef WP_LOOKUP_REACH
    return wp::wp_live_size(size, axis, mode);
#else
    (void)axis; (void)mode;
    return ((size + wp::WP_LIVE_DIVISOR - 1) / wp::WP_LIVE_DIVISOR) * wp::WP_LIVE_DIVISOR;
#endif
}
int mirrorRim(int size, int axis, int mode) {
#ifdef WP_LOOKUP_REACH
    return wp::wp_rim_pixels(size, axis, mode);
#else
    (void)size; (void)axis; (void)mode;
    return 0;
#endif
}
int maskRadius(int size, int axis) {
#ifdef WP_LOOKUP_REACH
    return wp::wp_mask_radius(size, axis);
#else
    (void)axis;
    return (static_cast<int>(std::ceil(size * 0.009f)) + 8) / 8;
#endif
}
std::array<int,4> mirrorPixels(const float* bounds, int w, int h, int mode) {
#ifdef WP_LOOKUP_REACH
    return wp::livePixels(bounds,w,h,mode);
#else
    (void)mode;
    return wp::paddedPixels(bounds,w,h);
#endif
}
void mirrorTransform(wp::NdcRect& rect, int w, int h, int mode) {
#ifdef WP_LOOKUP_REACH
    rect.scaleX = static_cast<float>(w) / mirrorSize(w,0,mode);
    rect.scaleY = static_cast<float>(h) / mirrorSize(h,1,mode);
    rect.biasX = static_cast<float>(w+2*mirrorRim(w,0,mode)) / mirrorSize(w,0,mode)-1;
    rect.biasY = static_cast<float>(h+2*mirrorRim(h,1,mode)) / mirrorSize(h,1,mode)-1;
#else
    (void)rect; (void)w; (void)h; (void)mode;
#endif
}
std::string planarSource(const char* path) {
    std::ifstream in(std::filesystem::path(MC2_REPO_ROOT) / path);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

TEST_CASE("water planar: all eight bell taps fit the rim scissor and wet mask") {
    constexpr float reach[2]{0.03f + 0.20f*0.16f, 0.03f + 0.20f*0.352f + 3.5f*0.0125f};
    for (const auto size : {std::array<int,2>{1280,720}, std::array<int,2>{1920,1080},
                            std::array<int,2>{3840,2160}, std::array<int,2>{1279,719}, std::array<int,2>{720,1280}}) {
        for (int mode : {0,1}) {
            const float bounds[4]{-1,-1,1,1};
            const auto pixels = mirrorPixels(bounds,size[0],size[1],mode);
            for (int axis = 0; axis < 2; ++axis) {
                const int n = size[axis], rim = mirrorRim(n,axis,mode), full = mirrorSize(n,axis,mode);
                CHECK(full % wp::WP_LIVE_DIVISOR == 0);
                CHECK(rim % wp::WP_LIVE_DIVISOR == 0);
                if (mode == 1) CHECK(rim >= std::ceil(n * 0.15f));
                for (float water : {0.5f, 7.5f, n*0.5f, n-7.5f, n-0.5f}) {
                    for (int tap = 0; tap < 8; ++tap) for (float sign : {-1.0f,1.0f}) {
                        const float shift = axis == 0 ? sign*reach[0] : sign*(0.03f+0.20f*0.352f)+(tap-3.5f)*0.0125f;
                        const float sample = (water + shift*n + rim) / wp::WP_LIVE_DIVISOR - 0.5f;
                        // Both neighbours of the actual bilinear footprint must be drawn.
                        for (int p : {static_cast<int>(std::floor(sample)), static_cast<int>(std::floor(sample))+1}) {
                            CHECK(p >= 0); CHECK(p < full/wp::WP_LIVE_DIVISOR);
                            CHECK(p*wp::WP_LIVE_DIVISOR >= pixels[axis]/wp::WP_LIVE_DIVISOR*wp::WP_LIVE_DIVISOR);
                            CHECK(p < (pixels[axis+2]+wp::WP_LIVE_DIVISOR-1)/wp::WP_LIVE_DIVISOR);
                            // Depth expansion clamps rim coordinates into the scene grid.
                            // This may overdraw the rim, but cannot lose a contributing tap.
                            const int block = std::clamp(p*wp::WP_LIVE_DIVISOR-rim,0,n-1)/8;
                            CHECK(std::abs(block-static_cast<int>(water)/8) <= maskRadius(n,axis));
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("water planar: low camera cull contains shifted samples outside the old screen") {
    for (int h : {720,1080,2160}) for (float angle : {5.0f,12.0f,25.0f}) {
        const int w=h*16/9;
        const glm::vec3 eye{0,-5000,5000*std::tan(glm::radians(angle))};
        const glm::mat4 main = glm::perspective(glm::radians(55.0f),float(w)/h,1.0f,50000.0f)
            * glm::lookAt(eye,glm::vec3(0),glm::vec3(0,0,1));
        const wp::View original(glm::value_ptr(main),0);
        const auto inverse = glm::inverse(glm::make_mat4(original.worldToClip.data()));
        const float bounds[4]{-0.98f,-0.8f,0.98f,-0.6f};
        const auto pixels=mirrorPixels(bounds,w,h,0);
        const int d=wp::WP_LIVE_DIVISOR;
        auto rect=wp::scissorNdcRect(pixels[0]/d,pixels[1]/d,
            (pixels[2]+d-1)/d-pixels[0]/d,(pixels[3]+d-1)/d-pixels[1]/d,mirrorSize(w,0,0)/d,mirrorSize(h,1,0)/d);
        mirrorTransform(rect,w,h,0);
        const wp::View reflected(glm::value_ptr(main),0,&rect);
        int checked=0;
        for (float x : {-0.98f,0.98f}) for (float y : {-0.8f,-0.6f})
            for (float dx : {-0.062f,0.062f}) for (float dy : {-0.14415f,0.14415f}) {
                glm::vec4 world=inverse*glm::vec4(x+2*dx,y+2*dy,0.9998f,1);
                world/=world.w;
                REQUIRE(world.z > 0); // the original (unmirrored) terrain/prop is above water
                const std::array<float,3> point{world.x,world.y,world.z};
                CHECK(reflected.intersects(point,point));
                const glm::vec4 clip=glm::make_mat4(reflected.worldToClip.data())*world;
                CHECK(std::abs(clip.x/clip.w)<=1); CHECK(std::abs(clip.y/clip.w)<=1);
                ++checked;
            }
        CHECK(checked==16);
    }
}

TEST_CASE("water planar: production and reference keep the same texel grid at odd sizes") {
    const glm::mat4 main{{2,1,3,4},{5,7,11,13},{17,19,23,29},{31,37,41,43}};
    const wp::View original(glm::value_ptr(main),350);
    for (const auto size : {std::array<int,2>{1280,720},std::array<int,2>{1279,719},std::array<int,2>{3841,2161}}) {
        for (int mode : {0,1}) {
            wp::NdcRect rect{-1,-1,1,1};
            mirrorTransform(rect,size[0],size[1],mode);
            const wp::View enlarged(glm::value_ptr(main),350,&rect);
            for (glm::vec4 world : {glm::vec4(1,2,351,1),glm::vec4(-5,4,400,1)}) {
                const auto a=glm::make_mat4(original.worldToClip.data())*world;
                const auto b=glm::make_mat4(enlarged.worldToClip.data())*world;
                CHECK(a.z==b.z); CHECK(a.w==b.w); // production never changes near/far
                for (int axis=0;axis<2;++axis) {
                    const float pixel=(b[axis]/b.w*.5f+.5f)*mirrorSize(size[axis],axis,mode)-mirrorRim(size[axis],axis,mode);
                    const float expected=(a[axis]/a.w*.5f+.5f)*size[axis];
                    CHECK(pixel==doctest::Approx(expected).epsilon(0.00001));
                }
            }
        }
    }
}

TEST_CASE("water planar: reference retains every CPU candidate without changing the bake") {
    wp::NdcRect rect{-1,-1,1,1};
#ifdef WP_LOOKUP_REACH
    const wp::LimitDebug normal{7}, referenceFlags{503};
    CHECK_FALSE(normal.reference()); CHECK_FALSE(normal.noScissor()); CHECK_FALSE(normal.noMask());
    CHECK_FALSE(normal.keepTerrain()); CHECK_FALSE(normal.keepProps());
    CHECK(referenceFlags.reference()); CHECK(referenceFlags.noScissor()); CHECK(referenceFlags.noMask());
    CHECK(referenceFlags.keepTerrain()); CHECK(referenceFlags.keepProps());
    CHECK_FALSE(referenceFlags.noNear()); CHECK_FALSE(referenceFlags.noFar());
    CHECK(wp::LimitDebug{2055}.rimMode()==2);
    rect.keepAll=referenceFlags.keepTerrain();
#endif
    const glm::mat4 main(1);
    const wp::View reference(glm::value_ptr(main),0,&rect), bake(glm::value_ptr(main),0);
    CHECK(reference.intersects({20,30,-100},{21,31,-90}));
    CHECK_FALSE(bake.intersects({20,30,-100},{21,31,-90}));
    const auto host=planarSource("GameOS/gameos/vulkan_water_island_run.cpp");
    CHECK(host.find("if (!limits.noMask())")!=std::string::npos);
    CHECK(host.find("target.keepAll = limits.keepProps()")!=std::string::npos);
    CHECK(host.find("if (limits.noScissor())")!=std::string::npos);
}

TEST_CASE("water planar: depth attribution switches preserve ordering and isolate clip faces") {
    wp::NdcRect nearRect{-1,-1,1,1}, farRect=nearRect;
#ifdef WP_LOOKUP_REACH
    nearRect.noNear=wp::LimitDebug{519}.noNear();
    farRect.noFar=wp::LimitDebug{1031}.noFar();
#endif
    glm::mat4 main(1);
    main[2][2]=0.001f; main[3][2]=2;
    const wp::View normal(glm::value_ptr(main),0), nearView(glm::value_ptr(main),0,&nearRect), farView(glm::value_ptr(main),0,&farRect);
    CHECK_FALSE(normal.intersects({0,0,1},{0,0,1})); // depth 1.999: before reverse-Z near
    CHECK(nearView.intersects({0,0,1},{0,0,1}));
    CHECK_FALSE(normal.intersects({0,0,2000.05f},{0,0,2000.05f})); // depth just below zero
    CHECK(farView.intersects({0,0,2000.05f},{0,0,2000.05f}));
    CHECK_FALSE(nearView.intersects({0,0,2001},{0,0,2001})); // near switch retains far cull
    CHECK_FALSE(farView.intersects({0,0,1},{0,0,1})); // far switch retains near cull
    const auto depth=[](const wp::View& view,float z) {
        const auto clip=glm::make_mat4(view.worldToClip.data())*glm::vec4(0,0,z,1);
        return clip.z/clip.w;
    };
    CHECK(depth(nearView,1)>depth(nearView,2));
    CHECK(depth(farView,1000)>depth(farView,1500));
    CHECK(depth(nearView,1)<1); CHECK(depth(farView,2000.05f)>0);
}

TEST_CASE("water planar: fast bounded dilation composes to the whole lookup reach") {
    // Compare the bounded-step implementation to an independent direct OR for
    // every position, with impulses at edges and across tile/block boundaries.
    for (int size : {720,1080,2160,3840,7680}) for (int axis : {0,1}) {
        const int radius=maskRadius(size,axis), n=(size+7)/8;
        std::vector<int> flags(n,0);
        for (int p : {0,7,15,16,n/2,n-1}) flags[p]=1;
        const auto original=flags;
        int steps=0;
        for (int left=radius; left>0; left-=8) {
            const int r=std::min(8,left);
            auto next=flags;
            for (int p=0;p<n;++p) {
                next[p]=0;
                for (int k=-r;k<=r;++k) next[p]|=flags[std::clamp(p+k,0,n-1)];
            }
            flags=std::move(next); ++steps;
        }
        for (int p=0;p<n;++p) {
            int expected=0;
            for (int k=-radius;k<=radius;++k) expected|=original[std::clamp(p+k,0,n-1)];
            CHECK(flags[p]==expected);
        }
        CHECK(steps==(radius+7)/8);
        int plane=(steps&1) ? 1 : 0; // the host's start plane (vulkan_water_island_run.cpp blockPlane): odd step counts start in plane 1
        for (int step=0; step<steps; ++step) plane^=1; // every step swaps
        CHECK(plane==0); // legacy depth must still read plane zero
    }
    const auto host=planarSource("GameOS/gameos/vulkan_water_island_run.cpp");
    CHECK(host.find("radiusX <= 8 && radiusY <= 8")==std::string::npos);
    CHECK(host.find("step < dilateSteps")!=std::string::npos);
    const auto fast=planarSource("shaders/vulkan/water_reflection_mask_fast.comp");
    const auto legacy=planarSource("shaders/vulkan/water_reflection_mask.comp.slang");
    CHECK(fast.find("wp_mask_radius")!=std::string::npos);
    CHECK(legacy.find("wp_mask_radius")!=std::string::npos);
    CHECK(fast.find("wp_rim_pixels")!=std::string::npos);
    CHECK(legacy.find("wp_rim_pixels")!=std::string::npos);
}

TEST_CASE("water planar: live reflection binds its own unbiased sampler") {
    const auto host=planarSource("GameOS/gameos/vulkan_water_island.cpp");
    CHECK(host.find("{s->reflectionSampler.get(),(s->reflectionMipView")!=std::string::npos);
    CHECK(host.find("{s->hdriSampler.get(),(s->reflectionMipView")==std::string::npos);
}

TEST_CASE("water planar: shader clamps complete shifts before mapping to the rim") {
    const auto shader=planarSource("shaders/vulkan/water_geom.frag.slang");
    CHECK(shader.find("screenUV + clamp(shift, -reach, reach)")!=std::string::npos);
    // Hit shift plus ripple are held to the reach less the outer tap before the taps, so the smear keeps its shape.
    CHECK(shader.find("float2 shiftReach = float2(WP_REACH_X, WP_REACH_Y - 3.5 * 0.0125);")!=std::string::npos);
    CHECK(shader.find("clamp(lookupShift + rip, -shiftReach, shiftReach)")!=std::string::npos);
    CHECK(shader.find("planarLookupUV(reflectionUV, shift + float2(0.0, smear * at)")!=std::string::npos);
    CHECK(shader.find("SampleLevel(planarLookupUV(reflectionUV, shift + float2(0.0, smear * at), u_waterScreenSize, imageSize), tapLod)")!=std::string::npos);
    CHECK(shader.find("SampleLevel(planarLookupUV(reflectionUV, lookupShift, u_waterScreenSize, imageSize), 0.0)")!=std::string::npos);
    CHECK(shader.find("clamp(reflectionUV + rip")==std::string::npos);
    CHECK(shader.find("float smear = kLowWater != 0 ? min(0.0125, 4.0 * halfTexel.y) : 0.0125;")==std::string::npos);
    CHECK(shader.find("float calmSmear = min(0.0125, 2.0 * halfTexel.y);")!=std::string::npos);
    CHECK(shader.find("float smear = lerp(calmSmear, 0.0125, seaSmear);")!=std::string::npos);
    CHECK(shader.find("float rippleMove = 2.2 * (atoll ? 0.08 : 0.16) * sqrt(max(wind.seen + wind.lost, 0.0));")!=std::string::npos);
    CHECK(shader.find("float seaSmear = kLowWater != 0 ? 0.0 : openSea * smoothstep(0.2, 0.4, rippleMove / 0.0125);")!=std::string::npos);
}

TEST_CASE("water planar: the live mirror keeps the terrain seen from below, the bake drops it") {
    // Taps past the shoreline land on the hill's underside; only an eye above the water (the bake) may drop those faces.
    for (const char* path : {"shaders/vulkan/terrain_tier1.frag.slang", "shaders/vulkan/terrain_tier1_baked.frag.slang"}) {
        const auto shader=planarSource(path);
        CHECK(shader.find("if (kPlanarReflection != 0 && mc2ToRender(uT.cameraPosMC2.xyz).z >= uT.shorelineWaterElev) {")!=std::string::npos);
        CHECK(shader.find("    if (kPlanarReflection != 0) {\n        float3 n = cross(")==std::string::npos);
    }
}

TEST_CASE("water planar: mirror fixes the plane and is an involution") {
    for (float water : {-350.0f, 0.0f, 350.0f}) {
        CHECK(wp::wp_mirror_z(water, water) == water);
        for (float z : {-700.0f, -1.0f, 0.0f, 350.0f, 1200.0f}) {
            CHECK(wp::wp_mirror_z(wp::wp_mirror_z(z, water), water) == doctest::Approx(z));
            CHECK(wp::wp_clip_distance(wp::wp_mirror_z(z, water), water)
                  == doctest::Approx(-wp::wp_clip_distance(z, water)));
        }
    }
}

TEST_CASE("water planar: clip original world heights including shoreline crossings") {
    CHECK(wp::wp_clip_distance(349.0f, 350.0f) < 0.0f);
    CHECK(wp::wp_clip_distance(350.0f, 350.0f) == 0.0f);
    CHECK(wp::wp_clip_distance(351.0f, 350.0f) > 0.0f);
    const float below = wp::wp_clip_distance(330.0f, 350.0f);
    const float above = wp::wp_clip_distance(390.0f, 350.0f);
    const float t = -below / (above - below);
    CHECK(330.0f + t * (390.0f - 330.0f) == doctest::Approx(350.0f));
}

TEST_CASE("water planar: compose reflection before an asymmetric perspective projection") {
    // Nonzero entries in every row expose transpose, wrong-side composition,
    // and forgetting to translate the mirror to the authored water elevation.
    const glm::mat4 main{{2, 1, 3, 4}, {5, 7, 11, 13}, {17, 19, 23, 29}, {31, 37, 41, 43}};
    const auto reflected = wp::reflectedWorldToClip(glm::value_ptr(main), 350.0f);
    const glm::mat4 matrix = glm::make_mat4(reflected.data());
    for (const glm::vec4 p : {glm::vec4(1, 2, 3, 1), glm::vec4(-5, 4, 350, 1), glm::vec4(7, -8, 900, 1)}) {
        const auto expected = main * glm::vec4(p.x, p.y, 700.0f - p.z, 1);
        const auto actual = matrix * p;
        for (int row = 0; row < 4; ++row) CHECK(actual[row] == doctest::Approx(expected[row]));
    }
    const auto twice = wp::reflectedWorldToClip(reflected.data(), 350.0f);
    for (int i = 0; i < 16; ++i) CHECK(twice[i] == doctest::Approx(glm::value_ptr(main)[i]));
}

TEST_CASE("water planar: one mirror reverses triangle winding") {
    const glm::mat4 identity(1);
    const auto mirror = wp::reflectedWorldToClip(glm::value_ptr(identity), 350);
    CHECK(glm::determinant(glm::make_mat4(mirror.data())) == doctest::Approx(-1));
    CHECK(wp::reversesWinding);
    // Project X,Z onto the image; the reflected triangle must have opposite area.
    const float before = (2.0f - 0.0f) * (360.0f - 350.0f);
    const float after = (2.0f - 0.0f) * (wp::wp_mirror_z(360, 350) - wp::wp_mirror_z(350, 350));
    CHECK(after == doctest::Approx(-before));
}

TEST_CASE("water planar: reflected cull admits geometry absent from the main view") {
    glm::mat4 main(1);
    main[2][2] = 0.1f;
    main[3][2] = -1; // main depth range is world z=10..20
    const wp::View view(glm::value_ptr(main), 20); // reflected world range is z=20..30
    CHECK(view.intersects({-0.5f, -0.5f, 22}, {0.5f, 0.5f, 25}));
    CHECK_FALSE(view.intersects({-0.5f, -0.5f, 15}, {0.5f, 0.5f, 19}));
    CHECK(view.intersects({-0.5f, -0.5f, 19}, {0.5f, 0.5f, 21}));
    CHECK(view.intersects({-0.5f, -0.5f, 20}, {0.5f, 0.5f, 20}));
    CHECK_FALSE(view.intersects({2, -0.5f, 22}, {3, 0.5f, 25}));
    CHECK_FALSE(view.intersects({-0.5f, -0.5f, 31}, {0.5f, 0.5f, 32}));
}

namespace {
struct TerrainFixture {
    std::vector<float> height = std::vector<float>(24 * 24, 10.0f);
    glm::mat4 main{1};
    Mc2TerrainTier1Feed source{};
    TerrainFixture() {
        main[0][0] = main[1][1] = 1.0f / 4096;
        main[2][2] = -0.01f;
        main[3][2] = 0.5f;
        source.mapSide = 24; source.halfMap = 1472;
        source.heightCpu = height.data(); source.heightBytes = height.size() * sizeof(float);
        source.heightVersion = 1;
        std::copy_n(glm::value_ptr(main), 16, source.worldToClipGL);
    }
};
}

TEST_CASE("water planar: terrain view selects the whole map independently of main patches") {
    TerrainFixture f;
    f.source.cameraPosMC2[0] = -100;
    f.source.cameraPosMC2[1] = 500;
    f.source.cameraPosMC2[2] = 200;
    // An empty main patch list must not remove reflected geometry.
    REQUIRE(f.source.patchCount == 0);
    wp::TerrainView view;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    const auto& out = view.feed();
    REQUIRE(out.patchCount == 4);
    CHECK(out.heightCpu == f.source.heightCpu);
    CHECK(f.source.patchCount == 0);
    CHECK(f.source.patches == nullptr);
    CHECK(f.source.worldToClipGL[10] == f.main[2][2]);
    CHECK(out.cameraPosMC2[0] == -100);
    CHECK(out.cameraPosMC2[1] == -500);
    CHECK(out.cameraPosMC2[2] == 200);
    CHECK(f.source.cameraPosMC2[1] == 500);
    int totalQuads = 0;
    for (uint32_t i = 0; i < out.patchCount; ++i) {
        const auto& p = out.patches[i];
        totalQuads += p.quadCountX * p.quadCountY;
        CHECK(p.blockOriginX + p.quadCountX <= 23);
        CHECK(p.blockOriginY + p.quadCountY <= 23);
        CHECK(p.lodStep == 1);
        CHECK(p.visualMode == 0);
        CHECK(p.skirtDepth == 0);
        CHECK(p.skirtEdgeMask == 0);
        CHECK(p.edgeStitch == 0);
        CHECK(p.morph == 0);
    }
    CHECK(totalQuads == 23 * 23);
    CHECK(out.patches[3].quadCountX == 3);
    CHECK(out.patches[3].quadCountY == 3);
}

TEST_CASE("water planar: terrain views own separate patches and reject underwater terrain") {
    TerrainFixture f;
    wp::TerrainView a, b;
    REQUIRE(a.prepare(f.source, glm::value_ptr(f.main), 0));
    const auto* firstPatches = a.feed().patches;
    REQUIRE(b.prepare(f.source, glm::value_ptr(f.main), 20));
    CHECK(b.feed().patchCount == 0);
    CHECK(a.feed().patches == firstPatches);
    CHECK(a.feed().patchCount == 4);
    CHECK(a.feed().patches[3].blockOriginX == 20);
    // Same buffers, new version: a terrain edit changes the reflected set.
    std::fill(f.height.begin(), f.height.end(), -10);
    ++f.source.heightVersion;
    REQUIRE(a.prepare(f.source, glm::value_ptr(f.main), 0));
    CHECK(a.feed().patchCount == 0);
}

TEST_CASE("water planar: fine bake peak keeps reflected terrain despite submerged coarse heights") {
    TerrainFixture f;
    std::fill(f.height.begin(), f.height.end(), -10);
    const int fineSide = (24 - 1) * 4 + 1;
    std::vector<float> fine(static_cast<size_t>(fineSide) * fineSide, -10);
    fine[10 * fineSide + 10] = 10;
    f.source.visualSide = fineSide;
    f.source.visualHeightCpu = fine.data();
    f.source.visualHeightBytes = fine.size() * sizeof(float);
    f.source.visualHeightVersion = 1;
    f.source.visualDisplaceFar = 1;
    wp::TerrainView view;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    REQUIRE(view.feed().patchCount == 1);
    CHECK(view.feed().patches[0].visualMode == 1);
    CHECK(view.feed().patches[0].blockOriginX == 0);
    CHECK(view.feed().patches[0].blockOriginY == 0);
    fine[10 * fineSide + 10] = -10;
    ++f.source.visualHeightVersion;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    CHECK(view.feed().patchCount == 0);
}

TEST_CASE("water planar: invalid terrain clears a previous view and cannot reuse cached bounds") {
    TerrainFixture f;
    wp::TerrainView view;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    --f.source.heightBytes;
    CHECK_FALSE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    CHECK(view.feed().patchCount == 0);
    ++f.source.heightBytes;
    f.source.visualSide = 2; // mismatched bake dimensions
    CHECK_FALSE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    f.source.visualSide = 0;
    f.height[0] = std::numeric_limits<float>::quiet_NaN();
    ++f.source.heightVersion;
    CHECK_FALSE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    CHECK(view.feed().patchCount == 0);
    f.height[0] = 10;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    CHECK(view.feed().patchCount == 4);
}

namespace {
GpuStaticPropInstance propAt(uint32_t type, float x, float y, float z) {
    GpuStaticPropInstance instance{};
    instance.modelMatrix[0] = instance.modelMatrix[5] = instance.modelMatrix[10] = instance.modelMatrix[15] = 1;
    struct Point { float x, y, z; } world{x, y, z};
    const auto stuff = mc2ToRender(world);
    instance.modelMatrix[3] = stuff.x;
    instance.modelMatrix[7] = stuff.y;
    instance.modelMatrix[11] = stuff.z;
    instance.typeID = type;
    return instance;
}

struct RecipeRange {
    uint32_t begin, count;
    bool live = true;
    bool visible = false;
    bool noShadow = false;
    bool multi() const { return live; }
};
}

TEST_CASE("water planar: prop bounds use Stuff transforms and reflected world Z") {
    glm::mat4 main{1};
    main[2][2] = 0.1f; main[3][2] = -1;
    const wp::View view(glm::value_ptr(main), 20);
    const std::array<mc2hzb::PropBounds, 1> bounds{{{{-0.1f, -0.1f, -0.1f}, {0.1f, 0.1f, 0.1f}, true}}};
    CHECK(wp::propIntersects(view, propAt(0, 0, 0, 24), bounds));
    CHECK_FALSE(wp::propIntersects(view, propAt(0, 0, 0, 14), bounds));
    CHECK_FALSE(wp::propIntersects(view, propAt(0, 3, 0, 24), bounds));
    CHECK_FALSE(wp::propIntersects(view, propAt(0, 0, 3, 24), bounds));
    CHECK(wp::propIntersects(view, propAt(0, 0, 0, 20), bounds)); // plane crossing retained
    auto nonuniform = propAt(0, 1.5f, 0, 24);
    nonuniform.modelMatrix[0] = 10;
    CHECK(wp::propIntersects(view, nonuniform, bounds)); // scaled box crosses viewport edge
}

TEST_CASE("water planar: unknown or invalid prop bounds retain candidates") {
    const glm::mat4 identity{1};
    const wp::View view(glm::value_ptr(identity), 0);
    const auto instance = propAt(0, 100, 100, 100);
    CHECK(wp::propIntersects(view, instance, {}));
    std::array<mc2hzb::PropBounds, 1> bounds{};
    CHECK(wp::propIntersects(view, instance, bounds));
    bounds[0].valid = true;
    bounds[0].lo[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(wp::propIntersects(view, instance, bounds));
}

TEST_CASE("water planar: leaf sway crossing reflected side planes stays visible") {
    glm::mat4 main{1};
    main[2][2] = 0.1f; main[3][2] = -1;
    const wp::View view(glm::value_ptr(main), 20);
    const std::array<mc2hzb::PropBounds, 1> bounds{{{{0, 0, 0}, {0, 0, 0}, true}}};
    CHECK(wp::propIntersects(view, propAt(0, 2.4f, 0, 24), bounds));
    CHECK(wp::propIntersects(view, propAt(0, -2.4f, 0, 24), bounds));
    CHECK(wp::propIntersects(view, propAt(0, 0, 1.8f, 24), bounds));
    CHECK(wp::propIntersects(view, propAt(0, 0, -1.8f, 24), bounds));
    CHECK_FALSE(wp::propIntersects(view, propAt(0, 2.6f, 0, 24), bounds));
    CHECK_FALSE(wp::propIntersects(view, propAt(0, 0, 2.0f, 24), bounds));
}

TEST_CASE("water planar: geometry bounds include every packet and retain only unknown types") {
    struct Packet { uint32_t firstIndex, indexCount, baseVertex; };
    struct Geometry {
        uint32_t vertexStride;
        const Packet* packets;
        uint32_t packetCount;
        const uint32_t* typeFirstPacket;
        const uint32_t* typePacketCount;
        uint32_t typeCount;
    };
    std::array<std::array<float, 4>, 4> vertices{{
        {-0.1f, -0.1f, -0.1f, 99}, {0.1f, 0.1f, 0.1f, 99},
        {0.5f, 2, 3, 99}, {-0.5f, -2, -3, 99}}};
    std::array<uint32_t, 4> indices{0, 1, 0, 1};
    const std::array<Packet, 3> packets{{{0, 2, 0}, {2, 2, 2}, {4, 1, 0}}};
    const std::array<uint32_t, 4> first{0, 0, 2, 3}, count{2, 1, 1, 0};
    Geometry geom{sizeof(vertices[0]), packets.data(), 3, first.data(), count.data(), 4};
    auto bounds = wp::geometryBounds(geom, std::as_bytes(std::span(vertices)), indices);
    REQUIRE(bounds.size() == 4);
    CHECK(bounds[0].valid);
    CHECK(bounds[0].lo[2] == -3);
    CHECK(bounds[0].hi[1] == 2);
    CHECK(bounds[1].valid);
    CHECK_FALSE(bounds[2].valid); // malformed packet is unknown
    CHECK_FALSE(bounds[3].valid); // no geometry is unknown
    glm::mat4 main{1};
    main[2][2] = 0.1f; main[3][2] = -1;
    const wp::View view(glm::value_ptr(main), 20);
    CHECK(wp::propIntersects(view, propAt(1, 0, 0, 24), bounds));
    CHECK_FALSE(wp::propIntersects(view, propAt(1, 3, 0, 24), bounds));
    CHECK_FALSE(wp::propIntersects(view, propAt(1, 0, 0, 14), bounds));
    CHECK(wp::propIntersects(view, propAt(2, 3, 0, 14), bounds));
    vertices[0][0] = std::numeric_limits<float>::infinity();
    bounds = wp::geometryBounds(geom, std::as_bytes(std::span(vertices)), indices);
    CHECK_FALSE(bounds[1].valid);
    indices[0] = 100;
    bounds = wp::geometryBounds(geom, std::as_bytes(std::span(vertices)), indices);
    CHECK_FALSE(bounds[0].valid);
}

TEST_CASE("water planar: full prop registry includes invisible alpha cards and rejects stale recipes") {
    const glm::mat4 identity{1};
    const wp::View view(glm::value_ptr(identity), 0);
    std::array<GpuStaticPropInstance, 5> recipes{propAt(3, 0, 0, 1), propAt(1, 0, 0, 1),
        propAt(3, 0, 0, 1), propAt(2, 0, 0, 1), propAt(4, 0, 0, 1)};
    recipes[0].actorTint = 123; recipes[0].flags = 17;
    recipes[2].actorTint = 456;
    const std::array<RecipeRange, 7> ranges{{{0, 1, true, false, true}, {1, 2}, {3, 1, false},
        {4, 0}, {4, UINT32_MAX}, {UINT32_MAX, 2}, {6, 1}}};
    std::vector<GpuStaticPropInstance> out;
    wp::ReflectionPropsCache cache;
    cache.collect(std::span<const GpuStaticPropInstance>(recipes),
        std::span<const RecipeRange>(ranges), 1, view, {}, out);
    REQUIRE(out.size() == 3);
    CHECK(out[0].typeID == 1);
    CHECK(out[1].typeID == 3);
    CHECK(out[2].typeID == 3);
    CHECK(out[1].actorTint == 123);
    CHECK(out[1].flags == 17);
    CHECK(out[2].actorTint == 456); // stable within a type, source order preserved
    CHECK(recipes[0].typeID == 3); // main/source recipes were not sorted in place
    cache.collect(std::span<const GpuStaticPropInstance>(recipes),
        std::span<const RecipeRange>{}, 1, view, {}, out);
    CHECK(out.empty()); // mission unload clears the previous reflected set
}

// Trigger paths: water_planar_props.h and gos_static_prop_registry.cpp.
TEST_CASE("water planar: reflection cache keys invalidate bounds order and membership") {
    glm::mat4 main{1};
    main[2][2] = 0.1f; main[3][2] = -1;
    wp::View view(glm::value_ptr(main), 20);
    std::array<GpuStaticPropInstance, 3> recipes{propAt(1, 0, 0, 24),
        propAt(0, 0, 0, 24), propAt(1, 3, 0, 24)};
    std::array<RecipeRange, 1> ranges{{{0, 3}}};
    std::array<mc2hzb::PropBounds, 2> bounds{{
        {{-.1f, -.1f, -.1f}, {.1f, .1f, .1f}, true},
        {{-.1f, -.1f, -.1f}, {.1f, .1f, .1f}, true}}};
    wp::ReflectionPropsCache cache;
    std::vector<GpuStaticPropInstance> out;
    uint64_t generation = 1;
    auto collect = [&] { return cache.collect(std::span<const GpuStaticPropInstance>(recipes),
        std::span<const RecipeRange>(ranges), generation, view, bounds, out); };
    REQUIRE(collect());
    REQUIRE(out.size() == 2);
    CHECK(out[0].typeID == 0);
    CHECK(out[1].typeID == 1);
    const auto* storage = out.data();
    const auto capacity = out.capacity();
    CHECK_FALSE(collect());
    CHECK(out.data() == storage);
    CHECK(out.capacity() == capacity);
    // View changes recull cached bounds; they do not rebuild registry order.
    main[3][0] = -3;
    view = wp::View(glm::value_ptr(main), 20);
    CHECK_FALSE(collect());
    REQUIRE(out.size() == 1);
    CHECK(out[0].modelMatrix[3] == recipes[2].modelMatrix[3]);
    main[3][0] = 0;
    view = wp::View(glm::value_ptr(main), 20);
    // A transform edit on the same allocation needs the registry revision.
    recipes[2] = propAt(1, 0, 0, 24);
    ++generation;
    CHECK(collect());
    REQUIRE(out.size() == 3);
    // Payload stays live even when no bounds/order key changes.
    recipes[2].actorTint = 123;
    recipes[2].lightDataIndex = 456;
    CHECK_FALSE(collect());
    CHECK(out[2].actorTint == 123);
    CHECK(out[2].lightDataIndex == 456);
    // Type ordering and geometry edits invalidate on the same allocations.
    recipes[0].typeID = 0;
    ++generation;
    CHECK(collect());
    CHECK(out[0].typeID == 0);
    bounds[0].lo[0] = 5;
    bounds[0].hi[0] = 6;
    CHECK(collect());
    REQUIRE(out.size() == 1);
    bounds[0].valid = false; // unknown geometry remains conservative
    CHECK(collect());
    CHECK(out.size() == 3);
    ranges[0].live = false; // expired TGL borrow without a recipe revision
    CHECK_FALSE(collect());
    CHECK(out.empty());
    ranges[0].count = 0;
    ++generation;
    CHECK(collect());
    CHECK(out.empty());
    ranges[0] = {0, 3}; // recycled recipe range
    ++generation;
    CHECK(collect());
    CHECK(out.size() == 3);
    const auto relocated = recipes;
    CHECK(cache.collect(std::span<const GpuStaticPropInstance>(relocated),
        std::span<const RecipeRange>(ranges), generation, view, bounds, out));
    CHECK(cache.collect(std::span<const GpuStaticPropInstance>{},
        std::span<const RecipeRange>{}, generation, view, bounds, out));
    CHECK(out.empty());
}

TEST_CASE("water planar: six native clip faces retain crossings and reject exterior boxes") {
    glm::mat4 main{1};
    main[2][2] = -1;
    const wp::View view(glm::value_ptr(main), 0); // reflected matrix is identity
    for (int axis = 0; axis < 3; ++axis) {
        for (int sign : {-1, 1}) {
            std::array<float, 3> lo{-0.25f, -0.25f, 0.25f}, hi{0.25f, 0.25f, 0.75f};
            const float face = axis == 2 && sign < 0 ? 0.0f : static_cast<float>(sign);
            lo[axis] = face - 0.1f; hi[axis] = face + 0.1f;
            CHECK(view.intersects(lo, hi));
            lo[axis] += sign * 0.3f; hi[axis] += sign * 0.3f;
            CHECK_FALSE(view.intersects(lo, hi));
        }
    }
}

TEST_CASE("water planar: cached bounds are reselected after camera and water changes") {
    TerrainFixture f;
    wp::TerrainView view;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    REQUIRE(view.feed().patchCount == 4);
    f.main[3][0] = 10;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    CHECK(view.feed().patchCount == 0);
    f.main[3][0] = 0;
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 20));
    CHECK(view.feed().patchCount == 0);
    REQUIRE(view.prepare(f.source, glm::value_ptr(f.main), 0));
    CHECK(view.feed().patchCount == 4);
}

TEST_CASE("water planar: each reflection quality level changes the bake and the uploaded march steps") {
    const auto low = wp::bakePlan(1), medium = wp::bakePlan(2), high = wp::bakePlan(3);
    // High is the shipped look: full-size bake, props, 8 march steps.
    CHECK(wp::bakeSize(1000, high) == 1000);
    CHECK(high.props); CHECK(high.marchSteps == 8);
    // Each lower level is strictly cheaper on every axis the levels own.
    CHECK(wp::bakeSize(1000, medium) < wp::bakeSize(1000, high));
    CHECK(wp::bakeSize(1000, low) < wp::bakeSize(1000, medium));
    CHECK(medium.props); CHECK_FALSE(low.props);
    CHECK(medium.marchSteps < high.marchSteps);
    CHECK(low.marchSteps < medium.marchSteps);
    CHECK(wp::bakeSize(1, low) == 1);
    CHECK(wp::bakePlan(99).marchSteps == high.marchSteps);
    CHECK(wp::bakePlan(0).marchSteps == low.marchSteps);   // bakeLevel clamps to 1..3
}

TEST_CASE("water planar: High draws the live planar reflection, Low and Medium the bake") {
    CHECK(wp::livePlanar(3));
    CHECK_FALSE(wp::livePlanar(2));
    CHECK_FALSE(wp::livePlanar(1));
    CHECK_FALSE(wp::livePlanar(0));
}

TEST_CASE("water planar: Off is sky-only, never level 0, and never the full bake") {
    CHECK(wp::effectiveReflectionQuality(0, 2) == 1);
    CHECK(wp::effectiveReflectionQuality(3, 2) == 2);
    CHECK(wp::effectiveReflectionQuality(1, 2) == 2);
    CHECK(wp::effectiveReflectionQuality(3, 0) == 0);
    CHECK(wp::effectiveReflectionQuality(0, 2) == 1);  // Off + unset legacy (defaults 2) keeps sky
    CHECK(wp::effectiveReflectionQuality(0, 0) == 0);  // explicit legacy Off
}

TEST_CASE("water planar: the uploaded debug.z carries each level's march steps and the shader fallback is High") {
    CHECK(wp::uploadedDebugZ(wp::bakePlan(1)) == 4.0f);
    CHECK(wp::uploadedDebugZ(wp::bakePlan(2)) == 6.0f);
    CHECK(wp::uploadedDebugZ(wp::bakePlan(3)) == static_cast<float>(wp::kHighSteps));
    std::ifstream input(std::filesystem::path(MC2_REPO_ROOT) / "shaders/vulkan/water_geom.frag.slang");
    REQUIRE(input.good());
    std::ostringstream text; text << input.rdbuf();
    const auto src = text.str();
    const auto at = src.find("int steps = F.debug.z > 0.5 ? int(F.debug.z) : ");
    REQUIRE(at != std::string::npos);
    CHECK(std::atoi(src.c_str() + at + std::strlen("int steps = F.debug.z > 0.5 ? int(F.debug.z) : ")) == wp::kHighSteps);
}

TEST_CASE("water planar: mask scratch holds exactly two block grids") {
    CHECK(wp::maskScratchFloats(3840, 2160) == 259200);
    CHECK(wp::maskScratchFloats(1, 1) == 2);
    CHECK(wp::maskScratchFloats(9, 9) == 8);
}

TEST_CASE("water planar: a bake without props ignores prop content and registry generation") {
    using R = wp::RebakeReason;
    const auto low = wp::bakePlan(1), medium = wp::bakePlan(2);
    //                          plan  content other drift gen   flat  1s
    CHECK(wp::rebakeReason(low,    true,  false, false, true,  false, true) == R::None);
    CHECK(wp::rebakeReason(medium, true,  false, false, false, false, true) == R::Content);
    CHECK(wp::rebakeReason(medium, false, false, false, true,  false, true) == R::Reveal);
    CHECK(wp::rebakeReason(medium, false, false, false, true,  false, false) == R::None);
    CHECK(wp::rebakeReason(low,    false, true,  false, false, false, false) == R::Content);   // water level, terrain keys
    CHECK(wp::rebakeReason(low,    false, false, true,  false, false, false) == R::Drift);
    CHECK(wp::rebakeReason(low,    false, false, false, false, true,  true) == R::Reveal);     // flat-pad light
    CHECK(wp::rebakeReason(low,    false, false, false, false, true,  false) == R::None);
}

// Trigger paths: water_planar_props.h and gos_static_prop_registry.cpp.
// Reference = the pre-grid collect: stable type order, per-entry multi() and view test.
TEST_CASE("water planar: grid collect matches the linear reference bit for bit") {
    constexpr uint32_t kTypes = 9;
    std::vector<mc2hzb::PropBounds> bounds(kTypes);
    for (uint32_t t = 0; t < kTypes; ++t)
        bounds[t] = {{-2.f - t, -1.f, -2.f}, {2.f + t, 3.f + t, 2.f}, t != 4};   // type 4: unknown bounds
    uint32_t seed = 12345;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<float>(seed >> 8) / 16777216.0f; };
    std::vector<GpuStaticPropInstance> recipes;
    for (uint32_t i = 0; i < 3000; ++i) {
        recipes.push_back(propAt(static_cast<uint32_t>(rnd() * kTypes), (rnd() - 0.5f) * 800, (rnd() - 0.5f) * 800, rnd() * 40));
        recipes.back().actorTint = i;   // identity marker: checks order and payload
    }
    std::vector<RecipeRange> ranges{{0, 1000}, {1000, 500, false}, {1500, 700}, {2200, 0}, {2200, 800}};
    std::vector<GpuStaticPropInstance> out, expect;
    wp::ReflectionPropsCache cache;
    size_t partial = 0, total = 0, bulkViews = 0, bulkCells = 0;
    for (int v = 0; v < 32; ++v) {   // views 24..31: water below every prop, so interior cells are fully inside
        glm::mat4 main{1};
        const float s = 0.002f * (1.0f + 6.0f * rnd());
        main[0][0] = s; main[1][1] = s; main[2][2] = 0.001f + 0.01f * rnd();
        main[3][0] = (rnd() - 0.5f) * 1.5f; main[3][1] = (rnd() - 0.5f) * 1.5f; main[3][2] = -1.0f * rnd();
        if (v == 0) { main[0][0] = main[1][1] = 1e-5f; main[3][0] = main[3][1] = 0; }   // everything inside
        const bool low = v >= 24;
        if (low) {   // reflected clip z = 0.6 - 0.01 z for z in -2..42: near/far contain every z; x/y partial
            const float sl = 0.0008f * (1.0f + 1.5f * rnd());
            main[0][0] = main[1][1] = sl; main[2][2] = 0.01f; main[3][2] = 0.7f;
            main[3][0] = (rnd() - 0.5f) * 0.6f; main[3][1] = (rnd() - 0.5f) * 0.6f;
        }
        const float water = low ? -5.0f : 10.0f + 20.0f * rnd();
        const wp::View view(glm::value_ptr(main), water);
        struct Ent { size_t recipe, range; };
        std::vector<Ent> all;
        for (size_t r = 0; r < ranges.size(); ++r)
            for (size_t i = ranges[r].begin; i < ranges[r].begin + ranges[r].count; ++i) all.push_back({i, r});
        std::stable_sort(all.begin(), all.end(), [&](const Ent& a, const Ent& b) { return recipes[a.recipe].typeID < recipes[b.recipe].typeID; });
        expect.clear();
        for (const auto& e : all)
            if (ranges[e.range].multi() && wp::propIntersects(view, recipes[e.recipe], bounds)) expect.push_back(recipes[e.recipe]);
        cache.collect(std::span<const GpuStaticPropInstance>(recipes), std::span<const RecipeRange>(ranges), 1, view, bounds, out);
        REQUIRE(out.size() == expect.size());
        CHECK(std::memcmp(out.data(), expect.data(), out.size() * sizeof(out[0])) == 0);
        size_t live = 0, unbounded = 0;
        for (const auto& e : all) if (ranges[e.range].multi()) { ++live; unbounded += !bounds[recipes[e.recipe].typeID].valid; }
        partial += out.size() > unbounded && out.size() < live;
        bulkViews += cache.bulkCells() > 0; bulkCells += cache.bulkCells();
        total += out.size();
    }
    CHECK(partial >= 3);   // views strictly between the unbounded count and the live count
    CHECK(bulkViews >= 3); CHECK(bulkCells > 0);   // the fully-inside bulk-accept branch really ran
    MESSAGE("grid collect: partial views=", partial, " bulk views=", bulkViews, " bulk cells=", bulkCells);
    CHECK(total > 0);
}

// Trigger paths: water_planar_view.h, vk_water_planar.h.
TEST_CASE("water planar: scissor rectangle view culls what the scissor cannot show") {
    CHECK(wp::scissorNdcRect(0, 0, 3840, 2160, 3840, 2160).x0 == -1.0f);
    const auto one = wp::scissorNdcRect(100, 50, 200, 100, 1000, 500);   // widened one pixel per side
    CHECK(one.x0 == doctest::Approx(2.0f * 99 / 1000 - 1)); CHECK(one.x1 == doctest::Approx(2.0f * 301 / 1000 - 1));
    CHECK(one.y0 == doctest::Approx(2.0f * 49 / 500 - 1)); CHECK(one.y1 == doctest::Approx(2.0f * 151 / 500 - 1));
    const auto full = wp::scissorNdcRect(0, 0, 1000, 500, 1000, 500);
    CHECK((full.x0 == -1.0f && full.y0 == -1.0f && full.x1 == 1.0f && full.y1 == 1.0f));
    glm::mat4 main{1};
    main[0][0] = main[1][1] = 0.1f; main[2][2] = 0.1f; main[3][2] = 0.5f;   // ndc x,y = 0.1 world; reflected z_clip = 0.5 - 0.1 z, w = 1
    const wp::NdcRect rect{-0.5f, -0.5f, 0.5f, 0.5f};
    const wp::View fullView(glm::value_ptr(main), 0), rectView(glm::value_ptr(main), 0, &rect);
    CHECK(fullView.intersects({-9, 0, 0}, {-8, 1, 1}));
    CHECK_FALSE(rectView.intersects({-9, 0, 0}, {-8, 1, 1}));   // inside the frustum, outside the rectangle
    CHECK(rectView.intersects({4, 0, 0}, {6, 1, 1}));   // straddles the rectangle edge
    uint32_t seed = 7;
    const auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<float>(seed >> 8) / 16777216.0f; };
    int kept = 0;
    for (int i = 0; i < 2000; ++i) {
        const std::array<float, 3> lo{rnd() * 30 - 15, rnd() * 30 - 15, rnd() * 3}, hi{lo[0] + rnd() * 4, lo[1] + rnd() * 4, lo[2] + rnd()};
        if (rectView.intersects(lo, hi)) { ++kept; CHECK(fullView.intersects(lo, hi)); }
    }
    CHECK(kept > 0);
    std::array<GpuStaticPropInstance, 4> recipes{propAt(1, -8, 0, 1), propAt(0, 0, 0, 1), propAt(1, 4.5f, 0, 1), propAt(0, 8, 0, 1)};
    const std::array<RecipeRange, 1> ranges{{{0, 4}}};
    const std::array<mc2hzb::PropBounds, 2> bounds{{{{-.1f, -.1f, -.1f}, {.1f, .1f, .1f}, true}, {{-.1f, -.1f, -.1f}, {.1f, .1f, .1f}, true}}};
    wp::ReflectionPropsCache a, b;
    std::vector<GpuStaticPropInstance> all, sub;
    a.collect(std::span<const GpuStaticPropInstance>(recipes), std::span<const RecipeRange>(ranges), 1, fullView, bounds, all);
    b.collect(std::span<const GpuStaticPropInstance>(recipes), std::span<const RecipeRange>(ranges), 1, rectView, bounds, sub);
    REQUIRE(all.size() == 4);
    REQUIRE(sub.size() == 2);   // the two props whose boxes miss the rectangle are gone
    size_t at = 0;
    for (const auto& s : sub) { while (at < all.size() && all[at].modelMatrix[3] != s.modelMatrix[3]) ++at; CHECK(at++ < all.size()); }   // subset, same order
}

// Trigger paths: water_planar.hglsl. Eight taps 13.5 texels apart turn a hard edge into steps unless they read a level as wide as their distance.
TEST_CASE("water planar: sea taps over a hard edge give a ramp without steps") {
    std::vector<std::vector<float>> mip{std::vector<float>(1080, 0.0f)};
    for (int i = 540; i < 1080; ++i) mip[0][i] = 1.0f;
    for (int l = 1; l < wp::WP_MIP_LEVELS; ++l) { mip.emplace_back(mip.back().size() / 2); for (size_t i = 0; i < mip[l].size(); ++i) mip[l][i] = 0.5f * (mip[l-1][2*i] + mip[l-1][2*i+1]); }
    const auto at = [&](float t, float lod) {   // trilinear, t in level-0 texels
        const int l0 = static_cast<int>(lod); const float f = lod - l0; float v[2];
        for (int k = 0; k < 2; ++k) {
            const auto& m = mip[std::min(l0 + k, wp::WP_MIP_LEVELS - 1)]; const int last = int(m.size()) - 1;
            const float x = std::clamp(t / float(1 << std::min(l0 + k, wp::WP_MIP_LEVELS - 1)) - 0.5f, 0.0f, float(last)); const int i = std::min(int(x), last - 1);
            v[k] = m[i] + (m[i + 1] - m[i]) * (x - i);
        }
        return v[0] + (v[1] - v[0]) * f;
    };
    const float bell[4]{0.17f, 0.15f, 0.11f, 0.07f}, smear = 0.0125f, lod = wp::wp_tap_lod(smear, 2160);
    const auto row = [&](float tapLod, float t) { float sum = 0; for (int k = 0; k < 8; ++k) sum += bell[int(std::abs(k - 3.5f))] * at(t + (k - 3.5f) * smear * 1080.0f, tapLod); return sum; };
    float oldJump = 0, newJump = 0, newBack = 0;
    for (float t = 400; t < 700; t += 1.0f) { oldJump = std::max(oldJump, row(0.0f, t + 1) - row(0.0f, t)); newJump = std::max(newJump, row(lod, t + 1) - row(lod, t)); newBack = std::min(newBack, row(lod, t + 1) - row(lod, t)); }
    CHECK(oldJump > 0.06f); CHECK(newJump < 0.03f); CHECK(newBack > -1e-4f);   // old: steps of one tap weight; new: monotone ramp
}
