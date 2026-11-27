#pragma once
#include "../RenderCore/axis_convert.h"

namespace mc2selection {
// Row-major placement and model delta, exactly as the GPU batcher composes them.
// Visit a rigid bone's rest VBO box in MC2 world coordinates.
template<class Vec, class Visit>
void placedBox(const Vec& lo, const Vec& hi, const float* delta,
               const float* placement, float lift, int liftAxis, Visit visit)
{
    for (int corner = 0; corner < 8; ++corner) {
        const float p[3] = {corner & 1 ? hi.x : lo.x,
                            corner & 2 ? hi.y : lo.y, corner & 4 ? hi.z : lo.z};
        float model[3], world[3];
        for (int r = 0; r < 3; ++r)
            model[r] = delta[r*4]*p[0] + delta[r*4+1]*p[1] + delta[r*4+2]*p[2] + delta[r*4+3];
        for (int r = 0; r < 3; ++r)
            world[r] = placement[r*4]*model[0] + placement[r*4+1]*model[1]
                     + placement[r*4+2]*model[2] + placement[r*4+3];
        world[liftAxis] += lift;
        Vec point;
        point.x = world[0]; point.y = world[1]; point.z = world[2];
        visit(renderToMc2(point));
    }
}
}
