#pragma once
// The box a model is DRAWN in, relative to its foot. TG_TypeMultiShape::minBox/maxBox are not that box: they are measured from the
// root node, look one parent up only, leave out the _PAB and LOS_ parts and know no animation. The view cull needs what is on screen.
#include "sim_pose_kernel.h"
#include <algorithm>
#include <cmath>
#include <span>
#include <vector>

namespace mc2 {

struct DrawnBox {
    glm::vec3 mn{100000.0f}, mx{-100000.0f};   // unset: mn > mx
    float part = 0.0f;                         // the farthest a vertex lies from its own node: what a drawn scale stretches
    void add(const glm::vec3& p, float reach = 0.0f) { mn = glm::min(mn, p - reach); mx = glm::max(mx, p + reach); }
};

struct DrawnNode {
    int parent = -1;
    glm::vec3 offset{};                 // from the parent node, a root's from the foot
    glm::vec3 mn{1.0f}, mx{-1.0f};      // the node's own vertices; unset for a helper
    bool turns = false;                 // a joint the game turns by code (turret, searchlight): any angle
    bool drawn() const { return mn.x <= mx.x; }
};

// One node's animation as the engine plays it (TransformMultiShape_BuildRecipe): a track may only turn the node, only move it, or both.
struct DrawnTrack {
    const glm::quat* turn = nullptr;
    const glm::vec3* move = nullptr;
    long frames = 0;
    bool plays() const { return frames > 0 && (turn || move); }
};

// Adds the model in one pose. track(n) returns the animated input of node n, or nullptr to keep it at rest.
template <class Track>
inline void growDrawnBox(DrawnBox& box, std::span<const DrawnNode> nodes, Track&& track)
{
    std::vector<glm::mat4> local(nodes.size());
    std::vector<float> step(nodes.size());   // the node's distance from its parent in this pose
    std::vector<unsigned char> done(nodes.size(), 0);
    const auto place = [&](auto& self, int n) -> void {
        if (done[n]) return;
        done[n] = 1;                    // before the parent: a loop in the links ends here
        mc2::sim::PoseNodeInput in;
        in.parent = nodes[n].parent;
        in.translation = nodes[n].offset;
        if (const mc2::sim::PoseNodeInput* t = track(n)) { in.animated = true; in.animation = t->animation; in.translation = t->translation; }
        step[n] = glm::length(in.translation);
        local[n] = mc2::sim::poseLocal(in);
        if (in.parent >= 0) { self(self, in.parent); local[n] = local[n] * local[in.parent]; }
    };
    for (int n = 0; n < static_cast<int>(nodes.size()); ++n) place(place, n);
    for (int n = 0; n < static_cast<int>(nodes.size()); ++n) {
        const DrawnNode& d = nodes[n];
        if (!d.drawn()) continue;
        // Below a turning joint every angle is possible: the ball round the outermost joint that holds the part.
        int joint = -1;
        float reach = 0.0f, chain = glm::length(glm::max(glm::abs(d.mn), glm::abs(d.mx)));
        box.part = std::max(box.part, chain);
        for (int a = n, steps = 0; a >= 0 && steps <= static_cast<int>(nodes.size()); a = nodes[a].parent, ++steps) {
            if (nodes[a].turns) { joint = a; reach = chain; }
            chain += step[a];
        }
        if (joint >= 0) { box.add(mc2::math::transformPoint(glm::vec3(0.0f), local[joint]), reach); continue; }
        for (int c = 0; c < 8; ++c)
            box.add(mc2::math::transformPoint({c & 1 ? d.mx.x : d.mn.x, c & 2 ? d.mx.y : d.mn.y, c & 4 ? d.mx.z : d.mn.z}, local[n]));
    }
}

// Adds the model in every frame of its tracks (index-parallel to the nodes); without a playing track that is the rest pose.
inline void growDrawnBox(DrawnBox& box, std::span<const DrawnNode> nodes, std::span<const DrawnTrack> tracks)
{
    long frames = 1;
    for (const DrawnTrack& t : tracks) if (t.plays()) frames = std::max(frames, t.frames);
    mc2::sim::PoseNodeInput pose;
    for (long f = 0; f < frames; ++f)
        growDrawnBox(box, nodes, [&](int n) -> const mc2::sim::PoseNodeInput* {
            const DrawnTrack& t = tracks[n];
            if (!t.plays()) return nullptr;
            const long at = std::min(f, t.frames - 1);
            pose.animation = t.turn ? t.turn[at] : mc2::math::quatXYZW(0.0f, 0.0f, 0.0f, 1.0f);
            pose.translation = t.move ? t.move[at] : nodes[n].offset;
            return &pose;
        });
}

}
