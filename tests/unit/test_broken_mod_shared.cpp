// Keep these tests and CMake slices when restoring production files for RED.
#include <doctest/doctest.h>
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace importer {
struct Diagnostic { std::string format, path, name; };
std::vector<Diagnostic> diagnostics;
int debuggerStops = 0;
namespace mc2::fmt {
void print_err(const char* format, const char* path, const char* name) {
    diagnostics.push_back({format, path, name});
}
}
struct aiString {
    const char* text;
    const char* C_Str() const { return text; }
};
struct aiNode {
    aiString mName;
    unsigned mNumChildren = 0;
    aiNode** mChildren = nullptr;
};
struct aiScene { aiNode* mRootNode; unsigned mNumMeshes = 1; };
#define STOP(...) (++debuggerStops)
#define PAUSE(...) ((void)0)
#include "broken_mod_validate_scene.inc"
#undef PAUSE
#undef STOP

TEST_CASE("broken mod duplicate node logs the file and name once before rejection") {
    for (bool ancestor : {false, true}) {
        aiNode first{{"duplicate%name"}}, second{{"duplicate%name"}};
        aiNode* children[] = {&first, &second};
        aiNode root{{"root"}, 2, children};
        if (ancestor) {
            root.mNumChildren = 1;
            first.mNumChildren = 1;
            first.mChildren = &children[1];
        }
        aiScene scene{&root};
        diagnostics.clear();
        debuggerStops = 0;
        CHECK_FALSE(ValidateScene(&scene, "mods/broken%model.glb"));
        CHECK(debuggerStops == 0);
        CHECK(diagnostics.size() == 1);
        if (diagnostics.size() == 1) {
            CHECK(diagnostics[0].path == "mods/broken%model.glb");
            CHECK(diagnostics[0].name == "duplicate%name");
            CHECK(diagnostics[0].format.find("duplicate node name") != std::string::npos);
            CHECK(std::count(diagnostics[0].format.begin(), diagnostics[0].format.end(), '\n') == 1);
        }
    }
}
TEST_CASE("broken mod validator keeps distinct and empty names valid and quiet") {
    for (const char* name : {"child", ""}) {
        aiNode child{{name}};
        aiNode* children[] = {&child};
        aiNode root{{""}, 1, children};
        aiScene scene{&root};
        diagnostics.clear();
        CHECK(ValidateScene(&scene, "stock.glb"));
        CHECK(diagnostics.empty());
    }
}
} // namespace importer

namespace shared_layout {
constexpr int NO_ERR = 0;
using DWORD = unsigned long;
std::vector<std::string> diagnostics;
int recordLayoutDiagnostic(FILE*, const char* format, ...) {
    char text[2048];
    va_list args;
    va_start(args, format);
    const int length = std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    diagnostics.emplace_back(text);
    return length;
}
struct FitIniFile {
    std::map<std::string, long> counts;
    std::string current;
    bool legacyTextCount = false;
    int seekBlock(const char* name) {
        current = name;
        return counts.count(current) ? NO_ERR : 1;
    }
    int readIdLong(const char* key, long& value) {
        if (legacyTextCount && std::strcmp(key, "TextEntryCount") == 0) return 1;
        const auto it = counts.find(current);
        if (it == counts.end()) return 1;
        value = it->second;
        return NO_ERR;
    }
    const char* getFilename() const { return "mods/missing-layout.fit"; }
};
struct aObject {
    std::string initializedFrom;
    bool showing = true;
    void init(FitIniFile*, const char* name, DWORD = 0) { initializedFrom = name; }
    void showGUIWindow(bool value) { showing = value; }
};
struct aRect : aObject {};
struct aText : aObject {};
struct aEdit : aObject {};
struct aAnimObject : aObject {};
struct aButton : aObject {
    int id = 0; // The real default constructor zeroes aButtonData, including ID.
    int getID() const { return id; }
    void setID(int value) { id = value; }
};
struct aAnimButton : aButton {
    void init(FitIniFile&, const char* name) { initializedFrom = name; id = 80; }
};
namespace UiDefs {
bool gameOsUiDefsEnabled() { return false; }
std::string replacementPathForLegacyFit(const char*) { return {}; }
struct GameOSPage { bool load(const char*) { return false; } };
}
struct LogisticsScreen {
    struct LayoutNeeds {
        const char* screen = "mcl_cm_layout.fit";
        long statics = 3, rects = 2, buttons = 3, edits = 2, texts = 2;
        bool staticsAtTail = false;
    } layoutNeeds;
    aObject* statics = nullptr;
    aRect* rects = nullptr;
    aAnimButton* buttons = nullptr;
    aText* textObjects = nullptr;
    aEdit* edits = nullptr;
    aAnimObject* animObjects = nullptr;
    UiDefs::GameOSPage* defsUiPage = nullptr;
    long staticCount = 0, rectCount = 0, buttonCount = 0, textCount = 0, editCount = 0, animObjectsCount = 0;
    std::vector<aAnimButton*> children;
    ~LogisticsScreen() { clear(); }
    void clear() {
        delete[] statics; statics = nullptr;
        delete[] rects; rects = nullptr;
        delete[] buttons; buttons = nullptr;
        delete[] textObjects; textObjects = nullptr;
        delete[] edits; edits = nullptr;
        delete[] animObjects; animObjects = nullptr;
        delete defsUiPage; defsUiPage = nullptr;
        staticCount = rectCount = buttonCount = textCount = editCount = animObjectsCount = 0;
        children.clear();
    }
    void addChild(aAnimButton* child) { children.push_back(child); }
    aButton* getButton(long);
    void init(FitIniFile&, const char*, const char*, const char*, const char*, const char*, const char*, DWORD);
    void load(FitIniFile& file) { init(file, "CMStatic", "CMText", "CMRect", "CMButton", "CMEdit", nullptr, 0); }
};
#define ZoneScopedN(...) ((void)0)
#include "broken_mod_shared_layout.inc"
#include "broken_mod_shared_button.inc"
#undef ZoneScopedN

TEST_CASE("broken mod shared layout pads every missing count block and logs once") {
    const std::array<const char*, 5> blocks{"CMStatics", "CMRects", "CMButtons", "CMTexts", "CMEdits"};
    // Every combination, including all absent; present blocks have stock counts.
    for (unsigned mask = 0; mask < 32; ++mask) {
        INFO(mask);
        FitIniFile file;
        const long counts[] = {3, 2, 3, 2, 2};
        for (size_t i = 0; i < blocks.size(); ++i)
            if (mask & (1u << i)) file.counts[blocks[i]] = counts[i];
        LogisticsScreen screen;
        diagnostics.clear();
        screen.load(file);
        CHECK(screen.staticCount == 3);
        CHECK(screen.rectCount == 2);
        CHECK(screen.buttonCount == 3);
        CHECK(screen.textCount == 2);
        CHECK(screen.editCount == 2);
        CHECK(screen.statics != nullptr);
        CHECK(screen.rects != nullptr);
        CHECK(screen.buttons != nullptr);
        CHECK(screen.textObjects != nullptr);
        CHECK(screen.edits != nullptr);
        CHECK(screen.children.size() == ((mask & 4) ? 3 : 0));
        CHECK(screen.getButton(0) == nullptr);
        CHECK((screen.getButton(80) != nullptr) == bool(mask & 4));
        CHECK(diagnostics.size() == (mask == 31 ? 0 : 1));
        if (!diagnostics.empty()) {
            CHECK(diagnostics[0].find("mcl_cm_layout.fit") != std::string::npos);
            CHECK(std::count(diagnostics[0].begin(), diagnostics[0].end(), '\n') == 1);
        }
        if (!(mask & 4)) for (long i = 0; i < screen.buttonCount; ++i) {
            CHECK(screen.buttons[i].getID() == -1);
            CHECK_FALSE(screen.buttons[i].showing);
            CHECK(screen.buttons[i].initializedFrom.empty());
        }
    }
}

TEST_CASE("broken mod shared padding keeps authored elements and tail alignment") {
    for (bool tail : {false, true}) for (long count : {-1L, 0L, 1L, 4L}) {
        FitIniFile file;
        file.counts = {{"CMStatics", count}, {"CMRects", count}, {"CMButtons", count},
                       {"CMTexts", count}, {"CMEdits", count}};
        file.legacyTextCount = true;
        LogisticsScreen screen;
        screen.layoutNeeds.staticsAtTail = tail;
        diagnostics.clear();
        screen.load(file);
        CHECK(screen.staticCount == std::max(3L, count));
        CHECK(screen.rectCount == std::max(2L, count));
        CHECK(screen.buttonCount == std::max(3L, count));
        CHECK(screen.textCount == std::max(2L, count));
        CHECK(screen.editCount == std::max(2L, count));
        CHECK(screen.children.size() == static_cast<size_t>(std::max(0L, count)));
        CHECK(diagnostics.size() == (count >= 1 && count < 3 ? 1 : 0));   // a block with count 0 is stock-exempt
        for (long i = 0; i < count; ++i) {
            const long shift = tail ? screen.staticCount - count : 0;
            CHECK(screen.statics[shift + i].initializedFrom == "CMStatic" + std::to_string(i));
            CHECK(screen.rects[i].initializedFrom == "CMRect" + std::to_string(i));
            CHECK(screen.buttons[i].initializedFrom == "CMButton" + std::to_string(i));
            CHECK(screen.textObjects[i].initializedFrom == "CMText" + std::to_string(i));
            CHECK(screen.edits[i].initializedFrom == "CMEdit" + std::to_string(i));
        }
        for (long i = std::max(0L, count); i < screen.buttonCount; ++i) {
            CHECK(screen.buttons[i].getID() == -1);
            CHECK_FALSE(screen.buttons[i].showing);
            CHECK(screen.buttons[i].initializedFrom.empty());
        }
        // Reinitialization with missing blocks must replace the old authored data.
        file.counts.clear();
        diagnostics.clear();
        screen.load(file);
        CHECK(screen.staticCount == 3);
        CHECK(screen.children.empty());
        CHECK(screen.getButton(80) == nullptr);
        CHECK(diagnostics.size() == 1);
    }
}

TEST_CASE("broken mod optional layout collections stay absent without requirements") {
    FitIniFile file;
    LogisticsScreen screen;
    diagnostics.clear();
    screen.init(file, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0);
    CHECK(screen.staticCount == 0);
    CHECK(screen.rectCount == 0);
    CHECK(screen.buttonCount == 0);
    CHECK(screen.textCount == 0);
    CHECK(screen.editCount == 0);
    CHECK(diagnostics.empty());
    screen.layoutNeeds = {nullptr, 0, 0, 0, 0, 0, false};
    screen.load(file);
    CHECK(screen.statics == nullptr);
    CHECK(screen.rects == nullptr);
    CHECK(screen.buttons == nullptr);
    CHECK(screen.textObjects == nullptr);
    CHECK(screen.edits == nullptr);
    CHECK(diagnostics.empty());
}
} // namespace shared_layout
} // namespace
