// A shot's hit point on a vehicle must not depend on which LOD model is drawn. The real GVAppearance::getHitNode body is
// compiled here (sliced from mclib/gvactor_geometry.cpp) against stand-in members.
#include "doctest.h"

#include <glm/glm.hpp>

#include <cstddef>
#include <vector>

#define GVAppearance FakeGV
struct FakeGV {
    struct Pose {
        bool ready = false;
        glm::vec3 hitLeft{0.0f};
        std::vector<glm::vec3> shapeNodes;
    };
    struct Shape {
        long hitnode = -1;
        long GetNodeNameId(const char*) const { return hitnode; }
    };
    bool simPresentationPass = false;
    Pose poseStorage;
    Pose* simPose = &poseStorage;
    Shape shapeStorage;
    Shape* gvShape = &shapeStorage;
    long hitNodeId = -1;
    std::vector<glm::vec3> drawNodes;  // the drawn model's node positions
    void updateSimPose() {
        simPose->ready = true;
        simPose->hitLeft = glm::vec3(7.0f, 8.0f, 9.0f);  // the near model's "hitnode"
    }
    glm::vec3 getNodeIdPosition(long id) {
        if (!simPresentationPass && simPose->ready)
            return id >= 0 && static_cast<size_t>(id) < simPose->shapeNodes.size() ? simPose->shapeNodes[id] : glm::vec3(0.0f);
        return id >= 0 && static_cast<size_t>(id) < drawNodes.size() ? drawNodes[id] : glm::vec3(0.0f);
    }
    glm::vec3 getHitNode(void);
};
#include "gv_get_hit_node.inc"
#undef GVAppearance

TEST_CASE("gv hit node: two drawn models with another hitnode number give the same sim hit point") {
    FakeGV near5, far6;
    near5.gvShape->hitnode = 5;
    far6.gvShape->hitnode = 6;
    for (FakeGV* g : {&near5, &far6}) {
        g->simPose->shapeNodes.assign(8, glm::vec3(0.0f));
        g->simPose->shapeNodes[5] = glm::vec3(7.0f, 8.0f, 9.0f);
        g->simPose->shapeNodes[6] = glm::vec3(-1.0f);
        g->updateSimPose();  // the pose is ready: a lookup of the drawn model's number in shapeNodes gives 7,8,9 against -1
    }
    const glm::vec3 a = near5.getHitNode();
    const glm::vec3 b = far6.getHitNode();
    CHECK(a == b);
    CHECK(a == glm::vec3(7.0f, 8.0f, 9.0f));
}

TEST_CASE("gv hit node: the drawing pass still looks the node up in the drawn model") {
    FakeGV g;
    g.simPresentationPass = true;
    g.gvShape->hitnode = 2;
    g.drawNodes = {glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(3.0f, 3.0f, 3.0f)};
    CHECK(g.getHitNode() == glm::vec3(3.0f));
}
