// Draw-call stepping aid: while enabled, the arrow keys limit how many draw calls a frame
// submits, B arms a break at the current count, R clears both, Escape clears and leaves.
static bool g_debug_draw_calls;

bool gos_RenderGetEnableDebugDrawCalls() { return g_debug_draw_calls; }
void gos_RenderEnableDebugDrawCalls() { g_debug_draw_calls = true; }
void gos_RenderUpdateDebugInput()
{
    gosASSERT(g_gos_renderer != nullptr);
    gosRenderer& renderer = *g_gos_renderer;
    const uint32_t current = renderer.getNumDrawCallsToDraw();
    const uint32_t step = gos_GetKeyStatus(KEY_LSHIFT) != KEY_FREE ? 10u : 1u;
    auto clearLimits = [&renderer] {
        renderer.setBreakOnDrawCall(false);
        renderer.setNumDrawCallsToDraw(0);
    };
    const DWORD pressed = gos_GetKey() >> 8;
    if (pressed == KEY_LEFT) {
        renderer.setNumDrawCallsToDraw(current > step ? current - step : 0u);
    } else if (pressed == KEY_RIGHT) {
        renderer.setNumDrawCallsToDraw(current + step);
    } else if (pressed == KEY_B) {
        renderer.setBreakOnDrawCall(!renderer.getBreakOnDrawCall());
        renderer.setBreakDrawCall(current);
    } else if (pressed == KEY_R) {
        clearLimits();
    } else if (pressed == KEY_ESCAPE) {
        clearLimits();
        g_debug_draw_calls = false;
    }
}
