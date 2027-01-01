// State and hooks that game_editor.cpp shares with the editor panels under code/editor_panels/.
#pragma once
#include "math/glm_config.h"
#include "../editor/document/CommandHistory.h"
#include "../editor/document/ObjectCatalog.h"
#include "../editor/document/PlacementPolicy.h"
#include "../3rdparty/glm/glm/vec3.hpp"
#include <array>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class GameObject;

namespace game_editor::detail {
using namespace editor::document;
inline std::unique_ptr<MissionDocument> document;
inline std::unique_ptr<CommandHistory> history;
inline std::unordered_map<std::uint64_t, GameObject*> objects;
inline std::unordered_map<std::uint64_t, std::int64_t> sceneTeams;
inline EntityId selected;
inline Transform draft;
inline std::uint64_t revision = ~std::uint64_t{};
inline bool inspector = true, focusInspector = false, grid = false, passability = false, rotate = false;
inline bool objectivesOpen = false;
inline bool missionSettingsOpen = false;
inline bool lightingOpen = false, lightingReload = false, todEdited = false;
inline std::array<char, 512 * 1024 + 1> todDraft{};
inline std::map<std::string, float> sunEdits;
inline bool placementOpen = false, placementArmed = false;
inline std::optional<ObjectCatalog> placementCatalog;
inline std::optional<PlacementPolicy> placementPolicy;
inline const CatalogEntry* placementEntry = nullptr;
inline int placementPlayer = 0;
inline unsigned placementVariant = 0;
inline char placementSearch[80]{};
inline NodeId areaPick;
inline bool reload = false, revertRequested = false, confirmStock = false, stockThenExit = false;
inline bool leaving = false, confirmExit = false, fromMenu = false, defaultedMission = false;
inline bool sceneKeyboard = false;
inline bool snapEyeToGround = false;	// the game camera eases Z up to the terrain over ~40 s; the editor opens already on the ground
inline std::string status;
inline char saveAsName[80]{};
inline bool confirmGrid = false, gridAsked = false, gridThenExit = false, confirmOpen = false;
inline std::string openChoice, openRequested, replaceArmed;
inline std::vector<std::string> openList;
inline bool saveUnverified = false;
inline EntityId waypointPick;

bool hasEdits();
void select(EntityId id);
void focus();
void result(std::expected<void, LoadError> edit);
std::optional<editor::document::Scalar> editValue(std::string_view label, editor::document::Scalar value);
void sync();

// A panel registers itself with a static object in its own file.
// open != nullptr: a window; the Tools window shows one button named `name` that toggles it and `draw` runs while it is open.
// open == nullptr: a section of the Tools window; `draw` runs under CollapsingHeader(name).
// A null hook is skipped; draw == nullptr gives neither button nor section.
struct Panel {
    const char* name;
    bool* open;
    void (*draw)();
    void (*tick)();
    bool (*sceneClick)(const glm::vec3& hit, bool begin);
    void (*sceneLoaded)();
};
void registerPanel(const Panel& panel);
const std::vector<Panel>& panels();
// The first three buttons keep today's order, so they are listed in game_editor.cpp instead of registering from static objects.
extern const Panel objectivesPanel, missionPanel, lightingPanel;

// Sets the shared editor look once per frame (empty until the theme lands).
void editorStyle();
}
