// The Multiplayer page: INTERNET (list, join by code, host) and HOME NETWORK (find, host, typed address), the waiting room and the notice.
// The look follows the Options pages (code/optionsarea.cpp drawPanel): amber on black, the UI face of the page ("agency"), square frames, amber
// hover and pressed buttons, the menu's click sounds. Sizes follow the screen height (1080 = 1.0), so every resolution shows the same page.
#include "coop_page.h"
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
#include "match_stop.h"
#include "diagnostic_trace.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <format>
#include <optional>
#include <string>
#include <thread>
#include <vector>

extern CPrefs prefs;

namespace {
bool& coopOpen = mc2::net::lobbyVisible();
bool lobbySearch = false;   // the last join was "Find game on this network"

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
    if (lobbySearch && !s.hosting && s.error == "MP peer disconnected")
        return "No game answered on this network. The host must press HOST GAME first. With a VPN or a second network, type the host's address instead.";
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
std::string currentPlayerName() { return lobbyCleanText(&prefs.playerName[0][0], 24); }
// The game title for the service: the typed name, else the stand-in "<player>'s game".
std::string currentGameTitle() {
    const std::string titled = lobbyCleanText(&prefs.gameTitle[0], 48);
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
// A proof run on one PC (MC2_MP_CODE_FILE): the internet buttons answer to the proof driver's names Host and Join.
bool internetProofNames() { return !mc2::gate::str<"MC2_MP_CODE_FILE">().empty(); }
bool internetBusy() {
    const auto& page = internetPage;
    return page.match && (page.match->busy() || page.match->phase() == mc2::net::InternetMatch::Phase::Failed ||
                          page.match->phase() == mc2::net::InternetMatch::Phase::Connected);
}
// Every frame the page is open, after pumpLobby.
void internetStep(bool list) {
    auto& page = internetPage;
    if (!page.match) return;
    const auto& state = mc2::net::lobbyState();
    if (!state.error.empty() && (page.match->busy() || page.match->phase() == mc2::net::InternetMatch::Phase::Connected)) page.match->cancel();
    const auto phase = page.match->phase();
    const bool listing = phase == mc2::net::InternetMatch::Phase::Idle || phase == mc2::net::InternetMatch::Phase::Listing;
    page.match->setListing(listing && list, mc2::net::protocolVersion, internetNow());
    page.match->step(internetNow());
}
// The page is closed or a match started: nothing keeps running.
void internetClose() {
    addressesRead = false;
    auto& page = internetPage;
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
const ImVec4 amber(1.f, 0.54f, 0.f, 1.f), amberDim(1.f, 0.54f, 0.f, 0.45f), amberHot(1.f, 0.7f, 0.2f, 1.f);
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
// Buttons and headings use the menu face (bold); lists and sentences the readable one.
bool mcButton(const char* label, float width = 0.f, bool selected = false, bool large = false) {
    ImGui::PushFont(look.head);
    if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, hoverBrown);
        ImGui::PushStyleColor(ImGuiCol_Border, amber);
    }
    const float h = (large ? 52.f : 40.f) * look.s;
    const bool pressed = ImGui::Button(label, ImVec2(width, h));
    if (selected) ImGui::PopStyleColor(2);
    hoverSound();
    ImGui::PopFont();
    if (pressed) clickSound();
    return pressed;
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
char playerNameEdit[25] = "";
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
    if (ImGui::InputText("##player_name", playerNameEdit, sizeof(playerNameEdit))) {
        prefs.setNewName(playerNameEdit);
        (void)prefs.save();
    }
    const bool haveName = !currentPlayerName().empty();
    if (!haveName) wrapped("Type the name the other player will see.", amberHot);
    ImGui::Dummy(ImVec2(0, 2 * s));
    return haveName;
}
char gameTitleEdit[49] = "";
bool gameTitleLoaded = false;
void drawGameNameField() {
    if (!gameTitleLoaded) {
        const std::string stored = lobbyCleanText(prefs.gameTitle, 48);
        std::snprintf(gameTitleEdit, sizeof(gameTitleEdit), "%s", stored.c_str());
        gameTitleLoaded = true;
    }
    ImGui::TextUnformatted("Game name");
    ImGui::SetNextItemWidth(-1);
    const std::string who = currentPlayerName();
    const std::string hint = (who.empty() ? std::string("Your") : who) + "'s game";
    if (ImGui::InputTextWithHint("##host_title", hint.c_str(), gameTitleEdit, sizeof(gameTitleEdit))) {
        prefs.setNewGameName(gameTitleEdit);
        (void)prefs.save();
    }
}
// The frame of the pages: a thick amber line, a thin inner one and the four heavier corners.
void drawFrame() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
    const float s = look.s;
    const ImU32 hard = ImGui::GetColorU32(amber), soft = ImGui::GetColorU32(amberDim);
    dl->AddRect(p, ImVec2(p.x + z.x, p.y + z.y), hard, 0.f, 0, std::max(2.f, 2.f * s));
    const float in = 8.f * s;
    dl->AddRect(ImVec2(p.x + in, p.y + in), ImVec2(p.x + z.x - in, p.y + z.y - in), soft, 0.f, 0, std::max(1.f, s));
    const float len = 34.f * s, th = std::max(3.f, 5.f * s);
    const float x0 = p.x + in, y0 = p.y + in, x1 = p.x + z.x - in, y1 = p.y + z.y - in;
    dl->AddLine(ImVec2(x0, y0), ImVec2(x0 + len, y0), hard, th); dl->AddLine(ImVec2(x0, y0), ImVec2(x0, y0 + len), hard, th);
    dl->AddLine(ImVec2(x1, y0), ImVec2(x1 - len, y0), hard, th); dl->AddLine(ImVec2(x1, y0), ImVec2(x1, y0 + len), hard, th);
    dl->AddLine(ImVec2(x0, y1), ImVec2(x0 + len, y1), hard, th); dl->AddLine(ImVec2(x0, y1), ImVec2(x0, y1 - len), hard, th);
    dl->AddLine(ImVec2(x1, y1), ImVec2(x1 - len, y1), hard, th); dl->AddLine(ImVec2(x1, y1), ImVec2(x1, y1 - len), hard, th);
}
// Virtual adapters (a VM host-only net, a link-local address) are of no use to a friend: left out, unless nothing else is left.
bool virtualAddress(const std::string& address) { return address.starts_with("169.254."); }   // link-local only: a subnet like 192.168.56. can be a real router's

// ---- the parts ----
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
        heading(match.hosting() ? "HOSTING" : "JOINING");
        wrapped(match.status(), amber);
    }
    if (!match.notice().empty()) { ImGui::Dummy(ImVec2(0, 6 * s)); wrapped(match.notice(), amberHot); }
    ImGui::Dummy(ImVec2(0, 10 * s));
    if (mcButton(match.phase() == Phase::Failed ? "BACK" : "CANCEL", 200 * s)) cancel();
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
    const float below = frameH * 3 + ImGui::GetStyle().ItemSpacing.y * 7 + lineH * 3;   // buttons, code row, two sentences
    const float listH = std::max(120 * s, ImGui::GetContentRegionAvail().y - below);
    if (ImGui::BeginChild("##net_games", ImVec2(-1, listH), ImGuiChildFlags_Borders)) {
        if (!games.empty()) {
            const float versionW = ImGui::CalcTextSize("other version").x + ImGui::GetStyle().CellPadding.x * 2.f + 10 * s;
            if (ImGui::BeginTable("##net_table", 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn("GAME", ImGuiTableColumnFlags_WidthStretch, 4.f);
                ImGui::TableSetupColumn("PLAYER", ImGuiTableColumnFlags_WidthStretch, 3.f);
                ImGui::TableSetupColumn("MISSION", ImGuiTableColumnFlags_WidthStretch, 3.f);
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
                    ImGui::PushID(row++);
                    if (state == mc2::net::GameState::OtherVersion) ImGui::PushStyleColor(ImGuiCol_Text, red);
                    const auto pos = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##game", selected == &game, ImGuiSelectableFlags_SpanAllColumns)) match.pick(game.id);
                    ImGui::GetWindowDrawList()->AddText(pos, ImGui::GetColorU32(ImGuiCol_Text), gameName.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(game.name.c_str());
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(missionName.c_str());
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
    if (pickedState == mc2::net::GameState::OtherVersion)
        wrapped("This game has another version of MechCommander 2 than yours: the two cannot play together.", red);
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
    const bool entered = ImGui::InputText("##net_code", page.code, sizeof(page.code), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase);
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
    ImGui::PushFont(look.body);
    if (ImGui::BeginCombo("##net_mission", stockMissionLabel(selectedMission).c_str())) {
        for (int i = 0; i < 24; ++i)
            if (ImGui::Selectable(stockMissionLabel(i).c_str(), selectedMission == i)) selectedMission = i;
        ImGui::EndCombo();
    }
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, 6 * s));
    if (mcButton("ONLY WITH CODE", -1.f, page.hostMode == 0)) page.hostMode = 0;
    if (mcButton("SHOW IN THE OPEN LIST", -1.f, page.hostMode == 1)) page.hostMode = 1;
    if (internetProofNames()) coopProofItem("HostOpen");
    wrapped(page.hostMode == 0 ? "Only a player who has your code can join." : "Every player with this version can see and join your game.", amberDim);
    ImGui::Dummy(ImVec2(0, 10 * s));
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
    ImGui::Dummy(ImVec2(0, 40 * s));
    heading("PLAY OVER THE INTERNET");
    wrapped("The other player can see your internet address.", amberHot);
    ImGui::Dummy(ImVec2(0, 4 * s));
    wrapped("The game contacts a list service and a STUN server only after you press CONTINUE.", amber);
    ImGui::Dummy(ImVec2(0, 16 * s));
    if (mcButton("CONTINUE", 200 * s, false, true)) {
        auto& page = internetPage;
        page.consented = true;
        page.service = mc2::net::makeLobbyService(serviceAddress());
        page.match.emplace(*page.service, mc2::net::internetNat());
    }
    ImGui::SameLine();
    if (mcButton("HOME NETWORK", 220 * s, false, true)) homeTab = true;
}

std::string hostedPort;   // the port the host pressed HOST GAME with, shown with the addresses while the host waits
void drawAddresses(const std::vector<std::string>& addresses, const std::string& port);
void drawHomePart(int& selectedMission, const std::vector<std::string>& addresses) {
    static char endpoint[64] = "127.0.0.1:23460";
    const float s = look.s;
    heading("HOME NETWORK");
    ImGui::TextUnformatted("Two PCs in the same house, or on a VPN. Both players need the same version of the game.");
    ImGui::Dummy(ImVec2(0, 8 * s));
    ImGui::TextUnformatted("Address");
    ImGui::SetNextItemWidth(300 * s);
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
    ImGui::PushFont(look.body);
    if (ImGui::BeginCombo("##home_mission", stockMissionLabel(selectedMission).c_str())) {
        for (int i = 0; i < 24; ++i)
            if (ImGui::Selectable(stockMissionLabel(i).c_str(), selectedMission == i)) selectedMission = i;
        ImGui::EndCombo();
    }
    ImGui::PopFont();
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
    if (mcButton("JOIN GAME", 220 * s, false, true)) { lobbySearch = false; mc2::net::openLobby(false, endpoint, "mc2_01", currentPlayerName()); }
    if (!internetProofNames()) coopProofItem("Join");
    ImGui::SameLine();
    if (mcButton("FIND GAME", 220 * s, false, true)) { lobbySearch = true; mc2::net::openLobby(false, "255.255.255.255" + port, "mc2_01", currentPlayerName()); }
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

void drawWaitingRoom(const mc2::net::LobbyState& state) {
    const float s = look.s;
    ImGui::Dummy(ImVec2(0, 10 * s));
    heading("WAITING ROOM");
    const std::string mission = "Mission: " + state.mission;
    ImGui::TextUnformatted(mission.c_str());
    ImGui::Dummy(ImVec2(0, 6 * s));
    const auto row = [&](const std::string& who, bool ready) {
        ImGui::TextUnformatted(who.c_str());
        ImGui::SameLine(220 * s);
        ImGui::PushStyleColor(ImGuiCol_Text, ready ? amberHot : red);
        ImGui::TextUnformatted(ready ? "READY" : "not ready");
        ImGui::PopStyleColor();
    };
    row(state.hostName, state.hosting ? state.localReady : state.peerReady);
    row(state.guestName, state.hosting ? state.peerReady : state.localReady);
    ImGui::Dummy(ImVec2(0, 12 * s));
    if (mcButton(state.localReady ? "NOT READY" : "I AM READY", 240 * s, state.localReady, true)) mc2::net::lobbyReady(!state.localReady);
    if (!state.localReady) coopProofItem("Ready");
    if (state.hosting) {
        ImGui::SameLine();
        ImGui::BeginDisabled(!state.canStart());
        if (mcButton("START MISSION", 260 * s, false, true)) mc2::net::lobbyStart();
        if (state.canStart()) coopProofItem("Start");
        ImGui::EndDisabled();
    } else {
        ImGui::Dummy(ImVec2(0, 6 * s));
        ImGui::TextUnformatted("The host starts when both players are ready.");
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
    internetStep(!homeTab);

    const float width = std::min(1180 * s, viewport->WorkSize.x * 0.94f), height = std::min(820 * s, viewport->WorkSize.y * 0.94f);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, viewport->WorkPos.y + viewport->WorkSize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(width, height));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.f, 0.f, 0.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.f, 0.f, 0.f, 0.f));
    ImGui::PushStyleColor(ImGuiCol_Text, amber);
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, amberDim);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, field);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0.1f, 0.14f, 0.22f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0.12f, 0.17f, 0.26f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_Border, amberDim);
    ImGui::PushStyleColor(ImGuiCol_Button, field);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hoverBrown);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, pressBrown);
    ImGui::PushStyleColor(ImGuiCol_Header, hoverBrown);
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0.45f, 0.25f, 0.f, 1.f));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, pressBrown);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.03f, 0.04f, 0.07f, 0.98f));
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
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, std::max(1.f, s));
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
    ImGui::PushStyleColor(ImGuiCol_Text, amberDim);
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
    const float footerH = 26 * s * 2 + 44 * s;
    const float bodyH = std::max(100 * s, ImGui::GetContentRegionAvail().y - footerH);
    ImGui::BeginChild("##coop_body", ImVec2(-1, bodyH));   // scrolls when the text is large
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
    } else if (state.offered && state.error.empty()) {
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
        const std::string waiting = state.hosting ? "Waiting for " + state.guestName + "..." : lobbySearch ? "Looking for a game on this network..." : "Connecting...";
        ImGui::TextUnformatted(waiting.c_str());
        if (state.hosting) drawAddresses(addresses, hostedPort);
    }
    ImGui::EndChild();

    // Footer: what went wrong, what the other side did, and the way back.
    if (!state.error.empty()) wrapped(lobbyErrorText(state), red);
    if (!state.notice.empty()) wrapped(state.notice, amberHot);
    logCoopLobby(state);
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y - 40 * s);
    const bool back = mcButton("BACK  (ESC)", 220 * s);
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
