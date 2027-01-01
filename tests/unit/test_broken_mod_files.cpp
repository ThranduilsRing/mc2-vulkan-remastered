// Verbatim production slices: dependencies are stubs, decisions stay in the game files.
// For RED, retain this file and its CMake slices while restoring production files to origin/main.
#include "doctest.h"
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
int logs = 0;
namespace mc2::fmt {
inline const char* safe(const char* text) { return text ? text : ""; }
inline int as_i32(int n) { return n; }
template<class... Args> void print_err(const char*, Args&&...) { ++logs; }
template<size_t N> void to_buf(char (&out)[N], const char*, const char* prefix, int n) {
    std::snprintf(out, N, "%s%d", prefix, n);
}
template<size_t N> void to_buf(char (&out)[N], const char*, int n) { std::snprintf(out, N, "Static%d", n); }
template<size_t N> void to_buf(char (&out)[N], const char*, const char* text) { std::snprintf(out, N, "%s", text); }
}
template<class T> struct CheckedPtr {
    T* ptr = nullptr;
    CheckedPtr(std::nullptr_t = nullptr) {}
    CheckedPtr(T* p) : ptr(p) {}
    operator T*() const { return ptr; }
    T* operator->() const { if (!ptr) throw std::runtime_error("null use"); return ptr; }
};
template<class T> struct CheckedArray {
    std::vector<T> entries;
    T& operator[](size_t i) { return entries.at(i); }
};
#define STOP(...) ((void)0)
#define MC2_LOG(...) ((void)0)
#define gosASSERT(...) ((void)0)
#define ZoneScopedN(...) ((void)0)
#define Assert(...) ((void)0)

namespace camera {
struct Object {
    bool exists = true;
    long commander = 1;
    bool getExists() const { return exists; }
    long getCommanderId() const { return commander; }
    int getLOSPosition() const { return 0; }
};
using GameObjectPtr = CheckedPtr<Object>;
struct Manager {
    Object* result = nullptr;
    GameObjectPtr findByPartId(long) { return result; }
} manager;
auto* ObjectManager = &manager;
struct Commander { static Commander* home; long getId() const { return 1; } } commander;
Commander* Commander::home = &commander;
struct Team {
    static Team* home;
    bool visible = false;
    int losCalls = 0;
    bool teamLineOfSight(int, float) { ++losCalls; return visible; }
} team;
Team* Team::home = &team;
#include "broken_mod_camera.inc"
TEST_CASE("broken mod camera rejects null targets and logs once per number") {
    manager.result = nullptr;
    logs = 0;
    GameObjectPtr result;
    for (int i = 0; i < 100; ++i) CHECK_NOTHROW(result = getCamObject(999999, true));
    CHECK(result.ptr == nullptr);
    CHECK(logs == 1);
    for (int i = 0; i < 100; ++i) CHECK_NOTHROW(result = getCamObject(0, true));
    CHECK(result.ptr == nullptr);
    CHECK(logs == 2);
    CHECK_NOTHROW(result = getCamObject(-1, true));
    CHECK(result.ptr == nullptr);
    CHECK(logs == 2);
    Object object;
    manager.result = &object;
    team.losCalls = 0;
    CHECK(getCamObject(1, true).ptr == &object);
    CHECK(team.losCalls == 0);
    object.commander = 2;
    CHECK(getCamObject(1, true).ptr == nullptr);
    team.visible = true;
    CHECK(getCamObject(1, true).ptr == &object);
    object.exists = false;
    CHECK(getCamObject(1, true).ptr == nullptr);
    CHECK(getCamObject(1, false).ptr == &object);
}
}

namespace literal_text {
using DWORD = unsigned long;
struct Renderer { std::string drawn; void drawText(const char* text) { drawn = text; } } renderer;
auto* g_gos_renderer = &renderer;
std::string measured, bounded;
#include "broken_mod_text.inc"
TEST_CASE("broken mod text APIs preserve percent signs literally") {
    // A%%B fails safely on base; %s and %n would invoke undefined varargs reads there.
    DWORD width = 0, height = 0;
    int top = 0, bottom = 0;
    gos_TextDraw("A%%B");
    gos_TextStringLength(&width, &height, "A%%B");
    gos_TextVisualBounds(&width, &top, &bottom, "A%%B");
    CHECK(renderer.drawn == "A%%B");
    CHECK(measured == "A%%B");
    CHECK(bounded == "A%%B");
    const std::string longText(10000, 'x');   // a mod file may hold any length; main cut at 4095
    gos_TextDraw(longText.c_str());
    gos_TextStringLength(&width, &height, longText.c_str());
    gos_TextVisualBounds(&width, &top, &bottom, longText.c_str());
    CHECK(renderer.drawn.size() == 4095);
    CHECK(measured.size() == 4095);
    CHECK(bounded.size() == 4095);
}
}

namespace screens {
enum { MSG_FIRST_MISSION = 100, MAX_MISSIONS_IN_GROUP = 8, MB_MSG_NEXT = 1, MB_MSG_PREV,
       MN_MSG_PLAY = 80, MN_MSG_PAUSE, MN_MSG_STOP, MB_MSG_MAINMENU,
       NEXT = 1, PREVIOUS, MAINMENU, LOG_VIDEOBUTTONS, LOG_DIGITALHIGHLIGHT };
struct aButton {
    bool pressed = true, visible = true, disabled = false;
    void press(bool b) { pressed = b; }
    bool isPressed() const { return pressed; }
    void showGUIWindow(bool b) { visible = b; }
    void disable(bool b) { disabled = b; }
    void setPressFX(int) {} void setHighlightFX(int) {}
};
struct Movie {
    int restarts = 0, stops = 0, pauses = 0;
    void restart() { ++restarts; } void stop() { ++stops; } void pause(int) { ++pauses; }
};
struct Text { std::string value; void setText(const std::string& s) { value = s; } };
struct Operation {
    int textCount = 0;
    CheckedArray<Text> textObjects;
    std::string defsText;
    void setDefsElementText(const std::string&, const std::string& s) { defsText = s; }
};
struct LogisticsData {
    static LogisticsData* instance;
    bool single = false;
    std::string getMissionFriendlyName(const char*) { return "mission"; }
    bool isSingleMission() const { return single; }
    bool isHomeCampaign() const { return false; }
} data;
LogisticsData* LogisticsData::instance = &data;
bool MPlayer = false;
struct FitIniFile { const char* getFilename() const { return "screen.fit"; } } file;
struct MissionSelectionScreen {
    std::array<aButton, 4> storage;
    unsigned mask = 0;
    CheckedPtr<aButton> getButton(unsigned long id) {
        const unsigned slot = id == MB_MSG_PREV ? 3 : static_cast<unsigned>(id - MN_MSG_PLAY);
        return slot < storage.size() && (mask & (1u << slot)) ? &storage[slot] : nullptr;
    }
    Movie movie;
    Movie* bMovie = &movie;
    bool bStop = false, bClicked = false;
    int status = 0, pressedButton = -1, missionCount = 1;
    const char* missionNames[8] = {"mission"};
    Operation operationScreen;
    std::string operationPageKey() const { return "page"; }
    bool setMission(int) { return true; }
    int handleMessage(unsigned long, unsigned long);
    void initMovieControls(FitIniFile* file) {
#include "broken_mod_selection_init.inc"
    void caption() {
#include "broken_mod_caption.inc"
    }
    struct List { void setDisabledFX(int) {} } missionListBox;
    void briefingInit(FitIniFile* file) {
#include "broken_mod_briefing_init.inc"
    }
    void briefingUpdate() {
#include "broken_mod_briefing_update.inc"
    }
};
#include "broken_mod_selection.inc"
TEST_CASE("broken mod selection handles absent Stop and Pause buttons") {
    for (unsigned mask = 0; mask < 8; ++mask) {
        MissionSelectionScreen s;
        s.mask = mask;
        logs = 0;
        s.initMovieControls(&file);
        int missing = 0;
        for (int i = 0; i < 3; ++i) if (!(mask & (1u << i))) ++missing;
        CHECK(logs == missing);
        CHECK_NOTHROW(s.handleMessage(0, MN_MSG_PLAY));
        CHECK(s.movie.restarts == 1);
        if (mask & 2) CHECK_FALSE(s.storage[1].pressed);
        if (mask & 4) CHECK_FALSE(s.storage[2].pressed);
        for (bool pressed : {false, true}) {
            s.storage[1].pressed = pressed;
            s.movie.pauses = 0;
            CHECK_NOTHROW(s.handleMessage(0, MN_MSG_PAUSE));
            CHECK(s.movie.pauses == ((mask & 2) ? 1 : 0));
        }
        CHECK(logs == missing);
    }
}
TEST_CASE("broken mod selection without caption texts still updates defs") {
    MissionSelectionScreen s;
    CHECK_NOTHROW(s.caption());
    s.pressedButton = 0;
    CHECK_NOTHROW(s.caption());
    CHECK(s.operationScreen.defsText == "mission");
    s.operationScreen.textCount = 1;
    s.operationScreen.textObjects.entries.resize(1);
    s.caption();
    CHECK(s.operationScreen.textObjects[0].value == "mission");
}
TEST_CASE("broken mod briefing tolerates each missing video or previous button") {
    for (unsigned mask = 0; mask < 16; ++mask) {
        MissionSelectionScreen s;
        s.mask = mask;
        logs = 0;
        CHECK_NOTHROW(s.briefingInit(&file));
        int missing = 0;
        for (int i = 0; i < 4; ++i) if (!(mask & (1u << i))) ++missing;
        CHECK(logs == missing);
        for (int i = 0; i < 3; ++i) if (mask & (1u << i)) CHECK_FALSE(s.storage[i].visible);
        data.single = true;
        for (int i = 0; i < 100; ++i) CHECK_NOTHROW(s.briefingUpdate());
        if (mask & 8) CHECK(s.storage[3].disabled);
        data.single = false;
        CHECK_NOTHROW(s.briefingUpdate());
        if (mask & 8) CHECK_FALSE(s.storage[3].disabled);
        CHECK(logs == missing);
    }
}
}

namespace pause {
constexpr int NO_ERR = 0;
enum { LOG_SELECT, INVALID_GUI, LOG_MAINMENUBUTTON, LOG_CLICKONBUTTON, IDS_DIALOG_ABORT_PROMPT,
       IDS_DIALOG_NO, IDS_DIALOG_YES, IDS_DIALOG_QUIT_PROMPT };
struct aFont {};
struct ButtonData { unsigned long textureHandle; int textID; char fileName[32]; };
struct FitIniFile;
struct ControlButton {
    enum { ENABLED, PRESSED, DISABLED, AMBIGUOUS, HIDDEN };
    long ID;
    int state;
    ButtonData* data;
    void press(bool on) { state = on ? PRESSED : ENABLED; }
    void disable(bool on) { state = on ? DISABLED : ENABLED; }
    static void initButtons(struct FitIniFile&, long, ControlButton*, ButtonData*, const char*, aFont*);
};
struct FitIniFile {
    bool window = true;
    long buttons = 0, statics = 0;
    int seekBlock(const char* block) {
        return std::strcmp(block, "PauseWindow") == 0 ? (window ? NO_ERR : 1)
            : std::strcmp(block, "PauseButton5") == 0 ? 1 : NO_ERR;
    }
    void readIdLong(const char* key, long& n) { n = std::strcmp(key, "ButtonCount") == 0 ? buttons : statics; }
    const char* getFilename() const { return "pause.fit"; }
};
struct ControlGui {
    static ControlGui* instance;
    bool objectives = false;
    void startObjectives(bool on) { objectives = on; }
} gui;
ControlGui* ControlGui::instance = &gui;
struct LogisticsData {
    static LogisticsData* instance;
    bool single = true;
    bool startedAsSolo() const { return single; }
    const std::string& getCampaignName() const { static const std::string name = "campaign"; return name; }
} data;
LogisticsData* LogisticsData::instance = &data;
struct LogisticsOKDialog {
    static LogisticsOKDialog* instance() { static LogisticsOKDialog d; return &d; }
    bool enterCancels = false;
    void setText(int, int, int) {} void setText(const char*) {} void setText(const char*, const char*, const char*) {} void begin() {}
};
struct MissionInterfaceManager {
    static MissionInterfaceManager* instance() { static MissionInterfaceManager m; return &m; }
    void togglePause() {}
};
struct Sound { void playDigitalSample(int) {} } sound;
auto* soundSystem = &sound;
bool MPlayer = false, saveInMissionSave = false, loadInMissionSave = false, bInvokeOptionsScreenFlag = false;
int S_stricmp(const char* a, const char* b) { return std::strcmp(a, b); }
void _splitpath(const char* s, void*, void*, char* stem, void*) { std::strcpy(stem, s); }
struct PauseWindow {
    enum { OBJECTIVES, SAVE, LOAD, OPTIONS, RESTART, EXIT, RETURN };
    CheckedArray<ControlButton> buttons;
    long buttonCount = 0, staticCount = 0;
    int backgrounds[2]{};
    float currentTime = 0;
    bool objectivesAlreadyOn = false, bPromptToQuit = false, bPromptToAbort = false, bPromptToLoad = false;
    ControlButton* buttonById(int);
    void begin(bool);
    void end();
    void handleClick(int);
    void updateRestrictions() {
#include "broken_mod_pause_restrictions.inc"
    void initCounts(FitIniFile& file) {
#include "broken_mod_pause_counts.inc"
    }
};
#include "broken_mod_pause_methods.inc"
#include "broken_mod_control_init.inc"
TEST_CASE("broken mod pause uses IDs for begin end click and update restrictions") {
    for (const auto& ids : std::vector<std::vector<int>>{{0,1,2,3,4,5,6}, {0,3,4,5,6}, {0,2,3,4,5,6}, {}, {6,5,4,3,2,1}}) {
        PauseWindow p;
        for (int id : ids) p.buttons.entries.push_back({id, ControlButton::ENABLED, nullptr});
        p.buttonCount = static_cast<long>(ids.size());
        for (bool on : {true, false}) CHECK_NOTHROW(p.begin(on));
        CHECK_NOTHROW(p.handleClick(PauseWindow::OBJECTIVES));
        CHECK_NOTHROW(p.handleClick(PauseWindow::RETURN));
        CHECK_NOTHROW(p.end());
        for (bool multiplayer : {false, true}) {
            MPlayer = multiplayer;
            logs = 0;
            for (int i = 0; i < 100; ++i) CHECK_NOTHROW(p.updateRestrictions());
            for (const auto& b : p.buttons.entries) {
                const bool disabled = b.ID == p.SAVE || b.ID == p.LOAD || (multiplayer && b.ID == p.OPTIONS);
                CHECK((b.state == ControlButton::DISABLED) == disabled);
            }
            CHECK(logs == 0);
        }
    }
    MPlayer = false;
}
TEST_CASE("broken mod pause counts default to zero for absent block and negative counts") {
    for (bool present : {false, true}) for (long count : {-1L, 0L}) {
        FitIniFile file;
        file.window = present;
        file.buttons = file.statics = count;
        PauseWindow p;
        p.buttonCount = p.staticCount = 7;
        logs = 0;
        p.initCounts(file);
        CHECK(p.buttonCount == 0);
        CHECK(p.staticCount == 0);
        CHECK(logs == ((!present || count < 0) ? 1 : 0));
    }
}
TEST_CASE("broken mod missing button block initializes poisoned storage as hidden") {
    ControlButton buttons[7];
    ButtonData data[7];
    std::memset(buttons, 0xcd, sizeof(buttons));
    std::memset(data, 0xcd, sizeof(data));
    FitIniFile file;
    logs = 0;
    ControlButton::initButtons(file, 7, buttons, data, "PauseButton", nullptr);
    CHECK(buttons[5].ID == -1);
    CHECK(buttons[5].state == ControlButton::HIDDEN);
    CHECK(buttons[5].data == &data[5]);
    CHECK(data[5].textureHandle == 0);
    CHECK(data[5].textID == 0);
    CHECK(data[5].fileName[0] == '\0');
    CHECK(logs == 1);
}
namespace mc2 { using czstring = const char*; }
#include "broken_mod_stop_line.inc"
TEST_CASE("broken mod STOP with a value is one complete STOP line, or nothing") {
    char line[1024];
    CHECK(formatStopLine(line, sizeof line, "Campaign %s cannot start", "x.fit"));
    CHECK(std::string(line) == "STOP: Campaign x.fit cannot start\n");
    CHECK(formatStopLine(line, sizeof line, "ends here\n", "ignored"));
    CHECK(std::string(line) == "STOP: ends here\n");
    CHECK(formatStopLine(line, sizeof line, "%s", nullptr));
    CHECK(std::string(line) == "STOP: \n");
    CHECK(!formatStopLine(line, sizeof line, "", "x"));
    CHECK(!formatStopLine(line, sizeof line, nullptr, "x"));
    CHECK(line[0] == '\0');
    const std::string longText(2000, 'a');
    CHECK(formatStopLine(line, sizeof line, "%s", longText.c_str()));
    CHECK(std::strlen(line) == sizeof line - 1);
    CHECK(line[sizeof line - 2] == '\n');
}
}
} // namespace
