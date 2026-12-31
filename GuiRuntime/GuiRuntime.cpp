#include "Platform/ImGuiHost.hpp"
#include "Platform/Crash.hpp"
#include "Platform/FileSystem.hpp"
#include "Platform/Input.hpp"
#include "Platform/Window.hpp"


#include "GuiRuntime_internal.h"
#include "UiScript.h"
#include "../mclib/file.h"
#include "../code/net/user_paths.h"
#include "GuiWindowPolicy.h"
#include "../gui/menu_focus.h"
#include "Gates/render_options.h"
#include "TuneMode.h"
#include <optional>
#include "mc2fmt.h"
#include "../GameOS/gameos/debug_renderer.h"
#include "../GameOS/gameos/hitch_stats.h"
#include "../GameOS/gameos/perf_readout.h"
#include "../GameOS/gameos/gos_visual_diff.h"
#include "../GameOS/gameos/gos_smoke.h"
#include "Gates/render_options.h"


// Live cliff mesh-decal tuning panel.
// Forward-declared plain API (defined in mclib/cliff_decal_tuning.cpp; resolved at
// mc2 link) so this TU need not pull in Stuff/batcher headers. See that file.
namespace CliffDecalTuning {
    bool cliffDecal_hasDecal();
    void cliffDecal_getKnobs(float* scale, float* offset, float* lateral,
                             float* lift, float* yawDeg, float* pitchDeg);
    void cliffDecal_setKnobsAndApply(float scale, float offset, float lateral,
                                     float lift, float yawDeg, float pitchDeg);
    void cliffDecal_logValues();
}

bool g_imguiInitialized = false;
// The context THIS runtime created. A process can host a second ImGui owner
// (the standalone Viewer creates its own context too); ImGui's "current context"
// is a single global, so we pin our own before any teardown to avoid the backend
// shutdown deref-ing a NULL or foreign context (the on-exit crash in
// ImGui_ImplOpenGL3_Shutdown -> DestroyPlatformWindows). NULL for the main game
// where this is the only context, in which case pinning is a no-op.
static ImGuiContext* s_imguiContext = nullptr;

static std::vector<std::function<void()>> s_postRenderFns;
static std::vector<std::function<bool()>> s_foregroundCursorFns;

namespace gui_runtime_detail {

bool s_frameActive = false;
bool s_useSDL3Backend = false;
std::unordered_map<std::string, ImFont*> s_uiFonts;
static ImGuiStyle s_unscaledStyle;

// Shared defaults and live controls use the same ImGuiStyle instance.
static void editorStyleDefaults() {
    ImGui::StyleColorsDark();
    auto& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(12,12);
    style.FramePadding = ImVec2(10,6);
    style.ItemSpacing = ImVec2(8,7);
    style.ItemInnerSpacing = ImVec2(6,5);
    style.WindowRounding = 6;
    style.FrameRounding = 4;
    style.GrabRounding = 4;
    style.TabRounding = 4;
    style.ScrollbarRounding = 6;
    style.WindowBorderSize = 1;
    style.FrameBorderSize = 1;
    style.DockingSeparatorSize = 5;
    auto* c = style.Colors;
    c[ImGuiCol_Text] = ImVec4(.88f,.90f,.92f,1);
    c[ImGuiCol_WindowBg] = ImVec4(.075f,.09f,.11f,1);
    c[ImGuiCol_ChildBg] = c[ImGuiCol_WindowBg];
    c[ImGuiCol_PopupBg] = ImVec4(.10f,.12f,.14f,1);
    c[ImGuiCol_Border] = ImVec4(.23f,.27f,.30f,1);
    c[ImGuiCol_FrameBg] = ImVec4(.12f,.15f,.18f,1);
    c[ImGuiCol_Button] = ImVec4(.17f,.21f,.25f,1);
    c[ImGuiCol_ButtonHovered] = ImVec4(.25f,.35f,.40f,1);
    c[ImGuiCol_ButtonActive] = ImVec4(.29f,.46f,.49f,1);
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_TitleBg] = c[ImGuiCol_WindowBg];
    c[ImGuiCol_TitleBgActive] = ImVec4(.12f,.18f,.21f,1);
    c[ImGuiCol_Tab] = c[ImGuiCol_FrameBg];
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TitleBgActive];
    c[ImGuiCol_TabHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_Header] = c[ImGuiCol_Button];
    c[ImGuiCol_HeaderHovered] = c[ImGuiCol_ButtonHovered];
    c[ImGuiCol_HeaderActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_CheckMark] = ImVec4(.53f,.77f,.73f,1);
    c[ImGuiCol_SliderGrab] = c[ImGuiCol_CheckMark];
    c[ImGuiCol_SliderGrabActive] = c[ImGuiCol_ButtonActive];
    c[ImGuiCol_DockingEmptyBg] = c[ImGuiCol_WindowBg];
    s_unscaledStyle = style;
}

static bool isEnabled() {
    static int cached = -1;
    if (cached < 0) {
        cached = mc2::gate::get<"MC2_IMGUI">();
    }
    return cached == 1;
}

// ImGui always draws through the Vulkan renderer (the GL ImGui renderer and its MC2_VK_IMGUI kill switch were removed).

static bool traceEnabled()
{
    return false;
}

static const char* fileForFamily(std::string_view family)
{
    // Agency (Elfring, restricted licence, broken 'u' glyph) and Impact (Monotype) are not redistributable;
    // the catalog names stay, the faces are the open Liberation Sans Narrow.
    if (family == "agency")        return "LiberationSansNarrow-Regular.ttf";
    if (family == "agency_bold")   return "LiberationSansNarrow-Bold.ttf";
    if (family == "impact")        return "LiberationSansNarrow-Bold.ttf";
    if (family == "blade_runner")  return "BladeRunnerMovieFont.ttf";
    if (family == "cousine")       return "Cousine-Regular.ttf";
    if (family == "roboto")        return "Roboto-Medium.ttf";
    if (family == "liberation_sans_narrow") return "LiberationSansNarrow-Regular.ttf";
    return "LiberationSans-Regular.ttf";
}

static std::filesystem::path executableDirectory()
{
    if (const auto* base = mc2::platform::ExecutableDirectory())
        // SDL includes the trailing separator. Strip it so parent searches start one level up.
        return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(base))).parent_path();
    return std::filesystem::current_path();
}

static bool regularFile(const std::filesystem::path& p)
{
    std::error_code ec;
    return std::filesystem::exists(p, ec) && std::filesystem::is_regular_file(p, ec);
}

static std::optional<std::filesystem::path> resolveFontFile(std::string_view filename)
{
    const std::filesystem::path exe = executableDirectory();
    const std::filesystem::path cwd = std::filesystem::current_path();
    const std::filesystem::path relData     = std::filesystem::path("data") / "fonts" / "ui" / filename;
    const std::filesystem::path relAssets   = std::filesystem::path("assets") / "graphics" / "fonts" / filename;
    const std::filesystem::path relVendored = std::filesystem::path("3rdparty") / "imgui" / "misc" / "fonts" / filename;

    const std::array<std::filesystem::path, 12> candidates = {
        exe / relData,
        cwd / relData,
        exe / relAssets,
        cwd / relAssets,
        exe / relVendored,
        cwd / relVendored,
        cwd.parent_path() / relVendored,
        exe.parent_path() / relVendored,
        cwd.parent_path().parent_path() / relVendored,
        exe.parent_path().parent_path() / relVendored,
        cwd.parent_path().parent_path().parent_path() / relVendored,
        exe.parent_path().parent_path().parent_path() / relVendored,
    };

    for (const std::filesystem::path& p : candidates) {
        if (regularFile(p))
            return p;
    }

    return std::nullopt;
}

static void loadFontFamily(ImGuiIO& io, std::string_view familyName, std::string_view filename)
{
    const auto fontPath = resolveFontFile(filename);
    std::vector<unsigned char> packed;
    if (!fontPath) {
        File file;
        const std::string key = "data/fonts/ui/" + std::string(filename);
        if (file.open(key.c_str()) != 0) return;
        packed.resize(file.getLength());
        if (packed.empty() || file.read(packed.data(), static_cast<long>(packed.size())) != static_cast<long>(packed.size())) return;
    }

    const int sizes[] = {8, 10, 12, 14, 16, 17, 18, 20, 22, 24, 28, 32, 36, 48};
    for (int size : sizes) {
        ImFont* font = nullptr;
        if (fontPath) font = io.Fonts->AddFontFromFileTTF(fontPath->string().c_str(), static_cast<float>(size));
        else {
            void* bytes = ImGui::MemAlloc(packed.size());
            std::memcpy(bytes, packed.data(), packed.size());
            font = io.Fonts->AddFontFromMemoryTTF(bytes, static_cast<int>(packed.size()), static_cast<float>(size));
        }
        if (font)
            s_uiFonts[fontKey(familyName, size)] = font;
    }

    if (traceEnabled())
        mc2::fmt::print_err("[IMGUI_FONT] loaded family={} file={}\n", familyName, fontPath ? fontPath->string().c_str() : "mc2pak");
}

static void loadUiFonts(ImGuiIO& io)
{
    s_uiFonts.clear();
    // Bake at 4K density while retaining 1080p metrics; resizing needs no atlas upload.
    ImFontConfig defaultConfig;
    defaultConfig.OversampleH = defaultConfig.OversampleV = 1;
    defaultConfig.PixelSnapH = true;
    defaultConfig.RasterizerDensity = 2.0f;
    io.FontDefault = io.Fonts->AddFontDefault(&defaultConfig);
    loadFontFamily(io, "agency",                fileForFamily("agency"));
    loadFontFamily(io, "agency_bold",           fileForFamily("agency_bold"));
    loadFontFamily(io, "impact",                fileForFamily("impact"));
    loadFontFamily(io, "blade_runner",          fileForFamily("blade_runner"));
    loadFontFamily(io, "cousine",               fileForFamily("cousine"));
    loadFontFamily(io, "roboto",                fileForFamily("roboto"));
    loadFontFamily(io, "liberation_sans",       fileForFamily("liberation_sans"));
    loadFontFamily(io, "liberation_sans_narrow",fileForFamily("liberation_sans_narrow"));
}

} // namespace gui_runtime_detail
using namespace gui_runtime_detail;

// Editor-mode flag (see header). Default false == GAME: no editor dockspace, so
// ImGui windows float. The editor sets it true before Init().
static bool s_editorMode = false;
void GuiRuntime::SetEditorMode(bool on) {
    s_editorMode = on;
    if (ImGui::GetCurrentContext()) {
        if (on) ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        else ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_DockingEnable;
    }
}
bool GuiRuntime::IsEditorMode() { return s_editorMode; }
void GuiRuntime::FocusEditorPanel(std::string_view name) {
    ImGui::SetNextWindowFocus();
    if (auto* window = ImGui::FindWindowByName(std::string(name).c_str()))
        if (window->DockNode && window->DockNode->TabBar)
            window->DockNode->TabBar->NextSelectedTabId = window->TabId;
}

void GuiRuntime::NotifyResize(int framebufferW, int framebufferH,
                               int windowW, int windowH)
{
    if (!g_imguiInitialized || !ImGui::GetCurrentContext())
        return;

    ImGuiIO& io = ImGui::GetIO();

    const float fbW = static_cast<float>(framebufferW > 0 ? framebufferW : 1);
    const float fbH = static_cast<float>(framebufferH > 0 ? framebufferH : 1);

    // Game UI draws in drawable pixels. The legacy logical canvas can
    // change mid-frame without changing that draw list's coordinate space.
    const float wW = s_editorMode && windowW > 0 ? static_cast<float>(windowW) : fbW;
    const float wH = s_editorMode && windowH > 0 ? static_cast<float>(windowH) : fbH;

    io.DisplaySize = ImVec2(wW, wH);

    // FramebufferScale bridges the logical-pixel DisplaySize and the
    // physical-pixel framebuffer for HiDPI displays.  On standard displays
    // this is (1,1); on Retina/HiDPI it is (2,2) or similar.
    io.DisplayFramebufferScale = ImVec2(wW > 0.0f ? fbW / wW : 1.0f,
                                        wH > 0.0f ? fbH / wH : 1.0f);
}

bool GuiRuntime::GetDisplaySize(float& w, float& h)
{
    w = 0.0f;
    h = 0.0f;
    // Prefer
    // Environment.drawableWidth/Height — the values gos updates SYNCHRONOUSLY
    // on every resolution/window change (gos_SetScreenMode handleEvents,
    // SIZE_CHANGED). io.DisplaySize is fed FROM these via
    // NotifyResize but lags during the load-time resolution-transition window
    // (the async load pump renders between the change request and the next
    // ImGui NewFrame), which drew load art / text with two different scales
    // for a frame. One source of truth ends that class. ImGui DisplaySize
    // stays as the fallback for early-boot frames where drawable is not yet
    // populated.
    {
        int dw = 0, dh = 0;
        gos_GetEnvironmentDrawableSize(&dw, &dh);
        if (dw > 0 && dh > 0) {
            w = static_cast<float>(dw);
            h = static_cast<float>(dh);
            return true;
        }
    }
    if (!g_imguiInitialized || !ImGui::GetCurrentContext())
        return false;
    const ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x <= 0.0f || io.DisplaySize.y <= 0.0f)
        return false;
    w = io.DisplaySize.x;
    h = io.DisplaySize.y;
    return true;
}

void GuiRuntime::Init() {
    if (!isEnabled()) return;
    if (g_imguiInitialized) return;

    IMGUI_CHECKVERSION();
    s_imguiContext = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
#ifndef PLATFORM_WINDOWS
    static std::string iniPath;
    iniPath = mc2::net::userFile("imgui.ini");
    io.IniFilename = iniPath.c_str();
#endif
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    // Stop the ImGui SDL backend from managing the OS
    // cursor (it calls SDL_ShowCursor/SDL_SetCursor every frame over its
    // windows). MC2 hides the OS cursor (SDL_HideCursor()) and draws
    // its own in-game cursor sprite; without this flag the ImGui menu re-shows
    // the Windows arrow on top of the in-game cursor.
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    // The SDL backend has its own capture/warp path, separate from GameOS.
    if (gos_NoUserPresentRequested()) io.ConfigFlags |= ImGuiConfigFlags_NoMouse;
    // Menus request an ImGui software pointer each frame so it composites
    // above their opaque UI through Vulkan. Gameplay retains the MC2 sprite.
    //
    // Docking (vendored ImGui v1.91.8-docking): floating editor panels ->
    // real dockable layout, default-docked into a right-side column on first run (see
    // BuildEditorDockspace). Layout persists via imgui.ini. Opt out: MC2_EDITOR_DOCK=0.
    // EDITOR ONLY: docking is an editor affordance. In the GAME (s_editorMode
    // false) we must NOT enable docking -- a docked window cannot be dragged out
    // and the central dockspace is editor UX. Game ImGui windows float.
    if (s_editorMode) {
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    }

    loadUiFonts(io);
    if (s_editorMode) editorStyleDefaults();
    else {
        ImGui::StyleColorsDark();
        s_unscaledStyle = ImGui::GetStyle();
    }

    mc2::platform::InitializeImGuiHost(graphics::getSDLWindow());
    io.Fonts->Build();

    g_imguiInitialized = true;
    if (s_editorMode) io.FontDefault = findUiFont("roboto", 17);
    s_useSDL3Backend = true;
}

void GuiRuntime::Shutdown() {
    if (!g_imguiInitialized) return;
#ifdef MC2_VULKAN
    // VK-IMGUI: shut the Vulkan ImGui renderer down first when it owns the frame.
    mc2vk::getOrCreateEnginePresentVk().shutdownImguiVulkanRenderer();
#endif
    g_imguiInitialized = false;
    s_frameActive = false;
    // Pin OUR context first: a second ImGui owner in the same process (the
    // standalone Viewer) shares ImGui's single global "current context" and may
    // have left a foreign context current -- or already destroyed it, leaving
    // NULL. Running the backend shutdown on a NULL/foreign context is what
    // crashed on exit (ImGui_ImplOpenGL3_Shutdown -> DestroyPlatformWindows).
    if (s_imguiContext)
        ImGui::SetCurrentContext(s_imguiContext);
    if (ImGui::GetCurrentContext() == nullptr) {
        s_imguiContext = nullptr;
        s_uiFonts.clear();
        s_useSDL3Backend = false;
        return;
    }
    // ImGui backend shutdown accesses internal context state (Viewports) that can
    // be corrupted by heap overwrites in the game's TGL/texture teardown paths.
    // On a process-exit path leaking GL objects is harmless; guard with SEH so
    // the crash doesn't surface to the user as a crash-report dialog.
    mc2::platform::InvokeProtected([](void*) {
        if (s_useSDL3Backend)
            mc2::platform::ShutdownImGuiHost();
        ImGui::DestroyContext();
    }, nullptr);

    s_imguiContext = nullptr;
    s_uiFonts.clear();
    s_useSDL3Backend = false;
}

// --- Dockspace -------------------------------------------------------------------
namespace {
bool s_editorPanelsVisible = true;
ImGuiID s_editorDockId = 0;
}
bool GuiRuntime::AutoDockActive() { return s_editorMode; }
bool GuiRuntime::EditorPanelsVisible() { return s_editorPanelsVisible; }
void GuiRuntime::SetEditorPanelsVisible(bool visible) { s_editorPanelsVisible = visible; }
bool GuiRuntime::EditorSceneRect(int& x, int& y, int& w, int& h) {
    if (!s_editorMode || !s_editorPanelsVisible || !s_editorDockId) return false;
    const auto* node = ImGui::DockBuilderGetCentralNode(s_editorDockId);
    if (!node) return false;
    const auto* vp = ImGui::GetMainViewport();
    x = static_cast<int>(node->Pos.x - vp->Pos.x);
    y = static_cast<int>(node->Pos.y - vp->Pos.y);
    w = std::max(1, static_cast<int>(node->Size.x));
    h = std::max(1, static_cast<int>(node->Size.y));
    return true;
}
void GuiRuntime::EditorSceneViewport(float* w, float* h, float* x, float* y) {
    gos_GetViewport(w,h,x,y);
    int ox=0, oy=0, sw=0, sh=0;
    if (EditorSceneRect(ox,oy,sw,sh)) {
        *w=static_cast<float>(sw); *h=static_cast<float>(sh);
        *x=0; *y=0;
    }
}
bool GuiRuntime::EditorScenePoint(int& x, int& y) {
    int ox=0, oy=0, w=0, h=0;
    if (!EditorSceneRect(ox,oy,w,h)) return true;
    x -= ox; y -= oy;
    return x >= 0 && y >= 0 && x < w && y < h;
}
void GuiRuntime::DrawEditorStyle() {
    if (ImGui::Begin("Editor Style")) {
        ImGui::TextUnformatted("Shared editor / tune appearance");
        ImGui::ShowStyleEditor();
        s_unscaledStyle = ImGui::GetStyle();
    }
    ImGui::End();
}
static void BuildEditorDockspace() {
    if (!s_editorMode) return;
    const auto* vp = ImGui::GetMainViewport();
    s_editorDockId = ImGui::GetID("MC2EditorDock");
    const bool build = !ImGui::DockBuilderGetNode(s_editorDockId);
    static int focusTools=0;
    if (build) focusTools=3;
    ImGui::DockSpaceOverViewport(s_editorDockId, vp,
        ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode |
        (s_editorPanelsVisible ? 0 : ImGuiDockNodeFlags_KeepAliveOnly));
    if (focusTools>0) { ImGui::SetWindowFocus("Tools"); --focusTools; }
    if (!build) return;
    ImGui::DockBuilderRemoveNode(s_editorDockId);
    ImGui::DockBuilderAddNode(s_editorDockId, ImGuiDockNodeFlags_DockSpace |
        ImGuiDockNodeFlags_PassthruCentralNode | ImGuiDockNodeFlags_NoDockingOverCentralNode);
    ImGui::DockBuilderSetNodeSize(s_editorDockId, vp->Size);
    ImGuiID center=s_editorDockId, left=0, right=0, lower=0;
    ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.19f, &left, &center);
    ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.27f, &right, &center);
    ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.38f, &lower, &left);
    for (const char* name : {"Object", "Inspector", "Object Inspector"})
        ImGui::DockBuilderDockWindow(name, left);
    ImGui::DockBuilderDockWindow("Scene Outliner", lower);
    for (const char* name : {"Tools", "Mission Tools", "Place Tool", "Map Generator", "Objects",
            "AI / Brain / Orders", "Asset Browser", "Objectives Overview", "Campaign Overview",
            "Telemetry", "Gameplay Debugger", "Playtest Results", "Undo History", "Command Palette",
            "Beauty Sidecar Preview", "Debug Overlays", "Task Monitor", "Foliage Detail",
            "Renderer Features", "GPU Passes", "Frame Inspector", "Mission Save Readiness", "Editor Style", "Editor Status",
            "Graphics Options  [Ctrl+Shift+G]", "Beauty", "Debug"})
        ImGui::DockBuilderDockWindow(name, right);
    ImGui::DockBuilderFinish(s_editorDockId);
}

void GuiRuntime::NewFrame() {
    if (!g_imguiInitialized) return;
#ifdef MC2_VULKAN
    { mc2_hitch2::Scope hitchPrep("gui.prepareVulkanFrame"); mc2vk::getOrCreateEnginePresentVk().prepareImguiVulkanFrame(); }
#endif
    // Keep SDL's OS capture/warp path disabled even when synthetic input is active.
    if (gos_NoUserPresentRequested()) ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouse;
    if (s_useSDL3Backend)
        mc2::platform::BeginImGuiHostFrame();

    // The foreign editor child uses physical client pixels at scale one.
    if (SDL_GetWindowFlags(graphics::getSDLWindow()) & SDL_WINDOW_EXTERNAL)
        ImGui::GetIO().DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
    if (!s_editorMode) {
        // Game UI lays out in drawable pixels (see NotifyResize), but the SDL backend just reset
        // DisplaySize to window points and FramebufferScale to the pixel density. On a HiDPI display
        // (macOS Retina, density 2) that drew the whole menu at 2x, cropped to the top-left.
        int dw = 0, dh = 0;
        gos_GetEnvironmentDrawableSize(&dw, &dh);
        if (dw > 0 && dh > 0) {
            ImGui::GetIO().DisplaySize = ImVec2(static_cast<float>(dw), static_cast<float>(dh));
            ImGui::GetIO().DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
        }
        const float scale = gui_window_policy::scaleForHeight(ImGui::GetIO().DisplaySize.y);
        // ACCESS-03: TextScale grows the game's ImGui text only (spacing keeps the height scale); 0 = 100% = unchanged.
        const float textMul = gui_window_policy::textScaleForOption(mc2::options::current().textScale);
        ImGui::GetIO().FontDefault->Scale = scale * textMul;
        // The fonts the menus and the options page actually push (FindUiFont) are separate atlas fonts: they scale too.
        for (auto& [key, font] : s_uiFonts)
            if (font && font != ImGui::GetIO().FontDefault) font->Scale = textMul;
        ImGui::GetStyle() = s_unscaledStyle;
        ImGui::GetStyle().ScaleAllSizes(scale);
    }

#ifdef PLATFORM_WINDOWS
    // Win32 input polling
    // The GL child HWND uses a custom WndProc (MC2EditorGLChild) that SDL does
    // not subclass, so SDL never generates SDL_Events for mouse/keyboard input.
    // ImGui_ImplSDL3 therefore cannot feed the ImGui IO queue automatically.
    //
    // Solution: poll Win32 state here, directly before ImGui::NewFrame(), so
    // that when NewFrame runs it has accurate mouse position and can set
    // WantCaptureMouse correctly for this frame's message dispatch.
    if (s_editorMode && !ui_script::enabled()) {
        ImGuiIO& io = ImGui::GetIO();

        auto* sdlWin = graphics::getSDLWindow();
        float mx = 0.f, my = 0.f;
        if (mc2::platform::CursorPosition(sdlWin, &mx, &my)) {
            const auto r = mc2::platform::WindowBounds(sdlWin);
            if (r.w > 0 && r.h > 0) {
                mx *= io.DisplaySize.x / static_cast<float>(r.w);
                my *= io.DisplaySize.y / static_cast<float>(r.h);
            }
            io.AddMousePosEvent(mx, my);
        }

        // Mouse buttons: NOT polled here via GetAsyncKeyState.
        //
        // Polling buttons every frame sets io.MouseDown[n]=true while any button
        // is physically held, which makes ImGui's internal mouse_any_down=true and
        // therefore forces WantCaptureMouse=true for ALL clicks -- including viewport
        // clicks that must reach the GameOS input system for inspector picks etc.
        //
        // Button injection is handled selectively in ForwardMouseToEditor:
        // only when WantCaptureMouse is already true (mouse hovering an ImGui window)
        // are events injected and the WM_BUTTON* message consumed.  Viewport clicks
        // fall through to the MFC/GameOS path unchanged.

        // Modifier keys: inject per-frame from Win32.
        // ImGui deduplicates state-unchanged key events, so unconditional calls
        // per frame are fine and match what the official SDL/Win32 backends do.
        io.AddKeyEvent(ImGuiMod_Ctrl,  (mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::LeftCtrl)) || mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::RightCtrl))));
        io.AddKeyEvent(ImGuiMod_Shift, (mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::LeftShift)) || mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::RightShift))));
        io.AddKeyEvent(ImGuiMod_Alt,   (mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::LeftAlt)) || mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::RightAlt))));

        // Individual keys (edge-detect):
        // F  -> demo window toggle (via ImGui::IsKeyPressed in Render())
        // G  -> Ctrl+Shift+G opens Graphics Options (ImGui shortcut)
        static bool s_F = false, s_G = false;
        bool F_cur = mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::F));
        bool G_cur = mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::G));
        if (F_cur != s_F) { io.AddKeyEvent(ImGuiKey_F, F_cur); s_F = F_cur; }
        io.AddKeyEvent(ImGuiKey_GraveAccent, mc2::platform::InputKeyDown(mc2::platform::ScanCode(mc2::platform::Key::Grave)));
        if (G_cur != s_G) { io.AddKeyEvent(ImGuiKey_G, G_cur); s_G = G_cur; }
    }
#endif

    // The off-screen scripted player also drives defs UI, through the same ImGui hit testing.
    float scriptX = 0.f, scriptY = 0.f;
    bool scriptButtons[2] = {};
    if (input::scriptMouseNorm(&scriptX, &scriptY, scriptButtons)) {
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
        io.AddFocusEvent(true);
        io.AddMousePosEvent(scriptX * io.DisplaySize.x, scriptY * io.DisplaySize.y);
        for (int button = 0; button < 2; ++button) {
            io.AddMouseButtonEvent(button, scriptButtons[button]);
        }
    }
    // The pad's menu pointer and its A button reach ImGui too; who owns the press is decided by
    // WantCaptureMouse (a page it owns takes it, otherwise the legacy menu does), never both.
    {
        static gui_window_policy::PadPointer s_pad;
        float padX = 0.f, padY = 0.f;
        bool padDown = false;
        const bool padActive = input::padPointerNorm(&padX, &padY, &padDown);
        ImGuiIO& io = ImGui::GetIO();
        // ImGui takes the press at the pad's position of THIS frame; the game gates its copy with WantCaptureMouse after NewFrame.
        const auto step = s_pad.step(padActive, padX, padY, padDown, (mc2::platform::InputMouseButtons() & 1u) != 0);
        if (step.movePos) io.AddMousePosEvent(step.x * io.DisplaySize.x, step.y * io.DisplaySize.y);
        if (step.sendButton) io.AddMouseButtonEvent(0, step.buttonDown);
    }
    ImGui::GetIO().MouseDrawCursor = false;
    // NoMouse only protects the SDL backend (capture/warp) above. A scripted
    // pointer must hit-test like a real one, so lift it for NewFrame only.
    const bool liftNoMouse = input::scriptActive() && (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouse);
    if (liftNoMouse) ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    ui_script::frame();
    {
        // One keyboard owner: inside an Options focus group the legacy ring holds Tab/Enter/Space, so ImGui nav is off (a text field keeps its keys).
        static bool s_navStripped = false;
        ImGuiIO& navIo = ImGui::GetIO();
        const ImGuiContext& navCtx = *ImGui::GetCurrentContext();
        const bool imguiActive = navCtx.OpenPopupStack.Size > 0 || navCtx.ActiveId != 0;
        const bool strip = gui_window_policy::stripsNavigation(mc2::menufocus::takeKeyboardClaim(), navIo.WantTextInput, imguiActive);
        if (strip) navIo.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
        else if (s_navStripped) navIo.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        s_navStripped = strip;
    }
    { mc2_hitch2::Scope hitchImgui("gui.imguiNewFrame"); ImGui::NewFrame(); }
    if (liftNoMouse) ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouse;
    if (!s_editorMode) {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        for (ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
            if (window->Flags & (ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_ChildWindow)) continue;
            const ImVec2 pos(
                gui_window_policy::clampPosition(window->Pos.x, window->Size.x, vp->WorkPos.x, vp->WorkSize.x),
                gui_window_policy::clampPosition(window->Pos.y, window->Size.y, vp->WorkPos.y, vp->WorkSize.y));
            if (pos.x != window->Pos.x || pos.y != window->Pos.y)
                ImGui::SetWindowPos(window, pos, ImGuiCond_Always);
        }
    }
    s_frameActive = true;
    DebugRenderer::drawFrozenPrimsToOverlay();

    // Editor dockspace (right-side panels) + scene-viewport-size feedback. Submitted
    // first so the panel windows dock into it this frame.
    BuildEditorDockspace();

    // Tell the game input layer whether ImGui has claimed the mouse this frame.
    input::setImguiWantsMouse(ImGui::GetIO().WantCaptureMouse);
    // Mouse drags and navigation focus must preserve held gameplay keys.
    input::setImguiWantsKeyboard(gui_window_policy::capturesKeyboard(ImGui::GetIO()));
    // Camera input belongs to any hovered panel, including during an active drag.
    input::setImguiHoversMouse(ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow |
        ImGuiHoveredFlags_AllowWhenBlockedByActiveItem | ImGuiHoveredFlags_AllowWhenBlockedByPopup));
}

// The Dear ImGui demo window is a developer affordance. It must NOT be one
// keypress away in the shipped game (a player hit 'F', opened it, and -- with
// docking on -- could not dismiss it). gui_runtime is a static lib built ONCE
// and linked into both the game and the editor, and MC2_IS_EDITOR is only
// defined on the editor exe target, so a compile macro cannot distinguish the
// two here. Gate the demo behind a runtime env, DEFAULT OFF (opt in with
// MC2_IMGUI_DEMO=1) -- unlike the other MC2_IMGUI* gates which default ON.
static bool demoEnabled() {
    static int cached = -1;
    if (cached < 0) {
        cached = mc2::gate::get<"MC2_IMGUI_DEMO">();
    }
    return cached == 1;
}

// Live cliff mesh-decal placement panel. Renders only when a
// CLIFF_WALL decal was captured this mission (a MarbleCliff was placed). Dragging a
// slider recomputes the decal's face-frame transform and re-uploads it to the
// static-prop registry the same frame — no relaunch. No decal captured => draws nothing.
static void DrawCliffDecalPanel() {
    if (!CliffDecalTuning::cliffDecal_hasDecal()) return;

    if (!ImGui::Begin("Cliff Decal")) { ImGui::End(); return; }

    float scale, offset, lateral, lift, yaw, pitch;
    CliffDecalTuning::cliffDecal_getKnobs(&scale, &offset, &lateral, &lift, &yaw, &pitch);

    ImGui::TextUnformatted("Live CLIFF_WALL mesh-decal placement.");
    ImGui::Separator();

    bool changed = false;
    changed |= ImGui::SliderFloat("Scale",   &scale,    0.5f,   5.0f, "%.3f");
    changed |= ImGui::SliderFloat("Offset",  &offset, -50.0f, 400.0f, "%.1f");
    changed |= ImGui::SliderFloat("Lateral", &lateral,-200.0f,200.0f, "%.1f");
    changed |= ImGui::SliderFloat("Lift",    &lift,   -200.0f,200.0f, "%.1f");
    changed |= ImGui::SliderFloat("Yaw",     &yaw,    -180.0f,180.0f, "%.1f");
    changed |= ImGui::SliderFloat("Pitch",   &pitch,   -90.0f, 90.0f, "%.1f");

    if (changed)
        CliffDecalTuning::cliffDecal_setKnobsAndApply(scale, offset, lateral, lift, yaw, pitch);

    // Shadow-side ambient/fill floor. Drives the batcher's
    // g_terrainDecalFill global, which is uploaded to u_terrainDecalFill every
    // frame and applied per-fragment ONLY to the flag-tagged cliff decal. No
    // transform re-apply needed — just write the value live. 0.0 => shadow side
    // goes black (raw N-L); ~0.20 => dark rock; higher washes the shadow side.
    {
        extern float g_terrainDecalFill;  // gos_static_prop_batcher.cpp
        ImGui::SliderFloat("Fill (shadow side)", &g_terrainDecalFill, 0.0f, 1.0f, "%.3f");
    }

    // RVT-style terrain-colormap blend. Drives the
    // batcher's g_terrainDecalColorBlend global (uploaded to
    // u_terrainDecalColorBlend), applied per-fragment ONLY to the flag-tagged
    // cliff decal: mixes the decal albedo toward the terrain colormap sampled at
    // the decal's world position so the cliff matches its surroundings. 0.0 =>
    // raw marble (byte-identical OFF); higher => more terrain-tinted.
    {
        extern float g_terrainDecalColorBlend;  // gos_static_prop_batcher.cpp
        ImGui::SliderFloat("Color blend (terrain)", &g_terrainDecalColorBlend, 0.0f, 1.0f, "%.3f");
    }

    ImGui::Separator();
    if (ImGui::Button("Copy current values (-> stderr)"))
        CliffDecalTuning::cliffDecal_logValues();
    ImGui::SameLine();
    ImGui::TextDisabled("freeze into CliffDecalTuning::kDefault*");

    ImGui::End();
}

static void maybeTraceVkImguiDecline() {
    static bool s_tracedInitial = false;
    static bool s_tracedArmed = false;

    int directPresentArmed = 0;
#ifdef MC2_VULKAN
    directPresentArmed = mc2vk::getOrCreateEnginePresentVk().directPresentFrameArmed() ? 1 : 0;
#endif
    if (directPresentArmed) {
        if (s_tracedArmed) return;
        s_tracedArmed = true;
    } else {
        if (s_tracedInitial) return;
        s_tracedInitial = true;
    }
    mc2::fmt::print_err("[VK_IMGUI] requested=1 used_vulkan=0 direct_present_armed={:d} fallback_reason=\"vulkan_renderer_not_ready\"\n", mc2::fmt::as_i32(directPresentArmed));
    std::fflush(stderr);
}

void GuiRuntime::Render() {
    if (!g_imguiInitialized || !s_frameActive) return;

    // F toggles the ImGui demo window (dev only -- see demoEnabled()).
    if (demoEnabled()) {
        static bool s_showDemo = false;
        if (ImGui::IsKeyPressed(ImGuiKey_F, /*repeat=*/false))
            s_showDemo = !s_showDemo;
        if (s_showDemo)
            ImGui::ShowDemoWindow(&s_showDemo);
    }

    EditorInspector::drawImGui();
    GraphicsOptionsWindow::draw();
    DrawCliffDecalPanel();
    TuneMode::draw();

    // Performance readout (Options > Performance): small text top right; never while a visual-diff or smoke capture runs.
    mc2::perfreadout::setMode(mc2::options::current().perfReadout);
    if (mc2::perfreadout::mode() != mc2::perfreadout::Off && !VisualDiff::isCaptureEnabled() && !SmokeMode::state().enabled && mc2::perfreadout::text()[0]) {
        float dw = 0.0f, dh = 0.0f;
        if (GetDisplaySize(dw, dh)) {
            const char* line = mc2::perfreadout::text();
            const ImVec2 sz = ImGui::CalcTextSize(line);
            int bx, by, bw, bh;
            gos_ComputeUiCanvasBox(static_cast<int>(dw), static_cast<int>(dh), &bx, &by, &bw, &bh);
            const ImVec2 at(bx + bw - sz.x - 8.0f, by + 6.0f);
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            fg->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 200), line);
            fg->AddText(at, IM_COL32(255, 255, 255, 230), line);
        }
    }

    // When the front-end 16:9
    // canvas is active and smaller than the display, paint the flank pads
    // opaque black in the foreground layer — appended here they sit on top of
    // everything drawn this frame (legacy HUD composites before ImGui; page
    // content never legitimately draws in the pads), so no layer can bleed
    // metal/backdrop into the flanks. Post-ImGui callbacks (cursor) still
    // draw above. Guarantees the "black flanks" contract at any layer's
    // expense instead of per-screen whack-a-mole.
    {
        int bx = 0, by = 0, bw = 0, bh = 0;
        float dw = 0.0f, dh = 0.0f;
        if (GetDisplaySize(dw, dh) &&
            gos_ComputeUiCanvasBox(static_cast<int>(dw), static_cast<int>(dh), &bx, &by, &bw, &bh))
        {
            ImDrawList* fg = ImGui::GetForegroundDrawList();
            const ImU32 black = IM_COL32(0, 0, 0, 255);
            if (bx > 0) {
                fg->AddRectFilled(ImVec2(0, 0), ImVec2(static_cast<float>(bx), dh), black);
                fg->AddRectFilled(ImVec2(static_cast<float>(bx + bw), 0), ImVec2(dw, dh), black);
            }
            if (by > 0) {
                fg->AddRectFilled(ImVec2(0, 0), ImVec2(dw, static_cast<float>(by)), black);
                fg->AddRectFilled(ImVec2(0, static_cast<float>(by + bh)), ImVec2(dw, dh), black);
            }
        }
    }

    // Vulkan cannot composite the legacy post-ImGui GL cursor callback.
    // Draw above opaque menu windows through the same renderer as the UI.
    bool gameCursorDrawn = false;
    for (auto& fn : s_foregroundCursorFns) gameCursorDrawn = fn() || gameCursorDrawn;
    s_foregroundCursorFns.clear();
    ImGui::GetIO().MouseDrawCursor = !gameCursorDrawn
        && (ImGui::GetIO().MouseDrawCursor || ImGui::GetIO().WantCaptureMouse)
        && !mc2::gate::get<"MC2_OS_CURSOR">();
    if (ImGui::GetIO().MouseDrawCursor && gos_NoUserPresentRequested()
        && false
        && !mc2::gate::isNonEmpty<"MC2_BOOT_TO_BAY">()) {
        // Synthetic in-process cursor for unattended menu captures; no OS input.
        auto& io = ImGui::GetIO();
        io.MousePos = ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f);
        static bool traced = false;
        if (!traced) {
            traced = true;
            mc2::fmt::print_err("[MENU_CURSOR_PROBE] software=1 pos={:.0f},{:.0f}\n", io.MousePos.x, io.MousePos.y);
        }
    }
    ImGui::Render();
    s_frameActive = false;

    // The Vulkan ImGui renderer draws the frame; when it declines the frame is dropped (and traced once).
#ifdef MC2_VULKAN
    if (mc2vk::getOrCreateEnginePresentVk().renderImguiVulkanDrawData(ImGui::GetDrawData())) {
        static bool s_tracedVkUsed = false;
        if (!s_tracedVkUsed) {
            s_tracedVkUsed = true;
            mc2::fmt::print_err("[VK_IMGUI] requested=1 used_vulkan=1 fallback_reason=\"\"\n");
            std::fflush(stderr);
        }
    } else {
        maybeTraceVkImguiDecline();
    }
#endif
    // The post-ImGui callbacks (cursor re-draw) are GL draws into a buffer the Vulkan present never shows; drop them so the list cannot
    // grow one entry per frame (they were never run under Vulkan either).
    s_postRenderFns.clear();
}

void GuiRuntime::RegisterForegroundCursor(std::function<bool()> fn)
{
    s_foregroundCursorFns.push_back(std::move(fn));
}

bool GuiRuntime::FrameActive()
{
    return g_imguiInitialized && s_frameActive;
}

bool GuiRuntime::VulkanReady()
{
#ifdef MC2_VULKAN
    return g_imguiInitialized && mc2vk::getOrCreateEnginePresentVk().imguiVulkanReady();
#else
    return false;
#endif
}

void GuiRuntime::RegisterPostImGuiRender(std::function<void()> fn)
{
    s_postRenderFns.push_back(std::move(fn));
}
