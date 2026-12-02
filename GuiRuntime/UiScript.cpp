#include "UiScript.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "gos_screenshot.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "diagnostic_trace.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string_view>
#include <atomic>
#ifdef PLATFORM_WINDOWS
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "Platform/win32/NativeWindow.hpp"
#include <SDL3/SDL.h>
#include "gos_render.h"
#endif

extern void (*mc2UiItemHook)(ImGuiContext*, ImGuiID, const ImRect&);
namespace ui_script {
namespace {
std::vector<Step> steps;
size_t index = 0;
int phase = 0, age = 0;
std::atomic<bool> running{false};
bool found = false;
ImVec2 position;
std::vector<ImGuiKey> held;

void finish(std::string_view result) {
    const auto& step = steps[index];
    if (enabled() || mc2_diag::tagRequested("UI_SCRIPT"))
        std::fprintf(stderr, "[UI_SCRIPT] step=%zu item=%s/%s result=%.*s\n", index + 1, step.window.c_str(), step.item.c_str(), static_cast<int>(result.size()), result.data());
    ++index; phase = 0; age = 0; found = false;
    if (index == steps.size()) {
        running = false; mc2UiItemHook = nullptr;
        if (enabled() || mc2_diag::tagRequested("UI_SCRIPT"))
            std::fprintf(stderr, "[UI_SCRIPT] complete steps=%zu\n", index);
    }
}

void item(ImGuiContext* ctx, ImGuiID id, const ImRect& rect) {
    if (!running || phase || (steps[index].op != "click" && steps[index].op != "drag") || !id) return;
    auto* window = ctx->CurrentWindow;
    const auto& step = steps[index];
    if (step.window != "*" && step.window != window->Name) return;
    // Resolve labels in the item's current PushID stack, just like GetID.
    const ImGuiID target = step.item.rfind("0x", 0) == 0
        ? static_cast<ImGuiID>(std::strtoul(step.item.c_str(), nullptr, 16)) : window->GetID(step.item.c_str());
    if (id != target || (ctx->LastItemData.ItemFlags & ImGuiItemFlags_Disabled)) return;
    if (!window->ClipRect.Contains(rect.GetCenter())) {
        ImGui::ScrollToRect(window, rect, ImGuiScrollFlags_KeepVisibleEdgeY); return;
    }
    ImGui::FocusWindow(window);
    position = rect.GetCenter(); found = true;
}

bool keys(std::string_view chord) {
    std::istringstream parts{std::string(chord)};
    std::string part;
    held.clear();
    while (std::getline(parts, part, '+')) {
        ImGuiKey key = ImGuiKey_None;
        if (part == "Ctrl") key = static_cast<ImGuiKey>(ImGuiMod_Ctrl);
        else if (part == "Shift") key = static_cast<ImGuiKey>(ImGuiMod_Shift);
        else if (part == "Alt") key = static_cast<ImGuiKey>(ImGuiMod_Alt);
        else for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_NamedKey_END; ++k)
            if (part == ImGui::GetKeyName(static_cast<ImGuiKey>(k))) { key = static_cast<ImGuiKey>(k); break; }
        if (key == ImGuiKey_None) { held.clear(); return false; }
        held.push_back(key);
    }
    return !held.empty();
}
}

bool enabled() {
    static const bool configured = mc2::gate::isNonEmpty<"MC2_UI_SCRIPT">();
    return configured;
}
bool active() { return running.load(); }
void frame() {
    static bool initialized = false;
    if (!initialized) {
        initialized = true;
        const std::string path = mc2::gate::str<"MC2_UI_SCRIPT">();
        if (path.empty()) return;
        std::ifstream input(path);
        auto script = parse(input);
        if (!input.is_open() || !script.error.empty()) {
            if (enabled() || mc2_diag::tagRequested("UI_SCRIPT"))
                std::fprintf(stderr, "[UI_SCRIPT] result=missing script=%s error=%s\n", path.c_str(), script.error.c_str());
            return;
        }
        steps = std::move(script.steps);
        running = !steps.empty();
        if (running) mc2UiItemHook = item;
    }
    if (!running) return;
    auto& io = ImGui::GetIO();
    io.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
    io.AddFocusEvent(true);
    const auto& step = steps[index];
    ++age;
    // Inactive dock tabs do not submit their controls to the item hook.
    if (!phase && (step.op == "click" || step.op == "drag") && step.window != "*") {
        if (auto* target = ImGui::FindWindowByName(step.window.c_str()))
            if (target->DockNode && target->DockNode->TabBar && !target->DockTabIsVisible) {
                target->DockNode->TabBar->NextSelectedTabId = target->TabId;
                ImGui::FocusWindow(target);
            }
    }
    if (!phase && !found && !step.window.empty() && step.window != "*")
        if (auto* window = ImGui::FindWindowByName(step.window.c_str())) ImGui::FocusWindow(window);
    if (step.op == "wait") { if (age > step.frames) finish("found"); }
    else if (step.op == "click" || step.op == "drag") {
        if (!phase && (step.item == "@title" || step.item.rfind("@point:", 0) == 0)) {
            if (auto* window = ImGui::FindWindowByName(step.window.c_str())) {
                ImGui::FocusWindow(window);
                if (step.item == "@title") {
                    position = ImVec2(window->Pos.x + window->Size.x * 0.5f, window->Pos.y + 8.f); found = true;
                } else {
                    std::istringstream point(step.item.substr(7));
                    char comma = 0;
                    float x = 0, y = 0;
                    if (point >> x >> comma >> y && comma == ',') {
                        position = ImVec2(window->Pos.x + x, window->Pos.y + y); found = true;
                    }
                }
            }
        }
        if (phase || found) io.AddMousePosEvent(position.x, position.y);
        if (phase == 0 && found) { io.AddMousePosEvent(position.x, position.y); phase = 1; }
        else if (phase == 1) { io.AddMouseButtonEvent(0, true); phase = 2; }
        else if (phase == 2) { position.x += step.dx; position.y += step.dy; io.AddMousePosEvent(position.x, position.y); phase = 3; }
        else if (phase == 3) { io.AddMouseButtonEvent(0, false); phase = 4; }
        else if (phase == 4) finish("found");
        else if (age > 180) finish("missing");
    } else if (step.op == "key") {
        if (phase == 0) {
            if (!keys(step.item)) { finish("missing"); return; }
            for (auto key : held) io.AddKeyEvent(key, true);
            phase = 1;
        } else {
            for (auto key : held) io.AddKeyEvent(key, false);
            held.clear(); finish("found");
        }
    } else if (step.op == "command" || step.op == "resize") {
#ifdef PLATFORM_WINDOWS
        auto* window = graphics::getSDLWindow();
        auto hwnd = mc2::platform::NativeWindow(window);
        bool ok = hwnd != nullptr;
        if (ok) {
            auto root = ::GetAncestor(hwnd, GA_ROOT);
            auto commandWindow = ::GetParent(hwnd);
            if (!commandWindow) commandWindow = root;
            ok = step.op == "command" ? !!::PostMessage(commandWindow, WM_COMMAND, step.frames, 0)
                : !!::SetWindowPos(root, nullptr, 0, 0, static_cast<int>(step.dx), static_cast<int>(step.dy), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        finish(ok ? "found" : "missing");
#else
        finish("missing");
#endif
    } else if (step.op == "text") { io.AddInputCharactersUTF8(step.item.c_str()); finish("found"); }
    else if (step.op == "wheel") {
        io.AddMousePosEvent(step.dx, step.dy);
        if (phase == 0) { io.AddMouseWheelEvent(0, static_cast<float>(step.frames)); phase = 1; }
        else finish("found");
    } else if (step.op == "screenshot") {
        if (phase == 0) {
            if (!gos::screenshot::request(step.item.c_str())) { finish("missing"); return; }
            phase = 1;
        } else if (!gos::screenshot::pending()) {
            std::ifstream saved(step.item, std::ios::binary | std::ios::ate);
            finish(saved && saved.tellg() > 18 ? "found" : "missing");
        }
    }
}
}
