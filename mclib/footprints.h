// Stock mech footfalls, retained from the former crater manager.
#pragma once
#include "math/glm_config.h"

namespace Footprints {
void init();
void destroy();
void add(long shape, const glm::vec3& position, float rotation);
void render();   // draws the frame's SceneDraw footprints, never the live ring
}
namespace mc2::render_view { struct SceneDraw; }
namespace Footprints {
void extractRenderDraw(mc2::render_view::SceneDraw& out);   // Main, at the render extract: the ring the mech update fills
}
