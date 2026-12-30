// Implementation of PlayerChrome.h; included once, by UiDefs_draw.cpp, which owns the mod-aware texture loader.
namespace mc2::chrome {

static ImVec2 a(Box r) { return {r.x, r.y}; }
static ImVec2 b(Box r) { return {r.x + r.w, r.y + r.h}; }
static ImDrawList* layer(ImDrawList* d) { return d ? d : (GuiRuntime::IsEditorMode() ? ImGui::GetForegroundDrawList() : ImGui::GetBackgroundDrawList()); }
static constexpr ImU32 amber = IM_COL32(255, 138, 13, 255), blue = IM_COL32(58, 143, 217, 255);
static constexpr ImU32 grey = IM_COL32(130, 130, 130, 255), black = IM_COL32_BLACK, steel = IM_COL32(104, 112, 122, 255);

static ImU32 tint(State s)
{
    return s.off ? grey : s.down ? IM_COL32(165, 165, 165, 255) : s.hot || s.selected ? IM_COL32_WHITE : IM_COL32(212, 212, 212, 255);
}

enum Sheet { Options, Hud, SheetCount };

// One crop of an atlas, `src` in texels. False (nothing drawn) when the art is not there, so each caller keeps a drawn fallback.
static bool tile(ImDrawList* d, Sheet sheet, Box src, Box dst, ImU32 color)
{
    if (!mc2::textures::ready() || dst.w <= 0 || dst.h <= 0)
        return false;
    static uidefs_detail::UiElement atlas[SheetCount];
    static const char* const names[SheetCount] = {"mcl_options_1", "MCUI_High1"};
    auto& e = atlas[sheet];
    if (!e.textureNodeAssigned) {
        e.legacyTexture = std::string(names[sheet]) + ".tga";
        e.texturePath = std::string("data/art/gui/") + names[sheet] + ".png";
        uidefs_detail::ensureTexture(e);
    }
    const std::uint64_t id = e.textureNode ? mc2::textures::uiId(e.textureNode) : 0;
    if (!id || e.textureWidth <= 0 || e.textureHeight <= 0)
        return false;
    auto uv = [&](float x, float y) { return ImVec2(x / e.textureWidth, y / e.textureHeight); };
    d->AddImage(static_cast<ImTextureID>(id), a(dst), b(dst), uv(src.x + .5f, src.y + .5f), uv(src.x + src.w - .5f, src.y + src.h - .5f), color);
    return true;
}

static void marks(ImDrawList* d, Box r, ImU32 color)
{
    const float n = std::min({r.w * .23f, r.h * .32f, 12.f}), t = std::max(1.f, n * .3f);
    for (int i : {-1, 1})
        for (int j : {-1, 1}) {
            const float x = i > 0 ? r.x : r.x + r.w, y = j > 0 ? r.y : r.y + r.h;
            d->AddLine({x, y}, {x + n * i, y}, color, t);
            d->AddLine({x, y}, {x, y + n * j}, color, t);
        }
}

void corners(Box r, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    marks(layer(d), {r.x - 1, r.y - 1, r.w + 2, r.h + 2}, black);
    marks(layer(d), r, IM_COL32_WHITE);
}

// Every field and button: a dark face in one thin line (owner 12-30: hazard corners, hatching and bars were too much). The line and the face carry the state.
static float hair() { return std::max(1.f, std::floor(ImGui::GetFontSize() / 18.f)); }
static void bezel(ImDrawList* d, Box r, State s, bool = false)
{
    if (r.w <= 0 || r.h <= 0) return;
    const ImU32 face = s.off ? black : s.down ? IM_COL32(0, 24, 44, 255) : s.selected ? IM_COL32(56, 30, 0, 255) : s.hot ? IM_COL32(0, 34, 62, 255) : IM_COL32(9, 13, 18, 255);
    const ImU32 line = s.off ? IM_COL32(44, 48, 54, 255) : s.selected ? amber : s.hot || s.down ? IM_COL32(150, 162, 176, 255) : IM_COL32(66, 74, 84, 255);
    d->AddRectFilled(a(r), b(r), face);
    d->AddRect(a(r), b(r), line, 0.f, 0, hair());
    if (s.focus && !s.off) corners(r, d);
}
// The handle of sliders and scroll bars.
static void grip(ImDrawList* d, Box t, State s)
{
    d->AddRectFilled(a(t), b(t), s.off ? IM_COL32(60, 64, 70, 255) : s.hot || s.down ? IM_COL32_WHITE : IM_COL32(150, 162, 176, 255));
}

// Window frame: black field in one steel line.
void panel(Box r, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive() || r.w <= 0 || r.h <= 0) return;
    d = layer(d);
    d->AddRectFilled(a(r), b(r), black);
    d->AddRect(a(r), b(r), steel, 0.f, 0, hair());
}

void button(Box r, State s, const char* label, float px, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    d = layer(d);
    bezel(d, r, s);
    if (!label || !*label || r.w < 6 || r.h < 6) return;
    auto* f = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", int(px + .5f)));
    if (!f) return;
    px = std::min(px, r.h * .68f);
    auto z = f->CalcTextSizeA(px, FLT_MAX, 0, label);
    if (z.x > r.w * .89f) px *= r.w * .89f / z.x;
    z = f->CalcTextSizeA(px, FLT_MAX, 0, label);
    const ImU32 ink = s.off ? grey : s.hot || s.down ? IM_COL32_WHITE : s.selected ? amber : blue;
    d->AddText(f, px, {r.x + (r.w - z.x) * .5f, r.y + (r.h - z.y) * .5f + (s.down ? 1 : 0)}, ink, label);
}

void toggle(bool experimental, bool enabled, int focus, float sx, float sy, float ox, float oy)
{
    if (!GuiRuntime::FrameActive()) return;
    ImDrawList* d = layer(nullptr);
    const Box all{ox + layout.x * sx, oy + layout.y * sy, layout.w * sx, layout.h * sy};
    const float edge = std::max(1.f, sy * .6f);
    d->AddRectFilled(a(all), b(all), steel);   // one shared edge: the steel shows between and around the two recesses
    for (int i : {0, 1}) {
        const Box t = half(i);
        const Box r{ox + t.x * sx, oy + t.y * sy, t.w * sx, t.h * sy};
        const Box in{r.x + (i ? edge * .5f : edge), r.y + edge, r.w - edge * 1.5f, r.h - edge * 2.f};
        const bool hot = enabled && ImGui::IsMouseHoveringRect(a(r), b(r), false);
        const bool down = hot && ImGui::IsMouseDown(0);
        const bool on = experimental == (i == 0);
        d->AddRectFilled(a(in), b(in), down ? IM_COL32(0, 20, 40, 255) : on ? IM_COL32(0, 47, 85, 255) : hot ? IM_COL32(20, 28, 36, 255) : IM_COL32(6, 9, 12, 255));
        const ImU32 ink = !enabled ? grey : hot || down ? IM_COL32_WHITE : on ? amber : blue;
        if (auto* f = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", int(9 * sy + .5f)))) {
            float px = std::min(9.f * sy, in.h * .8f);
            const char* label = i ? "CLASSIC" : "EXPERIMENTAL LAYOUT";
            auto z = f->CalcTextSizeA(px, FLT_MAX, 0, label);
            if (z.x > in.w * .92f) px *= in.w * .92f / z.x;
            z = f->CalcTextSizeA(px, FLT_MAX, 0, label);
            d->AddText(f, px, {in.x + (in.w - z.x) * .5f, in.y + (in.h - z.y) * .5f + (down ? 1 : 0)}, ink, label);
        }
        if (on && enabled) marks(d, {in.x + 1, in.y + 1, in.w - 2, in.h - 2}, amber);
        if (focus == i && enabled) corners(r, d);
    }
}

void check(Box r, State s, bool mixed, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    d = layer(d);
    if (!tile(d, Options, {s.selected && !mixed ? 205.f : 193.f, 47, 12, 12}, r, tint(s))) {
        marks(d, r, s.off ? grey : blue);
        if (s.selected) d->AddCircleFilled({r.x + r.w / 2, r.y + r.h / 2}, r.w * .24f, amber);
    }
    if (mixed) d->AddLine({r.x + r.w * .2f, r.y + r.h / 2}, {r.x + r.w * .8f, r.y + r.h / 2}, s.off ? grey : amber, r.h * .14f);
    if (s.focus) corners(r, d);
}

void arrow(Box r, bool down, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    const float w = std::min(r.w * .7f, r.h * 1.5f);
    tile(layer(d), Hud, {182, down ? 70.f : 48.f, 16, 8}, {r.x + (r.w - w) / 2, r.y + (r.h - w / 2) / 2, w, w / 2}, IM_COL32_WHITE);
}

void scroll(Box r, Box t, State s, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    d = layer(d);
    d->AddRectFilled(a(r), b(r), black);
    grip(d, t, s);
}

float sliderEnd(float railHeight) { return 19.f * railHeight / 21.f; }

void slider(Box r, Box t, State s, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    d = layer(d);
    // One thin rail, amber up to the handle.
    const float e = std::min(sliderEnd(r.h), r.w * .25f), h = std::max(2.f, std::round(r.h * .1f)), y = std::round(r.y + (r.h - h) * .5f), mid = t.x + t.w * .5f;
    d->AddRectFilled({r.x + e, y}, {r.x + r.w - e, y + h}, IM_COL32(52, 58, 66, 255));
    if (!s.off) d->AddRectFilled({r.x + e, y}, {mid, y + h}, IM_COL32(168, 90, 8, 255));
    const float w = std::max(4.f, std::round(t.w * .4f)), g = std::round(r.h * .56f);
    grip(d, {std::round(mid - w * .5f), std::round(r.y + (r.h - g) * .5f), w, g}, s);
    if (s.focus) corners(r, d);
}

void row(Box r, State s, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    d = layer(d);
    if (!s.off && (s.hot || s.down || s.selected)) {
        d->AddRectFilled(a(r), b(r), s.down ? IM_COL32(90, 42, 0, 255) : IM_COL32(0, 47, 85, 220));
    }
    if (s.focus) corners(r, d);
}

void edit(Box r, State s, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    bezel(layer(d), r, {s.hot, false, s.off, false, s.focus}, true);
}

void dropdown(Box r, State s, bool open, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive()) return;
    d = layer(d);
    bezel(d, r, s, true);
    arrow({r.x + r.w - r.h, r.y, r.h, r.h}, !open, d);
}

void tooltip(Box r, const char* text, float px, ImDrawList* d)
{
    if (!GuiRuntime::FrameActive() || !text || !*text) return;
    d = layer(d);
    bezel(d, r, {}, true);
    if (auto* f = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", int(px + .5f))))
        d->AddText(f, px, {r.x + px * .6f, r.y + (r.h - px) * .5f}, IM_COL32(232, 238, 244, 255), text);
}

}  // namespace mc2::chrome
