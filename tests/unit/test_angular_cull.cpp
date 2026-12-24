#include "angular_cull.h"
#include "cliff_decal_tuning.h"
#include "drawn_box.h"
#include "doctest.h"
#include <random>

// The live panel's registry call in cliff_decal_tuning.cpp; the wall matrix under test does not use it.
namespace GpuStaticPropRegistry { bool staticPropSetAllLeafMatrices(int32_t, const float[16]) { return false; } }

namespace {
struct Frame {
    glm::vec3 i{1, 0, 0}, j{0, 1, 0}, k{0, 0, 1};
    void trans_to_frame(glm::vec3& v) const {
        const float x = v.x, y = v.y, z = v.z;
        v.x = i.x * x + i.y * y + i.z * z;
        v.y = j.x * x + j.y * y + j.z * z;
        v.z = k.x * x + k.y * y + k.z * z;
    }
};
}

TEST_CASE("angular_cull: a box with a corner on screen is never dropped") {
    std::mt19937 rng(1222);
    auto u = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
    unsigned withCorner = 0, dropped = 0, oldDropped = 0;
    for (int n = 0; n < 100000; ++n) {
        const float yaw = u(0, 6.2831853f), pitch = u(-1.2f, 0.2f);
        Frame f;   // forward j, right i, up k, built from a yaw and a pitch of the camera
        const glm::vec3 fwd{std::sin(yaw) * std::cos(pitch), std::cos(yaw) * std::cos(pitch), std::sin(pitch)};
        f.j = fwd;
        f.i = glm::normalize(glm::cross(fwd, glm::vec3{0, 0, 1}));
        f.k = glm::cross(f.i, f.j);
        const float h = std::tan(u(0.2f, 0.8f)), v = std::tan(u(0.2f, 0.8f));
        glm::vec3 mn{-u(0.5f, 40), 0, -u(0.5f, 40)}, mx{u(0.5f, 40), u(0.5f, 30), u(0.5f, 40)};
        if (n % 4 == 1) mn.y = -u(0.5f, 30);                              // a model that reaches below its foot
        if (n % 4 == 2) mn.x = u(0, mx.x);                                // wholly on one side of the foot axis
        if (n % 4 == 3) { mx.z = -u(0, -mn.z); mn.y = -u(0.5f, 30); }     // both, on the other side
        const glm::vec3 foot{u(-60, 60), u(-60, 60), u(-20, 20)};
        const float rot = u(0, 6.2831853f);
        bool corner = false;
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 m{c & 1 ? mx.x : mn.x, c & 2 ? mx.y : mn.y, c & 4 ? mx.z : mn.z};   // model y is up
            glm::vec3 w{m.x * std::cos(rot) - m.z * std::sin(rot), m.x * std::sin(rot) + m.z * std::cos(rot), m.y};
            w += foot;
            f.trans_to_frame(w);
            if (w.y > 0 && std::fabs(w.x) <= w.y * h && std::fabs(w.z) <= w.y * v) corner = true;
        }
        const auto bound = mc2::angularBoundOfBox(mn, mx, 0.5f * glm::length(mx - mn));
        const bool outside = mc2::angularSphereOutside(foot, bound.lift, bound.radius, glm::vec3{0}, f, v, h);
        if (!corner) continue;
        ++withCorner;
        if (outside) ++dropped;
        // The form this replaces, on the old radius round the foot: kept only to show the test can fail.
        glm::vec3 oc = foot; oc.z += 0; f.trans_to_frame(oc);
        const float r = 0.5f * glm::length(mx - mn), d = glm::length(oc), cd = std::fabs(1.0f / oc.y);
        if (std::fabs(oc.z) * cd > v + r / d || std::fabs(oc.x) * cd > h + r / d) ++oldDropped;
    }
    CHECK(withCorner > 1000);
    CHECK(dropped == 0);
    MESSAGE("boxes with a corner on screen ", withCorner, ", dropped now ", dropped, ", dropped by the old form ", oldDropped);
}

TEST_CASE("angular_cull: the barrack of mc2_02 stays at the camera where the owner's film loses it") {
    // Film building-cull-2105.mp4, frame 93: 90 degree lens, camera solved from the picture (rms 0.7 px), barrack box from the mission.
    const glm::vec3 eye{699.4f, -1069.6f, 192.7f}, foot{832.0f, -1002.7f, 132.7f}, mn{-19.8f, -0.2f, -15.0f}, mx{19.5f, 19.6f, 58.0f};
    const float turn = 175.8f * 0.01745329f, pitch = 14.84f * 0.01745329f, h = 1.0f, v = 0.5625f, extent = 64.3f;
    Frame f;
    f.j = {std::sin(turn) * std::cos(pitch), -std::cos(turn) * std::cos(pitch), -std::sin(pitch)};
    f.i = glm::normalize(glm::cross(f.j, glm::vec3{0, 0, 1}));
    f.k = glm::cross(f.i, f.j);
    const float yaw = 45.0f * 0.01745329f;
    glm::vec3 corner{mn.x * std::cos(yaw) - mx.z * std::sin(yaw), mn.x * std::sin(yaw) + mx.z * std::cos(yaw), mx.y};   // the far roof corner
    corner += foot - eye;
    f.trans_to_frame(corner);
    CHECK((corner.y > 0 && std::fabs(corner.x) < corner.y * h && std::fabs(corner.z) < corner.y * v));
    const auto bound = mc2::angularBoundOfBox(mn, mx, extent);
    CHECK_FALSE(mc2::angularSphereOutside(foot - eye, bound.lift, bound.radius, glm::vec3{0}, f, v, h));
    // The test this replaces added radius / distance to the tangent; with a 90 degree lens that is half the reach needed, and it said outside.
    glm::vec3 oc = foot - eye;
    f.trans_to_frame(oc);
    CHECK(std::fabs(oc.x / oc.y) > h + extent / glm::length(oc));
}

TEST_CASE("angular_cull: a building modelled away from its foot is kept by its drawn box, not by the box round its root node") {
    // Root node 40 off the foot, a mast on it, a dish on the mast. The shape box (vertex + offset from the parent) knows neither the
    // root's offset nor the mast below the dish.
    std::vector<mc2::DrawnNode> nodes(3);
    nodes[0] = {-1, {40, 0, 0}, {-5, 0, -5}, {5, 10, 5}};
    nodes[1] = {0, {0, 10, 0}, {-1, 0, -1}, {1, 20, 1}};
    nodes[2] = {1, {0, 20, 0}, {-3, 0, -3}, {3, 6, 3}};
    mc2::DrawnBox drawn, shape;
    mc2::growDrawnBox(drawn, nodes, [](int) { return static_cast<const mc2::sim::PoseNodeInput*>(nullptr); });
    CHECK((drawn.mn == glm::vec3(35, 0, -5)));
    CHECK((drawn.mx == glm::vec3(45, 36, 5)));
    for (const auto& n : nodes)
        for (const auto& corner : {n.mn, n.mx}) shape.add(corner + (n.parent < 0 ? glm::vec3(0) : n.offset));
    // The foot is left of the view, the drawn building in the middle of it.
    Frame f;
    const auto outside = [&](const mc2::DrawnBox& b) {
        const auto bound = mc2::angularBoundOfBox(b.mn, b.mx, 1.0f);
        return mc2::angularSphereOutside({-40, 30, 0}, bound.lift, bound.radius, glm::vec3{0}, f, 0.3f, 0.3f);
    };
    CHECK(outside(shape));
    CHECK_FALSE(outside(drawn));
}

TEST_CASE("angular_cull: the drawn box holds an animated part in every pose and a joint at every angle") {
    std::vector<mc2::DrawnNode> nodes(2);
    nodes[0] = {-1, {0, 0, 0}, {-2, 0, -2}, {2, 4, 2}};
    nodes[1] = {0, {0, 4, 0}, {-1, 0, 0}, {1, 1, 30}};   // a crane arm along z
    mc2::DrawnBox box;
    mc2::sim::PoseNodeInput pose;
    pose.translation = {0, 4, 0};
    for (int d = 0; d <= 90; d += 30) {
        pose.animation = mc2::math::quatFromEuler(mc2::math::Euler(0.0f, d * 0.01745329f, 0.0f));
        mc2::growDrawnBox(box, nodes, [&](int n) { return n == 1 ? &pose : nullptr; });
    }
    CHECK(std::max(std::fabs(box.mn.x), std::fabs(box.mx.x)) > 29.9f);   // the arm swung to x
    CHECK(box.mx.z > 29.9f);
    // A pop-up turret: its track only moves the node, no rotation. The raised gun belongs to the box.
    const std::vector<glm::vec3> rise{{0, 4, 0}, {0, 24, 0}, {0, 44, 0}};
    std::vector<mc2::DrawnTrack> tracks(2);
    tracks[1] = {nullptr, rise.data(), 3};
    mc2::DrawnBox raised, rest;
    mc2::growDrawnBox(raised, nodes, std::span<const mc2::DrawnTrack>(tracks));
    CHECK((raised.mx == glm::vec3(2, 45, 30)));
    // A track that only turns the node leaves it on its own offset; a node without a track rests.
    const glm::quat quarter = mc2::math::quatFromEuler(mc2::math::Euler(0.0f, 1.5707963f, 0.0f));
    tracks[1] = {&quarter, nullptr, 1};
    mc2::DrawnBox turned;
    mc2::growDrawnBox(turned, nodes, std::span<const mc2::DrawnTrack>(tracks));
    CHECK(std::max(std::fabs(turned.mn.x), std::fabs(turned.mx.x)) > 29.9f);
    CHECK(turned.mx.y == doctest::Approx(5.0f));
    tracks[1] = {};
    mc2::growDrawnBox(rest, nodes, std::span<const mc2::DrawnTrack>(tracks));
    CHECK((rest.mx == glm::vec3(2, 5, 30)));
    // The raised gun also turns: the ball stands where the track has moved the joint.
    nodes[1].turns = true;
    tracks[1] = {nullptr, rise.data(), 3};
    mc2::DrawnBox raisedJoint;
    mc2::growDrawnBox(raisedJoint, nodes, std::span<const mc2::DrawnTrack>(tracks));
    CHECK(raisedJoint.mx.y > 74.0f);
    mc2::DrawnBox joint;
    mc2::growDrawnBox(joint, nodes, [](int) { return static_cast<const mc2::sim::PoseNodeInput*>(nullptr); });
    CHECK(joint.mn.x < -30.0f);
    CHECK(joint.mx.y > 34.0f);
    CHECK(joint.mn.z < -30.0f);
}

TEST_CASE("angular_cull: centre behind the camera, sphere touching the view") {
    Frame f;
    const float h = 1.0f;
    CHECK_FALSE(mc2::angularSphereOutside({0, -1, 0}, 0, 5, glm::vec3{0}, f, h, h));   // the sphere reaches past the eye plane
    CHECK(mc2::angularSphereOutside({0, -10, 0}, 0, 5, glm::vec3{0}, f, h, h));
    CHECK(mc2::angularSphereOutside({50, 10, 0}, 0, 1, glm::vec3{0}, f, h, h));
}

TEST_CASE("angular_cull: bound of an unset or broken box keeps the old radius on the foot") {
    const auto unset = mc2::angularBoundOfBox({100000, 100000, 100000}, {-100000, -100000, -100000}, 7.0f);
    CHECK(unset.lift == 0.0f);
    CHECK(unset.radius == 7.0f);
    const auto box = mc2::angularBoundOfBox({-3, 0, -4}, {3, 10, 4}, 1.0f);
    CHECK(box.lift == 5.0f);
    CHECK(box.radius == doctest::Approx(std::sqrt(9.0f + 25.0f + 16.0f)));
}

TEST_CASE("angular_cull: a tree tipped about its foot stays inside its bound at any pitch") {
    const glm::vec3 mn{-2, 0, -2}, mx{2, 30, 2};
    const auto bound = mc2::angularBoundOfBox(mn, mx, 1.0f, true);
    CHECK(bound.lift == 0.0f);
    for (int d = 0; d <= 90; d += 5) {   // the crown after a fall of d degrees, lateral 2
        const float a = d * 3.14159265f / 180.0f;
        const glm::vec3 crown{2.0f, 30.0f * std::cos(a), 30.0f * std::sin(a)};
        CHECK(glm::length(crown) <= bound.radius + 1e-3f);
    }
    // The yaw-only bound of the same box would lose the lying crown.
    CHECK(mc2::angularBoundOfBox(mn, mx, 1.0f).radius < 30.0f * 1.09f);
}

namespace {
struct SideView {   // camera at the origin looking along +y, 90 degree lens
    Frame f;
    bool outside(const glm::vec3& foot, const mc2::AngularBound& b) const {
        return mc2::angularSphereOutside(foot, b.lift, b.radius, glm::vec3{0}, f, 1.0f, 1.0f);
    }
    static bool sees(const glm::vec3& w) { return w.y > 0 && std::fabs(w.x) < w.y && std::fabs(w.z) < w.y; }
};
}

TEST_CASE("angular_cull: a marker drawn at the player's cursor scale stays while a part of it is on screen") {
    // As preview_draw.cpp draws it: the vertices scale about their node (pos *= shapeScalar), the node keeps its place. An arrow on a
    // node above the foot and a bar on a node above the arrow.
    std::vector<mc2::DrawnNode> nodes(2);
    nodes[0] = {-1, {0, 8, 0}, {-6, -8, -6}, {6, 9, 6}};
    nodes[1] = {0, {0, 14, 0}, {-7, -1, -2}, {7, 1, 2}};
    mc2::DrawnBox box;
    mc2::growDrawnBox(box, nodes, [](int) { return static_cast<const mc2::sim::PoseNodeInput*>(nullptr); });
    CHECK(box.part == doctest::Approx(std::sqrt(36.0f + 81.0f + 36.0f)));
    const auto type = mc2::angularBoundOfBox(box.mn, box.mx, 1.0f);
    const SideView view;
    for (const float scale : {1.5f, 2.0f, 3.0f}) {
        const auto placed = mc2::placedBound(type, box.part, {scale});
        unsigned seen = 0, dropped = 0, droppedUnscaled = 0, droppedAboutFoot = 0;
        for (float x = -220; x <= 220; x += 1)
            for (float z = -220; z <= 220; z += 10) {
                const glm::vec3 foot{x, 100, z};
                bool corner = false;
                for (const auto& [at, node] : {std::pair{glm::vec3(0, 8, 0), nodes[0]}, std::pair{glm::vec3(0, 22, 0), nodes[1]}})
                    for (int c = 0; c < 8; ++c) {
                        const glm::vec3 p = at + scale * glm::vec3(c & 1 ? node.mx.x : node.mn.x, c & 2 ? node.mx.y : node.mn.y, c & 4 ? node.mx.z : node.mn.z);
                        corner |= view.sees(foot + glm::vec3(p.x, p.z, p.y));
                    }
                if (!corner) continue;
                ++seen;
                if (view.outside(foot, placed)) ++dropped;
                if (view.outside(foot, type)) ++droppedUnscaled;
                if (view.outside(foot, {type.lift * scale, type.radius * scale})) ++droppedAboutFoot;
            }
        CHECK(seen > 100);
        CHECK(dropped == 0);
        CHECK(droppedUnscaled > 0);                   // the type's own bound loses it
        if (scale == 3.0f) CHECK(droppedAboutFoot > 0);   // and so does a bound scaled about the foot
    }
    // No scale set (0) and a smaller one keep the type's own reach.
    CHECK(mc2::placedBound(type, box.part, {0.0f}).radius >= type.radius);
    CHECK(mc2::placedBound(type, box.part, {0.5f}).radius >= type.radius);
}

TEST_CASE("angular_cull: a cliff wall stays while a part of it is on screen, on the frame it is drawn with") {
    const glm::vec3 mn{-12, 0, -1}, mx{12, 16, 1};
    const SideView view;
    CliffDecalTuning::Knobs tuned;
    tuned.scale = 1.5f; tuned.lateral = 20; tuned.lift = -9; tuned.yawDeg = 30; tuned.pitchDeg = 40;
    for (const CliffDecalTuning::Knobs& k : {CliffDecalTuning::Knobs{}, tuned}) {
        const float part = glm::length(glm::max(glm::abs(mn), glm::abs(mx)));
        const auto placed = mc2::placedBound(mc2::angularBoundOfBox(mn, mx, 1.0f, true), part, CliffDecalTuning::drawnPlacement(k));
        unsigned seen = 0, dropped = 0, lostBefore = 0;
        for (int d = 0; d < 360; d += 15)
            for (float x = 100; x < 180; x += 1) {
                const glm::vec3 foot{x, 100, 0};
                const float a = d * 0.01745329f;
                glm::mat4 m;
                CliffDecalTuning::buildCliffWallMatrix({-foot.x, foot.z, foot.y}, {std::cos(a), std::sin(a), 0.3f}, k, m);
                bool corner = false;
                for (int c = 0; c < 8; ++c) {
                    const glm::vec3 s = mc2::math::transformPoint({c & 1 ? mx.x : mn.x, c & 2 ? mx.y : mn.y, c & 4 ? mx.z : mn.z}, m);
                    corner |= view.sees({-s.x, s.z, s.y});
                }
                if (!corner) continue;
                ++seen;
                if (view.outside(foot, placed)) ++dropped;
                if (view.outside(foot, mc2::angularBoundOfBox(mn, mx, 1.0f))) ++lostBefore;   // the sphere of the box on the foot
            }
        CHECK(seen > 100);
        CHECK(dropped == 0);
        CHECK(lostBefore > 0);
    }
}

TEST_CASE("angular_cull: a tree's second copy stays in the tree's bound") {
    // mc2_03 draws trees twice, 90 units east and 60.3 north; the copy is part of the tree's own recipe.
    const auto type = mc2::angularBoundOfBox({-8, 0, -8}, {8, 30, 8}, 1.0f, true);
    const SideView view;
    const glm::vec3 foot{-170, 100, 0}, copy = foot + glm::vec3(90, 60.3f, 12);
    CHECK(view.sees(copy));
    CHECK(view.outside(foot, type));
    CHECK_FALSE(view.outside(foot, mc2::placedBound(type, 32.1f, {1.0f, glm::length(copy - foot) + mc2::kLeafSwayReach})));
    CHECK(mc2::kLeafSwayReach >= glm::length(glm::vec2(1.5f, 0.9f)));
}

TEST_CASE("angular_cull: an empty box keeps the old radius") {
    const auto b = mc2::angularBoundOfBox({0, 0, 0}, {0, 0, 0}, 1.0f);
    CHECK(b.radius == 1.0f);
}
