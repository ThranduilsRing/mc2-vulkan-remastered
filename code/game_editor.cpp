// The game owns rendering and input; the portable document owns authored edits.
#include "mechcmd2_internal.h"
#include "game_editor.h"
#include "game_editor_input.h"
#include "Gates/gate_cold.h"
#include "diagnostic_trace.h"
#include "vk_scene_renderer.h"
#include "gameplay_pick.h"
#include "team.h"
#include "mapdata.h"
#include "terrtxm.h"
#include "../GameOS/gameos/gos_terrain_indirect.h"
#include "../GameOS/gameos/gos_terrain_water_stream.h"
#include "../GameOS/gameos/visual_tuning_profile.h"
#include "../mclib/lighting_tod_json.h"
#include "mission_catalog.h"
#include "vfs.h"
#include "fastfile.h"
#include "pak_zip.h"
#include "../editor/document/CommandHistory.h"
#include "../editor/document/FileResolver.h"
#include "../editor/document/ObjectCatalog.h"
#include "../editor/document/PlacementPolicy.h"
#include "imgui.h"
#include "../3rdparty/ImGuizmo/ImGuizmo.h"
#include "GuiRuntime.h"
#include "GraphicsOptionsWindow.h"
#include "UiScript.h"
#include "../3rdparty/glm/glm/gtc/matrix_transform.hpp"
#include "../3rdparty/glm/glm/gtc/type_ptr.hpp"
#include <unordered_map>
#include <unordered_set>
#include <cmath>
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <mdspan>
#include <set>
#include <string_view>
#include <tuple>

extern float zoomMax;

namespace game_editor {
namespace {
using namespace editor::document;
std::unique_ptr<MissionDocument> document;
std::unique_ptr<CommandHistory> history;
std::unordered_map<std::uint64_t, GameObject*> objects;
std::unordered_map<std::uint64_t, std::int64_t> sceneTeams;
EntityId selected;
Transform draft;
std::uint64_t revision = ~std::uint64_t{};
bool inspector = true, focusInspector = false, grid = false, passability = false, rotate = false;
bool objectivesOpen = false;
bool missionSettingsOpen = false;
bool lightingOpen = false, lightingReload = false, todEdited = false;
std::array<char, 512 * 1024 + 1> todDraft{};
std::map<std::string, float> sunEdits;
bool placementOpen = false, placementArmed = false;
std::optional<ObjectCatalog> placementCatalog;
std::optional<PlacementPolicy> placementPolicy;
const CatalogEntry* placementEntry = nullptr;
int placementPlayer = 0;
unsigned placementVariant = 0;
char placementSearch[80]{};
NodeId areaPick;
bool reload = false, revertRequested = false, confirmStock = false, stockThenExit = false;
bool leaving = false, confirmExit = false, fromMenu = false, defaultedMission = false;
ExitConfirmation exitConfirmation;
bool sceneKeyboard = false;
bool snapEyeToGround = false;	// the game camera eases Z up to the terrain over ~40 s; the editor opens already on the ground
std::string status;
mc2::missions::Mission saveMission;
constexpr std::array<std::string_view, 4> missionExtensions{".fit", ".pak", "_ai.fit", "_specials.fit"};
char saveAsName[80]{};
bool confirmGrid = false, gridAsked = false, gridThenExit = false, confirmOpen = false;
std::string openChoice, openRequested, replaceArmed;
std::vector<std::string> openList;

bool saveUnverified = false;
bool hasEdits() { return document && (document->modified() || saveUnverified || todEdited || !sunEdits.empty()); }
// A release install keeps its stock data (the object catalog, text tables) only inside the mounted paks/*.mc2pak archives.
// The portable resolver indexes loose files and FST archives, so without this it finds no catalog and no nav-marker object ids.
// Mods stay with the resolver's own mod layers.
std::shared_ptr<const ExternalFiles> packFiles() {
    auto files = std::make_shared<ExternalFiles>();
    files->read = [](std::string_view key) -> std::optional<std::vector<std::byte>> {
        for (const auto& candidate : mc2::vfs::candidates(key)) {
            if (candidate.provider == mc2::vfs::Provider::Mod) return std::nullopt;
            if (!candidate.pak) continue;
            const auto* member = candidate.pak->find(candidate.member());
            if (!member) continue;
            auto bytes = candidate.pak->read(*member);
            if (!bytes) continue;
            const auto* first = reinterpret_cast<const std::byte*>(bytes->data());
            return std::vector<std::byte>(first, first + bytes->size());
        }
        return std::nullopt;
    };
    files->keys = [](std::string_view prefix) {
        std::vector<std::string> result;
        const auto slash = prefix.rfind('/');
        const auto directory = prefix.substr(0, slash == prefix.npos ? 0 : slash + 1);
        for (const auto& entry : mc2::vfs::enumerate(directory, {}, true))
            if (entry.pak && entry.provider != mc2::vfs::Provider::Mod && entry.key.starts_with(prefix)) result.push_back(entry.key);
        return result;
    };
    return files;
}
std::string missionKey(std::string_view name, std::string_view ext) {
    return mc2::vfs::key(std::string(missionPath) + std::string(name) + std::string(ext));
}
bool nameConflict(const std::string& name, bool createOnly) {
    if (missionNameConflict(name, [](const std::string& file) {
        return file == "mc2_editor_working.pak" || mc2::vfs::lookup(missionKey(file, "")).has_value();
    })) return true;
    if (createOnly)
        for (const auto ext : missionExtensions)
            if (mc2::vfs::lookup(missionKey(name, ext))) return true;
    return false;
}
std::expected<std::string, LoadError> readCompanion(const mc2::vfs::Entry& source) {
    if (source.pak) {
        const auto* member = source.pak->find(source.member());
        if (member && member->size <= fitByteLimit)
            if (auto data = source.pak->read(*member)) return std::string(data->begin(), data->end());
    } else if (source.provider == mc2::vfs::Provider::Fst) {
        long handle = -1;
        if (auto* archive = FastFileFind(source.key.c_str(), handle)) {
            const auto size = archive->sizeFast(handle);
            std::string data;
            const bool valid = size >= 0 && static_cast<std::size_t>(size) <= fitByteLimit;
            if (valid) data.resize(size);
            const bool read = valid && (!size || archive->readFast(handle, data.data(), size) == size);
            archive->closeFast(handle);
            if (read) return data;
        }
    } else return readBrainSidecar(source.physicalPath);
    return std::unexpected(LoadError{source.key, "sidecar_read_failed", 0});
}
bool isWindowsDeviceName(std::string_view name) {
    std::string stem(name.substr(0, name.find('.')));
    for (char& c : stem)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul") return true;
    return stem.size() == 4 && (stem.substr(0, 3) == "com" || stem.substr(0, 3) == "lpt") &&
        stem[3] >= '1' && stem[3] <= '9';
}
std::filesystem::path savePath(const mc2::missions::Mission& target, std::string_view ext) {
    return mc2::missions::overridePath(std::filesystem::current_path(), target, ext);
}
bool save(const mc2::missions::Mission& target, bool createOnly = false) {
    if (nameConflict(target.name, createOnly)) {
        status = "Save failed: name conflicts with another mission.";
        return false;
    }
    for (const auto ext : missionExtensions) {
        const auto source = mc2::vfs::lookup(missionKey(target.name, ext));
        if (source && source->provider == mc2::vfs::Provider::Mod && source->mountName != target.modId) {
            status = "Save failed: a different mod owns " + source->key + ". Use Save As.";
            return false;
        }
    }
    std::optional<std::string> tod;
    if (todEdited) {
        tod = todDraft.data();
        const auto curve = mc2::lighting::parseTodCurve(*tod);
        if (!curve || (*curve && (*curve)->droppedKeys)) {
            status = curve ? "Too many time-of-day keys" : curve.error();
            return false;
        }
    }
    const auto pak = savePath(target, ".pak");
    if (auto saved = document->save(pak, {}, createOnly); !saved) {
        status = "Save failed: " + saved.error().reason;
        return false;
    }
    saveMission = target;
    if (target.modId.empty()) mc2::vfs::invalidate();
    else InitModSearchPaths("./mods/");
    saveUnverified = false;
    for (std::size_t i = 0; i < missionExtensions.size(); ++i) {
        const auto ext = missionExtensions[i];
        const auto winner = mc2::vfs::resolve(missionKey(target.name, ext));
        if (i >= 2 && !document->brainSidecars()[i - 2]) continue;
        const auto path = savePath(target, ext);
        std::error_code ec;
        std::fprintf(stderr, "[MISSION_SAVE v1] path=%s winner=%s\n", path.string().c_str(),
            winner ? winner->mountName.c_str() : "missing");
        if (!winner || winner->pak || !std::filesystem::equivalent(winner->physicalPath, path, ec)) {
            status = "Files written, but the game cannot reopen " + path.string();
            saveUnverified = true;
        }
    }
    if (saveUnverified) return false;
    if ((tod || !sunEdits.empty()) && !visualTuning_saveLighting(visualTuning_getActiveMission(), sunEdits, tod)) {
        status = "Mission FIT and PAK saved. Could not write the lighting profile.";
        return false;
    }
    lightingReload |= tod.has_value() || !sunEdits.empty();
    todEdited = false;
    sunEdits.clear();
    status = "Saved to " + pak.string();
    if (document->needsMapRebuild()) status += ". The path grid and small map still show the old ground and placements.";
    return true;
}
// A Save here puts a loose copy over a shipped (pak or FST) mission of the campaign.
bool replacesShippedMission(const mc2::missions::Mission& target) {
    if (!target.modId.empty()) return false;
    for (const auto& source : mc2::vfs::candidates(missionKey(target.name, ".fit")))
        if (source.provider == mc2::vfs::Provider::Pak || source.provider == mc2::vfs::Provider::Fst) return true;
    return false;
}
// The sun and time of day are saved under the active profile (the FIT's ScenarioScript), not the file name: another mission changes too.
bool sharedLight(const mc2::missions::Mission& target) {
    return (todEdited || !sunEdits.empty()) && mc2::vfs::key(visualTuning_getActiveMission()) != target.name;
}
// Save, but a shipped mission asks first (the Replace Campaign Mission popup); true = saved.
bool saveAsked(const mc2::missions::Mission& target, bool thenExit) {
    // Save does not rewrite the path grid yet: a map with moved buildings or changed ground asks first.
    if (document && document->needsMapRebuild() && !std::exchange(gridAsked, false)) {
        confirmGrid = true;
        gridThenExit = thenExit;
        return false;
    }
    if (!replacesShippedMission(target) && !sharedLight(target)) return save(target);
    confirmStock = true;
    stockThenExit = thenExit;
    return false;
}
// The maps the editor can open: a FIT with its PAK in data/missions, from the install or the active mod (another mod's maps are not ours to save).
// Finish or roll back every cut-off save of the player's own maps (data/missions of the install and of the active mod) before they are
// listed or loaded. Returns the maps whose repair is still pending (another program holds the map, or a file would not move): only
// those are refused, every other map opens as usual.
std::vector<PendingMap> recoverMaps() {
    const auto install = std::filesystem::current_path();
    mc2::missions::Mission modMission;
    modMission.name = "x";
    modMission.modId = mc2::gate::str<"MC2_ACTIVE_MOD">();
    std::vector<std::filesystem::path> directories{install / "data" / "missions"};
    if (!modMission.modId.empty()) directories.push_back(mc2::missions::overridePath(install, modMission, ".fit").parent_path());
    std::vector<PendingMap> pending;
    bool touched = false;
    for (const auto& directory : directories) {
        const auto layer = directory == directories.front() ? PendingLayer::Install : PendingLayer::Mod;
        std::set<std::string> stems;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
            const auto file = it->path().filename().string();
            if (const auto at = file.find(".transaction."); at != file.npos && at > 0) stems.insert(file.substr(0, at));
        }
        for (const auto& stem : stems) {
            touched = true;
            if (!MissionDocument::recover(directory / (stem + ".fit"))) {
                std::fprintf(stderr, "[EDITOR_RECOVER v1] %s still pending\n", stem.c_str());
                pending.push_back({mc2::vfs::key(stem), layer});
            }
        }
    }
    if (touched) mc2::vfs::invalidate();
    return pending;
}
MapSource sourceOf(std::string_view name, const char* extension) {
    const auto entry = mc2::vfs::lookup(missionKey(name, extension));
    if (!entry) return MapSource::Missing;
    if (entry->provider == mc2::vfs::Provider::Mod) return entry->mountName == mc2::gate::str<"MC2_ACTIVE_MOD">() ? MapSource::Mod : MapSource::Stock;
    return entry->provider == mc2::vfs::Provider::Loose ? MapSource::Install : MapSource::Stock;
}
// The one question "may this map open": asked by the files the game would open for it, not by its name.
bool mapPending(const std::vector<PendingMap>& pending, std::string_view name) {
    return mapBlocked(pending, mc2::vfs::key(name), sourceOf(name, ".fit"), sourceOf(name, ".pak"));
}
std::vector<std::string> listMaps() {
    recoverMaps();
    std::vector<std::string> names;
    std::set<std::string> fits;
    const auto activeMod = mc2::gate::str<"MC2_ACTIVE_MOD">();
    constexpr std::string_view directory = "data/missions/";
    for (const auto& entry : mc2::vfs::enumerate(directory, ".fit")) {
        if (entry.provider == mc2::vfs::Provider::Mod && entry.mountName != activeMod) continue;
        std::string stem = entry.key.substr(directory.size());
        stem.resize(stem.size() - 4);
        if (stem.empty() || stem.find('/') != stem.npos || stem == "mc2_editor_working") continue;
        fits.insert(stem);
        if (mc2::vfs::lookup(missionKey(stem, ".pak"))) names.push_back(stem);
    }
    // A companion (<map>_ai, <map>_specials) is not a map of its own while its map exists; with no such map it is a map named that way.
    std::erase_if(names, [&](const std::string& n) {
        for (const auto suffix : {std::string_view("_ai"), std::string_view("_specials")})
            if (n.size() > suffix.size() && n.ends_with(suffix) && fits.contains(n.substr(0, n.size() - suffix.size()))) return true;
        return false;
    });
    std::ranges::sort(names);
    names.erase(std::ranges::unique(names).begin(), names.end());
    return names;
}
// A map of the player's own: every copy of its FIT and PAK is a loose file (no pack, no mod), so Save As may replace it after one question.
bool ownLooseMap(const mc2::missions::Mission& target) {
    if (!target.modId.empty()) return false;
    for (const auto* ext : {".fit", ".pak"}) {
        const auto sources = mc2::vfs::candidates(missionKey(target.name, ext));
        if (sources.empty() || !std::ranges::all_of(sources, [](const auto& s) { return s.provider == mc2::vfs::Provider::Loose; })) return false;
    }
    return true;
}
bool canRevert() {
    if (!saveMission.modId.empty()) return false;
    bool loose = false;
    for (const auto* ext : {".fit", ".pak"}) {
        const auto sources = mc2::vfs::candidates(missionKey(saveMission.name, ext));
        if (sources.empty() || sources.front().provider == mc2::vfs::Provider::Mod) return false;
        loose |= sources.front().provider == mc2::vfs::Provider::Loose;
        if (std::none_of(sources.begin(), sources.end(), [](const auto& source) {
            return source.provider == mc2::vfs::Provider::Pak || source.provider == mc2::vfs::Provider::Fst;
        })) return false;
    }
    std::error_code error;
    return loose || std::filesystem::exists(savePath(saveMission, "_ai.fit"), error) ||
        std::filesystem::exists(savePath(saveMission, "_specials.fit"), error);
}
void settleTerrainStroke();
void requestExit() {
    settleTerrainStroke();
    if (game_editor::exitNeedsConfirm(hasEdits())) confirmExit = true;
    else leaving = true;
}
// Tear the editor mission down and return to where the player came from.
void leave() {
    leaving = confirmExit = reload = revertRequested = confirmGrid = gridAsked = confirmOpen = false;
    openRequested.clear(); openChoice.clear(); replaceArmed.clear();
    placementOpen = placementArmed = false;
    lightingOpen = lightingReload = false;
    placementEntry = nullptr;
    placementCatalog.reset(); placementPolicy.reset();
    sceneKeyboard = false;
    exitConfirmation.cancel();
    objects.clear(); sceneTeams.clear(); history.reset(); document.reset();
    selected = {}; status.clear(); revision = ~std::uint64_t{};
    GuiRuntime::SetEditorMode(false);
    mission->editorMode = false;
    if (!fromMenu) { quitGame = true; return; }
    mc2::textures::flushSources(false);
    mc2::VkSceneRenderer::reset();
    mission->destroy();
    justStartMission = false;
    if (defaultedMission) missionName[0] = 0;
    logistics->start(log_SPLASH);
}

void logSelection() {
    if (!ui_script::enabled()) return;
    const auto* entity = document->entity(selected);
    auto* object = objects.contains(selected.value) ? objects.at(selected.value) : nullptr;
    if (!entity) return;
    const bool matches = object &&
        glm::distance(object->getPosition(), glm::vec3(entity->position[0], entity->position[1], entity->position[2])) < .01f &&
        std::abs(std::remainder(object->getRotation() - entity->rotation, 360.0)) < .01;
    std::fprintf(stderr, "Editor document sync: revision=%llu objects=%zu selected=%llu x=%.3f matches=%d yaw=%.3f team=%lld live_team=%ld\n",
        static_cast<unsigned long long>(document->revision()), document->entities().size(),
        static_cast<unsigned long long>(selected.value), entity->position[0], matches, entity->rotation,
        static_cast<long long>(entity->team), object ? object->getTeamId() : -2L);
    if (object && entity->packetRecord)
        std::fprintf(stderr, "Editor building: id=%llu damaged=%d live_damage=%.3f\n",
            static_cast<unsigned long long>(selected.value), entity->damaged, object->getDamage());
    if (object && entity->exportedPart)
        if (const auto lance = document->lance(selected)) {
            const auto expected = ObjectManager->calcPartId(object->getObjectClass(), object->getCommanderId(), (*lance)[0], (*lance)[1]);
            std::fprintf(stderr, "Editor lance: id=%llu group=%d mate=%d live=%ld expected=%ld\n",
                static_cast<unsigned long long>(selected.value), (*lance)[0], (*lance)[1], object->getPartId(), expected);
        }
}

void select(EntityId id) {
    selected = id;
    for (const auto& [key, object] : objects) object->setSelected(key == id.value);
    if (const auto* entity = document->entity(id)) draft = {entity->position, entity->rotation};
    logSelection();
}
void focus() { inspector = true; focusInspector = true; }
EntityId waypointPick;
void result(std::expected<void, LoadError> edit) {
    status = edit ? "Applied" : edit.error().reason;
    if (!edit && ui_script::enabled())
        std::fprintf(stderr, "Editor command rejected: %s\n", status.c_str());
}
void drawPlacement() {
    if (ImGui::Begin("Place Tool", &placementOpen)) {
        if (!placementPolicy || !placementCatalog) {
            ImGui::TextUnformatted("Object catalog or pilot tables unavailable");
        } else {
            ImGui::InputText("Search objects", placementSearch, sizeof placementSearch);
            const auto search = identifier(placementSearch);
            if (ImGui::BeginCombo("Object type", placementEntry ? placementEntry->displayName.c_str() : "Select an object")) {
                for (const auto& entry : placementCatalog->entries()) {
                    if (identifier(entry.displayName).find(search) == std::string::npos &&
                        identifier(entry.stem).find(search) == std::string::npos) continue;
                    ImGui::PushID(&entry);
                    const auto label = entry.displayName + "###" + entry.stem;
                    if (ImGui::Selectable(label.c_str(), placementEntry == &entry)) {
                        placementEntry = &entry;
                        placementVariant = 0;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            ImGui::SliderInt("Player", &placementPlayer, 0, 7);
            if (placementEntry && !placementEntry->variants.empty()) {
                const auto label = std::to_string(placementVariant);
                if (ImGui::BeginCombo("Variant", label.c_str())) {
                    for (const auto& variant : placementEntry->variants)
                        if (ImGui::Selectable(variant.name.c_str(), placementVariant == variant.index))
                            placementVariant = variant.index;
                    ImGui::EndCombo();
                }
            }
            ImGui::BeginDisabled(!placementEntry);
            if (ImGui::Button(placementArmed ? "Cancel placement" : "Place on map")) {
                placementArmed = !placementArmed;
                areaPick = {};
                waypointPick = {};
            }
            ImGui::EndDisabled();
            if (placementArmed) ImGui::TextUnformatted("Click a terrain location");
        }
    }
    ImGui::End();
    if (!placementOpen) placementArmed = false;
}
void placeObject(const glm::vec3& hit) {
    const auto* mapping = document->find("Player" + std::to_string(placementPlayer), "DefaultTeam");
    const auto* team = mapping && mapping->value.size() == 1 ? std::get_if<std::int64_t>(&mapping->value[0]) : nullptr;
    if (!team || *team < 0 || *team >= 8) {
        status = "Selected player has no valid team";
        return;
    }
    const PlacementChoice choice{placementPlayer, static_cast<std::int32_t>(*team), {{hit.x, hit.y, hit.z}, 0}, placementVariant};
    auto placed = placementPolicy->make(*document, *placementEntry, choice)
        .and_then([](const PlacementPlan& plan) { return plan.insert(*history); });
    if (!placed) { result(std::unexpected(placed.error())); return; }
    selected = *placed;
    placementArmed = false;
    reload = true;
    status = "Object placed";
    if (ui_script::enabled())
        std::fprintf(stderr, "Editor placed: stem=%s id=%llu\n", placementEntry->stem.c_str(),
            static_cast<unsigned long long>(selected.value));
}
void drawTeam(const Entity& entity) {
    if (entity.packetRecord && (!placementCatalog ||
        std::ranges::none_of(placementCatalog->entries(), [&](const auto& entry) {
            return entry.id == entity.objectNumber && entry.alignable;
        }))) return;
    const auto preview = entity.team < 0 ? "Neutral" : "Team " + std::to_string(entity.team);
    if (!ImGui::BeginCombo("Alignment", preview.c_str())) return;
    for (long team = entity.packetRecord ? -1L : 0L; team < MAX_TEAMS; ++team) {
        if (team >= 0 && !Team::teams[team]) continue;
        const auto label = team < 0 ? "Neutral" : "Team " + std::to_string(team);
        if (ImGui::Selectable(label.c_str(), team == entity.team) && team != entity.team)
            result(history->setTeam(entity.id, team));
    }
    ImGui::EndCombo();
}
void drawObjectProperties(const Entity& entity) {
    if (!ImGui::CollapsingHeader("Object Properties")) return;
    const auto change = [&](std::string_view key, editor::document::Scalar value) {
        auto edit = history->setObjectProperty(entity.id, key, std::move(value));
        reload |= edit.has_value();
        result(std::move(edit));
    };
    bool damaged = entity.damaged;
    if (ImGui::Checkbox("Damaged", &damaged)) change("Damage", damaged);
    const CatalogEntry* type = nullptr;
    if (placementCatalog) {
        const auto& entries = placementCatalog->entries();
        const auto entry = std::ranges::find_if(entries, [&](const CatalogEntry& candidate) {
            return candidate.id == entity.objectNumber && (!entity.csvFile || entity.csvFile->empty() ||
                identifier(candidate.stem) == identifier(*entity.csvFile));
        });
        if (entry != entries.end()) type = &*entry;
        if (type && type->family != ObjectFamily::marker && ImGui::BeginCombo("Object Type", type->displayName.c_str())) {
            for (const auto& option : entries) {
                if (option.family != type->family || option.runtimeClass != type->runtimeClass || option.alignable != type->alignable) continue;
                const auto label = option.displayName + "###type_" + option.stem;
                if (ImGui::Selectable(label.c_str(), &option == type) && &option != type) {
                    auto edit = history->changeObjectType(entity.id, *type, option);
                    reload |= edit.has_value();
                    result(std::move(edit));
                }
            }
            ImGui::EndCombo();
        }
    }
    if (!entity.section) return;
    const auto number = [&](std::string_view key, std::int64_t fallback) {
        const auto* field = document->find(*entity.section, key);
        const auto* value = field && field->value.size() == 1 ? std::get_if<std::int64_t>(&field->value[0]) : nullptr;
        return value ? *value : fallback;
    };
    bool repair = number("SelfRepairBehavior", 1) != 0;
    ImGui::TextDisabled("Self Repair: %s (legacy field, ignored by game)", repair ? "enabled" : "disabled");
    auto squad = number("SquadNum", 0);
    if (ImGui::InputScalar("Squad", ImGuiDataType_S64, &squad, nullptr, nullptr, nullptr, ImGuiInputTextFlags_EnterReturnsTrue))
        change("SquadNum", squad);
    const auto lance = document->lance(entity.id);
    int group = lance ? (*lance)[0] : -1;
    if (ImGui::InputInt("Lance (-1 unassigned)", &group, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) {
        auto edit = history->assignLance(entity.id, group);
        reload |= edit.has_value();
        result(std::move(edit));
    }
    if (lance) ImGui::Text("Mate %d", (*lance)[1]);
    for (const auto& [key, label, fallback] : {std::tuple{"BaseColor", "Base Color", 0xffffffu},
            {"HighlightColor1", "Highlight 1", 0xc0c0c0u}, {"HighlightColor2", "Highlight 2", 0x808080u}}) {
        auto color = static_cast<std::uint32_t>(number(key, fallback));
        if (ImGui::InputScalar(label, ImGuiDataType_U32, &color, nullptr, nullptr, "%08X",
                ImGuiInputTextFlags_CharsHexadecimal | ImGuiInputTextFlags_EnterReturnsTrue))
            change(key, static_cast<std::int64_t>(color));
    }
    if (type && !type->variants.empty()) {
        const auto variant = number("VariantNumber", 0);
        const auto current = std::ranges::find(type->variants, variant, &CatalogVariant::index);
        const auto preview = current == type->variants.end() ? std::to_string(variant) : current->name;
        if (ImGui::BeginCombo("Variant", preview.c_str())) {
            for (const auto& option : type->variants)
                if (ImGui::Selectable(option.name.c_str(), option.index == variant) && option.index != variant)
                    change("VariantNumber", static_cast<std::int64_t>(option.index));
            ImGui::EndCombo();
        }
    }
    if (placementPolicy && entity.warrior) {
        const auto* field = document->find(*entity.warrior, "Profile");
        const auto* value = field && field->value.size() == 1 ? std::get_if<std::string>(&field->value[0]) : nullptr;
        const auto profile = value ? *value : std::string{};
        if (ImGui::BeginCombo("Warrior Profile", profile.empty() ? "Select a pilot" : profile.c_str())) {
            for (const auto& pilot : placementPolicy->pilots(entity.team == 0))
                if (ImGui::Selectable(pilot.profile.c_str(), pilot.profile == profile) && pilot.profile != profile)
                    change("Profile", pilot.profile);
            ImGui::EndCombo();
        }
    }
}
void drawNavigation(const Entity& entity, std::optional<PatrolPath>& route) {
    const auto marker = document->markerReference(entity.id);
    if (marker && *marker) {
        const auto* field = document->find(**marker, "radius");
        if (field && field->value.size() == 1) {
            const auto* real = std::get_if<double>(&field->value[0]);
            const auto* integer = std::get_if<std::int64_t>(&field->value[0]);
            auto radius = real ? *real : integer ? static_cast<double>(*integer) : 0.0;
            if (ImGui::InputDouble("Marker Radius", &radius, 0, 0, "%.3f", ImGuiInputTextFlags_EnterReturnsTrue)) {
                auto changed = history->setMarkerRadius(entity.id, radius);
                reload |= changed.has_value();
                result(std::move(changed));
            }
        }
    }
    if (!entity.section) return;
    if (!ImGui::CollapsingHeader("Patrol Path")) {
        if (waypointPick == entity.id) waypointPick = {};
        return;
    }
    ImGui::BeginDisabled(route && route->points.size() >= 8);
    if (ImGui::Button(waypointPick == entity.id ? "Cancel Waypoint" : "Place Waypoint")) {
        waypointPick = waypointPick == entity.id ? EntityId{} : entity.id;
        areaPick = {};
        placementArmed = false;
    }
    ImGui::EndDisabled();
    if (waypointPick == entity.id) ImGui::TextUnformatted("Click a terrain location");
    if (!route) return;
    auto path = *route;
    bool changed = ImGui::Checkbox("Loop", &path.loop);
    changed |= ImGui::SliderInt("Stance", &path.stance, 0, 5);
    for (std::size_t i = 0; i < path.points.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const auto& point = path.points[i];
        ImGui::Text("%zu   %.0f, %.0f, %.0f", i + 1, point.position[0], point.position[1], point.position[2]);
        ImGui::SameLine();
        ImGui::BeginDisabled(i == 0);
        const bool move = ImGui::SmallButton("Move Up");
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton("Remove");
        ImGui::PopID();
        if (move) { std::swap(path.points[i], path.points[i - 1]); changed = true; break; }
        if (remove) { path.points.erase(path.points.begin() + i); changed = true; break; }
    }
    if (changed) {
        route = path.points.empty() ? std::nullopt : std::optional{std::move(path)};
        result(history->setPatrolPath(std::span{&entity.id, 1}, route));
    }
}
std::optional<editor::document::Scalar> editValue(std::string_view label, editor::document::Scalar value) {
    constexpr auto enter = ImGuiInputTextFlags_EnterReturnsTrue;
    if (auto* number = std::get_if<std::int64_t>(&value)) {
        if (ImGui::InputScalar(label.data(), ImGuiDataType_S64, number, nullptr, nullptr, nullptr, enter)) return value;
        return {};
    }
    if (auto* real = std::get_if<double>(&value)) {
        if (ImGui::InputDouble(label.data(), real, 0, 0, "%.9g", enter)) return value;
        return {};
    }
    if (auto* flag = std::get_if<bool>(&value)) {
        if (ImGui::Checkbox(label.data(), flag)) return value;
        return {};
    }
    auto& text = std::get<std::string>(value);
    std::array<char, objectiveTextLimit + 1> buffer{};
    if (text.size() >= buffer.size()) {
        ImGui::TextWrapped("%s: %s", label.data(), text.c_str());
        return {};
    }
    std::copy(text.begin(), text.end(), buffer.begin());
    if (!ImGui::InputText(label.data(), buffer.data(), buffer.size(), enter)) return {};
    text = buffer.data();
    return value;
}

void drawMissionSettings() {
    ImGui::SetNextWindowSize(ImVec2(520, 640), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Mission Settings", &missionSettingsOpen)) {
        for (const auto& spec : missionSettingFields()) {
            const auto* field = document->find("MissionSettings", spec.key);
            editor::document::Scalar value = std::int64_t{static_cast<std::int64_t>(spec.minimum)};
            if (spec.prefix == "st") value = std::string{};
            else if (spec.prefix == "b") value = false;
            else if (spec.prefix == "f") value = spec.minimum;
            if (field && field->value.size() == 1) {
                const auto& authored = field->value[0];
                if (authored.index() == value.index()) value = authored;
                else if (const auto* number = std::get_if<std::int64_t>(&authored)) {
                    if (spec.prefix == "f") value = static_cast<double>(*number);
                    else if (spec.prefix == "b") value = *number != 0;
                }
            }
            std::optional<editor::document::Scalar> changed;
            if (spec.key == "Blurb" || spec.key == "Blurb2") {
                auto text = std::get<std::string>(value);
                std::erase(text, '\r');
                std::array<char, objectiveTextLimit + 1> buffer{};
                if (text.size() < buffer.size()) {
                    std::ranges::copy(text, buffer.begin());
                    if (ImGui::InputTextMultiline(spec.label.data(), buffer.data(), buffer.size(), ImVec2(0, 75),
                            ImGuiInputTextFlags_CtrlEnterForNewLine | ImGuiInputTextFlags_EnterReturnsTrue))
                        changed = std::string(buffer.data());
                } else ImGui::TextWrapped("%s", text.c_str());
            } else changed = editValue(spec.label, std::move(value));
            if (changed) {
                auto edit = history->setMissionSetting(spec.key, std::move(*changed));
                reload |= edit.has_value();
                result(std::move(edit));
            }
        }
    }
    ImGui::End();
}

void drawLighting() {
    ImGui::SetNextWindowSize(ImVec2(500, 815), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Lighting and Time of Day", &lightingOpen)) {
        std::string_view section;
        for (const auto& spec : lightingFields()) {
            if (section != spec.section) {
                section = spec.section;
                ImGui::SeparatorText(section == "Cameras" ? "Sun, Ambient and Fog" :
                    section == "TheSky" ? "Sky" : "Water");
            }
            const editor::document::Field* field = nullptr;
            if (!spec.dayKey.empty() && document->find(spec.section, "DayToNightTime"))
                field = document->find(spec.section, spec.dayKey);
            if (!field) field = document->find(spec.section, spec.key);
            double value = spec.key == "SkyNumber" ? mission->theSkyNumber : 0.0;
            if (field && field->value.size() == 1) {
                if (const auto* real = std::get_if<double>(&field->value[0])) value = *real;
                if (const auto* integer = std::get_if<std::int64_t>(&field->value[0]))
                    value = spec.alphaByte ? (*integer >> 24) & 255 : *integer;
            }
            auto sun = visualTuning_sunValue(spec.sunKey);
            if (const auto edit = sunEdits.find(std::string(spec.sunKey)); edit != sunEdits.end()) {
                const auto& [editKey, editValue] = *edit;
                (void)editKey;
                sun = editValue;
            }
            if (sun) value = *sun;
            std::optional<editor::document::Scalar> changed;
            if (spec.key == "FogColor") {
                const auto rgb = static_cast<unsigned>(value);
                float color[] = {((rgb >> 16) & 255) / 255.f, ((rgb >> 8) & 255) / 255.f, (rgb & 255) / 255.f};
                if (ImGui::ColorEdit3(spec.label.data(), color, ImGuiColorEditFlags_Uint8 | ImGuiColorEditFlags_NoInputs)) {
                    const auto byte = [](float channel) { return std::lround(channel * 255.f); };
                    changed = std::int64_t{(byte(color[0]) << 16) | (byte(color[1]) << 8) | byte(color[2])};
                }
            } else {
                changed = editValue(spec.label, spec.prefix == "f" ? editor::document::Scalar{value} :
                    editor::document::Scalar{static_cast<std::int64_t>(value)});
            }
            if (!changed) continue;
            const double number = spec.prefix == "f" ? std::get<double>(*changed) : std::get<std::int64_t>(*changed);
            if (sun) {
                const auto minimum = spec.sunKey == "sunPitch" ? 26.0 : spec.minimum;
                if (std::isfinite(number) && number >= minimum && number <= spec.maximum)
                    sunEdits[std::string(spec.sunKey)] = static_cast<float>(number);
                else status = "Lighting value out of range";
            } else {
                auto edit = history->setLighting(spec.key, number);
                reload |= edit.has_value();
                result(std::move(edit));
            }
        }
        ImGui::SeparatorText("Time of Day");
        ImGui::TextWrapped("Save to apply the curve. Missions using the same scenario script share its lighting profile.");
        if (ImGui::Button("New Curve") && !todDraft[0]) {
            std::strcpy(todDraft.data(), R"({"start":0,"rate":0,"keys":[{"t":0,"sunPitch":30},{"t":1,"sunPitch":60}]})");
            todEdited = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear Curve") && todDraft[0]) { todDraft[0] = '\0'; todEdited = true; }
        todEdited |= ImGui::InputTextMultiline("Curve JSON", todDraft.data(), todDraft.size(), ImVec2(0, 115));
    }
    ImGui::End();
}

void drawConditions(const editor::document::Objective& objective, std::size_t list) {
    const auto schema = conditionSchema();
    static std::array<ConditionSpecies, 2> choices{ConditionSpecies::elapsed, ConditionSpecies::elapsed};
    auto& species = choices[list / 2];
    const auto chosen = std::ranges::find(schema, species, &ConditionSpec::species);
    if (ImGui::BeginCombo("Condition type", chosen->name.data(), ImGuiComboFlags_HeightLargest)) {
        for (const auto& spec : schema)
            if (ImGui::Selectable(spec.name.data(), species == spec.species)) species = spec.species;
        ImGui::EndCombo();
    }
    const auto spec = std::ranges::find(schema, species, &ConditionSpec::species);
    ImGui::BeginDisabled(spec->reference && !document->entity(selected));
    const bool added = ImGui::Button("Add condition");
    ImGui::EndDisabled();
    if (spec->reference) ImGui::TextWrapped("Select the target in the scene or outliner.");
    if (added) {
        result(history->addObjectiveCondition(objective.section, list, species,
            spec->reference ? std::optional{selected} : std::nullopt).transform([](NodeId) {}));
        return;
    }
    for (const auto& entry : objective.entries[list]) {
        const auto current = std::get_if<ConditionSpecies>(&entry.species);
        const auto info = current ? std::ranges::find(schema, *current, &ConditionSpec::species) : schema.end();
        ImGui::PushID(std::to_string(entry.section.value).c_str());
        if (!ImGui::TreeNode("##condition", "%s", info != schema.end() ? info->name.data() : "Legacy condition")) {
            ImGui::PopID();
            continue;
        }
        bool edited = false;
        if (ImGui::Button("Delete condition")) {
            result(history->deleteObjectiveEntry(entry.section));
            edited = true;
        } else {
            ImGui::SameLine();
            ImGui::BeginDisabled(!current || *current == species || !entry.policy.empty() ||
                (spec->reference && !document->entity(selected)));
            const bool changeType = ImGui::Button("Use condition type above");
            ImGui::EndDisabled();
            if (changeType) {
                result(history->changeObjectiveCondition(entry.section, species,
                    spec->reference ? std::optional{selected} : std::nullopt).transform([](NodeId) {}));
                edited = true;
            }
            if (!edited && info != schema.end() && info->reference) {
                if (entry.reference.target)
                    ImGui::Text("Target ID %llu", static_cast<unsigned long long>(entry.reference.target->value));
                else ImGui::TextUnformatted(entry.reference.reason.data());
                ImGui::BeginDisabled(!document->entity(selected));
                const bool retarget = ImGui::Button("Use selected object");
                ImGui::EndDisabled();
                if (retarget) {
                    result(history->resolveObjectiveEntry(entry.section, selected, true));
                    edited = true;
                }
            }
            if (!edited && entry.policy.empty()) {
                const auto fields = objectivePayloadSchema(entry);
                if (std::ranges::any_of(fields, [](const auto& field) { return field.key == "TargetCenterX"; })) {
                    if (ImGui::Button("Pick center on map")) { areaPick = entry.section; placementArmed = false; waypointPick = {}; }
                    if (areaPick == entry.section) ImGui::TextWrapped("Click the terrain to set the center.");
                }
                for (std::size_t i = 0; i < std::min(fields.size(), entry.payload.size()); ++i) {
                    auto value = editValue(fields[i].key, entry.payload[i]);
                    if (!value) continue;
                    result(history->setObjectivePayload(entry.section, fields[i].key, std::move(*value)));
                    edited = true;
                    break;
                }
            }
        }
        ImGui::TreePop();
        ImGui::PopID();
        if (edited) return;
    }
}

void drawObjectives() {
    static NodeId selection;
    static int team = 0;
    const auto previous = selection;
    if (ImGui::SliderInt("Team", &team, 0, 7)) areaPick = {};
    if (ImGui::Button("Add objective")) {
        auto added = history->addObjective(team);
        if (added) selection = *added;
        result(std::move(added).transform([](NodeId) {}));
    }
    const auto label = [](const editor::document::Objective& objective) {
        const auto* title = document->objectiveScalar(objective.section, "Title");
        return std::to_string(objective.exportedIndex + 1) + ". " +
            (title ? std::get<std::string>(title->value) : std::string{});
    };
    const auto* objective = document->objective(selection);
    if (objective && objective->team != static_cast<unsigned>(team)) objective = nullptr;
    if (ImGui::BeginCombo("Objective", objective ? label(*objective).c_str() : "Select objective")) {
        for (const auto& item : document->objectives()) {
            if (item.team != static_cast<unsigned>(team)) continue;
            ImGui::PushID(std::to_string(item.section.value).c_str());
            if (ImGui::Selectable(label(item).c_str(), selection == item.section)) {
                selection = item.section;
                objective = &item;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (selection != previous || !objective) areaPick = {};
    if (!objective) return;
    if (ImGui::Button("Delete objective")) {
        result(history->deleteObjective(selection));
        areaPick = {};
        return;
    }
    const auto* priority = document->objectiveScalar(selection, "Priority");
    bool primary = priority && std::get<std::int64_t>(priority->value) == 1;
    if (ImGui::Checkbox("Primary objective", &primary)) {
        result(history->setObjectiveScalar(selection, "Priority", std::int64_t{primary ? 1 : 2}));
        return;
    }
    for (auto key : {"Title", "Description"}) {
        if (const auto* field = document->objectiveScalar(selection, key)) {
            if (auto value = editValue(key, field->value)) {
                ObjectiveTextDraft text;
                text.literal = std::get<std::string>(std::move(*value));
                result(history->setObjectiveText(selection, key, text));
                return;
            }
        }
    }
    for (const auto list : {std::size_t{0}, std::size_t{2}}) {
        if (!ImGui::CollapsingHeader(list ? "Failure conditions" : "Success conditions")) continue;
        ImGui::PushID(static_cast<int>(list));
        const auto before = document->revision();
        drawConditions(*objective, list);
        ImGui::PopID();
        if (before != document->revision()) return;
    }
}

enum class TerrainBrush { select, raise, lower, flatten, smooth, paint };
TerrainBrush terrainBrush = TerrainBrush::select;
float brushRadius = 180.0f;
float brushStrength = 32.0f;
int brushMaterial = 1;
std::vector<PostcompVertex> terrainBeforeStroke;
std::vector<bool> terrainTouched;
std::uint64_t liveTerrainRevision = 0;

void traceTerrain(std::string_view event) {
    if (!land || !land->mapData ||
        document->terrainSide() != static_cast<std::size_t>(land->realVerticesMapSide)) return;
    const auto* blocks = land->mapData->getBlocks();
    std::uint64_t hash = 14695981039346656037ULL;
    bool matches = true;
    if (ui_script::enabled() || mc2_diag::tagRequested("EDITOR_TERRAIN")) {
        for (const auto& tile : document->terrain()) {
            const auto height = std::bit_cast<std::uint32_t>(blocks->elevation);
            hash = (hash ^ height) * 1099511628211ULL;
            hash = (hash ^ blocks->terrainType) * 1099511628211ULL;
            matches &= height == std::bit_cast<std::uint32_t>(tile.elevation) && blocks->terrainType == tile.material;
            ++blocks;
        }
        std::fprintf(stderr, "[EDITOR_TERRAIN v1] %.*s hash=%016llx document_match=%d\n",
            static_cast<int>(event.size()), event.data(), static_cast<unsigned long long>(hash), matches);
    }
}

void drawTerrainTools() {
    constexpr std::array labels{"Select objects", "Raise", "Lower", "Flatten", "Smooth", "Paint tile"};
    const auto mode = static_cast<int>(terrainBrush);
    if (ImGui::BeginCombo("Brush", labels[mode])) {
        for (int i = 0; i < static_cast<int>(labels.size()); ++i)
            if (ImGui::Selectable(labels[i], i == mode)) terrainBrush = static_cast<TerrainBrush>(i);
        ImGui::EndCombo();
    }
    if (terrainBrush == TerrainBrush::select) return;
    if (terrainBrush != TerrainBrush::flatten)
        ImGui::SliderFloat("Radius", &brushRadius, Terrain::worldUnitsPerVertex, Terrain::worldUnitsPerVertex * 8);
    if (terrainBrush == TerrainBrush::raise || terrainBrush == TerrainBrush::lower)
        ImGui::SliderFloat("Strength", &brushStrength, 1, Terrain::worldUnitsPerVertex);
    if (terrainBrush == TerrainBrush::paint && land->terrainTextures) {
        const auto types = static_cast<int>(land->terrainTextures->getNumTypes());
        if (types > 1) {
            brushMaterial = std::clamp(brushMaterial, 1, types - 1);
            ImGui::SliderInt("Terrain type", &brushMaterial, 1, types - 1);
        }
    }
    ImGui::TextWrapped("Drag over the terrain to apply the brush.");
}

void invalidateTerrainVertex(int row, int col, int side) {
    for (int y = std::max(0, row - 1); y <= std::min(row, side - 2); ++y)
        for (int x = std::max(0, col - 1); x <= std::min(col, side - 2); ++x)
            gos_terrain_indirect::InvalidateRecipeForVertexNum(y * side + x);
}

void paintTerrain(const glm::vec3& hit, bool begin) {
    const auto side = static_cast<int>(document->terrainSide());
    if (side != land->realVerticesMapSide) return;
    auto* blocks = land->mapData->getBlocks();
    const std::mdspan<PostcompVertex, std::dextents<int, 2>> vertices(blocks, side, side);
    const auto step = Terrain::worldUnitsPerVertex;
    const auto x = (hit.x - land->mapTopLeft3d.x) / step;
    const auto y = (land->mapTopLeft3d.y - hit.y) / step;
    const auto centerX = static_cast<int>(std::round(x));
    const auto centerY = static_cast<int>(std::round(y));
    if (begin) {
        terrainBeforeStroke.assign(blocks, blocks + side * side);
        terrainTouched.assign(side * side, false);
    }
    if (terrainBeforeStroke.empty()) return;
    if (terrainBrush == TerrainBrush::flatten) {
        if (centerX < 0 || centerX >= side || centerY < 0 || centerY >= side) return;
        const auto index = centerY * side + centerX;
        if (terrainTouched[index]) return;
        terrainTouched[index] = true;
        float sum = 0;
        int count = 0;
        for (int row = std::max(0, centerY - 1); row <= std::min(centerY + 1, side - 1); ++row)
            for (int col = std::max(0, centerX - 1); col <= std::min(centerX + 1, side - 1); ++col) {
                sum += vertices[row, col].elevation;
                ++count;
            }
        land->setVertexHeight(index, sum / count);
        invalidateTerrainVertex(centerY, centerX, side);
        return;
    }
    const auto range = static_cast<int>(std::ceil(brushRadius / step)) + 1;
    for (int row = std::max(0, centerY - range); row <= std::min(centerY + range, side - 1); ++row) {
        for (int col = std::max(0, centerX - range); col <= std::min(centerX + range, side - 1); ++col) {
            const auto index = row * side + col;
            const auto distance = std::hypot(x - col, y - row) * step;
            if (terrainTouched[index] || distance > brushRadius) continue;
            terrainTouched[index] = true;
            if (terrainBrush == TerrainBrush::paint) {
                if (land->terrainTextures && brushMaterial < land->terrainTextures->getNumTypes())
                    land->setTerrain(row, col, brushMaterial);
                continue;
            }
            const auto t = 1 - distance / brushRadius;
            const auto falloff = t * t * (3 - 2 * t);
            const auto current = blocks[index].elevation;
            auto height = current;
            if (terrainBrush == TerrainBrush::raise || terrainBrush == TerrainBrush::lower) {
                const auto direction = terrainBrush == TerrainBrush::raise ? 1 : -1;
                height = current + direction * brushStrength * falloff;
            } else if (terrainBrush == TerrainBrush::smooth) {
                float sum = 0;
                int count = 0;
                for (const auto& [dx, dy] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}}) {
                    if (row + dy < 0 || row + dy >= side || col + dx < 0 || col + dx >= side) continue;
                    sum += vertices[row + dy, col + dx].elevation;
                    ++count;
                }
                height = current + (sum / count - current) * falloff;
            }
            land->setVertexHeight(index, height);
            invalidateTerrainVertex(row, col, side);
        }
    }
}

void finishTerrainStroke() {
    auto* blocks = land->mapData->getBlocks();
    if (std::ranges::equal(terrainBeforeStroke, std::span(blocks, terrainBeforeStroke.size()),
            [](const auto& before, const auto& after) {
                return before.elevation == after.elevation && before.terrainType == after.terrainType &&
                    before.textureData == after.textureData;
            })) {
        terrainBeforeStroke.clear();
        terrainTouched.clear();
        return;
    }
    land->recalcWater();
    land->mapData->calcLight();
    WaterStream::Reset();
    WaterStream::Build();
    land->refreshTerrainTypeSSBO();
    static_assert(sizeof(PostcompVertex) == terrainTileBytes);
    const auto packet = std::as_bytes(std::span(blocks, terrainBeforeStroke.size()));
    auto edit = history->setTerrain(packet);
    if (!edit) {
        std::ranges::copy(terrainBeforeStroke, blocks);
        reload = true;
    } else traceTerrain("stroke");
    liveTerrainRevision = document->terrainRevision();
    result(std::move(edit));
    terrainBeforeStroke.clear();
    terrainTouched.clear();
}

// A stroke still held down is committed first, so exit and close see the edit; no further stroke starts until a new click.
void settleTerrainStroke() {
    if (land && land->mapData && !terrainBeforeStroke.empty()) finishTerrainStroke();
}

void sync() {
    if (revision == document->revision()) return;
    for (const auto& [id, object] : objects) {
        const auto* entity = document->entity({id});
        object->setExists(entity != nullptr);
        if (!entity) continue;
        if (sceneTeams.at(id) != entity->team) reload = true;
        object->setPosition(glm::vec3(entity->position[0], entity->position[1], entity->position[2]));
        object->setRotation(static_cast<float>(entity->rotation));
        object->setSelected(selected.value == id);
    }
    revision = document->revision();
    if (const auto* entity = document->entity(selected)) draft = {entity->position, entity->rotation};
    logSelection();
}
void bind() {
    areaPick = {};
    waypointPick = {};
    if (ui_script::enabled()) std::fprintf(stderr, "Editor mission time limit: %.3f\n", mission->m_timeLimit);
    liveTerrainRevision = document->terrainRevision();
    terrainBeforeStroke.clear();
    terrainTouched.clear();
    traceTerrain("load");
    if (ui_script::enabled() || mc2_diag::tagRequested("EDITOR_MISSION_CAMERA")) {
        const auto* scale = document->find("Cameras", "NewScale");
        if (scale && !scale->value.empty()) {
            if (const auto* authored = std::get_if<double>(&scale->value.front()))
                std::fprintf(stderr, "[EDITOR_MISSION_CAMERA v1] authored=%.9g runtime=%.9g\n",
                    static_cast<float>(*authored), eye->getScaleFactor());
        }
    }
    objects.clear();
    sceneTeams.clear();
    std::unordered_set<GameObject*> used;
    for (const auto& entity : document->entities()) {
        GameObject* match = nullptr;
        if (entity.exportedPart) {
            match = mission->getPartObject(static_cast<long>(*entity.exportedPart));
            if (match && used.count(match)) match = nullptr;
        } else {
            // Positional matching only for a non-mover of the same object type; two such candidates in reach are ambiguous and stay unbound.
            int inReach = 0;
            for (long handle = 1; handle <= ObjectManager->getMaxObjects(); ++handle) {
                auto* candidate = ObjectManager->get(handle);
                if (!candidate || !candidate->getExists() || used.count(candidate) || candidate->isMover()) continue;
                auto* type = candidate->getObjectType();
                if (!type || static_cast<std::uint32_t>(type->getObjTypeNum()) != entity.objectNumber) continue;
                const auto position = candidate->getPosition();
                if (std::hypot(position.x - entity.position[0], position.y - entity.position[1]) >= 1.0) continue;
                ++inReach; match = candidate;
            }
            if (inReach != 1) match = nullptr;
        }
        if (match) {
            objects.emplace(entity.id.value, match);
            sceneTeams.emplace(entity.id.value, entity.team);
            used.insert(match);
        }
    }
    revision = ~std::uint64_t{};
}
void load() {
    if (mapPending(recoverMaps(), missionName)) {
        status = "An earlier save of this map is still being finished; reopen the editor in a moment.";
        document.reset();
        return;
    }
    mc2::vfs::invalidate();
    saveUnverified = false;
    todEdited = false;
    sunEdits.clear();
    const auto& tod = visualTuning_timeOfDay();
    const std::size_t n = std::min(tod.size(), todDraft.size() - 1);
    std::copy_n(tod.begin(), n, todDraft.begin());
    todDraft[n] = '\0';
    saveMission = {};
    saveMission.name = mc2::vfs::key(missionName);
    const auto fitSource = mc2::vfs::resolve(missionKey(missionName, ".fit"));
    const auto pakSource = mc2::vfs::resolve(missionKey(missionName, ".pak"));
    const auto activeMod = mc2::gate::str<"MC2_ACTIVE_MOD">();
    const auto useMod = [&](const auto& source) {
        if (source && source->provider == mc2::vfs::Provider::Mod && source->mountName == activeMod)
            saveMission.modId = activeMod;
    };
    useMod(fitSource);
    useMod(pakSource);
    // File is the game's mounted VFS: loose files, active mod and FST all share precedence.
    auto bytes = [](std::string_view extension) {
        FullPathFileName path;
        path.init(missionPath, missionName, std::string(extension).c_str());
        File file;
        std::vector<std::byte> data;
        if (file.open(path) == NO_ERR) {
            data.resize(file.fileSize());
            file.read(reinterpret_cast<MemoryPtr>(data.data()), static_cast<long>(data.size()));
        }
        return data;
    };
    auto fit = bytes(".fit"), pak = bytes(".pak");
    placementArmed = false;
    placementEntry = nullptr;
    placementCatalog.reset(); placementPolicy.reset();
    auto resolver = FileResolver::mount({.base = std::filesystem::current_path(), .mods = "mods",
        .activeMod = activeMod, .external = packFiles()});
    if (resolver) {
        placementCatalog = ObjectCatalog::load(*resolver, {});
        if (auto policy = PlacementPolicy::load(*resolver)) placementPolicy = std::move(*policy);
    }
    const auto markers = placementCatalog ? placementCatalog->navMarkerObjects() : std::vector<std::uint32_t>{};
    const bool loosePair = fitSource && pakSource && !fitSource->physicalPath.empty() &&
        !pakSource->physicalPath.empty() && !fitSource->pak && !pakSource->pak;
    auto loaded = loosePair
        ? MissionDocument::read(fitSource->physicalPath, pakSource->physicalPath, {}, markers, false)
        : MissionDocument::decode(fit.empty() ? std::string{} :
            std::string(reinterpret_cast<const char*>(fit.data()), fit.size()), std::move(pak), missionName, {}, markers);
    if (!loaded && !loosePair) {
        std::fprintf(stderr, "Editor VFS document: mission=%s reason=%s\n", missionName, loaded.error().reason.c_str());
        if (resolver) {
            const auto stem = std::string("data/missions/") + missionName;
            auto source = resolver->read(stem + ".fit"), packets = resolver->read(stem + ".pak");
            if (source && packets)
                loaded = MissionDocument::decode(std::string(reinterpret_cast<const char*>(source->bytes.data()), source->bytes.size()),
                    std::move(packets->bytes), missionName, {}, markers);
        }
    }
    BrainSidecars sidecars;
    for (std::size_t i = 0; loaded && i < sidecars.size(); ++i) {
        const auto stem = saveMission.name + std::string(brainSuffixes[i]);
        const auto source = mc2::vfs::resolve(missionKey(stem, ".fit"));
        if (!source || mc2::vfs::resolve(missionKey(stem, ".pak"))) continue;
        if (source->provider == mc2::vfs::Provider::Mod && source->mountName != saveMission.modId) continue;
        auto data = readCompanion(*source);
        if (!data) loaded = std::unexpected(LoadError{source->key, "Cannot read " + source->key, 0});
        else sidecars[i] = std::move(*data);
    }
    if (!loaded) {
        status = loaded.error().reason;
        std::fprintf(stderr, "Editor document failed: %s\n", status.c_str());
        std::fprintf(stderr, "[EDITOR_LOAD v1] mission=%s ok=0 reason=%s catalog=%zu markers=%zu\n", missionName, status.c_str(),
            placementCatalog ? placementCatalog->entries().size() : std::size_t{0}, markers.size());
        return;
    }
    loaded->importBrainSidecars(std::move(sidecars));
    loaded->setMissionPath(savePath(saveMission, ".fit").string());
    document = std::make_unique<MissionDocument>(std::move(*loaded));
    // The editor's only load verdict in mc2.log; run_smoke --editor and run_editor_capture key on it.
    std::fprintf(stderr, "[EDITOR_LOAD v1] mission=%s ok=1 objects=%zu catalog=%zu markers=%zu\n", missionName, document->entities().size(),
        placementCatalog ? placementCatalog->entries().size() : std::size_t{0}, markers.size());
    document->setColorMapStem(saveMission.name);
    history = std::make_unique<CommandHistory>(*document);
    bind();
    for (const auto& entity : document->entities())
        if (entity.packetRecord && objects.count(entity.id.value)) { select(entity.id); break; }
    for (const auto& entity : document->entities()) {
        auto* object = objects.contains(entity.id.value) ? objects.at(entity.id.value) : nullptr;
        const char* name = object ? object->getName() : nullptr;
        if (name && std::strstr(name, "Hangar")) { select(entity.id); break; }
    }
    // turn is also the legacy renderer's initialization epoch (>1). No simulation tick runs.
    turn = std::max(turn, 2L);
    sync();
}

void reloadScene(std::string_view name) {
    const auto position = eye->getPosition();
    const auto rotation = eye->getRotation();
    objects.clear();
    mission->destroy();
    char commanders[MAX_MC_PLAYERS][3] = {{0,0,0},{1,1,1},{2,0,2},{3,3,3},{4,4,4},{5,5,5},{6,6,6},{7,7,7}};
    mission->init(std::string(name).c_str(), MissionLoadType::MISSION_LOAD_SP_QUICKSTART, 0, nullptr, commanders, 2);
    eye->activate(); eye->setPosition(position, false); eye->setRotation(rotation);
    mission->start();
    turn = 2;
}
}

bool startBlocked(const char* mission) {
    if (!GuiRuntime::IsEditorMode()) return false;
    if (!mapPending(recoverMaps(), mission)) return false;
    std::fprintf(stderr, "[EDITOR_ENTER v1] refused: the last save of %s is not finished\n", mission);
    GuiRuntime::SetEditorMode(false);
    return true;
}

void enter(bool menu) {
    recoverMaps();   // repairs what it can; the map that will open is asked once its name is final (startBlocked)
    GuiRuntime::SetEditorMode(true);
    justStartMission = true;
    fromMenu = menu;
    snapEyeToGround = true;
    defaultedMission = !missionName[0];
    if (defaultedMission) std::strcpy(missionName, "mc2_01");
}
bool confirmWindowClose(std::string_view reason) {
    if (!GuiRuntime::IsEditorMode()) return false;
    settleTerrainStroke();
    if (!hasEdits()) return false;
    exitConfirmation.requestClose(reason);
    confirmExit = true;
    return true;
}

std::string_view takeConfirmedWindowClose() { return exitConfirmation.takeClose(); }

void tick() {
    if (!GuiRuntime::IsEditorMode() || !mission || !mission->isActive()) return;
    if (leaving) { leave(); return; }
    if (revertRequested) {
        revertRequested = reload = false;
        const auto name = saveMission.name;
        if (nameConflict(name, false)) { status = "Revert blocked: name conflicts with another mission."; return; }
        if (!canRevert()) { status = "Shipped mission override is unavailable"; return; }
        std::string cleanup;
        if (const auto reverted = MissionDocument::revertOverride(savePath(saveMission, ".fit")); !reverted) {
            if (reverted.error().field == "revert_cleanup") {
                cleanup = reverted.error().reason;
                if (!cleanup.empty() && cleanup[0] == 'C') cleanup[0] = 'c';
            } else {
                status = "Revert failed: " + reverted.error().reason;
                mc2::vfs::invalidate();
                return;
            }
        }
        mc2::vfs::invalidate();
        history.reset(); document.reset(); selected = {};
        reloadScene(name);
        std::strcpy(missionName, name.c_str());
        load();
        if (document) {
            status = cleanup.empty() ? "Reverted to shipped mission" : "Reverted to shipped mission; " + cleanup;
            std::fprintf(stderr, "[MISSION_REVERT v1] name=%s\n", name.c_str());
        }
    }
    if (!openRequested.empty()) {
        const auto name = std::exchange(openRequested, {});
        reload = false;
        if (nameConflict(name, false)) { status = "Open blocked: name conflicts with another mission."; return; }
        if (mapPending(recoverMaps(), name)) { status = "Open blocked: an earlier save of a map is still being finished; try again."; return; }
        history.reset(); document.reset(); selected = {};
        areaPick = {}; waypointPick = {};
        std::snprintf(missionName, sizeof(missionName), "%s", name.c_str());
        reloadScene(name);
        load();
        if (document) status = "Opened " + name;
    }
    mission->editorMode = true;
    turn = std::max(turn, 2L);
    if (!document && status.empty()) load();
    if (snapEyeToGround && document && land) {
        snapEyeToGround = false;
        auto p = eye->getPosition();
        p.z = std::max(land->getTerrainElevation(p), Terrain::waterElevation);
        eye->setPosition(p, false);
        eye->freezeScriptedCameraForCapture();
    }
    if (document && liveTerrainRevision != document->terrainRevision()) reload = true;
    if (lightingReload && document) {
        lightingReload = reload = false;
        reloadScene(saveMission.name);
        bind();
    } else if (reload && document) {
        reload = false;
        if (nameConflict("mc2_editor_working", false)) { status = "Preview name conflicts with another mission."; return; }
        FullPathFileName path;
        path.init(missionPath, "mc2_editor_working", "");
        auto working = *document;
        for (const auto suffix : brainSuffixes) {
            std::error_code ec;
            std::filesystem::remove(std::filesystem::path(static_cast<const char*>(path)).concat(std::string(suffix) + ".fit"), ec);
            if (ec) { status = "Preview failed: cannot remove the old preview file."; return; }
        }
        auto saved = working.save(std::filesystem::path(static_cast<const char*>(path)), {}, false, true);
        if (!saved) { status = saved.error().reason; return; }
        mc2::vfs::invalidate();
        reloadScene("mc2_editor_working");
        bind();
    }
    if (document) sync();
    if (ui_script::enabled()) {
        static float time = scenarioTime;
        static long epoch = turn;
        static unsigned frames = 0;
        if (++frames % 60 == 0)
            std::fprintf(stderr, "Editor pause check: frames=%u paused=%d turn=%ld time=%.3f\n",
                frames, time == scenarioTime && epoch == turn, turn, scenarioTime);
    }
}

void draw() {
    if (!GuiRuntime::IsEditorMode() || !GuiRuntime::FrameActive()) return;
    if (land && !terrainBeforeStroke.empty() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) finishTerrainStroke();
    if (ImGui::Begin("Tools")) {
        ImGui::TextUnformatted("Mission Editor | simulation paused");
        ImGui::Text("Mission: %s%s", document ? saveMission.name.c_str() : missionName, hasEdits() ? " *" : "");
        if (ImGui::Button("Inspector")) focus();
        ImGui::SameLine();
        if (ImGui::Button("Objectives")) objectivesOpen = !objectivesOpen;
        if (ImGui::Button("Mission Settings")) missionSettingsOpen = !missionSettingsOpen;
        if (ImGui::Button("Lighting")) lightingOpen = !lightingOpen;
        if (document && ImGui::Button("Place Tool")) {
            placementOpen = !placementOpen;
            if (placementOpen) GuiRuntime::FocusEditorPanel("Place Tool");
            else placementArmed = false;
        }
        if (history) {
            ImGui::BeginDisabled(!history->canUndo());
            if (ImGui::Button("Undo")) { reload |= history->undo(); sync(); }
            ImGui::EndDisabled(); ImGui::SameLine();
            ImGui::BeginDisabled(!history->canRedo());
            if (ImGui::Button("Redo")) {
                reload |= history->redo();
                sync();
            }
            ImGui::EndDisabled();
        }
        ImGui::BeginDisabled(!document);
        if (ImGui::Button("Use current zoom for mission camera"))
            result(history->setMissionCameraZoom(eye->getScaleFactor(), zoomMax));
        if (ImGui::Button("Save")) saveAsked(saveMission, false);
        ImGui::SameLine();
        if (ImGui::Button("Save As")) {
            saveAsName[0] = 0;
            ImGui::OpenPopup("Save Mission As");
        }
        ImGui::SameLine();
        if (ImGui::Button("Open mission")) {
            openList = listMaps();
            openChoice.clear();
            ImGui::OpenPopup("Open Mission");
        }
        ImGui::BeginDisabled(!document || !canRevert());
        if (ImGui::Button("Revert to shipped")) ImGui::OpenPopup("Revert Mission?");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (ImGui::BeginPopupModal("Save Mission As", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::InputText("Mission file name", saveAsName, sizeof(saveAsName));
            auto target = saveMission;
            target.name = mc2::vfs::key(saveAsName);
            const bool valid = !target.name.empty() && target.name != "mc2_editor_working" &&
                !isWindowsDeviceName(target.name) && target.name.find_first_not_of(
                "abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
            const bool taken = valid && nameConflict(target.name, true);
            const bool replaceable = taken && target.name != saveMission.name && ownLooseMap(target) && !nameConflict(target.name, false);
            if (replaceArmed != target.name) replaceArmed.clear();
            if (document && document->needsMapRebuild())
                ImGui::TextWrapped("Buildings or ground changed: the saved map keeps its old path grid, so units may path through new buildings.");
            ImGui::BeginDisabled(!valid || taken);
            if (ImGui::Button("Save new mission") && save(target, true)) ImGui::CloseCurrentPopup();
            ImGui::EndDisabled();
            if (taken && !replaceable) ImGui::TextUnformatted("This mission name is already in use.");
            if (replaceable) {
                ImGui::TextWrapped("%s is a map of your own. Replacing it keeps its old files as .previous copies.", target.name.c_str());
                if (replaceArmed != target.name) { if (ImGui::Button("Replace this map")) replaceArmed = target.name; }
                else if (ImGui::Button(("Yes, replace " + target.name).c_str()) && save(target)) { replaceArmed.clear(); ImGui::CloseCurrentPopup(); }
            }
            if (sharedLight(target))
                ImGui::TextWrapped("The light is shared with mission %s: that mission changes too. Revert does not undo it.",
                    visualTuning_getActiveMission());
            ImGui::TextWrapped("%s", status.c_str());
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopupModal("Open Mission", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            if (openList.empty()) ImGui::TextUnformatted("No maps found in data/missions.");
            if (ImGui::BeginChild("maps", ImVec2(320, 240), true)) {
                for (const auto& name : openList)
                    if (ImGui::Selectable(name.c_str(), name == openChoice)) openChoice = name;
            }
            ImGui::EndChild();
            if (hasEdits()) ImGui::TextWrapped("You have unsaved edits: opening another map discards them.");
            ImGui::BeginDisabled(openChoice.empty());
            const std::string label = std::string(hasEdits() ? "Discard edits and open " : "Open ") + (openChoice.empty() ? "a map" : openChoice);
            if (ImGui::Button(label.c_str())) { openRequested = openChoice; ImGui::CloseCurrentPopup(); }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopupModal("Revert Mission?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Remove the loose mission files and discard unsaved edits?");
            if (ImGui::Button("Revert")) { revertRequested = true; ImGui::CloseCurrentPopup(); }
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::Checkbox("Grid", &grid);
        ImGui::Checkbox("Passability", &passability);
        if (document && land && ImGui::CollapsingHeader("Terrain editing")) drawTerrainTools();
        ImGui::RadioButton("Move", !rotate); if (ImGui::IsItemClicked()) rotate = false;
        ImGui::RadioButton("Yaw", rotate); if (ImGui::IsItemClicked()) rotate = true;
        ImGui::TextWrapped("Scene: click to select. WASD/arrows or middle drag: pan. Right drag: orbit. Wheel: zoom. Esc: exit.");
        ImGui::TextWrapped("%s", status.c_str());
        if (ImGui::Button("Exit Editor")) requestExit();
    }
    ImGui::End();
    if (confirmGrid) { ImGui::OpenPopup("Path Grid Not Updated"); confirmGrid = false; }
    if (ImGui::BeginPopupModal("Path Grid Not Updated", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("You moved buildings or changed the ground. Saving does not rewrite the path grid yet: in play, units plan paths "
            "through new buildings and around removed ones.");
        ImGui::TextUnformatted("Save anyway?");
        if (ImGui::Button("Save anyway")) {
            gridAsked = true;
            const bool saved = saveAsked(saveMission, gridThenExit);
            if (saved && gridThenExit) leaving = exitConfirmation.accept();
            else if (!saved && gridThenExit && !confirmStock) exitConfirmation.cancel();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) { if (gridThenExit) exitConfirmation.cancel(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    if (confirmStock) { ImGui::OpenPopup("Replace Campaign Mission?"); confirmStock = false; }
    if (ImGui::BeginPopupModal("Replace Campaign Mission?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (replacesShippedMission(saveMission))
            ImGui::TextUnformatted("This map replaces the campaign mission until \"Revert to shipped\".");
        if (sharedLight(saveMission))
            ImGui::TextWrapped("The light is shared with mission %s: that mission changes too. Revert does not undo it.",
                visualTuning_getActiveMission());
        ImGui::TextUnformatted("Save it?");
        if (ImGui::Button("Yes")) {
            const bool saved = save(saveMission);
            if (saved && stockThenExit) leaving = exitConfirmation.accept();
            else if (!saved && stockThenExit) exitConfirmation.cancel();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("No")) { if (stockThenExit) exitConfirmation.cancel(); ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
    if (confirmExit) { ImGui::OpenPopup("Exit Editor?"); confirmExit = false; }
    if (ImGui::BeginPopupModal("Exit Editor?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("Save changes before exiting?");
        if (ImGui::Button("Save and exit")) {
            if (saveAsked(saveMission, true)) leaving = exitConfirmation.accept();
            if (leaving || confirmStock || confirmGrid) ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard and exit")) {
            leaving = exitConfirmation.accept();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || (!ImGui::GetIO().KeyAlt && ImGui::IsKeyPressed(ImGuiKey_Escape))) {
            exitConfirmation.cancel();
            ImGui::CloseCurrentPopup();
        }
        ImGui::TextWrapped("%s", status.c_str());
        ImGui::EndPopup();
    } else if (!ImGui::GetIO().KeyAlt && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        if (placementArmed) placementArmed = false;
        else if (areaPick.value) areaPick = {};
        else if (waypointPick.value) waypointPick = {};
        else requestExit();
    }
    GuiRuntime::DrawEditorStyle();
    if (!document) return;
    if (missionSettingsOpen) drawMissionSettings();
    if (lightingOpen && document) drawLighting();
    if (objectivesOpen) {
        ImGui::SetNextWindowSize(ImVec2(430, 520), ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Objectives", &objectivesOpen)) drawObjectives();
        ImGui::End();
    }
    if (!objectivesOpen) areaPick = {};
    if (ImGui::Begin("Scene Outliner")) {
        ImGui::Text("Objects: %zu", document->entities().size());
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(document->entities().size()));
        while (clipper.Step()) for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            const auto& entity = document->entities()[i];
            char label[128];
            auto* object = objects.contains(entity.id.value) ? objects.at(entity.id.value) : nullptr;
            const char* name = object ? object->getName() : "Unmapped";
            const auto id = static_cast<unsigned long long>(entity.id.value);
            std::snprintf(label, sizeof(label), "%.62s %llu###entity_%llu", name ? name : "Object", id, id);
            if (ImGui::Selectable(label, selected == entity.id)) select(entity.id);
        }
    }
    ImGui::End();
    if (ImGui::Begin("Object")) {
        ImGui::Text("Selected: %llu", static_cast<unsigned long long>(selected.value));
        if (ImGui::Button("Open Inspector (full detail)")) focus();
        if (ImGui::Button("Locate (center camera)"))
            if (const auto* entity = document->entity(selected))
                eye->setPosition(glm::vec3(entity->position[0], entity->position[1], entity->position[2]), false);
    }
    ImGui::End();
    if (placementOpen) drawPlacement();
    std::optional<PatrolPath> route;
    if (const auto* entity = document->entity(selected); entity && entity->section)
        if (auto path = document->patrolPath(selected)) route = std::move(*path);
    if (waypointPick != selected || !inspector) waypointPick = {};
    if (inspector) {
        if (focusInspector) {
            GuiRuntime::FocusEditorPanel("Inspector");
            focusInspector = false;
        }
        if (ImGui::Begin("Inspector", &inspector)) {
            if (const auto* entity = document->entity(selected)) {
                const Entity source = *entity;
                ImGui::Text("Object %u | ID %llu | Team %lld", entity->objectNumber,
                    static_cast<unsigned long long>(selected.value), static_cast<long long>(entity->team));
                drawTeam(source);
                drawObjectProperties(source);
                drawNavigation(source, route);
                ImGui::InputDouble("X", &draft.position[0]);
                ImGui::InputDouble("Y", &draft.position[1]);
                ImGui::InputDouble("Z", &draft.position[2]);
                ImGui::InputDouble("Rotation", &draft.rotation);
                if (ImGui::Button("Apply Transform")) { result(history->transform(selected, draft)); sync(); }
                if (ImGui::Button("Move +X")) { draft.position[0] += Terrain::worldUnitsPerCell; result(history->transform(selected, draft)); sync(); }
                if (ImGui::Button("Rotate +45")) { draft.rotation += 45; result(history->transform(selected, draft)); sync(); }
                if (ImGui::Button("Delete")) { result(history->erase(selected)); sync(); }
                if (source.packetRecord && ImGui::Button("Place copy +X")) {
                    auto inserted = document->buildingCopy(source.id).and_then([](BuildingPlacement building) {
                        building.transform.position[0] += Terrain::worldUnitsPerCell * 2;
                        return history->insertBuilding(building);
                    });
                    if (inserted) { select(*inserted); reload = true; }
                    else status = inserted.error().reason;
                }
            } else ImGui::TextUnformatted("No selection");
        }
        ImGui::End();
    }
    if (ImGui::Begin("Beauty")) {
        if (ImGui::Button("Graphics Options")) GraphicsOptionsWindow::setOpen(true);
    }
    ImGui::End();
    if (ImGui::Begin("Debug")) {
        ImGui::Text("Simulation paused | turn %ld | time %.3f", turn, scenarioTime);
        ImGui::Text("Document revision %llu", static_cast<unsigned long long>(document->revision()));
    }
    ImGui::End();
    int x=0,y=0,w=0,h=0;
    if (!GuiRuntime::EditorSceneRect(x,y,w,h)) return;
    const auto& io = ImGui::GetIO();
    const bool scene = io.MousePos.x >= x && io.MousePos.y >= y && io.MousePos.x < x+w && io.MousePos.y < y+h;
    const bool popupOpen = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup);
    for (auto button : {ImGuiMouseButton_Left, ImGuiMouseButton_Right, ImGuiMouseButton_Middle}) {
        if (ImGui::IsMouseClicked(button))
            sceneKeyboard = scene && !io.WantCaptureMouse && !popupOpen;
    }
    if (popupOpen) sceneKeyboard = false;
    // The dock rect is in ImGui points; the camera viewport is in drawable pixels (2x on a Retina display).
    float viewMulX = 0, viewMulY = 0, viewAddX = 0, viewAddY = 0;
    gos_GetViewport(&viewMulX, &viewMulY, &viewAddX, &viewAddY);
    const long pickX = static_cast<long>((io.MousePos.x - x) * (viewMulX > 0 ? viewMulX / w : 1.f));
    const long pickY = static_cast<long>((io.MousePos.y - y) * (viewMulY > 0 ? viewMulY / h : 1.f));
    if (scene && !io.WantCaptureMouse) {
        if (placementArmed && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            glm::vec3 hit;
            if (eye->pickTerrainRay(pickX, pickY, hit, nullptr, true)) placeObject(hit);
        } else if (waypointPick.value && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const auto* entity = document->entity(selected);
            if (!entity || !entity->exportedPart) {
                waypointPick = {};
            } else {
                glm::vec3 hit;
                if (eye->pickTerrainRay(pickX, pickY, hit, nullptr, true)) {
                    if (!route) route = PatrolPath{*entity->exportedPart, "Patrol"};
                    std::uint32_t id = 1;
                    while (std::ranges::find(route->points, id, &PatrolPoint::id) != route->points.end()) ++id;
                    route->points.push_back({id, {hit.x, hit.y, hit.z}});
                    result(history->setPatrolPath(std::span{&selected, 1}, route));
                    waypointPick = {};
                }
            }
        } else if (areaPick.value && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            glm::vec3 hit;
            if (eye->pickTerrainRay(pickX, pickY, hit, nullptr, true)) {
                result(history->setObjectiveAreaCenter(areaPick, hit.x, hit.y));
                areaPick = {};
            }
        } else if (!placementArmed && !areaPick.value && terrainBrush != TerrainBrush::select && land && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            glm::vec3 hit;
            if (eye->pickTerrainRay(pickX, pickY, hit, nullptr, true))
                paintTerrain(hit, ImGui::IsMouseClicked(ImGuiMouseButton_Left));
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGuizmo::IsOver()) {
            auto* picked = pickGameplaySelection(pickX, pickY);
            EntityId hit{};
            for (const auto& [id, object] : objects) if (object == picked) { hit = {id}; break; }
            select(hit);
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
            eye->rotateLeft(-io.MouseDelta.x * .2f); eye->tiltUp(-io.MouseDelta.y * .2f);
        }
        // Same proportional zoom the game uses; scaled by the zoom factor so a notch is a fixed share of the altitude range.
        if (const int zoom = game_editor::zoomDirection(io.MouseWheel)) {
            if (zoom > 0) eye->ZoomIn(eye->getScaleFactor()); else eye->ZoomOut(eye->getScaleFactor());
        }
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) {
            eye->moveLeft(io.MouseDelta.x * 6.f); eye->moveUp(io.MouseDelta.y * 6.f);
        }
    }
    if (sceneKeyboard && !io.WantCaptureKeyboard && !io.WantTextInput) {
        const float step = frameLength * 600.f;
        if (ImGui::IsKeyDown(ImGuiKey_A) || ImGui::IsKeyDown(ImGuiKey_LeftArrow)) eye->moveLeft(step);
        if (ImGui::IsKeyDown(ImGuiKey_D) || ImGui::IsKeyDown(ImGuiKey_RightArrow)) eye->moveRight(step);
        if (ImGui::IsKeyDown(ImGuiKey_W) || ImGui::IsKeyDown(ImGuiKey_UpArrow)) eye->moveUp(step);
        if (ImGui::IsKeyDown(ImGuiKey_S) || ImGui::IsKeyDown(ImGuiKey_DownArrow)) eye->moveDown(step);
    }
    {
        static unsigned frames = 0;
        if (++frames % 30 == 0 && mc2_diag::tagRequested("EDITOR_CAM")) {
            const auto p = eye->getPosition();
            std::fprintf(stderr, "[EDITOR_CAM] pos=%.1f,%.1f,%.1f alt=%.1f pitch=%.1f rot=%.1f scale=%.3f wantMouse=%d scene=%d\n", p.x, p.y, p.z,
                eye->getCameraAltitude(), eye->getProjectionAngle(), eye->getCameraRotation(), eye->getScaleFactor(), io.WantCaptureMouse, scene);
        }
    }
    ImGuizmo::BeginFrame();
    ImGuizmo::SetRect(static_cast<float>(x),static_cast<float>(y),static_cast<float>(w),static_cast<float>(h));
    ImGuizmo::SetOrthographic(!eye->getUsePerspective());
    auto view = glm::transpose(eye->worldToViewGL());
    auto projection = glm::transpose(eye->cameraToClipGL_const());
    if (grid) {
        auto matrix = glm::rotate(glm::mat4(1), glm::radians(90.f), glm::vec3(1,0,0));
        ImGuizmo::DrawGrid(glm::value_ptr(view),glm::value_ptr(projection),glm::value_ptr(matrix),1000.f);
    }
    if (const auto* entity = document->entity(selected)) {
        auto point = glm::vec3(entity->position[0],entity->position[1],entity->position[2]);
        Stuff::Vector4D screen;
        auto* overlay = ImGui::GetForegroundDrawList();
        overlay->PushClipRect(ImVec2(static_cast<float>(x),static_cast<float>(y)), ImVec2(static_cast<float>(x+w),static_cast<float>(y+h)),true);
        if (eye->projectZ(point,screen))
            overlay->AddCircle(ImVec2(screen.x,screen.y),22.f,IM_COL32(255,220,40,255),32,2.f);
        if (route) {
            std::optional<ImVec2> first, previous;
            for (const auto& waypoint : route->points) {
                glm::vec3 position(waypoint.position[0], waypoint.position[1], waypoint.position[2]);
                if (!eye->projectZ(position, screen)) {
                    previous.reset();
                    continue;
                }
                const ImVec2 current(screen.x, screen.y);
                constexpr auto color = IM_COL32(255, 220, 40, 255);
                if (&waypoint == &route->points.front()) first = current;
                if (previous) overlay->AddLine(*previous, current, color, 2.f);
                overlay->AddCircleFilled(current, 4.f, color);
                previous = current;
            }
            if (route->loop && first && previous)
                overlay->AddLine(*previous, *first, IM_COL32(255, 220, 40, 255), 2.f);
        }
        if (passability && GameMap) {
            int row=0,col=0;
            land->worldToCell(point,row,col);
            for (int r=row-4;r<=row+4;++r) for(int c=col-4;c<=col+4;++c) {
                if (r<0 || c<0 || r>=(Terrain::realVerticesMapSide-1)*3 || c>=(Terrain::realVerticesMapSide-1)*3) continue;
                glm::vec3 cell;
                land->cellToWorld(r,c,cell);
                cell.z = land->getTerrainElevation(cell)+2.f;
                if (eye->projectZ(cell,screen))
                    overlay->AddCircleFilled(ImVec2(screen.x,screen.y),3.f,
                        GameMap->getPassable(r,c) ? IM_COL32(40,220,80,200) : IM_COL32(255,40,40,200));
            }
        }
        overlay->PopClipRect();
        glm::mat4 matrix = glm::translate(glm::mat4(1),glm::vec3(entity->position[0],entity->position[1],entity->position[2]));
        matrix = glm::rotate(matrix,glm::radians(static_cast<float>(entity->rotation)),glm::vec3(0,0,1));
        if (!placementArmed && !areaPick.value && !waypointPick.value && terrainBrush == TerrainBrush::select && ImGuizmo::Manipulate(glm::value_ptr(view),glm::value_ptr(projection),
                rotate ? ImGuizmo::ROTATE_Z : ImGuizmo::OPERATION(ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y),
                ImGuizmo::WORLD,glm::value_ptr(matrix))) {
            Transform transformed{{matrix[3].x,matrix[3].y,matrix[3].z},glm::degrees(std::atan2(matrix[0].y,matrix[0].x))};
            result(history->transform(selected, transformed)); sync();
        }
    }
}
}
