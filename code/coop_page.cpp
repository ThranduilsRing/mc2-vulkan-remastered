// The Multiplayer page: INTERNET (list, join by code, host) and HOME NETWORK (find, host, typed address), the waiting room and the notice.
// The look follows the Options pages (code/optionsarea.cpp drawPanel): amber on black, the UI face of the page ("agency"), square frames, amber
// hover and pressed buttons, the menu's click sounds. Sizes follow the screen height (1080 = 1.0), so every resolution shows the same page.
#include "coop_page.h"
#include "../gui/PlayerChrome.h"
#include "mclib.h"
#include "logisticsdata.h"
#include "gamesound.h"
#include "prefs.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"   // str<>()
#include "Gates/own/MC2_MP_CODE_FILE.h"
#include "Gates/own/MC2_MP_SERVICE.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/GuiRuntime.h"
#include "imgui.h"
#include "net/runtime.h"
#include "net/internet_match.h"
#include "net/internet_check.h"
#include "Platform/SaveDir.hpp"
#include <array>
#include "net/lobby_client.h"
#include "gameos.hpp"
#include "match_stop.h"
#include "diagnostic_trace.h"
#include "../GameOS/gameos/player_screenshot.h"   // connectionLine
#include "../mclib/campaign_mods.h"
#include "../3rdparty/include/nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <format>
#include <optional>
#include <string>
#include <thread>
#include <vector>

extern CPrefs prefs;

namespace {
bool& coopOpen = mc2::net::lobbyVisible();
enum class JoinMode { Address, Search, Internet };
JoinMode joinMode = JoinMode::Address;

// What the lobby shows: one line when the connection opens and one per message.
void logCoopLobby(const mc2::net::LobbyState& state) {
    static bool opened = false;
    static std::string error;
    static std::uint32_t notices = 0;
    const bool print = mc2_diag::tagRequested("COOP_UI");
    if (state.opened && !opened) {
        notices = 0;   // a new connection counts from 0 again
        if (print) std::fprintf(stderr, "[COOP_UI] lobby opened role=%s\n", state.hosting ? "host" : "join");
    }
    if (print && !state.error.empty() && state.error != error)
        std::fprintf(stderr, "[COOP_UI] lobby error: %s%s\n", state.refused ? "handshake refused: " : "", state.error.c_str());
    if (print && !state.notice.empty() && state.notices != notices)
        std::fprintf(stderr, "[COOP_UI] lobby notice: handshake refused: %s\n", state.notice.c_str());
    if (!state.notice.empty()) notices = state.notices;
    opened = state.opened;
    error = state.error;
}
// A plain sentence for the common lobby faults; state.error keeps its text for the logs and the proof tools.
std::string lobbyErrorText(const mc2::net::LobbyState& s) {
    const std::string other = s.hosting ? s.guestName : s.hostName;
    if (joinMode == JoinMode::Internet && !s.hosting && !s.rematch && s.error == "MP peer disconnected")
        return other + " left or the connection was lost. Join again from the game list or ask the host for a new code.";
    if (joinMode == JoinMode::Search && !s.hosting && !s.rematch && s.error == "MP peer disconnected")
        return "No game answered on this network. The host must press HOST GAME first. With a VPN or a second network, type the host's address instead.";
    if (s.rematch && s.error == "MP peer disconnected") {
        mc2::net::StopNotice notice;
        notice.reason = mc2::net::stopReason(s.error, s.closeCode);
        notice.peerName = other;
        return mc2::net::stopSentence(notice);
    }
    if (s.error == "MP peer disconnected") return s.hosting ? other + " left or the connection was lost. Press HOST GAME to wait again."
        : "No answer from " + other + ", or " + other + " closed the lobby. Check the address, that the host pressed HOST GAME, and that the host's firewall lets the game through (UDP, the port in the address).";
    if (s.error == "ENet host creation failed") return "This port is in use, perhaps by a second copy of the game. Close it or type another port.";
    if (s.error.starts_with("invalid MP endpoint")) return "Type the host's address, for example 192.168.1.5:23460, or the name of the host's PC.";
    if (s.error.starts_with("MP loading timeout")) return other + " did not finish connecting within 10 minutes. Try again.";
    return s.error;
}
std::string stockMissionName(int index) {
    char name[16]; std::snprintf(name, sizeof(name), "mc2_%02d", index + 1);
    return std::string(name);
}
std::string stockMissionLabel(int index) {
    const std::string id = stockMissionName(index);
    const std::string friendly = LogisticsData::instance ? LogisticsData::instance->getMissionFriendlyName(id.c_str()) : std::string();
    return friendly.empty() ? id : friendly + " (" + id + ")";
}
// The player's own name as it is shown to others: clean, at most 24 characters; empty means not chosen yet.
std::string currentPlayerName() { return mc2::net::lobbyCleanText(&prefs.playerName[0][0], 24); }
// The game title for the service: the typed name, else the stand-in "<player>'s game".
std::string currentGameTitle() {
    const std::string titled = mc2::net::lobbyCleanText(&prefs.gameTitle[0], 48);
    if (!titled.empty()) return titled;
    const std::string name = currentPlayerName();
    return name.empty() ? std::string() : name + "'s game";
}
// A listed mission's name on this PC, else the id the service sent.
std::string missionTitle(const std::string& id) {
    if (id.empty()) return {};
    const std::string friendly = LogisticsData::instance ? LogisticsData::instance->getMissionFriendlyName(id.c_str()) : std::string();
    return friendly.empty() ? id : friendly;
}

// Internet play (1325). Hidden until the service address is set; no contact with the service or a STUN server before "CONTINUE".
struct InternetPage {
    std::unique_ptr<mc2::net::InternetService> service;
    std::optional<mc2::net::InternetMatch> match;
    bool consented = false;
    int hostMode = 0;   // hostMode 0 = only with code, 1 = in the open list
    char code[16] = "";
    std::string codeError;
    std::string handoff;             // the code last written to MC2_MP_CODE_FILE
    ~InternetPage() {
        if (!match) return;
        match->abandon();   // nothing through the session: it is destroyed before this page
        // The close request of a host goes out on the service's own thread; give it a moment, it is not worth a hang.
        const auto limit = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
        while (service && service->busy() && std::chrono::steady_clock::now() < limit) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
};
InternetPage internetPage;
bool addressesRead = false;
std::string serviceAddress() {
    // Set (even empty) wins over the built-in address: an empty value hides the internet part.
    if (mc2::gate::isSet<"MC2_MP_SERVICE">()) return mc2::gate::str<"MC2_MP_SERVICE">();
    return mc2::net::lobbyServiceUrl;
}
std::uint32_t internetNow() {
    return static_cast<std::uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
// 16 hex digits of the mounted mods (campaign mod and add-ons), the same for every copy that plays the same ones.
std::string internetModsText() {
    std::uint64_t hash = 1469598103934665603ull;
    for (const unsigned char c : PlayerFrontEnd::activeModId() + "|" + PlayerFrontEnd::activeModDeps()) { hash ^= c; hash *= 1099511628211ull; }
    return std::format("{:016x}", hash);
}
// The campaign mod and add-ons mounted now as "name=version;", the version being the one in the pack's mod.json (0 when it has none).
std::string localPacksText() {
    std::string list;
    for (const auto& id : mc2::mods::split(PlayerFrontEnd::activeModId() + "," + PlayerFrontEnd::activeModDeps())) {
        std::ifstream stream(std::filesystem::path("mods") / id / "mod.json");
        const auto json = nlohmann::json::parse(stream, nullptr, false);
        std::string version = "0";
        if (json.is_object()) if (const auto found = json.find("version"); found != json.end() && found->is_string()) version = found->get<std::string>();
        for (auto& c : version) if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-') c = '_';
        list += id + "=" + version + ";";
    }
    return list;
}
// A proof run on one PC (MC2_MP_CODE_FILE): the internet buttons answer to the proof driver's names Host and Join.
bool internetProofNames() { return !mc2::gate::str<"MC2_MP_CODE_FILE">().empty(); }
bool internetBusy() {
    const auto& page = internetPage;
    return page.match && (page.match->busy() || page.match->phase() == mc2::net::InternetMatch::Phase::Failed ||
                          page.match->phase() == mc2::net::InternetMatch::Phase::Connected);
}
// The player's check file: the user folder of saves and settings, never the rotating folder of a session. A failed write is skipped.
void internetCheckWrite(const mc2::net::InternetMatch& match) {
    static std::uint32_t written = 0;
    if (match.notesRevision() == written) return;
    written = match.notesRevision();
    std::array<char, 1024> userDir{};
    if (!gos_GetUserDataDirectory(userDir)) return;
    mc2::net::writeInternetCheck(mc2::platform::Utf8Path(userDir.data()) / "internet-check.txt", mc2::net::internetBuildText(), match.notes());
}
// Every frame the page is open, after pumpLobby.
void internetStep(bool list) {
    auto& page = internetPage;
    if (!page.match) return;
    const auto& state = mc2::net::lobbyState();
    if (!state.error.empty() && (page.match->busy() || page.match->phase() == mc2::net::InternetMatch::Phase::Connected)) {
        page.match->note("lobby: ended, lobby transport error");
        page.match->cancel();
    }
    const auto phase = page.match->phase();
    const bool listing = phase == mc2::net::InternetMatch::Phase::Idle || phase == mc2::net::InternetMatch::Phase::Listing;
    page.match->setListing(listing && list, mc2::net::protocolVersion, internetNow());
    page.match->step(internetNow());
    internetCheckWrite(*page.match);
}
// The page is closed or a match started: nothing keeps running.
void internetClose() {
    addressesRead = false;
    auto& page = internetPage;
    page.codeError.clear();
    if (!page.match) return;
    page.match->cancel();
    page.handoff.clear();
}
mc2::net::InternetMatch::Setup internetSetup(const std::string& mission, const std::string& title) {
    mc2::net::InternetMatch::Setup setup;
    setup.proto = mc2::net::protocolVersion;
    setup.build = mc2::net::internetBuildText();
    setup.mods = internetModsText();
    setup.name = currentPlayerName();
    setup.mission = mission;
    setup.title = title;
    setup.isPrivate = internetPage.hostMode == 0;
    return setup;
}

// ---- the look ----
// The amber, the field and the hover and pressed browns of the Options pages (code/optionsarea.cpp drawPanel).
const ImVec4 amber(1.f, 0.54f, 0.f, 1.f), amberDim(1.f, 0.54f, 0.f, 0.45f), amberHot(1.f, 0.7f, 0.2f, 1.f), amberSoft(1.f, 0.54f, 0.f, 0.8f);
const ImVec4 field(0.055f, 0.08f, 0.13f, 1.f), hoverBrown(0.3f, 0.17f, 0.f, 1.f), pressBrown(0.5f, 0.28f, 0.f, 1.f);
const ImVec4 red(0.95f, 0.25f, 0.18f, 1.f);

struct Look {
    float s = 1.f;                       // screen height / 1080
    ImFont *body = nullptr, *head = nullptr;
};
Look look;

// The game's click and highlight sounds on the ImGui widgets of this page.
void clickSound() { if (soundSystem) soundSystem->playDigitalSample(LOG_CLICKONBUTTON); }
void hoverSound() {
    static ImGuiID last = 0;
    if (ImGui::IsItemHovered()) {
        if (last != ImGui::GetItemID() && soundSystem) soundSystem->playDigitalSample(LOG_HIGHLIGHTBUTTONS);
        last = ImGui::GetItemID();
    } else if (last == ImGui::GetItemID()) last = 0;
}
// The game's own steel art (gui/PlayerChrome.h) under ImGui's widgets, as on the option pages; ImGui's frames are transparent here.
using mc2::chrome::Box;
constexpr ImU32 inkBlue = IM_COL32(58, 143, 217, 255), inkGrey = IM_COL32(130, 130, 130, 255);
Box itemBox(float w, float h) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    return {p.x, p.y, w > 0.f ? w : w < 0.f ? std::max(1.f, ImGui::GetContentRegionAvail().x + w + 1.f) : ImGui::CalcItemWidth(), h > 0.f ? h : ImGui::GetFrameHeight()};
}
mc2::chrome::State itemState(Box r, bool selected = false) {
    const bool off = ImGui::GetStyle().Alpha < 1.f;   // inside BeginDisabled
    const bool hot = !off && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(ImVec2(r.x, r.y), ImVec2(r.x + r.w, r.y + r.h));
    return {hot, hot && ImGui::IsMouseDown(0), off, selected, false};
}
void focusMarks(Box r) { if (ImGui::GetIO().NavVisible && ImGui::IsItemFocused() && !ImGui::IsItemHovered()) mc2::chrome::corners(r, ImGui::GetWindowDrawList()); }
void editFrame() { const Box r = itemBox(0.f, 0.f); mc2::chrome::edit(r, itemState(r), ImGui::GetWindowDrawList()); }   // call right before the InputText
// Buttons and headings use the menu face (bold); lists and sentences the readable one.
bool mcButton(const char* label, float width = 0.f, bool selected = false, bool large = false) {
    ImGui::PushFont(look.head);
    const Box r = itemBox(width != 0.f ? width : ImGui::CalcTextSize(label, nullptr, true).x + 2.f * ImGui::GetStyle().FramePadding.x, (large ? 52.f : 40.f) * look.s);
    const auto st = itemState(r, selected);
    mc2::chrome::button(r, st, nullptr, 0.f, ImGui::GetWindowDrawList());
    ImGui::PushStyleColor(ImGuiCol_Text, st.off ? inkGrey : st.hot ? IM_COL32_WHITE : selected ? ImGui::ColorConvertFloat4ToU32(amber) : inkBlue);
    const bool pressed = ImGui::Button(label, ImVec2(r.w, r.h));
    ImGui::PopStyleColor();
    focusMarks(r);
    hoverSound();
    ImGui::PopFont();
    if (pressed) clickSound();
    return pressed;
}
// The mission list of the three host forms; -1 = no new choice.
int missionList(const char* id, int current) {
    int chosen = -1;
    ImGui::PushFont(look.body);
    const Box r = itemBox(0.f, 0.f);
    mc2::chrome::dropdown(r, itemState(r), false, ImGui::GetWindowDrawList());
    ImGui::SetNextItemWidth(r.w);
    const bool open = ImGui::BeginCombo(id, stockMissionLabel(current).c_str(), ImGuiComboFlags_NoArrowButton);
    if (open) {
        const ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
        mc2::chrome::panel({p.x, p.y, z.x, z.y}, ImGui::GetWindowDrawList());
        for (int i = 0; i < 24; ++i)
            if (ImGui::Selectable(stockMissionLabel(i).c_str(), current == i)) chosen = i;
        ImGui::EndCombo();
    } else
        focusMarks(r);
    ImGui::PopFont();
    return chosen;
}
void heading(const char* text) {
    ImGui::PushFont(look.head);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(a.x, a.y), ImVec2(a.x + ImGui::GetContentRegionAvail().x, a.y), ImGui::GetColorU32(amberDim), std::max(1.f, look.s));
    ImGui::Dummy(ImVec2(0, 4 * look.s));
}
void wrapped(const std::string& text, const ImVec4& color) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos();
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}
// The player's name: at the top of both tabs, empty on the first visit, and required for every action button.
// The names are limited in characters (up to 4 bytes each), ImGui limits bytes. A quote is refused: options.cfg strings end at one.
constexpr int playerNameChars = 24, gameTitleChars = 48;
constexpr ImGuiInputTextFlags nameFlags = ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_CallbackEdit;
int nameFilter(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) return data->EventChar == '"';
    const auto lead = [&](int i) { return (static_cast<unsigned char>(data->Buf[i]) & 0xC0) != 0x80; };
    int chars = 0;
    for (int i = 0; i < data->BufTextLen; ++i) chars += lead(i);
    for (; chars > *static_cast<const int*>(data->UserData) && data->CursorPos > 0; --chars) {   // drop what was just put in
        int start = data->CursorPos - 1;
        while (start > 0 && !lead(start)) --start;
        data->DeleteChars(start, data->CursorPos - start);
    }
    return 0;
}
char playerNameEdit[playerNameChars * 4 + 1] = "";
bool playerNameLoaded = false, nameFocusPending = true;
bool drawNameField() {
    const float s = look.s;
    if (!playerNameLoaded) {
        const std::string clean = currentPlayerName();
        std::snprintf(playerNameEdit, sizeof(playerNameEdit), "%s", clean.c_str());
        playerNameLoaded = true;
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("YOUR NAME");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(360 * s);
    if (nameFocusPending) {
        if (playerNameEdit[0] == 0) ImGui::SetKeyboardFocusHere();
        nameFocusPending = false;
    }
    editFrame();
    if (ImGui::InputText("##player_name", playerNameEdit, sizeof(playerNameEdit), nameFlags, nameFilter, const_cast<int*>(&playerNameChars))) {
        prefs.setNewName(playerNameEdit);
        (void)prefs.save();
    }
    coopProofItem("NameField");
    const bool haveName = !currentPlayerName().empty();
    if (!haveName) wrapped("Type the name the other player will see.", amberHot);
    wrapped("Game files of the match may be sent to the other player; a joining player's copies are kept only until they leave the match.", amber);
    ImGui::Dummy(ImVec2(0, 2 * s));
    return haveName;
}
char gameTitleEdit[gameTitleChars * 4 + 1] = "";
bool gameTitleLoaded = false;
void drawGameNameField() {
    if (!gameTitleLoaded) {
        const std::string stored = mc2::net::lobbyCleanText(prefs.gameTitle, 48);
        std::snprintf(gameTitleEdit, sizeof(gameTitleEdit), "%s", stored.c_str());
        gameTitleLoaded = true;
    }
    ImGui::TextUnformatted("Game name");
    ImGui::SetNextItemWidth(-1);
    const std::string who = currentPlayerName();
    const std::string hint = (who.empty() ? std::string("Your") : who) + "'s game";
    editFrame();
    if (ImGui::InputTextWithHint("##host_title", hint.c_str(), gameTitleEdit, sizeof(gameTitleEdit), nameFlags, nameFilter, const_cast<int*>(&gameTitleChars))) {
        prefs.setNewGameName(gameTitleEdit);
        (void)prefs.save();
    }
}
// The window frame of the other new pages: black field in steel rails.
void drawFrame() {
    const ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
    mc2::chrome::panel({p.x, p.y, z.x, z.y}, ImGui::GetWindowDrawList());
}
// Virtual adapters (a VM host-only net, a link-local address) are of no use to a friend: left out, unless nothing else is left.
bool virtualAddress(const std::string& address) { return address.starts_with("169.254."); }   // link-local only: a subnet like 192.168.56. can be a real router's

// ---- the parts ----
// The text cut to a width with "..." at the end, so a long name does not run into the next column.
std::string fitted(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    std::string cut = text;
    while (!cut.empty() && ImGui::CalcTextSize((cut + "...").c_str()).x > width) {
        while (cut.size() > 1 && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80) cut.pop_back();   // whole UTF-8 characters
        cut.pop_back();
    }
    return cut + "...";
}
void drawInternetBusy(const mc2::net::LobbyState& state, bool& closeLobbyNow) {
    using Phase = mc2::net::InternetMatch::Phase;
    auto& page = internetPage;
    auto& match = *page.match;
    const auto cancel = [&] { match.cancel(); mc2::net::closeLobby(); page.handoff.clear(); };
    (void)state; (void)closeLobbyNow;
    const float s = look.s;
    ImGui::Dummy(ImVec2(0, 10 * s));
    if (match.phase() == Phase::Failed) {
        heading("COULD NOT CONNECT");
        wrapped(match.error(), red);
    } else if (match.phase() == Phase::Listing) {
        heading("PLAY NOW");
        wrapped(match.status(), amber);
    } else if (!match.code().empty() && match.hosting() && match.phase() == Phase::Waiting) {
        heading("YOUR GAME CODE");
        const ImVec2 sizeBefore = ImGui::GetContentRegionAvail();
        ImGui::PushFont(look.head);
        ImGui::SetWindowFontScale(4.2f);   // this child already inherits the page's scale s
        const float w = ImGui::CalcTextSize(match.code().c_str()).x;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (sizeBefore.x - w) * 0.5f));
        ImGui::PushStyleColor(ImGuiCol_Text, amberHot);
        ImGui::TextUnformatted(match.code().c_str());
        ImGui::PopStyleColor();
        ImGui::SetWindowFontScale(1.f);
        ImGui::PopFont();
        const float copyW = 180 * s;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.f, (sizeBefore.x - copyW) * 0.5f));
        if (mcButton("COPY", copyW)) ImGui::SetClipboardText(match.code().c_str());
        ImGui::Dummy(ImVec2(0, 8 * s));
        wrapped("Tell the other player this code. " + match.status(), amber);
        if (const std::string file = mc2::gate::str<"MC2_MP_CODE_FILE">(); !file.empty() && page.handoff != match.code()) {
            // Test support: two copies on one PC pass the code through a file instead of typing it.
            if (std::FILE* out = std::fopen(file.c_str(), "wb")) { std::fputs(match.code().c_str(), out); std::fclose(out); }
            page.handoff = match.code();
            if (mc2_diag::tagRequested("COOP_UI")) std::fprintf(stderr, "[COOP_UI] Listening 0 0\n");   // the proof driver's cue for the guest
        }
    } else {
        heading(match.notice() == mc2::net::playNowNoGameNotice ? "LOOKING FOR A PLAYER" : match.hosting() ? "HOSTING" : "JOINING");
        wrapped(match.status(), amber);
    }
    if (!match.notice().empty()) { ImGui::Dummy(ImVec2(0, 6 * s)); wrapped(match.notice(), amberHot); }
    ImGui::Dummy(ImVec2(0, 10 * s));
    if (mcButton(match.phase() == Phase::Failed ? "TO THE GAME LIST" : "CANCEL", 240 * s)) cancel();
    coopProofItem("NetCancel");
}

void drawInternetPart(int& selectedMission) {
    auto& page = internetPage;
    auto& match = *page.match;
    using Phase = mc2::net::InternetMatch::Phase;
    const float s = look.s;
    if (static bool printed = false; !printed && mc2_diag::tagRequested("COOP_UI")) {   // proof support: the build and mods a listed game is compared with
        printed = true;
        std::fprintf(stderr, "[COOP_UI] internet build=%s mods=%s\n", mc2::net::internetBuildText().c_str(), internetModsText().c_str());
    }
    const bool haveName = !currentPlayerName().empty();
    ImGui::BeginDisabled(!haveName);
    if (mcButton("PLAY NOW", -1.f, false, true)) {
        joinMode = JoinMode::Internet;
        auto joinSetup = internetSetup({}, {});
        auto hostSetup = internetSetup(stockMissionName(selectedMission), currentGameTitle());
        hostSetup.isPrivate = false;
        mc2::net::closeLobby();   // a stale lobby error must not cancel the list wait
        match.startPlayNow(std::move(joinSetup), std::move(hostSetup), internetNow());
    }
    ImGui::EndDisabled();
    coopProofItem("PlayNow");
    ImGui::Dummy(ImVec2(0, 4 * s));
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float gap = 28 * s, leftW = (avail.x - gap) * 0.58f, rightW = avail.x - gap - leftW;
    const float lineH = ImGui::GetTextLineHeightWithSpacing(), frameH = 40 * s;
    ImGui::BeginChild("##net_left", ImVec2(leftW, avail.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    heading("OPEN GAMES");
    const auto& games = match.games();
    const float below = frameH * 2 + ImGui::GetStyle().ItemSpacing.y * 6 + lineH;   // buttons, code row, one sentence
    const float listH = std::max(120 * s, ImGui::GetContentRegionAvail().y - below);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4 * s, 2 * s));   // the table reaches the box's edges
    const bool gamesOpen = ImGui::BeginChild("##net_games", ImVec2(-1, listH), ImGuiChildFlags_Borders);
    ImGui::PopStyleVar();
    if (gamesOpen) {
        if (!games.empty()) {
            const float versionW = ImGui::CalcTextSize("other rules").x + ImGui::GetStyle().CellPadding.x * 2.f + 10 * s;
            if (ImGui::BeginTable("##net_table", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("GAME", ImGuiTableColumnFlags_WidthStretch, 3.f);
                ImGui::TableSetupColumn("PLAYER", ImGuiTableColumnFlags_WidthStretch, 2.5f);
                ImGui::TableSetupColumn("MISSION", ImGuiTableColumnFlags_WidthStretch, 4.5f);
                ImGui::TableSetupColumn("VERSION", ImGuiTableColumnFlags_WidthFixed, versionW);
                ImGui::TableHeadersRow();
                const auto* selected = match.picked();
                int row = 0;
                for (const auto& game : games) {
                    const auto state = mc2::net::gameState(game, mc2::net::internetBuildText(), internetModsText());
                    const std::string gameName = game.title.empty() ? (game.name.empty() ? std::string("Game") : game.name + "'s game") : game.title;
                    const std::string missionName = missionTitle(game.mission);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ++row;
                    ImGui::PushID(game.id.c_str());
                    if (state == mc2::net::GameState::OtherVersion) ImGui::PushStyleColor(ImGuiCol_Text, red);
                    const auto pos = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##game", selected == &game, ImGuiSelectableFlags_SpanAllColumns)) match.pick(game.id);
                    if (row == 2) coopProofItem("NetRow2");   // proof run: the second row of the list
                    ImGui::GetWindowDrawList()->AddText(pos, ImGui::GetColorU32(ImGuiCol_Text), fitted(gameName, ImGui::GetContentRegionAvail().x).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(fitted(game.name, ImGui::GetContentRegionAvail().x).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(fitted(missionName, ImGui::GetContentRegionAvail().x).c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(mc2::net::gameStateText(state));
                    if (state == mc2::net::GameState::OtherVersion) ImGui::PopStyleColor();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        if (games.empty() && match.listError().empty()) ImGui::TextUnformatted(match.listed() ? "No open games right now." : "Looking for open games ...");
        if (!match.listError().empty()) wrapped(match.listError(), red);
    }
    ImGui::EndChild();
    if (internetProofNames() && !match.picked())   // proof run: no one clicks a row; the first game of this version is taken
        for (const auto& game : games)
            if (mc2::net::gameState(game, mc2::net::internetBuildText(), internetModsText()) == mc2::net::GameState::Same) { match.pick(game.id); break; }
    const auto* picked = match.picked();
    const auto pickedState = picked ? mc2::net::gameState(*picked, mc2::net::internetBuildText(), internetModsText()) : mc2::net::GameState::Same;
    ImGui::BeginDisabled(!haveName || !picked || pickedState != mc2::net::GameState::Same);
    if (mcButton("JOIN", 160 * s)) {
        joinMode = JoinMode::Internet;
        mc2::net::openMeetingLobby(false, "mc2_01", currentPlayerName());
        auto setup = internetSetup({}, {});
        setup.id = picked->id;
        match.startGuest(std::move(setup), internetNow());
    }
    if (!internetProofNames()) coopProofItem("NetJoin");
    else if (picked && pickedState == mc2::net::GameState::Same) coopProofItem("NetJoinList");   // proof run: the row is picked first
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (mcButton("REFRESH", 160 * s)) match.refreshList();
    coopProofItem("NetRefresh");
    if (pickedState == mc2::net::GameState::OtherVersion)
        wrapped("This game plays by other rules than yours (another game version or other start options): the two cannot play together.", red);
    else if (pickedState == mc2::net::GameState::OtherMods)
        wrapped("This game uses other mods than yours.", amberHot);
    else ImGui::Dummy(ImVec2(0, lineH));
    if (page.code[0] == 0)
        if (const std::string file = mc2::gate::str<"MC2_MP_CODE_FILE">(); !file.empty())
            if (std::FILE* in = std::fopen(file.c_str(), "rb")) {   // test support: the host's code from a file
                const auto got = std::fread(page.code, 1, sizeof(page.code) - 1, in);
                page.code[got] = 0;
                std::fclose(in);
            }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("CODE");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(170 * s);
    editFrame();
    const bool entered = ImGui::InputText("##net_code", page.code, sizeof(page.code), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase);
    if (ImGui::IsItemEdited()) page.codeError.clear();
    ImGui::SameLine();
    ImGui::BeginDisabled(!haveName);
    const bool joinByCodeClicked = mcButton("JOIN BY CODE", 0.f);
    ImGui::EndDisabled();
    const bool joinByCode = joinByCodeClicked || (haveName && entered);
    if (joinByCode) {
        const std::string normal = mc2::net::lobbyNormalizeCode(page.code);
        if (normal.empty()) page.codeError = mc2::net::internetErrorText("bad_code", {});
        else {
            page.codeError.clear();
            joinMode = JoinMode::Internet;
            mc2::net::openMeetingLobby(false, "mc2_01", currentPlayerName());
            auto setup = internetSetup({}, {});
            setup.code = normal;
            match.startGuest(std::move(setup), internetNow());
        }
    }
    coopProofItem(internetProofNames() ? "Join" : "NetJoinCode");
    if (!page.codeError.empty()) wrapped(page.codeError, red);
    ImGui::EndChild();
    ImGui::SameLine(0.f, gap);
    ImGui::BeginChild("##net_right", ImVec2(rightW, avail.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    heading("HOST A GAME");
    drawGameNameField();
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::TextUnformatted("Mission");
    ImGui::SetNextItemWidth(-1);
    if (const int i = missionList("##net_mission", selectedMission); i >= 0) selectedMission = i;
    ImGui::Dummy(ImVec2(0, 6 * s));
    if (mcButton("ONLY WITH CODE", -1.f, page.hostMode == 0)) page.hostMode = 0;
    if (mcButton("SHOW IN THE OPEN LIST", -1.f, page.hostMode == 1)) page.hostMode = 1;
    if (internetProofNames()) coopProofItem("HostOpen");
    wrapped(page.hostMode == 0 ? "Only a player who has your code can join." : "Your game will appear in the public list.", amberSoft);
    ImGui::Dummy(ImVec2(0, 6 * s));
    ImGui::BeginDisabled(!haveName);
    if (mcButton("HOST GAME", -1.f, false, true)) {
        const std::string mission = stockMissionName(selectedMission);
        mc2::net::openMeetingLobby(true, mission, currentPlayerName());
        match.startHost(internetSetup(mission, currentGameTitle()), internetNow());
    }
    ImGui::EndDisabled();
    coopProofItem(internetProofNames() ? "Host" : "NetHost");
    ImGui::EndChild();
    (void)Phase::Idle;
}

void drawConsent(bool& homeTab) {
    const float s = look.s;
    ImGui::Dummy(ImVec2(0, 8 * s));
    heading("PLAY OVER THE INTERNET");
    wrapped("The other player can see your internet address.", amberHot);
    ImGui::Dummy(ImVec2(0, 4 * s));
    wrapped("The game contacts a list service and an address helper only after you press CONTINUE.", amber);
    ImGui::Dummy(ImVec2(0, 16 * s));
    if (mcButton("CONTINUE", 200 * s, false, true)) {
        auto& page = internetPage;
        page.consented = true;
        page.service = mc2::net::makeLobbyService(serviceAddress());
        page.match.emplace(*page.service, mc2::net::internetNat());
    }
    coopProofItem("NetContinue");
    (void)homeTab;   // the HOME NETWORK tab above is the way there
}

std::string hostedPort;   // the port the host pressed HOST GAME with, shown with the addresses while the host waits
void drawAddresses(const std::vector<std::string>& addresses, const std::string& port);
void drawHomePart(int& selectedMission, const std::vector<std::string>& addresses) {
    static char endpoint[64] = "127.0.0.1:23460";
    const float s = look.s;
    heading("HOME NETWORK");
    ImGui::TextUnformatted("Two PCs in the same house, or on a VPN. Different game versions can play together when their rules are the same.");
    ImGui::Dummy(ImVec2(0, 8 * s));
    ImGui::TextUnformatted("Address");
    ImGui::SetNextItemWidth(300 * s);
    editFrame();
    ImGui::InputText("##home_address", endpoint, sizeof(endpoint));
    ImGui::SameLine();
    ImGui::TextUnformatted("Type the host's address to join, or the port to host on.");
    // A bare number is a port to host on: "24567" means ":24567".
    const std::string_view typedView(endpoint);
    const std::string typed = !typedView.empty() && std::ranges::all_of(typedView, [](char c) { return c >= '0' && c <= '9'; }) ? ":" + std::string(typedView) : std::string(typedView);
    const std::string port = mc2::net::allInterfacesEndpoint(typed).substr(std::string_view("0.0.0.0").size());   // ":23460"
    ImGui::Dummy(ImVec2(0, 6 * s));
    ImGui::TextUnformatted("Mission");
    ImGui::SetNextItemWidth(420 * s);
    if (const int i = missionList("##home_mission", selectedMission); i >= 0) selectedMission = i;
    ImGui::Dummy(ImVec2(0, 10 * s));
    const bool haveName = !currentPlayerName().empty();
    ImGui::BeginDisabled(!haveName);
    if (mcButton("HOST GAME", 220 * s, false, true)) {
        // The page promises every interface at the typed port; the transport binds exactly the address it is given.
        hostedPort = port;
        mc2::net::openLobby(true, mc2::net::allInterfacesEndpoint(typed), stockMissionName(selectedMission), currentPlayerName());
        if (mc2::net::lobbyState().error.empty() && mc2_diag::tagRequested("COOP_UI")) std::fprintf(stderr, "[COOP_UI] Listening 0 0\n");
    }
    if (!internetProofNames()) coopProofItem("Host");
    ImGui::SameLine();
    if (mcButton("JOIN GAME", 220 * s, false, true)) { joinMode = JoinMode::Address; mc2::net::openLobby(false, endpoint, "mc2_01", currentPlayerName()); }
    if (!internetProofNames()) coopProofItem("Join");
    ImGui::SameLine();
    if (mcButton("FIND GAME", 220 * s, false, true)) { joinMode = JoinMode::Search; mc2::net::openLobby(false, "255.255.255.255" + port, "mc2_01", currentPlayerName()); }
    ImGui::EndDisabled();
    ImGui::Dummy(ImVec2(0, 4 * s));
    ImGui::TextUnformatted("FIND GAME looks on this network only. The host presses HOST GAME first.");
    ImGui::Dummy(ImVec2(0, 14 * s));
    drawAddresses(addresses, port);
}
void drawAddresses(const std::vector<std::string>& addresses, const std::string& port) {
    const float s = look.s;
    std::vector<std::string> shown;
    for (const auto& address : addresses) if (!virtualAddress(address)) shown.push_back(address);
    if (shown.empty()) shown = addresses;
    if (!shown.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, amber);
        ImGui::TextUnformatted("This PC (give one to the other player):");
        ImGui::PopStyleColor();
        for (const auto& address : shown) {
            ImGui::PushID(address.c_str());
            ImGui::AlignTextToFramePadding();
            ImGui::PushStyleColor(ImGuiCol_Text, amber);
            ImGui::TextUnformatted((address + port).c_str());
            ImGui::PopStyleColor();
            ImGui::SameLine();
            if (ImGui::SmallButton("COPY")) { clickSound(); ImGui::SetClipboardText((address + port).c_str()); }
            ImGui::PopID();
        }
    }
}

const char* difficultyName(std::uint32_t level) {
    static const char* const names[] = {"Easy", "Normal", "Hard", "Expert"};
    return level < 4 ? names[level] : "Normal";
}
void drawWaitingRoom(const mc2::net::LobbyState& state) {
    const float s = look.s;
    ImGui::Dummy(ImVec2(0, 10 * s));
    heading("WAITING ROOM");
    const std::string& other = state.hosting ? state.guestName : state.hostName;
    if (state.returning) {
        wrapped("Waiting for " + other + " to close the result.", amberHot);
        return;
    }
    // The mission and the rules of this match, one block, for the host and the guest alike.
    ImGui::TextUnformatted(("Mission: " + missionTitle(state.mission) + " (" + state.mission + ")").c_str());
    if (!state.hosting) {   // the host reads both on the buttons below
        ImGui::TextUnformatted(("Difficulty: " + std::string(difficultyName(state.rules.difficulty))).c_str());
        ImGui::TextUnformatted(std::string(state.rules.unlimitedAmmo ? "Ammunition: unlimited" : "Ammunition: limited").c_str());
    }
    if (!state.packsNote.empty()) wrapped(state.packsNote, amberHot);
    if (state.hosting) {
        const int current = std::stoi(state.mission.substr(4)) - 1;
        ImGui::Dummy(ImVec2(0, 4 * s));
        ImGui::BeginDisabled(state.counting);
        const float cell = 300 * s;   // one grid column: every control of these two rows is this wide and 40 high
        ImGui::BeginDisabled(state.playedMission.empty() || (state.mission == state.playedMission && state.rules == state.playedRules));
        if (mcButton("PLAY AGAIN", cell)) mc2::net::lobbyChange(state.playedMission, state.playedRules);
        coopProofItem("PlayAgain");
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (mcButton("NEXT MISSION", cell)) mc2::net::lobbyChange(stockMissionName((current + 1) % 24), state.rules);
        coopProofItem("NextMission");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(cell);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, std::max(0.f, (40 * s - ImGui::GetFontSize()) * 0.5f)));
        if (const int i = missionList("##room_mission", current); i >= 0) mc2::net::lobbyChange(stockMissionName(i), state.rules);
        ImGui::PopStyleVar();
        auto rules = state.rules;
        std::string difficultyLabel = std::string(difficultyName(rules.difficulty));
        std::ranges::transform(difficultyLabel, difficultyLabel.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        difficultyLabel = "DIFFICULTY: " + difficultyLabel;
        if (mcButton(difficultyLabel.c_str(), cell)) { rules.difficulty = (rules.difficulty + 1) % (mc2::net::maxDifficulty + 1); mc2::net::lobbyChange(state.mission, rules); }
        coopProofItem("Difficulty");
        ImGui::SameLine();
        const std::string ammoLabel = rules.unlimitedAmmo ? "AMMUNITION: UNLIMITED" : "AMMUNITION: LIMITED";
        if (mcButton(ammoLabel.c_str(), cell)) { rules.unlimitedAmmo = rules.unlimitedAmmo ? 0u : 1u; mc2::net::lobbyChange(state.mission, rules); }
        coopProofItem("Ammunition");
        ImGui::EndDisabled();
    } else
        ImGui::TextUnformatted("The host picks the mission and the rules; after a change both players must press READY again.");
    ImGui::Dummy(ImVec2(0, 6 * s));
    const auto row = [&](const std::string& who, bool ready) {
        ImGui::TextUnformatted(fitted(who, 200 * s).c_str());
        ImGui::SameLine(220 * s);
        ImGui::PushStyleColor(ImGuiCol_Text, ready ? amberHot : red);
        ImGui::TextUnformatted(ready ? "READY" : "not ready");
        ImGui::PopStyleColor();
    };
    row(state.hostName, state.hosting ? state.localReady : state.peerReady);
    row(state.guestName, state.hosting ? state.peerReady : state.localReady);
    if (const std::string line = mc2::player_screenshot::connectionLine(mc2::net::lobbyRtt()); !line.empty())
        ImGui::TextUnformatted(line.c_str());
    ImGui::Dummy(ImVec2(0, 12 * s));
    ImGui::BeginDisabled(!state.offered || state.committed());
    if (mcButton(state.localReady ? "NOT READY" : "I AM READY", 240 * s, state.localReady, true)) mc2::net::lobbyReady(!state.localReady);
    if (!state.localReady) coopProofItem("Ready");
    ImGui::EndDisabled();
    if (state.hosting) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!state.canStart());
        if (mcButton("START MISSION", 260 * s, false, true)) mc2::net::lobbyStart();
        if (state.canStart()) coopProofItem("Start");
        ImGui::EndDisabled();
    } else if (!state.counting)
        ImGui::TextUnformatted("The host starts when both players are ready.");
    if (state.counting) {
        const unsigned left = state.secondsLeft(mc2::net::LobbyState::Clock::now());
        ImGui::Dummy(ImVec2(0, 6 * s));
        ImGui::PushFont(look.head);
        ImGui::TextUnformatted(left ? std::format("Starting in {} ...", left).c_str() : "Starting ...");
        ImGui::PopFont();
        ImGui::TextUnformatted("NOT READY or LEAVE stops the start.");
    }
}
}

void mc2::coop_page::shutdown() {
    internetClose();
    if (coopOpen) mc2::net::closeLobby();
    mc2::net::shutdownPortMapping();
}

void mc2::coop_page::draw() {
    if (!ImGui::GetCurrentContext()) return;
    // Adapters and DHCP leases change between visits: read this PC's addresses again each time the lobby opens.
    static std::vector<std::string> addresses;
    static int selected = 0;
    static bool homeTab = false, tabChosen = false;
    if (!coopOpen) {
        tabChosen = false;
        internetClose();
        playerNameLoaded = gameTitleLoaded = false;
        nameFocusPending = true;
        return;
    }
    if (!addressesRead) {
        addresses = mc2::net::lanAddresses();
        addressesRead = true;
        mc2::net::onLobbyStart(&internetClose);
    }
    mc2::net::pumpLobby();
    const auto* viewport = ImGui::GetMainViewport();
    const float s = std::max(0.3f, viewport->WorkSize.y / 1080.0f);
    look.s = s;
    look.body = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency", 24));
    look.head = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency_bold", 24));
    ImFont* const title = static_cast<ImFont*>(GuiRuntime::FindUiFont("agency_bold", 48));
    const bool hasService = !serviceAddress().empty();
    if (!tabChosen) { homeTab = !hasService; tabChosen = true; }
    if (!hasService) homeTab = true;
    const auto& lobby = mc2::net::lobbyState();
    internetStep(!homeTab && (!lobby.rematch || !lobby.error.empty()));

    const float width = std::min(1180 * s, viewport->WorkSize.x * 0.94f), height = std::min(820 * s, viewport->WorkSize.y * 0.94f);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.f, 0.f, 0.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_Text, amber);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, amberDim);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_Border, amberDim);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_Header, hoverBrown);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.45f, 0.25f, 0.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, pressBrown);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.f, 0.f, 0.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, amber);
    ImGui::PushStyleColor(ImGuiCol_Separator, amberDim);
    ImGui::PushStyleColor(ImGuiCol_TableHeaderBg, field);
    ImGui::PushStyleColor(ImGuiCol_TableBorderLight, amberDim);
    ImGui::PushStyleColor(ImGuiCol_TableRowBg, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, ImVec4(1.f, 0.54f, 0.f, 0.06f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, ImVec4(0.f, 0.f, 0.f, 0.3f));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, amberDim);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(36 * s, 30 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14 * s, 7 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(12 * s, 9 * s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, std::max(1.f, s));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarRounding, 0.f);
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 12 * s);
    ImGui::Begin("##coop_page", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PushFont(look.body);
    ImGui::SetWindowFontScale(s);
    drawFrame();
    const auto& state = mc2::net::lobbyState();
    const bool internetRunning = internetBusy();
    const bool idleLobby = !state.opened && !state.offered && !state.preparing && !mc2::net::lobbyConnected();   // while preparing, mission, mode and Host stay out of reach

    // Title row: MULTIPLAYER, the small "experimental" line, the two tabs.
    ImGui::PushFont(title);
    ImGui::TextUnformatted("MULTIPLAYER");
    ImGui::PopFont();
    const ImVec2 titleEnd = ImGui::GetItemRectMax();
    ImGui::SameLine();
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, titleEnd.y - ImGui::GetTextLineHeight() - 6 * s));
    ImGui::PushStyleColor(ImGuiCol_Text, amberSoft);
    ImGui::Text("experimental");
    ImGui::PopStyleColor();
    if (hasService && idleLobby && !internetRunning) {
        const float tabW = 230 * s;
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - 2 * tabW - ImGui::GetStyle().ItemSpacing.x);
        if (mcButton("INTERNET", tabW, !homeTab)) homeTab = false;
        coopProofItem("TabInternet");
        ImGui::SameLine();
        if (mcButton("HOME NETWORK", tabW, homeTab)) homeTab = true;
        coopProofItem("TabHome");
    }
    ImGui::Dummy(ImVec2(0, 2 * s));

    // The body: a region of fixed height, so the footer (errors, BACK) sits at the same place on every part.
    const std::string errorText = state.error.empty() ? std::string() : lobbyErrorText(state);
    float messageH = 0;   // the wrapped messages under the body, so they never run into the button
    for (const auto* text : {&errorText, &state.notice})
        if (!text->empty()) messageH += ImGui::CalcTextSize(text->c_str(), nullptr, false, ImGui::GetContentRegionAvail().x).y + ImGui::GetStyle().ItemSpacing.y;
    const float footerH = std::max(26 * s, messageH) + 44 * s;
    const float bodyH = std::max(100 * s, ImGui::GetContentRegionAvail().y - footerH);
    ImGui::BeginChild("##coop_body", ImVec2(-1, bodyH));   // scrolls when the text is large
    if (idleLobby) {   // before any HOST or JOIN: the hello carries it; read again only when the mounted packs change
        static std::string mounted = "?", packs;
        if (const auto now = PlayerFrontEnd::activeModId() + "," + PlayerFrontEnd::activeModDeps(); now != mounted) { mounted = now; packs = localPacksText(); }
        mc2::net::setLocalPacks(packs);
    }
    if (idleLobby && !internetRunning) {
        if (homeTab || !hasService) {
            drawNameField();
            drawHomePart(selected, addresses);
        } else if (!internetPage.consented && internetProofNames()) {   // a scripted proof run has no one to click CONTINUE
            internetPage.consented = true;
            internetPage.service = mc2::net::makeLobbyService(serviceAddress());
            internetPage.match.emplace(*internetPage.service, mc2::net::internetNat());
        } else if (!internetPage.consented) {
            drawNameField();
            drawConsent(homeTab);
        } else {
            drawNameField();
            drawInternetPart(selected);
        }
    } else if (internetRunning && !state.offered) {
        bool closeNow = false;
        drawInternetBusy(state, closeNow);
    } else if ((state.offered || state.rematch) && state.error.empty()) {
        drawWaitingRoom(state);
    } else if (state.preparing && state.error.empty()) {
        ImGui::Dummy(ImVec2(0, 10 * s));
        heading(state.hosting ? "HOSTING" : "JOINING");
        // A guest's mission name is a placeholder until the host's offer arrives: only the host shows it.
        if (state.hosting) ImGui::Text("Preparing %s for the other player... %u%%", state.mission.c_str(), state.percent);
        else ImGui::Text("Reading the game files... %u%%", state.percent);
    } else if (!state.offered && state.opened && state.error.empty()) {
        ImGui::Dummy(ImVec2(0, 10 * s));
        heading(state.hosting ? "HOSTING" : "JOINING");
        const std::string waiting = state.hosting ? "Waiting for " + state.guestName + "..." : joinMode == JoinMode::Search ? "Looking for a game on this network..." : "Connecting...";
        ImGui::TextUnformatted(waiting.c_str());
        if (state.dataKb) wrapped(std::format("The host's game files of this match: {:.1f} MB; only what the guest lacks is sent.", state.dataKb / 1024.0), amber);
        if (state.hosting) drawAddresses(addresses, hostedPort);
    }
    ImGui::EndChild();

    // Footer: what went wrong, what the other side did, and the way back.
    if (!state.error.empty()) wrapped(errorText.empty() ? lobbyErrorText(state) : errorText, red);
    if (!state.notice.empty()) wrapped(state.notice, amberHot);
    logCoopLobby(state);
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y - 40 * s);
    const bool back = mcButton((state.rematch || state.counting) && state.error.empty() ? "LEAVE  (ESC)" : "BACK  (ESC)", 220 * s);
    coopProofItem("Back");
    // A field or open list takes the Escape that ends its edit; that press is not the page's until it is released.
    static bool escapeOwned = false, fieldOwnsInput = false;
    const bool escapeDown = ImGui::IsKeyDown(ImGuiKey_Escape) || userInput->getKeyDown(KEY_ESCAPE);
    if (!escapeDown) escapeOwned = false;
    else if (fieldOwnsInput) escapeOwned = true;
    fieldOwnsInput = ImGui::IsAnyItemActive() || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    if (back || (escapeDown && !escapeOwned)) coopOpen = false;
    ImGui::PopFont();
    ImGui::End();
    ImGui::PopStyleVar(11);
    ImGui::PopStyleColor(23);
    if (!coopOpen) { mc2::net::closeLobby(); internetClose(); }
}
