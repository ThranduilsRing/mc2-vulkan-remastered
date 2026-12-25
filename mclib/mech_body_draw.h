#pragma once
// What a mech draws this frame, from its gates (649c; Astra HIGH 105/107). Pure, so tests/unit pins it.

struct MechBodyDraw {
    bool pose = false;        // updateGeometry this frame
    bool submit = false;      // body reaches the GPU mech batcher
    bool shadowOnly = false;  // ... with kMechRenderFlagShadowOnly: skin, shadow casters and RT movers, no depth/colour draw
    bool effects = false;     // attached dust, jump jets, smoke
    bool overlays = false;    // bars, brackets, name tags
};

// renderVis: the render gate (inView, or the lagged GPU readback when the cull lifecycle is on). shownModel: visible && contactView.model.
// cullSkip: the lagged GPU cull and the CPU test agree a drawn body is off the view. The cockpit eye hides the body and its
// overlays only: the body still casts (raster and RT shadow) and its effects keep drawing.
constexpr MechBodyDraw mechBodyDraw(bool renderVis, bool shownModel, bool cullSkip, bool cockpitHidden, bool shadowInView) {
    MechBodyDraw d;
    d.pose = renderVis || shadowInView || cockpitHidden;
    if (!shownModel) return d;
    if (renderVis) {
        d.submit = !cullSkip;
        d.shadowOnly = cockpitHidden;
        d.effects = true;
        d.overlays = !cockpitHidden;
    } else if (shadowInView || cockpitHidden) {
        d.submit = true;
        d.shadowOnly = true;
        d.effects = cockpitHidden;
    }
    return d;
}
