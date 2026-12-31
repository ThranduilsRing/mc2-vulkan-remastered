#include "../3rdparty/imgui/imgui.h"
#include "UiDefs_internal.h"
#include "aedit.h"
#include "menu_focus.h"               // ACCESS-10 keyboard menus
#include "screen_reader.h"            // ACCESS-11 screen reader prototype
#include "../GameOS/gameos/utils/mc2log.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include <chrono>
#include <span>
#include "../GameOS/gameos/gos_input.h"
#include "Gates/render_options.h"
#include "Gates/gate.h"
#include "dropdown_hit_test.h"
#include "../mclib/texture_assets.h"
#include <tracy/Tracy.hpp>


struct UiDefs::GameOSPage::Impl {
    bool loaded = false;
    std::string key;
    int localWidth = 800;
    int localHeight = 600;
    bool renderScaleTraced = false;
    // page-local -> screen transform needs the same offsets
    // render() was last called with; getElementScreenRect used (0,0) and
    // returned page-local coords, so the mech-preview composite landed at the
    // wrong screen position (e.g. mechlopedia's (285,58) page offset lost).
    std::chrono::steady_clock::time_point lastRenderTime{};
    int lastRenderXOffset = 0;
    int lastRenderYOffset = 0;
    bool suppressAnimationElements = false;
    bool legacyPassthrough = false;
    // draw-output telemetry for the zero-draw
    // fail-soft (LogisticsScreen falls back to legacy when a rendered
    // non-passthrough page emitted no draw commands).
    bool hasRendered = false;
    int  lastRenderDrawCount = 0;
    bool zeroDrawLogged = false;
    bool keyboardFocusMoved = false;   // this frame's key moved the focus: the widget it landed on does not also act on that key
    int keyboardFocus = -1;   // ACCESS-10: element index holding the keyboard focus, -1 none
    std::unordered_map<std::string, UiDefs::WheelRows> listWheel;
    std::vector<UiElement> elements;
};

// ACCESS-10 keyboard menus (option KeyboardMenus, off by default). Tab / Shift+Tab / arrows move a focus over the page's enabled, visible
// buttons (gui/menu_focus.h); Enter or Space (on release, like the native dialogs) presses the focused button with the message a click sends. A mouse click drops the focus.
// Off, on a page whose screen drives the keyboard itself, while a combo is open or a text box has focus: no focus and no key reads.
// Returns the element index to activate this frame, or -1.
static int updateKeyboardFocus(int& focus, std::vector<UiElement>& elements, LogisticsScreen* target, const std::string& pageKey,
                               bool comboOpen, bool clicked)
{
    const int before = focus;
    bool editing = false;
    for (long i = 0; target && i < target->editCount && !editing; ++i)
        editing = target->edits[i].hasFocus();
    for (const UiElement& e : elements)
        editing = editing || (e.kind == UiElement::EditBox && e.editBoxActive);
    // A field of an ImGui page: the Enter that ends its entry must not press a button here, not even when the key comes up a few frames later.
    static bool enterOfField = false;
    const bool field = ImGui::GetCurrentContext() && ImGui::GetIO().WantTextInput;
    if (gos_GetKeyStatus(KEY_RETURN) == KEY_FREE) enterOfField = false;
    else if (field) enterOfField = true;
    editing = editing || field || enterOfField;
    // Tab starts the focus before "Keyboard menus" was ever switched on, so the options that hold the switch can be reached by key; the
    // option off and no focus yet, every other key is left alone.
    const bool tabStart = gos_GetKeyStatus(KEY_TAB) == KEY_PRESSED;
    if (!(mc2::options::current().keyboardMenus || focus >= 0 || tabStart || mc2::menufocus::pendingEntry(target) || mc2::menufocus::layoutHolds(target)) || mc2::menufocus::pageHasOwnKeyboard(pageKey.c_str()) || comboOpen || editing) {
        focus = -1;
        mc2::menufocus::dropLayoutFocus(target);
    } else {
        std::vector<mc2::menufocus::Item> items(elements.size());
        for (std::size_t i = 0; i < elements.size(); ++i) {
            const UiElement& e = elements[i];
            // Lists and sliders are Tab stops too: a focused list takes Up/Down/Page/Home/End, a focused slider Left/Right (below).
            const bool usable = (e.kind == UiElement::Button && e.visible && messageIdForElement(target, e) > 0 && isButtonEnabled(target, e)) ||
                                (e.kind == UiElement::List && e.visible && !e.items.empty()) || (e.kind == UiElement::Slider && e.visible);
            items[i] = {e.rect.x, e.rect.y, e.rect.w, e.rect.h, usable};
        }
        const auto pressed = [](gosEnum_KeyIndex k) { return gos_GetKeyStatus(k) == KEY_PRESSED; };
        using K = mc2::menufocus::Key;
        const bool shift = gos_GetKeyStatus(KEY_LSHIFT) != KEY_FREE || gos_GetKeyStatus(KEY_RSHIFT) != KEY_FREE;
        K key = pressed(KEY_TAB) ? (shift ? K::Prev : K::Next) : pressed(KEY_UP) ? K::Up : pressed(KEY_DOWN) ? K::Down
                    : pressed(KEY_LEFT) ? K::Left : pressed(KEY_RIGHT) ? K::Right : K::None;
        const bool onList = focus >= 0 && focus < static_cast<int>(elements.size()) && elements[focus].kind == UiElement::List;
        const bool onSlider = focus >= 0 && focus < static_cast<int>(elements.size()) && elements[focus].kind == UiElement::Slider;
        if (mc2::menufocus::widgetKeepsKey(onList, onSlider, key)) key = K::None;
        if (clicked) {
            focus = -1;
            mc2::menufocus::dropLayoutFocus(target);
        } else {
            // The layout switch (Mech Lab / Mech Bay) is two more stops of this ring: while a half holds the focus no button does.
            mc2::menufocus::routeKeys(target, items, focus, key, gos_GetKeyStatus(KEY_RETURN) == KEY_RELEASED || gos_GetKeyStatus(KEY_SPACE) == KEY_RELEASED);
        }
        if (focus >= static_cast<int>(items.size()) || (focus >= 0 && !items[focus].enabled)) focus = -1;
    }
    for (std::size_t i = 0; i < elements.size(); ++i) elements[i].keyboardFocus = static_cast<int>(i) == focus;
    // Only a focused button owns Enter; a focused list or slider leaves it to the screen's own handler (it loads the selected save).
    mc2::menufocus::setKeyboardFocusOwner(target, mc2::menufocus::layoutHolds(target) || (focus >= 0 && focus < static_cast<int>(elements.size()) && elements[focus].kind == UiElement::Button));
    static mc2::screenreader::AnnounceQueue queue;
    if (!mc2::options::current().screenReader) {
        queue.clear();   // off: no pushes, no drains, and nothing stale waits for the next enable
    } else {   // ACCESS-11 prototype: name the newly focused button; the log stands in for speech
        const auto nowMs = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        if (focus >= 0 && focus != before)
            queue.push(mc2::screenreader::labelFor(elements[focus].text, elements[focus].key), nowMs);
        std::string line;
        if (queue.pop(nowMs, line) && mc2_diag::tagRequested("A11Y_SPEAK"))   // gated: MC2_DIAG_TAGS=A11Y_SPEAK; the real speech backend is a later slice
            MC2_LOG(Ui, Info, "[A11Y_SPEAK] text={}", line);
    }
    return mc2::menufocus::activation(focus, gos_GetKeyStatus(KEY_RETURN) == KEY_RELEASED, gos_GetKeyStatus(KEY_SPACE) == KEY_RELEASED);
}

bool UiDefs::gameOsUiDefsEnabled()
{
    // The data/defs GameOS UI path is the replacement path, not an opt-in demo.
    // Set MC2_GAMEOS_UI_DEFS=0/false/off/no to force the legacy GameOS FIT path
    // when comparing behavior or bisecting UI regressions.
    return true;   // Std row, default on
}

bool UiDefs::GameOSPage::useSoloMissionFrame(int mountX, int mountY, bool modsPanel)
{
    // Owner 12-03: the Game Rules screen wears the Solo Missions (Load Map) dialog exactly as that screen draws it:
    // its 800x600 art stretched over the whole screen, CANCEL / RULES / ACCEPT sockets in the bottom band.
    GameOSPage solo;
    if (!solo.load(replacementPathForLegacyFit("mcl_mp_loadmap.fit").c_str()))
        return false;

    // Load Map's 800x600 page fills the screen; this page fills it at localWidth x localHeight, mounted at mountX, mountY.
    const int pageW = impl->localWidth > 0 ? impl->localWidth : 1778, pageH = impl->localHeight > 0 ? impl->localHeight : 1000;
    auto x = [&](int v) { return v * pageW / 800 - mountX; };
    auto y = [&](int v) { return v * pageH / 600 - mountY; };
    auto fit = [&](Rect r) { return Rect{x(r.x), y(r.y), x(r.x + r.w) - x(r.x), y(r.y + r.h) - y(r.y)}; };
    const auto& source = solo.impl->elements;
    auto find = [&](const char* suffix) -> const UiElement* {
        const std::string key = std::string("game.mcl_mp_loadmap.") + suffix;
        const auto item = std::find_if(source.begin(), source.end(), [&](const UiElement& e) { return e.key == key; });
        return item == source.end() ? nullptr : &*item;
    };
    for (auto& e : impl->elements) {
        if (e.key.size() <= impl->key.size() || e.key.compare(0, impl->key.size(), impl->key) != 0 || e.key[impl->key.size()] != '.')
            continue;
        const auto suffix = e.key.substr(impl->key.size() + 1);
        if (impl->key == "game.mcl_gamerules") {
            if (suffix.starts_with("button.row") || suffix.starts_with("button.ai_"))
                e.disabledTextColor = 0xff909090u;
            if (suffix.starts_with("text.value")) e.textAlign = 1;
        }
        const UiElement* stock = nullptr;
        // Footer sockets in 800x600 units, left to right: BACK (Load Map's CANCEL), DEFAULTS, PRESET, mods DEFAULTS, LAUNCH (its ACCEPT).
        int socketX = -1, socketW = 128;
        if (suffix == "text.title") {
            if (const auto* header = find("text.main_header")) {
                const Rect band = fit(header->rect);
                e.rect = e.textRect = Rect{e.rect.x, band.y, e.rect.w, band.h};
            }
            continue;
        }
        if (suffix == "button.back" && !modsPanel)
            stock = find("button.cancel_button"), socketX = 5;
        else if (suffix == "button.accept" && !modsPanel)
            stock = find("button.accept_button"), socketX = 666;
        else if (suffix == "button.defaults")
            stock = find("button.rules"), socketX = modsPanel ? 507 : 148;
        else if (suffix == "button.preset" && !modsPanel)
            stock = find("button.rules"), socketX = impl->key == "game.mcl_campaign_options" ? 325 : 290, socketW = 150;
        if (!stock) continue;
        UiElement styled = *stock;
        styled.key = e.key;
        styled.text = e.text;
        styled.fontSize = std::max(styled.fontSize, e.fontSize);
        styled.textKey.clear();
        styled.legacyId = e.legacyId;
        styled.legacyButtonIndex = -1;
        styled.helpId = 0;
        styled.rect = fit(Rect{socketX, 536, socketW, 59});
        styled.textRect = fit(Rect{socketX + 14, 550, socketW - 28, 30});
        e = std::move(styled);
    }
    if (modsPanel) return true;
    // Black header band and body behind the two columns, then the riveted frame tiles over the screen.
    for (const Rect r : {Rect{115, 59, 569, 32}, Rect{115, 101, 569, 371}}) {
        if (const UiElement* panel = find("rect.main_header_background_black")) {
            UiElement black = *panel;
            black.key += r.y == 59 ? "_rules_header" : "_rules_body";
            black.rect = fit(r);
            black.outline = false;
            black.fillColor = 0xff000000;
            black.borderColor = 0;
            impl->elements.insert(impl->elements.begin(), std::move(black));
        }
    }
    for (auto e : source) {
        if (e.key.compare(0, 35, "game.mcl_mp_loadmap.image.mcl_mp_ad") != 0)
            continue;
        e.rect = fit(e.rect);
        impl->elements.push_back(std::move(e));
    }
    return true;
}

std::string UiDefs::replacementPathForEditorShell()
{
    const std::filesystem::path path = defsRoot() / "ui" / "packages" / "default" / "editor" / "missionscrn.fit";
    if (fileExistsPath(path)) {
        uiDefsTrace("editor shell FIT=%s", path.string().c_str());
        return path.string();
    }
    uiDefsTrace("editor shell FIT missing at %s", path.string().c_str());
    return std::string();
}

std::string UiDefs::replacementPathForLegacyFit(const char* legacyFitPath)
{
    const std::string stem = baseNameNoExt(legacyFitPath);
    if (stem.empty())
        return std::string();

    // the mission-results defs page
    // (mcui_mr_layout: salvage / pilot review / promotion) is UNFINISHED
    // modder content — the game-side screens were explicitly not done in the
    // ImGui-port handoff, and the generated page breaks the AAR while pure
    // legacy renders it correctly. Keep the AAR on the legacy path until the
    // page is actually authored. MC2_UI_DEFS_RESULTS=1 opts the page back in
    // for iterating on it.
    // The generated
    // loading-screen pages (mcl_loadingscreen*) regressed the load sequence
    // (door art shifted to the top-left instead of centered, residual
    // logo/hourglass banner art over pilot-ready and mission start) while
    // pure legacy renders it correctly. Pin them to legacy until authored.
    // MC2_UI_DEFS_LOADSCREEN=1 opts back in for iteration.
    if (stem.rfind("mcl_loadingscreen", 0) == 0) {
        static const bool s_loadDefs = false;
        if (!s_loadDefs) {
            uiDefsTrace("legacy FIT %s -> LEGACY (loadscreen page opt-out)", legacyFitPath ? legacyFitPath : "<null>");
            return std::string();
        }
    }

    if (stem == "mcui_mr_layout") {
        static const bool s_resultsDefs = false;
        if (!s_resultsDefs) {
            uiDefsTrace("legacy FIT %s -> LEGACY (results page opt-out)", legacyFitPath ? legacyFitPath : "<null>");
            return std::string();
        }
    }

    const std::filesystem::path root = defsRoot() / "ui" / "packages" / "default";
    const std::filesystem::path gamePath = root / "game" / (stem + ".fit");
    if (fileExistsPath(gamePath)) {
        uiDefsTrace("legacy FIT %s -> %s", legacyFitPath ? legacyFitPath : "<null>", gamePath.string().c_str());
        return gamePath.string();
    }

    if (stem == "mcl_m$") {
        const std::filesystem::path dollarPath = root / "game" / "mcl_mdollar.fit";
        if (fileExistsPath(dollarPath)) {
            uiDefsTrace("legacy FIT %s -> %s", legacyFitPath ? legacyFitPath : "<null>", dollarPath.string().c_str());
            return dollarPath.string();
        }
    }

    const std::filesystem::path editorPath = root / "editor" / (stem + ".fit");
    if (fileExistsPath(editorPath)) {
        uiDefsTrace("legacy FIT %s -> %s", legacyFitPath ? legacyFitPath : "<null>", editorPath.string().c_str());
        return editorPath.string();
    }

    uiDefsTrace("legacy FIT %s has no data/defs replacement under %s", legacyFitPath ? legacyFitPath : "<null>", root.string().c_str());
    return std::string();
}

UiDefs::GameOSPage::GameOSPage()
    : impl(new Impl())
{
}

UiDefs::GameOSPage::~GameOSPage()
{
    clear();
    delete impl;
    impl = nullptr;
}

bool UiDefs::GameOSPage::load(const char* path)
{
    clear();
    if (!path || !path[0])
        return false;

    // version-skewed package => refuse every page
    // (loud, once) so the caller falls back to the legacy screen path.
    if (!uiPackageVersionCheckPassed()) {
        uiDefsTrace("page load refused (package version gate): %s", path);
        return false;
    }

    if (!fileExistsPath(std::filesystem::path(path))) {
        uiDefsLog("page load FAILED (file missing): %s -- falling back to legacy screen", path);
        return false;
    }

    const std::vector<Block> blocks = parseTypedFit(path);
    if (blocks.empty()) {
        uiDefsLog("page load FAILED (parse failure / no typed blocks): %s -- falling back to legacy screen", path);
        return false;
    }

    std::string pageKey;
    for (const Block& b : blocks) {
        if (b.type == "GuiPage" || b.type == "UiV2Page") {
            pageKey = field(b.fields, "key");
            impl->key = pageKey;
            parseInt(field(b.fields, "localWidth", "800"), impl->localWidth);
            parseInt(field(b.fields, "localHeight", "600"), impl->localHeight);
            impl->legacyPassthrough = parseBool(b.fields, "legacyPassthrough", false);
            break;
        }
    }

    for (const Block& b : blocks) {
        if (b.type == "GuiPage" || b.type == "UiV2Page" || b.type == "GuiMetadata")
            continue;
        // V2 metadata/unrenderable blocks.
        if (b.type == "UiV2FamilyCount" || b.type == "UiV2Cursor" ||
            b.type == "UiV2SourceBlock" || b.type == "UiV2Animation")
            continue;
        // Shadowed duplicate blocks are unreachable by the engine (seekBlock
        // is first-match-wins); skip them.
        if (field(b.fields, "shadowedDuplicate") == "true")
            continue;
        const std::string page = field(b.fields, "pageKey");
        if (!pageKey.empty() && !page.empty() && page != pageKey)
            continue;
        UiElement e = makeElement(b);
        // Load runtime-populated elements too (authored visible=false with no static
        // string, e.g. the cbills readout / help text area); the render + hit-test
        // passes already skip !visible, and setElementText reveals them once real text
        // is routed in. Dropping them here made those keys unreachable at runtime.
        if (e.rect.w >= 0 && e.rect.h >= 0)
            impl->elements.push_back(e);
    }

    // a page with zero elements can never draw
    // anything; accepting it would arm the black-clear over an empty page
    // Fail loud so the legacy screen renders instead.
    if (!pageElementCountAcceptable(impl->elements.size())) {
        uiDefsLog("page load FAILED (zero elements): key=%s path=%s -- falling back to legacy screen",
                  impl->key.empty() ? "<none>" : impl->key.c_str(), path);
        clear();
        return false;
    }

    // Pages are initialized while the previous screen/loading screen is active.
    // Resolve authored art and queue decode here, not on the first visible draw.
    if (mc2::textures::ready()) {
        ZoneScopedN("UiDefs.PreloadTextures");
        struct CachedTexture { int node = 0, width = 0, height = 0; };
        std::unordered_map<std::string, CachedTexture> resolved;
        for (auto& element : impl->elements) {
            if (!element.texturePath.empty()) {
                const std::string cacheKey = element.texturePath + '\n' + element.legacyTexture;
                const auto found = resolved.find(cacheKey);
                if (found != resolved.end()) {
                    element.textureNode = found->second.node;
                    element.textureWidth = found->second.width;
                    element.textureHeight = found->second.height;
                    element.textureNodeAssigned = true;
                    if (element.textureNode) {   // ensureTexture's tail: an element without its own sub-rect takes the whole texture
                        if (element.uvW == 0) element.uvW = element.textureWidth;
                        if (element.uvH == 0) element.uvH = element.textureHeight;
                    }
                } else {
                    ensureTexture(element);
                    resolved.emplace(cacheKey, CachedTexture{element.textureNode, element.textureWidth, element.textureHeight});
                }
            }
            if (element.textureNode) (void)mc2::textures::uiId(element.textureNode);
        }
    }
    impl->loaded = true;
    uiDefsTrace("loaded page key=%s file=%s elements=%zu local=%dx%d",
        impl->key.c_str(), path, impl->elements.size(), impl->localWidth, impl->localHeight);
    return true;
}

void UiDefs::GameOSPage::clear()
{
    if (!impl)
        return;
    // Texture nodes are intentionally left under mc2::textures::ready() ownership.
    // Several legacy UI classes follow the same cache lifetime; removing here
    // can invalidate shared page art while another screen still references it.
    impl->elements.clear();
    impl->listWheel.clear();
    impl->key.clear();
    impl->loaded = false;
}

bool UiDefs::GameOSPage::isLoaded() const
{
    return impl && impl->loaded;
}

bool UiDefs::GameOSPage::isLegacyPassthrough() const
{
    return impl && impl->legacyPassthrough;
}

bool UiDefs::GameOSPage::setElementText(const std::string& elementKey, const std::string& text)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == elementKey) {
            e.text = text;
            // Runtime-populated text elements (cbills readout, help area) are authored
            // visible=false by the converter since they have no static string; reveal
            // them once real text is routed in (empty text still renders nothing).
            if (!text.empty()) e.visible = true;
            return true;
        }
    }
    uiDefsTrace("setElementText MISS key=%s", elementKey.c_str());
    return false;
}

bool UiDefs::GameOSPage::setElementTextColor(const std::string& elementKey, unsigned int argb)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == elementKey) {
            e.textColor = e.pressedTextColor = e.highlightTextColor = argb;
            e.legacyAnimateText = false;  // a colour set by the screen wins over the art's text animation
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setElementDisabled(const std::string& elementKey, bool disabled)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == elementKey) {
            e.forceDisabled = disabled;
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setElementLookDisabled(const std::string& elementKey, bool lookDisabled)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == elementKey) {
            e.lookDisabled = lookDisabled;
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setElementHelpReason(const std::string& elementKey, const std::string& reason)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == elementKey) {
            e.helpReason = reason;
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setElementVisible(const std::string& elementKey, bool visible)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == elementKey) {
            e.visible = visible;
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setElementShiftY(const std::string& elementKey, int shiftY)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == elementKey) {
            const int d = shiftY - e.shiftY;
            e.rect.y += d;
            e.textRect.y += d;
            e.shiftY = shiftY;
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setElementRect(const std::string& key, long x, long y, long w, long h, bool textRect)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key != key) continue;
        if (!e.hasRect0) { e.rect0 = e.rect; e.textRect0 = e.textRect; e.hasTextRect0 = e.hasTextRect; e.hasRect0 = true; }
        Rect& r = textRect ? e.textRect : e.rect;
        r = { static_cast<int>(x), static_cast<int>(y), static_cast<int>(w), static_cast<int>(h) };
        if (textRect) e.hasTextRect = true;
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::getElementBaseRect(const std::string& key, long& x, long& y, long& w, long& h, bool textRect) const
{
    if (!isLoaded()) return false;
    for (const UiElement& e : impl->elements) {
        if (e.key != key) continue;
        const Rect& r = e.hasRect0 ? (textRect ? e.textRect0 : e.rect0) : (textRect ? e.textRect : e.rect);
        x = r.x; y = r.y; w = r.w; h = r.h;
        return true;
    }
    return false;
}

void UiDefs::GameOSPage::restoreElementRects()
{
    if (!isLoaded()) return;
    for (UiElement& e : impl->elements)
        if (e.hasRect0) { e.rect = e.rect0; e.textRect = e.textRect0; e.hasTextRect = e.hasTextRect0; e.hasRect0 = false; }
}

bool UiDefs::GameOSPage::setElementTexture(const std::string& key, const std::string& texturePath)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key == key) {
            if (e.texturePath != texturePath) {
                e.texturePath = texturePath;
                e.textureNodeAssigned = false;
                // the fit-authored pixel sub-rect (uvX/Y/W/H)
                // and cached texture size belong to the PREVIOUS texture. Left
                // stale, a runtime swap (e.g. per-pilot portrait) crops the new
                // texture with the old sheet's sub-rect -> striped garbage.
                // Reset like setElementTextureNode does; ensureTexture re-derives
                // size (and full-texture UV) for the new asset.
                e.uvX = e.uvY = e.uvW = e.uvH = 0;
                e.flipV = false;
                e.textureWidth = e.textureHeight = 0;
            }
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setElementTextureNode(const std::string& key, long textureNode)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key != key)
            continue;
        // Runtime-supplied texture (e.g. a mission tac-map extracted from a .pak
        // by getMissionTGA): inject the legacy texture manager node directly instead
        // of loading from a file path. drawUiImageElement resolves the GL handle
        // from textureNode every frame.
        e.texturePath.clear();
        if (textureNode <= 0) {
            e.textureNode = 0;
            e.textureNodeAssigned = false;   // nothing to draw
        } else {
            e.textureNode = static_cast<int>(textureNode);
            e.textureNodeAssigned = true;
            e.flipV = true;                           // pak TGA is stored flipped
            e.uvX = e.uvY = e.uvW = e.uvH = 0;        // full-texture UV (0..1)
            e.textureWidth = e.textureHeight = 0;     // query logical size lazily
        }
        return true;
    }
    return false;
}

// does this page carry an element mirroring the given
// legacy control section ("Static4" / "Rect0" / "Text2" / "Button3")? Used by
// LogisticsScreen's inverted bridging: legacy widgets WITHOUT page coverage
// render through the gui bridge; covered ones stand down (page owns them).
bool UiDefs::GameOSPage::coversLegacySection(const char* section) const
{
    if (!isLoaded() || !section || !section[0]) return false;
    for (const UiElement& e : impl->elements)
        if (e.legacySection == section)
            return true;
    return false;
}

// kind+index coverage. Legacy section names are NOT
// uniform across screens ("Text13" in some fits, "MechBayTextEntry13" in
// others), so match by kind substring + trailing integer instead of exact
// string. kind is "Rect" / "Static" / "Text" / "Button".
bool UiDefs::GameOSPage::coversLegacyControl(const char* kind, int index) const
{
    if (!isLoaded() || !kind || !kind[0]) return false;
    for (const UiElement& e : impl->elements) {
        const std::string& sec = e.legacySection;
        if (sec.empty() || sec.find(kind) == std::string::npos)
            continue;
        // trailing integer
        size_t end = sec.size();
        size_t beg = end;
        while (beg > 0 && isdigit((unsigned char)sec[beg-1])) --beg;
        if (beg == end) continue;   // no numeric suffix
        int idx = 0;
        for (size_t i = beg; i < end; ++i) idx = idx*10 + (sec[i]-'0');
        if (idx == index)
            return true;
    }
    return false;
}

static int renderElements(std::span<UiElement> elements, int xOffset, int yOffset, const PageScale& s,
                          float frameDelta, bool suppressAnimationElements);

bool UiDefs::GameOSPage::drawButtonArt(const std::string& key, float x, float y, float w, float h,
                                     const char* label, int fontSize, bool pressed, float highlightTime)
{
    for (UiElement& source : impl->elements) {
        if (source.key != key || source.kind != UiElement::Button || source.uvW <= 0 || source.uvH <= 0)
            continue;
        ensureTexture(source);
        UiElement art = source;
        if (label && !fontSize && art.fontSize > 0 && art.rect.w > 0 && art.rect.h > 0) {
            // Run a copy through the page painter. It has its own hover clock and never joins the keyboard focus ring.
            const PageScale scale{w / art.rect.w, h / art.rect.h, x, y};
            art.rect.x = art.rect.y = 0;
            art.hasTextRect = art.keyboardFocus = false;
            art.text = label;
            art.btnState = pressed ? UiElement::BtnState::HighlightPressed :
                           highlightTime >= 0 ? UiElement::BtnState::Hover : UiElement::BtnState::Normal;
            art.animTimeHover = art.animTimeHighlightPressed = std::max(0.f, highlightTime);
            // Keep even a four-digit-per-part version on one line between the frame corners.
            if (auto* font = static_cast<ImFont*>(GuiRuntime::FindUiFont(art.fontPath.c_str(), scaledFontSize(art.fontSize, scale)))) {
                const float width = font->CalcTextSizeA(art.fontSize * scale.sy, FLT_MAX, 0, label).x;
                const float fit = std::min({font->Scale, .68f * art.rect.h / art.fontSize, .88f * w / std::max(1.f, width)});
                art.fontSize = std::max(1, static_cast<int>(art.fontSize * fit));
            }
            return renderElements({&art, 1}, 0, 0, scale, 0.f, false) != 0;
        }
        if (pressed && art.uvPressedX >= 0) {
            art.uvX = art.uvPressedX;
            art.uvY = art.uvPressedY;
        }
        art.rect = {0, 0, art.uvW, art.uvH};
        PageScale scale{w / art.uvW, h / art.uvH, x, y};
        if (!label) { // Stretch the rail and black face while keeping the button's corners.
            const PageScale page = currentPageScale(impl->localWidth, impl->localHeight);
            art.rect.w = std::max(1, static_cast<int>(w / page.sx + 0.5f));
            art.rect.h = std::max(1, static_cast<int>(h / page.sy + 0.5f));
            scale.sx = w / art.rect.w;
            scale.sy = h / art.rect.h;
            art.hasNineSlice = true;
            art.nineSlice[0] = art.nineSlice[2] = 28;
            art.nineSlice[1] = art.nineSlice[3] = 10;
        }
        const bool drawn = drawUiImageElement(art, 0, 0, scale);
        if (label)
            GuiRuntime::DrawUiText(x, y, w, h, label, pressed ? source.pressedTextColor : source.textColor,
                                  fontSize, 2, "Agency Regular");
        return drawn;
    }
    return false;
}

bool UiDefs::GameOSPage::getElementScreenRect(const std::string& key, float& x, float& y, float& w, float& h)
{
    if (!isLoaded()) return false;
    for (const UiElement& e : impl->elements) {
        if (e.key != key)
            continue;
        const PageScale s = currentPageScale(impl->localWidth, impl->localHeight);
        // Use the same offsets render() draws with so this is a true SCREEN rect.
        const FRect r = scaledRect(e.rect, impl->lastRenderXOffset, impl->lastRenderYOffset, s);
        x = r.x; y = r.y; w = r.w; h = r.h;
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::getElementPageRect(const std::string& key, long& x, long& y, long& w, long& h) const
{
    if (!isLoaded()) return false;
    for (const UiElement& e : impl->elements) {
        if (e.key != key)
            continue;
        x = e.rect.x; y = e.rect.y; w = e.rect.w; h = e.rect.h;
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::setElementGosTexture(const std::string& key, unsigned int gosHandle)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key != key)
            continue;
        // Direct raw gos texture handle (e.g. a live decoded video frame). Unlike
        // setElementTextureNode this is NOT a texture-manager node: drawUiImageElement
        // draws the GL texture this gos handle backs and skips the manager lookup.
        // gosHandle == 0 clears the override so the element falls back to its
        // authored texture/node.
        e.gosTextureOverride = gosHandle;
        if (gosHandle != 0) {
            e.uvX = e.uvY = e.uvW = e.uvH = 0;     // full-frame UV (0..1)
            e.textureWidth = e.textureHeight = 0;
        }
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::setElementImageRegion(const std::string& key,
                                               const std::string& texturePath,
                                               int uvX, int uvY, int uvW, int uvH,
                                               int dstX, int dstY, int dstW, int dstH,
                                               bool legacyUvSpace)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.key != key)
            continue;
        // Runtime file-backed image with an explicit sub-rect (texel UVs) and a
        // destination rect -- e.g. the encyclopedia weapon icon, sized
        // cellW*48 x cellH*32 of its icon sheet, centered in the icon box.
        // legacyUvSpace: uv coords are in the legacy size/uvScale addressing
        // space (old setUVs math), not the logical PNG space.
        if (e.texturePath != texturePath) {
            e.texturePath = texturePath;
            e.textureNodeAssigned = false;        // force reload
            e.textureNode = 0;
            e.textureWidth = e.textureHeight = 0;  // re-query logical size on load
        }
        e.uvX = uvX; e.uvY = uvY; e.uvW = uvW; e.uvH = uvH;
        e.uvLegacySpace = legacyUvSpace;
        e.flipV = false;
        e.rect = { dstX, dstY, dstW, dstH };
        return true;
    }
    return false;
}

void UiDefs::GameOSPage::setSuppressAnimationElements(bool suppress)
{
    if (impl)
        impl->suppressAnimationElements = suppress;
}

const char* UiDefs::GameOSPage::key() const
{
    return impl ? impl->key.c_str() : "";
}

void UiDefs::GameOSPage::update(LogisticsScreen* target, int xOffset, int yOffset)
{
    if (!isLoaded() || !target || !userInput)
        return;

    // The page fills the active UI canvas. Convert directly to authored pixels
    // so a camera viewport left over from a mission cannot resize its hit areas.
    const bool clicked = userInput->isLeftClick();
    const bool released = userInput->leftMouseReleased();
    const int mx = static_cast<int>(std::floor(userInput->normMouseX() * impl->localWidth)) - xOffset;
    const int my = static_cast<int>(std::floor(userInput->normMouseY() * impl->localHeight)) - yOffset;

    if (clicked && uiDefsTraceEnabled())
        uiDefsTrace("click: raw=(%d,%d) env=%dx%d drawable=%dx%d local=(%d,%d) offset=(%d,%d)",
                    (int)userInput->getMouseX(), (int)userInput->getMouseY(),
                    (int)Environment.screenWidth, (int)Environment.screenHeight,
                    (int)Environment.drawableWidth, (int)Environment.drawableHeight,
                    mx, my, xOffset, yOffset);

    // GuiCombo: consume click when it lands in an expanded popup or collapses it.
    bool clickConsumed = false;
    {
        for (UiElement& e : impl->elements) {
            if (e.kind != UiElement::Combo || !e.expanded)
                continue;
            const Rect popupRect = { e.rect.x, e.rect.y + e.rect.h, e.rect.w, e.popupHeight };
            if (clicked) {
                if (pointInRect(popupRect, mx, my)) {
                    const int rowH = e.itemHeight > 0 ? e.itemHeight : (e.fontSize + 6);
                    if (rowH > 0) {
                        const int row = (my - popupRect.y - e.itemOffsetY) / rowH;
                        const int itemIndex = e.scrollOffset + row;
                        if (row >= 0 && itemIndex >= 0 && itemIndex < static_cast<int>(e.items.size()))
                            e.selectedIndex = itemIndex;
                    }
                    e.expanded = false;
                    clickConsumed = true;
                } else if (!pointInRect(e.rect, mx, my)) {
                    // Click outside header and popup: collapse.
                    e.expanded = false;
                }
            }
        }
    }
    // Update hoverIndex for expanded combos so the render pass can draw hover highlight.
    for (UiElement& e : impl->elements) {
        if (e.kind != UiElement::Combo || !e.expanded) {
            e.hoverIndex = -1;
            continue;
        }
        const Rect popupRect = { e.rect.x, e.rect.y + e.rect.h, e.rect.w, e.popupHeight };
        if (!pointInRect(popupRect, mx, my)) {
            e.hoverIndex = -1;
            continue;
        }
        const int rowH = e.itemHeight > 0 ? e.itemHeight : (e.fontSize + 6);
        if (rowH <= 0) { e.hoverIndex = -1; continue; }
        const int row = (my - popupRect.y - e.itemOffsetY) / rowH;
        const int idx = e.scrollOffset + row;
        e.hoverIndex = (row >= 0 && idx >= 0 && idx < static_cast<int>(e.items.size())) ? idx : -1;
    }

    // GuiCombo header click: toggle expand, collapsing any other open combos.
    if (clicked && !clickConsumed) {
        for (UiElement& e : impl->elements) {
            if (e.kind != UiElement::Combo)
                continue;
            if (pointInRect(e.rect, mx, my)) {
                const bool newExpanded = !e.expanded;
                if (uiDefsTraceEnabled())
                    uiDefsTrace("combo click: key=%s items=%zu expanded=%d->%d click=(%d,%d) rect={%d,%d,%d,%d}",
                                e.key.c_str(), e.items.size(),
                                (int)e.expanded, (int)newExpanded,
                                mx, my,
                                e.rect.x, e.rect.y, e.rect.w, e.rect.h);
                for (UiElement& other : impl->elements)
                    if (other.kind == UiElement::Combo)
                        other.expanded = false;
                e.expanded = newExpanded;
                // Snap scrollOffset to show the selected item when the popup
                // first opens, so the current choice is immediately visible.
                if (newExpanded && !e.items.empty() && e.selectedIndex >= 0) {
                    const int rowH = e.itemHeight > 0 ? e.itemHeight : (e.fontSize + 6);
                    const int visRows = rowH > 0 ? e.popupHeight / rowH : 0;
                    const int icount = static_cast<int>(e.items.size());
                    const int maxSc = std::max(0, icount - visRows);
                    if (e.selectedIndex < e.scrollOffset)
                        e.scrollOffset = e.selectedIndex;
                    else if (visRows > 0 && e.selectedIndex >= e.scrollOffset + visRows)
                        e.scrollOffset = std::min(e.selectedIndex - visRows + 1, maxSc);
                }
                clickConsumed = true;
                break;
            }
        }
    }

    // An open combo popup is modal for the pointer: the buttons it draws over do not hover while the pointer is inside it
    // (their click is already consumed above). Without this the rows beneath an open drop-down highlight as the pointer moves
    // down the popup (player 12-06, Game Rules).
    const UiElement* openCombo = nullptr;
    for (const UiElement& e : impl->elements)
        if (e.kind == UiElement::Combo && e.expanded && !e.items.empty()) { openCombo = &e; break; }
    const bool overPopup = openCombo != nullptr && mc2::dropdown::overList(true,
        Rect{ openCombo->rect.x, openCombo->rect.y + openCombo->rect.h, openCombo->rect.w, openCombo->popupHeight },
        static_cast<float>(mx), static_cast<float>(my));

    const int focusBefore = impl->keyboardFocus;
    const int keyboardActivate = updateKeyboardFocus(impl->keyboardFocus, impl->elements, target, impl->key, openCombo != nullptr, clicked);
    impl->keyboardFocusMoved = !mc2::menufocus::widgetActs(focusBefore, impl->keyboardFocus);
    for (UiElement& e : impl->elements) {
        if (e.kind != UiElement::Button)
            continue;

        const int messageId = messageIdForElement(target, e);
        if (messageId <= 0)
            continue;
        const bool focused = e.keyboardFocus;   // ACCESS-10; always false with KeyboardMenus off

        // Sync persistent pressed state (checkbox/radio) from the legacy aButton.
        // This ensures initial state (set by reset()) is reflected visually, and
        // that toggle state persists after handleMessage() flips the legacy button.
        {
            aButton* syncBtn = target->getButton(static_cast<long>(messageId));
            if (syncBtn) e.pressed = syncBtn->isPressed();
        }

        const bool enabled = isButtonEnabled(target, e);
        // An invisible element is not drawn and takes no pointer: a hidden pair (UNDO/RESET of the other layout) never fires.
        const bool insideElement = UiDefs::buttonTakesPointer(e.visible, overPopup, pointInRect(e.rect, mx, my) || (e.hasTextRect && pointInRect(e.textRect, mx, my)));
        if (!enabled) {
            e.pressed = false;
            e.isHovered = false;
        } else {
            if (insideElement && clicked && !clickConsumed) {
                e.pressed = true;
                target->handleMessage(aMSG_LEFTMOUSEDOWN, static_cast<unsigned long>(messageId));
            } else if (focused && keyboardActivate == static_cast<int>(&e - impl->elements.data())) {
                // ACCESS-10: Enter/Space on the focused button sends the click's message (no sticky pressed state).
                target->handleMessage(aMSG_LEFTMOUSEDOWN, static_cast<unsigned long>(messageId));
                mc2::menufocus::noteActivated(target, static_cast<unsigned long>(messageId));
            } else if (released) {
                e.pressed = false;
            }
            e.isHovered = insideElement && !e.pressed;
            // Feed the legacy help system: a hovered button publishes its help
            // caption id, which LogisticsScreen::update() (running right after
            // this call) loads into the screen's help-text box. Reset to 0 at the
            // end of that same update, so it only persists while hovered.
            // A keyboard-focused button publishes it too (ACCESS-10).
        }
        if ((insideElement || focused) && (e.helpId > 0 || !e.helpReason.empty())) {
            ::helpTextID = e.helpId > 0 ? e.helpId : kHelpReasonOnly;   // a button with no help string of its own still shows its reason
            helpTextReason = e.helpReason;
        }

        const UiElement::BtnState ns =
            (!enabled || e.lookDisabled)     ? UiElement::BtnState::Disabled
            : (e.pressed && insideElement)   ? UiElement::BtnState::HighlightPressed
            : e.pressed                      ? UiElement::BtnState::Pressed
            : (insideElement || focused)     ? UiElement::BtnState::Hover
                                             : UiElement::BtnState::Normal;
        if (ns != e.btnState) {
            // Reset one-shot state timers on entry; looping timers continue.
            if (ns == UiElement::BtnState::Pressed)          e.animTimePressed          = 0.0f;
            if (ns == UiElement::BtnState::HighlightPressed) e.animTimeHighlightPressed = 0.0f;
            if (ns == UiElement::BtnState::Hover)            e.animTimeHover            = 0.0f;
            e.btnState = ns;
        }
    }

    // Use the same thumb geometry as drawUiListElement; retain the grab point.
    const PageScale listScale = currentPageScale(impl->localWidth, impl->localHeight);
    for (UiElement& e : impl->elements) {
        if (e.kind != UiElement::List || e.items.empty()) continue;
        if (released) e.scrollDragging = false;
        const int rowH = e.itemHeight > 0 ? e.itemHeight : e.fontSize + 6;
        const int rows = rowH > 0 ? e.rect.h / rowH : 0;
        const int maxScroll = std::max(0, static_cast<int>(e.items.size()) - rows);
        if (rows <= 0 || maxScroll == 0) { e.scrollDragging = false; continue; }
        const float thumbH = std::min(static_cast<float>(e.rect.h), std::max(
            static_cast<float>(listScrollbarW(e, listScale)), static_cast<float>(e.rect.h * rows) / e.items.size()));
        const float travel = e.rect.h - thumbH;
        const float thumbY = e.rect.y + travel * e.scrollOffset / maxScroll;
        if (clicked && !clickConsumed && pointInRect(e.rect, mx, my) &&
            mx >= e.rect.x + e.rect.w - listScrollbarW(e, listScale)) {
            if (my >= thumbY && my < thumbY + thumbH) {
                e.scrollDragging = true;
                e.scrollGrabY = my - thumbY;
            } else {
                e.scrollOffset = std::clamp(e.scrollOffset + (my < thumbY ? -rows : rows), 0, maxScroll);
            }
            clickConsumed = true;
        }
        if (e.scrollDragging && travel > 0.0f) {
            e.scrollOffset = std::clamp(static_cast<int>(std::round(
                (my - e.rect.y - e.scrollGrabY) * maxScroll / travel)), 0, maxScroll);
            clickConsumed = true;
        }
    }

    // GuiList click-to-select: a click inside the box selects the row under
    // the cursor. Screens read the result back via getListSelection() and
    // decide what a selection change means (e.g. MPLoadMap::updateMapInfo).
    if (clicked && !clickConsumed) {
        for (UiElement& e : impl->elements) {
            if (e.kind != UiElement::List || e.items.empty())
                continue;
            if (!pointInRect(e.rect, mx, my))
                continue;

            const int rowH = e.itemHeight > 0 ? e.itemHeight : (e.fontSize + 6);
            if (rowH <= 0)
                continue;

            const int rowY = my - e.rect.y - e.itemOffsetY;
            const int rowInBox = rowY / rowH;
            const int itemIndex = e.scrollOffset + rowInBox;
            if (rowY >= 0 && rowInBox < e.rect.h / rowH && itemIndex >= 0 && itemIndex < static_cast<int>(e.items.size()))
                e.selectedIndex = itemIndex;
        }
    }

    // GuiSlider: grab on press inside the track, then follow the mouse X while the
    // button stays down. Value 0 at the left edge, sliderMax at the right; the
    // thumb center tracks the cursor (matching drawUiSliderElement's geometry).
    {
        const bool heldDown = (userInput->getMouseLeftButtonState() == MC2_MOUSE_DOWN);
        for (UiElement& e : impl->elements) {
            if (e.kind != UiElement::Slider)
                continue;
            if (clicked && pointInRect(e.rect, mx, my))
                e.sliderActive = true;
            if (!heldDown)
                e.sliderActive = false;
            if (e.sliderActive && e.rect.w > 0) {
                const float thumbW = std::max(8.0f, e.rect.h * listScale.sy * 0.55f) / listScale.sx;   // the drawn thumb, in page pixels
                const float travel = std::max(1.0f, static_cast<float>(e.rect.w) - thumbW);
                float frac = (static_cast<float>(mx - e.rect.x) - thumbW * 0.5f) / travel;
                frac = std::clamp(frac, 0.0f, 1.0f);
                e.sliderValue = static_cast<int>(frac * static_cast<float>(e.sliderMax) + 0.5f);
            }
        }
    }

    // A keyboard-focused slider: Left/Right move it a twentieth of its range.
    if (!impl->keyboardFocusMoved && impl->keyboardFocus >= 0 && impl->keyboardFocus < static_cast<int>(impl->elements.size())) {
        UiElement& e = impl->elements[impl->keyboardFocus];
        const int dir = (gos_GetKeyStatus(KEY_RIGHT) == KEY_PRESSED ? 1 : 0) - (gos_GetKeyStatus(KEY_LEFT) == KEY_PRESSED ? 1 : 0);
        if (e.kind == UiElement::Slider && dir != 0)
            e.sliderValue = std::clamp(e.sliderValue + dir * std::max(1, e.sliderMax / 20), 0, e.sliderMax);
    }

    // An open combo popup owns the wheel: it draws over the list beneath it (owner 12-03).
    const bool comboOpen = std::any_of(impl->elements.begin(), impl->elements.end(),
        [](const UiElement& c) { return c.kind == UiElement::Combo && c.expanded && !c.items.empty(); });
    // Mouse wheel: scroll GuiList and expanded GuiCombo popups, one row per full
    // notch; fractional notches add up and the rest is kept while the pointer
    // stays on the same list in the same direction.
    {
        const float notches = UiDefs::wheelNotches(input::getMouseInfo()->wheel_notches_);
        bool hovered = false;
        for (UiElement& e : impl->elements) {
            const bool list = e.kind == UiElement::List;
            const bool combo = e.kind == UiElement::Combo && e.expanded;
            if (!list && !combo) {
                if (e.kind == UiElement::Combo)
                    impl->listWheel[e.key].reset();
                continue;
            }
            Rect checkRect = e.rect;
            if (combo)
                // Accept scroll anywhere in the header+popup area so the
                // user doesn't have to move into the popup to wheel-scroll.
                checkRect = { e.rect.x, e.rect.y, e.rect.w, e.rect.h + e.popupHeight };
            const bool eligible = !comboOpen || combo;
            const bool over = eligible && !e.items.empty() && pointInRect(checkRect, mx, my);
            UiDefs::WheelRows& wheel = impl->listWheel[e.key];
            if (!over || hovered) {
                wheel.reset();
                continue;
            }
            hovered = true;
            const int rowH = e.itemHeight > 0 ? e.itemHeight : (e.fontSize + 6);
            const int rectH = combo ? e.popupHeight : e.rect.h;
            const int visibleRows = rowH > 0 ? rectH / rowH : 0;
            const int maxScroll = std::max(0, static_cast<int>(e.items.size()) - visibleRows);
            if (notches == 0.0f) {
                if (maxScroll == 0)
                    wheel.reset();
                continue;
            }
            if (maxScroll == 0) {
                wheel.reset();
                continue;
            }
            const int delta = wheel.add(notches);
            if (delta != 0)
                e.scrollOffset = std::clamp(e.scrollOffset + delta, 0, maxScroll);
        }
    }

    // List keyboard navigation while no text box owns the keys and neither the
    // page itself nor the KeyboardMenus focus does; only lists that opted in
    // take the arrow/page/home/end keys.
    {
        bool textInUse = isAnyEditBoxFocused();
        for (const UiElement& e : impl->elements)
            if (e.kind == UiElement::EditBox && e.visible && (e.editBoxActive || e.focusRequested))
                textInUse = true;
        for (long i = 0; target && i < target->editCount && !textInUse; ++i)
            textInUse = target->edits[i].hasFocus();
        const bool pageOwn = mc2::menufocus::pageHasOwnKeyboard(impl->key.c_str());
        const int fi = impl->keyboardFocus;
        const UiElement* focusedEl = fi >= 0 && fi < static_cast<int>(impl->elements.size()) ? &impl->elements[fi] : nullptr;
        const bool listFocused = focusedEl && focusedEl->kind == UiElement::List;
        const bool listActs = listFocused && !impl->keyboardFocusMoved;
        const bool menuFocusActive = (mc2::options::current().keyboardMenus || impl->keyboardFocus >= 0) && !pageOwn && !comboOpen && !textInUse && !listFocused;
        if (!textInUse && !menuFocusActive) {
            const gosEnum_KeyStatus edge = listFocused ? KEY_PRESSED : KEY_RELEASED;   // a focused list moves on the press, once, like the focus keys
            const bool up = !(listFocused && !listActs) && gos_GetKeyStatus(KEY_UP) == edge;
            const bool down = !(listFocused && !listActs) && gos_GetKeyStatus(KEY_DOWN) == edge;
            const bool pageUp = !(listFocused && !listActs) && gos_GetKeyStatus(KEY_PRIOR) == edge;
            const bool pageDown = !(listFocused && !listActs) && gos_GetKeyStatus(KEY_NEXT) == edge;
            const bool home = !(listFocused && !listActs) && gos_GetKeyStatus(KEY_HOME) == edge;
            const bool end = !(listFocused && !listActs) && gos_GetKeyStatus(KEY_END) == edge;
            if (up || down || pageUp || pageDown || home || end) {
                for (UiElement& e : impl->elements) {
                    if (e.kind != UiElement::List || !e.visible || e.items.empty())
                        continue;
                    if (listFocused ? &e != focusedEl : !listTakesArrowKeys(e.listArrowKeys, pageOwn, menuFocusActive))
                        continue;
                    const int rowH = e.itemHeight > 0 ? e.itemHeight : (e.fontSize + 6);
                    const int visibleRows = rowH > 0 ? e.rect.h / rowH : 0;
                    if (visibleRows <= 0)
                        break;
                    const int count = static_cast<int>(e.items.size());
                    const int maxScroll = std::max(0, count - visibleRows);
                    int selected = e.selectedIndex;
                    if (home) {
                        selected = firstListRow(count, e.listSkippedRows);
                    } else if (end) {
                        selected = lastListRow(count, e.listSkippedRows);
                    } else {
                        const int delta = down ? 1 : up ? -1
                                        : pageDown ? visibleRows : -visibleRows;
                        selected = moveListSelection(selected, count, delta, e.listSkippedRows);
                    }
                    if (selected < 0)
                        break;
                    e.selectedIndex = selected;
                    if (e.selectedIndex < e.scrollOffset)
                        e.scrollOffset = e.selectedIndex;
                    else if (e.selectedIndex >= e.scrollOffset + visibleRows)
                        e.scrollOffset = e.selectedIndex - visibleRows + 1;
                    e.scrollOffset = std::clamp(e.scrollOffset, 0, maxScroll);
                    if (listFocused)   // the screen's own key poll (a hotkey row waits for its new key) must not read the move
                        gos_KeyboardFlush();
                    break;
                }
            }
        }
    }
}

void UiDefs::GameOSPage::render(int xOffset, int yOffset)
{
    if (!isLoaded())
        return;

    const float frameDelta = getFrameDelta(impl->lastRenderTime);
    impl->lastRenderXOffset = xOffset;
    impl->lastRenderYOffset = yOffset;
    const PageScale s = currentPageScale(impl->localWidth, impl->localHeight);

    // One-shot per page (MC2_UI_DEFS_TRACE=1): proves THIS scaled render
    // loop is the one in the running exe and shows the scale it applied.
    if (uiDefsTraceEnabled() && !impl->renderScaleTraced)
    {
        impl->renderScaleTraced = true;
        uiDefsTrace("render[scaled-v2]: page local=%dx%d sx=%.3f sy=%.3f elements=%d",
                    impl->localWidth, impl->localHeight, s.sx, s.sy,
                    (int)impl->elements.size());
    }

    const int drawn = renderElements(impl->elements, xOffset, yOffset, s, frameDelta, impl->suppressAnimationElements);
    // A loaded page with no draw output yields to the legacy screen next frame.
    impl->hasRendered = true;
    impl->lastRenderDrawCount = drawn;
    if (drawn == 0 && !impl->legacyPassthrough && !impl->zeroDrawLogged) {
        impl->zeroDrawLogged = true;
        uiDefsLog("page '%s' rendered ZERO draw commands (elements=%zu) -- fail-soft to legacy screen next frame",
                  impl->key.empty() ? "<none>" : impl->key.c_str(), impl->elements.size());
    }
}

static int renderElements(std::span<UiElement> elements, int xOffset, int yOffset, const PageScale& s,
                          float frameDelta, bool suppressAnimationElements)
{
    // Legacy LogisticsScreen::render draws in z-passes, not file order:
    //   1. fully-opaque filled rects (panel backings, behind everything)
    //   2. statics/images
    //   3. outline rects
    //   4. semi-transparent filled rects ("transparencies after statics")
    //   5. buttons
    //   6. text
    // Reproduce that here; within a pass, file order holds.
    enum Pass { OpaqueFills, Images, Outlines, TransparentFills, Buttons, Texts, Popups, PassCount };
    // count draw-emitting element visits this frame.
    // Suppressed animation elements count as output: their content IS on
    // screen, drawn by the live legacy animObject twins through the aObject
    // GUI bridge (e.g. the splash intro page is ONLY animation elements --
    // without this it would false-positive the zero-draw fail-soft).
    int drawn = 0;
    if (suppressAnimationElements) {
        for (const UiElement& e : elements)
            if (e.visible && e.fromAnimation)
                ++drawn;
    }
    for (int pass = 0; pass < PassCount; ++pass) {
        for (UiElement& e : elements) {
            if (!e.visible)
                continue;
            if (e.fromAnimation && suppressAnimationElements)
                continue;

            switch (pass) {
            case OpaqueFills:
                if ((e.fillColor & 0xff000000) == 0xff000000 &&
                    ((e.kind == UiElement::RectElement && !e.outline) ||
                      e.kind == UiElement::Text)) {
                    drawUiRectElement(scaledRect(e.rect, xOffset, yOffset, s), e.fillColor, true);
                    ++drawn;
                }
                break;
            case Images:
                if (e.kind == UiElement::Image) {
                    drawUiImageElement(e, xOffset, yOffset, s);
                    ++drawn;
                } else if (e.kind == UiElement::List) {
                    drawUiListElement(e, xOffset, yOffset, s);
                    ++drawn;
                } else if (e.kind == UiElement::Combo) {
                    ++drawn;
                    // Collapsed header: fill, border, arrow indicator, selected item text.
                    const FRect r = scaledRect(e.rect, xOffset, yOffset, s);
                    drawUiRectElement(r, e.fillColor, true);
                    drawUiRectElement(r, e.borderColor, false);
                    // Down-pointing triangle arrow on the right side of the header.
                    {
                        const int arrowW = e.rect.h;
                        const FRect ar = scaledRect(
                            { e.rect.x + e.rect.w - arrowW, e.rect.y, arrowW, e.rect.h },
                            xOffset, yOffset, s);
                        GuiRuntime::DrawUiTriangle(ar.x, ar.y, ar.w, ar.h, e.textColor);
                    }
                    if (e.selectedIndex >= 0 && e.selectedIndex < static_cast<int>(e.items.size())) {
                        UiElement row = e;
                        row.kind = UiElement::Text;
                        row.hasTextRect = false;
                        row.rect = { e.rect.x + e.itemOffsetX, e.rect.y + e.itemOffsetY,
                                     e.rect.w - 2 * e.itemOffsetX - e.rect.h, e.rect.h };
                        row.text = e.items[e.selectedIndex];
                        renderTextElement(row, xOffset, yOffset, e.textColor, s);
                    }
                } else if (e.kind == UiElement::Placeholder) {
                    const FRect r = scaledRect(e.rect, xOffset, yOffset, s);
                    drawUiRectElement(r, e.fillColor ? e.fillColor : 0x30000000, true);
                    drawUiRectElement(r, e.borderColor, false);
                    renderTextElement(e, xOffset, yOffset, e.textColor, s);
                    ++drawn;
                }
                break;
            case Outlines:
                if (e.kind == UiElement::RectElement &&
                    (e.outline || (e.borderColor & 0xff000000))) {
                    drawUiRectElement(scaledRect(e.rect, xOffset, yOffset, s), e.borderColor, false);
                    ++drawn;
                }
                break;
            case TransparentFills:
                if (e.kind == UiElement::RectElement && !e.outline &&
                    (e.fillColor & 0xff000000) != 0 &&
                    (e.fillColor & 0xff000000) != 0xff000000) {
                    drawUiRectElement(scaledRect(e.rect, xOffset, yOffset, s), e.fillColor, true);
                    ++drawn;
                }
                break;
            case Buttons: {
                if (e.keyboardFocus && (e.kind == UiElement::List || e.kind == UiElement::Slider)) {   // ACCESS-10 focus ring, as on a button
                    const FRect r = scaledRect(e.rect, xOffset, yOffset, s);
                    for (int ring = 1; ring <= 2; ++ring) {
                        const float g = static_cast<float>(ring);
                        drawUiRectElement(FRect{r.x - g, r.y - g, r.w + 2.0f * g, r.h + 2.0f * g}, ring == 1 ? 0xffffffffu : 0xff000000u, false);
                    }
                }
                if (e.kind == UiElement::Slider) {	// above the translucent fills (a translucent panel must not dim its sliders)
                    drawUiSliderElement(e, xOffset, yOffset, s);
                    ++drawn;
                } else if (e.kind == UiElement::Button &&
                    e.buttonStyle != UiElement::ButtonStyle::Normal) {
                    // Modern checkbox/radio glyph + stable label (no flash).
                    drawUiCheckRadioElement(e, xOffset, yOffset, s);
                    ++drawn;
                } else if (e.kind == UiElement::Button) {
                    ++drawn;
                    unsigned int artTint;
                    unsigned int textCol;
                    int stateUvX = e.uvX;
                    int stateUvY = e.uvY;
                    switch (e.btnState) {
                    case UiElement::BtnState::Disabled: {
                        e.animTimeDisabled += frameDelta;
                        const unsigned int ac = (e.legacyDisabledAnimKFCount > 0)
                            ? sampleLegacyAnim(e.legacyDisabledAnimKF,
                                               e.legacyDisabledAnimKFCount,
                                               e.legacyDisabledAnimLoops,
                                               e.animTimeDisabled)
                            : 0xffffffff;
                        // Stock aButton: the bitmap is white unless AnimateBmp drives it. The text colour
                        // (blue on Load/Cancel/Close) must never tint the art.
                        artTint = e.legacyAnimateBmp  ? ac : 0xffffffffu;
                        textCol = e.legacyAnimateText ? ac : e.disabledTextColor;
                        if (e.uvDisabledX >= 0) { stateUvX = e.uvDisabledX; stateUvY = e.uvDisabledY; }
                        break;
                    }
                    case UiElement::BtnState::HighlightPressed: {
                        e.animTimeHighlightPressed += frameDelta;
                        unsigned int ac;
                        if (e.legacyHighlightPressedAnimKFCount > 0)
                            ac = sampleLegacyAnim(e.legacyHighlightPressedAnimKF,
                                                   e.legacyHighlightPressedAnimKFCount,
                                                   e.legacyHighlightPressedAnimLoops,
                                                   e.animTimeHighlightPressed);
                        else if (e.legacyHighlightAnimKFCount > 0)
                            ac = sampleLegacyAnim(e.legacyHighlightAnimKF,
                                                   e.legacyHighlightAnimKFCount,
                                                   e.legacyHighlightAnimLoops,
                                                   e.animTimeHighlightPressed);
                        else
                            ac = 0xffffffff;
                        // Stock aButton: the bitmap is white unless AnimateBmp drives it. The text colour
                        // (blue on Load/Cancel/Close) must never tint the art.
                        artTint = e.legacyAnimateBmp  ? ac : 0xffffffffu;
                        textCol = e.legacyAnimateText ? ac : e.pressedTextColor;
                        if (e.uvPressedX >= 0) { stateUvX = e.uvPressedX; stateUvY = e.uvPressedY; }
                        break;
                    }
                    case UiElement::BtnState::Pressed: {
                        e.animTimePressed += frameDelta;
                        const unsigned int ac = (e.legacyPressedAnimKFCount > 0)
                            ? sampleLegacyAnim(e.legacyPressedAnimKF,
                                               e.legacyPressedAnimKFCount,
                                               e.legacyPressedAnimLoops,
                                               e.animTimePressed)
                            : 0xffffffff;
                        // Stock aButton: the bitmap is white unless AnimateBmp drives it. The text colour
                        // (blue on Load/Cancel/Close) must never tint the art.
                        artTint = e.legacyAnimateBmp  ? ac : 0xffffffffu;
                        textCol = e.legacyAnimateText ? ac : e.pressedTextColor;
                        if (e.uvPressedX >= 0) { stateUvX = e.uvPressedX; stateUvY = e.uvPressedY; }
                        break;
                    }
                    case UiElement::BtnState::Hover: {
                        e.animTimeHover += frameDelta;
                        const unsigned int ac = (e.legacyHighlightAnimKFCount > 0)
                            ? sampleLegacyAnim(e.legacyHighlightAnimKF,
                                               e.legacyHighlightAnimKFCount,
                                               e.legacyHighlightAnimLoops,
                                               e.animTimeHover)
                            : 0xffffffff;
                        // Stock aButton: the bitmap is white unless AnimateBmp drives it. The text colour
                        // (blue on Load/Cancel/Close) must never tint the art.
                        artTint = e.legacyAnimateBmp  ? ac : 0xffffffffu;
                        textCol = e.legacyAnimateText ? ac : e.highlightTextColor;
                        if (e.uvHoverX >= 0) { stateUvX = e.uvHoverX; stateUvY = e.uvHoverY; }
                        break;
                    }
                    default: { // Normal
                        e.animTimeNormal += frameDelta;
                        const unsigned int ac = (e.legacyNormalAnimKFCount > 0)
                            ? sampleLegacyAnim(e.legacyNormalAnimKF,
                                               e.legacyNormalAnimKFCount,
                                               e.legacyNormalAnimLoops,
                                               e.animTimeNormal)
                            : 0xffffffff;
                        // Stock aButton: the bitmap is white unless AnimateBmp drives it. The text colour
                        // (blue on Load/Cancel/Close) must never tint the art.
                        artTint = e.legacyAnimateBmp  ? ac : 0xffffffffu;
                        textCol = e.legacyAnimateText ? ac : e.textColor;
                        break;
                    }
                    }

                    // A selected campaign mission marker stays full bright: no flash-in dim, no hover pulse.
                    if ((e.btnState == UiElement::BtnState::Pressed || e.btnState == UiElement::BtnState::HighlightPressed) &&
                        e.key.starts_with("game.mcl_cm_op") && e.legacyAnimateBmp && e.legacyPressedAnimKFCount > 0)
                        artTint = e.legacyPressedAnimKF[e.legacyPressedAnimKFCount - 1].color;
                    const int savedUvX = e.uvX;
                    const int savedUvY = e.uvY;
                    e.uvX = stateUvX;
                    e.uvY = stateUvY;
                    if (!drawUiImageElement(e, xOffset, yOffset, s, artTint)) {
                        const FRect r = scaledRect(e.rect, xOffset, yOffset, s);
                        drawUiRectElement(r, e.fillColor, true);
                    }
                    e.uvX = savedUvX;
                    e.uvY = savedUvY;
                    drawUiRectElement(scaledRect(e.rect, xOffset, yOffset, s), e.borderColor, false);
                    renderTextElement(e, xOffset, yOffset, textCol, s);
                    // Legacy data.outlineText (a hollow rect around the label): a button WITHOUT art is
                    // that box (BUY +5 T, price box), so it keeps it. On a button WITH art the rect lands
                    // as a thin stray line inside the art's dark box, so it is not drawn
                    // (owner 11-28: quit dialog, bay BACK / NEXT / ADD / REMOVE).
                    if (e.textOutline && e.texturePath.empty()) {
                        const Rect& tr = e.hasTextRect ? e.textRect : e.rect;
                        drawUiRectElement(scaledRect(tr, xOffset, yOffset, s), textCol, false);
                    }
                    // ACCESS-10 focus ring: white then black, one pixel each, just outside the keyboard-focused button.
                    if (e.keyboardFocus) {
                        const FRect r = scaledRect(e.rect, xOffset, yOffset, s);
                        for (int ring = 1; ring <= 2; ++ring) {
                            const float g = static_cast<float>(ring);
                            drawUiRectElement(FRect{r.x - g, r.y - g, r.w + 2.0f * g, r.h + 2.0f * g}, ring == 1 ? 0xffffffffu : 0xff000000u, false);
                        }
                    }
                }
                break;
            }
            case Texts:
                if (e.kind == UiElement::Text) {
                    renderTextElement(e, xOffset, yOffset, e.textColor, s);
                    ++drawn;
                }
                break;
            case Popups:
                // Expanded GuiCombo popup renders last so it appears above all other elements.
                if (e.kind == UiElement::Combo && e.expanded && !e.items.empty()) {
                    ++drawn;
                    const Rect savedRect = e.rect;
                    e.rect = { savedRect.x, savedRect.y + savedRect.h, savedRect.w, e.popupHeight };
                    drawUiListElement(e, xOffset, yOffset, s);
                    e.rect = savedRect;
                }
                break;
            }
        }
    }

    // EditBox pass: ImGui::InputText widgets live in their own windows (middle
    // layer, above GameOS art but below the foreground draw list).  They are
    // rendered last so the draw-list elements above don't overlap the editable
    // area.  Each element's editBuffer is owned here and handed directly to
    // ImGui; hasFocus is stored back so callers can query keyboard capture.
    for (UiElement& e : elements) {
        if (e.kind != UiElement::EditBox || !e.visible)
            continue;
        ++drawn;
        const FRect sr = scaledRect(e.rect, xOffset, yOffset, s);
        e.editBoxActive = GuiRuntime::DrawUiEditBox(
            e.key.c_str(),
            sr.x, sr.y, sr.w, sr.h,
            e.editBuffer, static_cast<std::size_t>(e.maxLength + 1),
            e.fillColor, e.borderColor, e.textColor,
            scaledFontSize(e.fontSize, s), e.fontPath.c_str(),
            e.focusRequested);
        e.focusRequested = false;

    }

    return drawn;
}

bool UiDefs::GameOSPage::lastRenderProducedOutput() const
{
    if (!impl)
        return false;
    return !UiDefs::pageShouldFailSoftToLegacy(
        impl->loaded, impl->legacyPassthrough, impl->hasRendered, impl->lastRenderDrawCount);
}

bool UiDefs::GameOSPage::inside(int x, int y, int xOffset, int yOffset) const
{
    if (!isLoaded())
        return false;
    // Same Environment -> local mapping as update(): callers pass GameOS
    // mouse coordinates, which are in legacy Environment space.
    const float mouseSx = (Environment.screenWidth > 0 && impl->localWidth > 0)
        ? static_cast<float>(impl->localWidth) / static_cast<float>(Environment.screenWidth)
        : 1.0f;
    const float mouseSy = (Environment.screenHeight > 0 && impl->localHeight > 0)
        ? static_cast<float>(impl->localHeight) / static_cast<float>(Environment.screenHeight)
        : 1.0f;
    const int lx = static_cast<int>(x * mouseSx) - xOffset;
    const int ly = static_cast<int>(y * mouseSy) - yOffset;
    for (const UiElement& e : impl->elements) {
        if (e.visible && pointInRect(e.rect, lx, ly))
            return true;
    }
    return false;
}

bool UiDefs::GameOSPage::setListKeyboard(const std::string& elementKey, bool arrowKeys, bool keepScroll)
{
    if (!isLoaded())
        return false;
    for (UiElement& e : impl->elements) {
        if (e.kind != UiElement::List || e.key != elementKey)
            continue;
        e.listArrowKeys = arrowKeys;
        e.keepScrollOnChange = keepScroll;
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::setListSkippedRows(const std::string& elementKey, const std::vector<unsigned char>& skipped)
{
    if (!isLoaded())
        return false;
    for (UiElement& e : impl->elements) {
        if (e.kind != UiElement::List || e.key != elementKey)
            continue;
        e.listSkippedRows = skipped;
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::setListItems(const std::string& elementKey, const std::vector<std::string>& items)
{
    if (!isLoaded())
        return false;
    for (UiElement& e : impl->elements) {
        if ((e.kind != UiElement::List && e.kind != UiElement::Combo) || e.key != elementKey)
            continue;
        // Unchanged content: preserve the user's scroll offset and selection.
        // Screens re-push their items every frame; resetting scrollOffset below
        // would make the list impossible to scroll. Skipping also avoids the
        // per-frame trace spam.
        if (e.items == items)
            return true;
        if (uiDefsTraceEnabled())
            uiDefsTrace("setListItems: key=%s count=%zu kind=%s",
                        elementKey.c_str(), items.size(),
                        e.kind == UiElement::Combo ? "Combo" : "List");
        e.items = items;
        if (e.selectedIndex >= static_cast<int>(e.items.size()))
            e.selectedIndex = e.items.empty() ? -1 : static_cast<int>(e.items.size()) - 1;
        if (e.listSkippedRows.size() > e.items.size())
            e.listSkippedRows.resize(e.items.size());
        const int rowH = e.itemHeight > 0 ? e.itemHeight : (e.fontSize + 6);
        const int visibleRows = rowH > 0 ? e.rect.h / rowH : 0;
        e.scrollOffset = listScrollAfterItemsChange(e.scrollOffset, e.keepScrollOnChange,
                                                    static_cast<int>(e.items.size()), visibleRows);
        return true;
    }
    if (uiDefsTraceEnabled())
        uiDefsTrace("setListItems: NO MATCH for key=%s (checked %zu elements)",
                    elementKey.c_str(), impl->elements.size());
    return false;
}

// pre-wrap helper for screens that push paragraph text into a
// fixed-row-height GuiList. drawUiListElement draws each row via DrawUiText with
// wrapWidth = the row rect width in DISPLAY pixels and fontSize scaled by sy; a
// char-count pre-wrap (e.g. the old 88-char briefing wrap) disagrees with that
// pixel wrap, so an overlong row re-wraps INSIDE its one-line-high row and the
// spill paints under the next row (the mission-briefing overlapping-paragraphs
// bug). This computes the wrap with the SAME width/font/size math the renderer
// uses, so rows and visual lines are 1:1.
bool UiDefs::GameOSPage::wrapListItemText(const std::string& elementKey,
                                          const std::string& text,
                                          std::vector<std::string>& outLines)
{
    outLines.clear();
    if (!isLoaded())
        return false;
    for (UiElement& e : impl->elements) {
        if ((e.kind != UiElement::List && e.kind != UiElement::Combo) || e.key != elementKey)
            continue;
        const PageScale s = currentPageScale(impl->localWidth, impl->localHeight);
        // Mirror drawUiListElement's itemRect width. The scrollbar is only
        // reserved when content overflows; assume it IS present (paragraph
        // producers overflow by definition) -- a conservatively narrower wrap
        // can only wrap earlier, never overlap.
        const int itemW = std::max(0, e.rect.w - 2 * e.itemOffsetX - listScrollbarW(e, s));
        const float wrapWidth = static_cast<float>(itemW) * s.sx;
        return GuiRuntime::CalcUiTextWrapLines(text.c_str(), wrapWidth,
                                               scaledFontSize(e.fontSize, s),
                                               e.fontPath.c_str(), outLines);
    }
    return false;
}

// Per-item text colors for a GuiList, parallel to its items (ARGB). A shorter
// vector than the item list leaves the remaining rows on the element textColor.
// Pushed separately from setListItems so the unchanged-items fast-path there
// still skips work while colors can refresh independently.
bool UiDefs::GameOSPage::setListItemColors(const std::string& elementKey,
                                           const std::vector<unsigned int>& colors)
{
    if (!isLoaded())
        return false;
    for (UiElement& e : impl->elements) {
        if ((e.kind != UiElement::List && e.kind != UiElement::Combo) || e.key != elementKey)
            continue;
        e.itemColors = colors;
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::setSliderValue(const std::string& elementKey, int value)
{
    if (!isLoaded())
        return false;
    for (UiElement& e : impl->elements) {
        if (e.kind != UiElement::Slider || e.key != elementKey)
            continue;
        e.sliderValue = std::clamp(value, 0, e.sliderMax);
        return true;
    }
    return false;
}

int UiDefs::GameOSPage::getSliderValue(const std::string& elementKey) const
{
    if (!isLoaded())
        return 0;
    for (const UiElement& e : impl->elements) {
        if (e.kind == UiElement::Slider && e.key == elementKey)
            return e.sliderValue;
    }
    return 0;
}

int UiDefs::GameOSPage::getListItemCount(const std::string& elementKey) const
{
    if (!isLoaded())
        return 0;
    for (const UiElement& e : impl->elements) {
        if ((e.kind == UiElement::List || e.kind == UiElement::Combo) && e.key == elementKey)
            return static_cast<int>(e.items.size());
    }
    return 0;
}

int UiDefs::GameOSPage::getListSelection(const std::string& elementKey) const
{
    if (!isLoaded())
        return -1;
    for (const UiElement& e : impl->elements) {
        if ((e.kind == UiElement::List || e.kind == UiElement::Combo) && e.key == elementKey)
            return e.selectedIndex;
    }
    return -1;
}

void UiDefs::GameOSPage::setListSelection(const std::string& elementKey, int index)
{
    if (!isLoaded())
        return;
    for (UiElement& e : impl->elements) {
        if ((e.kind != UiElement::List && e.kind != UiElement::Combo) || e.key != elementKey)
            continue;
        if (index < -1)
            index = -1;
        if (index >= static_cast<int>(e.items.size()))
            index = static_cast<int>(e.items.size()) - 1;
        e.selectedIndex = index;
        return;
    }
}

bool UiDefs::GameOSPage::hasEditBox() const
{
    if (!isLoaded()) return false;
    for (const UiElement& e : impl->elements) {
        if (e.kind == UiElement::EditBox && e.visible)
            return true;
    }
    return false;
}

bool UiDefs::GameOSPage::getEditText(const std::string& elementKey, std::string& text) const
{
    if (!isLoaded()) return false;
    for (const UiElement& e : impl->elements) {
        if (e.kind == UiElement::EditBox && e.key == elementKey) {
            text = e.editBuffer;
            return true;
        }
    }
    return false;
}

bool UiDefs::GameOSPage::setEditText(const std::string& elementKey, const std::string& text)
{
    if (!isLoaded()) return false;
    for (UiElement& e : impl->elements) {
        if (e.kind != UiElement::EditBox || e.key != elementKey)
            continue;
        const std::size_t len = std::min(text.size(), static_cast<std::size_t>(e.maxLength));
        std::memcpy(e.editBuffer, text.c_str(), len);
        e.editBuffer[len] = '\0';
        return true;
    }
    return false;
}

bool UiDefs::GameOSPage::isEditBoxFocused(const std::string& elementKey) const
{
    if (!isLoaded()) return false;
    for (const UiElement& e : impl->elements) {
        if (e.kind == UiElement::EditBox && e.key == elementKey)
            return e.editBoxActive;
    }
    return false;
}

bool UiDefs::GameOSPage::isAnyEditBoxFocused() const
{
    if (!isLoaded()) return false;
    for (const UiElement& e : impl->elements) {
        if (e.kind == UiElement::EditBox && e.editBoxActive)
            return true;
    }
    return false;
}

void UiDefs::GameOSPage::requestEditFocus(const std::string& elementKey)
{
    if (!isLoaded()) return;
    for (UiElement& e : impl->elements) {
        if (e.kind == UiElement::EditBox && e.key == elementKey) {
            e.focusRequested = true;
            return;
        }
    }
}
