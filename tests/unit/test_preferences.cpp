#include "Gates/gate_cold.h"
#include "doctest.h"
#include "inifile.h"
#include "gamelog.h"
#include "Gates/preferences_cfg.h"
#include "code/prefs.h"
#include <filesystem>
#include <chrono>
#include <fstream>
#include <cstdlib>
#include <string>
#include <iterator>

// prefs_io.cpp asks the engine whether this is an unattended run; the unit binary has no window, so it is never one.
bool gos_UnattendedRunRequested() { return false; }

#ifdef _WIN32
#include "Platform/win32/ProfilePath.hpp"

TEST_CASE("Preferences/Windows profile paths retain Unicode") {
    char path[128];
    for (const auto profile : {L"C:/Users/\u0141ukasz", L"C:/Users/\u0418\u0432\u0430\u043d"}) {
        REQUIRE(mc2::platform::ProfilePathToUtf8(profile, path));
        CHECK(std::filesystem::u8path(path).native() == profile);
        CHECK_FALSE(mc2::platform::ProfilePathToUtf8(profile, std::span(path).first(9)));
    }
}
#endif

TEST_CASE("Preferences/quickstart AI parses mixed overrides") {
    mc2::options::RenderOptions options;
    std::vector<mc2::options::Reject> rejects;
    long ai = 0;
    CHECK(mc2::options::applyOverrides(options,
        " ShadowQuality=0, gamerulesai = 4,GameRulesAI=9,GameRulesAI=1x", rejects, &ai) == 2);
    CHECK(ai == 4);
    CHECK(rejects.size() == 2);
}
namespace {
using mc2::options::Preferences;
using mc2::options::RenderOptions;
TEST_CASE("Preferences/AA fresh and legacy defaults use SMAA; explicit FSR survives reload") {
    CHECK(RenderOptions{}.spatialAA == 1);
    CHECK_FALSE(RenderOptions{}.temporalAA());
    for (int mode = 0; mode <= 4; ++mode) {
        RenderOptions render;
        const auto* option = mc2::options::find("SpatialAA");
        REQUIRE(option);
        // 1 was the stored default even while present incorrectly forced FSR for every nonzero mode.
        const auto text = mc2::options::cfg::set("FITini\n[MechCommander2]\nFITend\n", *option, std::to_string(mode));
        mc2::options::cfg::loadFromText(render, text);
        CHECK(render.spatialAA == mode);
        CHECK(render.temporalAA() == (mode == 4));
        const auto snapshot = mc2::options::preferenceSnapshot(Preferences{}, render);
        const auto saved = mc2::options::rewritePreferences(text, {}, snapshot);
        RenderOptions reloaded;
        mc2::options::cfg::loadFromText(reloaded, saved);
        CHECK(reloaded.spatialAA == mode);
        CHECK(reloaded.temporalAA() == (mode == 4));
    }
    RenderOptions fresh;
    mc2::options::cfg::loadFromText(fresh, "FITini\n[MechCommander2]\nFITend\n");
    CHECK(fresh.spatialAA == 1);
    CHECK_FALSE(fresh.temporalAA());
}
void load(const std::string& text, Preferences& p, RenderOptions& render) {
    FitIniFile file;
    REQUIRE(file.open(text.data(), static_cast<int>(text.size())) == NO_ERR);
    mc2::options::loadPreferences(file, p);
    file.close();
    mc2::options::cfg::loadFromText(render, text);
}
TEST_CASE("Preferences/building art persists and command line overrides only the process") {
    using namespace mc2::options;
    CHECK_FALSE(RenderOptions{}.remasteredBuildings); // shipped default is Classic
    const auto* option = find("RemasteredBuildings");
    REQUIRE(option);
    auto text = cfg::set("FITini\n[MechCommander2]\nFITend\n", *option, "false");
    RenderOptions loaded;
    cfg::loadFromText(loaded, text);
    CHECK_FALSE(loaded.remasteredBuildings);
    text = cfg::set(text, *option, "true");
    cfg::loadFromText(loaded, text);
    CHECK(loaded.remasteredBuildings);
    const auto old = g_current;
    const auto oldArgument = g_buildingArtCommandLine;
    const auto oldPublished = g_published;
    const auto oldChanged = g_publishChanged;
    REQUIRE(buildingArtArgument("--classic-assets"));
    publish(loaded);
    CHECK_FALSE(current().remasteredBuildings);
    publish(loaded); // CPrefs publishes again after the early options read.
    CHECK_FALSE(current().remasteredBuildings);
    CHECK(loaded.remasteredBuildings); // transient flag never changes the saved draft
    REQUIRE(buildingArtArgument("--remastered-assets"));
    loaded.remasteredBuildings = false;
    publish(loaded);
    CHECK(current().remasteredBuildings);
    CHECK_FALSE(buildingArtArgument("--classic-assets-other"));
    g_buildingArtCommandLine = oldArgument;
    g_current = old;
    g_published = oldPublished;
    g_publishChanged = oldChanged;
}
}
TEST_CASE("Preferences/updated trees defaults off and persists both values") {
    using namespace mc2::options;
    const auto* option = find("UpdatedTrees");
    REQUIRE(option);
    std::string text = "FITini\n[MechCommander2]\nFITend\n";
    RenderOptions loaded;
    cfg::loadFromText(loaded, text);
    CHECK_FALSE(loaded.updatedTrees);
    text = cfg::set(text, *option, "true");
    cfg::loadFromText(loaded, text);
    CHECK(loaded.updatedTrees);
    text = cfg::set(text, *option, "false");
    cfg::loadFromText(loaded, text);
    CHECK_FALSE(loaded.updatedTrees);
}

TEST_CASE("Preferences/Captions defaults off, round-trips, and an untouched file gains no key (ACCESS-13)") {
    const std::string text = "FITini \r\n\r\n[MechCommander2]\r\nl MusicVolume = 64\r\nFITend \r\n";
    Preferences settings; RenderOptions render;
    load(text, settings, render);
    CHECK_FALSE(settings.captions);
    CHECK_FALSE(settings.compassStatus);
    const auto original = mc2::options::preferenceSnapshot(settings, render);
    CHECK(mc2::options::rewritePreferences(text, original, original) == text);
    settings.captions = true;
    settings.compassStatus = true;
    const auto updated = mc2::options::rewritePreferences(text, original, mc2::options::preferenceSnapshot(settings, render));
    CHECK(updated.find("b Captions = TRUE") != std::string::npos);
    Preferences reloaded; RenderOptions nextRender;
    load(updated, reloaded, nextRender);
    CHECK(reloaded.captions);
    CHECK(reloaded.compassStatus);
    CHECK(reloaded.MusicVolume == 64);
}

TEST_CASE("Preferences/an automatic slope look stays automatic across a save; a chosen 0 is kept") {
    Preferences settings; RenderOptions render;
    const auto created = mc2::options::rewritePreferences("", {}, mc2::options::preferenceSnapshot(settings, render));
    CHECK(created.find("GroundSlopeLook") == std::string::npos);
    CHECK(created.find("GroundRockLook") == std::string::npos);
    const auto file = [](const char* line) { return std::string("FITini \r\n\r\n[MechCommander2]\r\n") + line + "\r\nFITend \r\n"; };
    const auto read = [&](const std::string& text) { Preferences p; RenderOptions r; load(text, p, r); return r; };
    CHECK_FALSE(read(created).groundRockExplicit);
    const auto released = read(file("l GroundRockLook = 0"));   // 0.2.0/0.2.1 wrote this for everybody
    CHECK_FALSE(released.groundRockExplicit);
    CHECK(released.groundRockLook == RenderOptions{}.groundRockLook);
    const auto testBuild = read(file("l GroundRockLook = 3584"));   // main wrote its default of 12-30 for everybody
    CHECK_FALSE(testBuild.groundRockExplicit);
    CHECK(testBuild.groundRockLook == RenderOptions{}.groundRockLook);
    CHECK(read(file("l GroundRockLook = 3")).groundRockLook == 3);
    CHECK(read(file("l GroundRockLook = 3")).groundRockExplicit);
    const auto off = read(file("l GroundSlopeLook = 0\r\nl GroundRockLook = 3"));
    CHECK(off.groundRockExplicit);
    CHECK(off.groundRockLook == 0);
    const auto kept = mc2::options::rewritePreferences("", {}, mc2::options::preferenceSnapshot(Preferences{}, off));
    CHECK(kept.find("GroundSlopeLook = 0") != std::string::npos);
}

TEST_CASE("Preferences/unchanged options.cfg retains every byte") {
    const char* source = std::getenv("MC2_PREFS_TEST_CFG");
    const std::string text = source ? mc2::options::cfg::readTextFile(source) :
        "FITini \r\n\r\n[MechCommander2]\r\n// player comment\r\n"
        "l DigitalMasterVolume = 192\r\nl MusicVolume = 64\r\n"
        "b Shadows = false\r\nST PlayerName0 = \"Pilot\"\r\n"
        "st IPAddress0 = \"127.0.0.1\"\r\nf ScrollSpeedMult = 2.000000\r\n"
        "b PostCAS = FALSE\r\nf PostCASSharpness = 0.500000\r\n"
        "st ModOwned = \"keep me\"\r\n[Keyboard]\r\nl Key0 = 123\r\nFITend \r\n";
    REQUIRE_FALSE(text.empty());
    Preferences settings; RenderOptions render;
    load(text, settings, render);
    const auto original = mc2::options::preferenceSnapshot(settings, render);
    CHECK(mc2::options::rewritePreferences(text, original, original) == text);
    if (source) std::printf("Preferences round-trip: %zu bytes identical (%s)\n", text.size(), source);
    const long next = settings.MusicVolume == 99 ? 98 : 99;
    settings.MusicVolume = next;
    const auto updated = mc2::options::rewritePreferences(text, original, mc2::options::preferenceSnapshot(settings, render));
    Preferences reloaded; RenderOptions nextRender;
    load(updated, reloaded, nextRender);
    CHECK(reloaded.MusicVolume == next);
    if (text.find("[Keyboard]") != std::string::npos)
        CHECK(updated.substr(updated.find("[Keyboard]")) == text.substr(text.find("[Keyboard]")));
    // Saving again without another edit is also a byte identity.
    const auto snapshot = mc2::options::preferenceSnapshot(reloaded, nextRender);
    CHECK(mc2::options::rewritePreferences(updated, snapshot, snapshot) == updated);
}
TEST_CASE("Preferences/water quality defaults and all levels persist") {
    using namespace mc2::options;
    CHECK(RenderOptions{}.reflectionQuality == 3);
    CHECK(RenderOptions{}.waterDetail == 1);
    const std::string source = "FITini\n[MechCommander2]\nst ModOwned = \"keep\"\nFITend\n";
    Preferences settings;
    RenderOptions original;
    const auto before = preferenceSnapshot(settings, original);
    for (int reflection = 0; reflection <= 3; ++reflection) {
        for (int detail = 0; detail <= 1; ++detail) {
            auto changed = original;
            changed.reflectionQuality = reflection;
            changed.waterDetail = detail;
            const auto text = rewritePreferences(source, before, preferenceSnapshot(settings, changed));
            Preferences reloadedSettings;
            RenderOptions reloaded;
            load(text, reloadedSettings, reloaded);
            CHECK(reloaded == changed);
            CHECK(text.find("st ModOwned = \"keep\"") != std::string::npos);
        }
    }
    RenderOptions invalid;
    std::vector<Reject> rejected;
    cfg::loadFromText(invalid, "[MechCommander2]\nl ReflectionQuality = 4\nl WaterDetail = -1\n", &rejected);
    CHECK(rejected.size() == 2);
    CHECK(invalid == original);
}
TEST_CASE("Preferences/string edits and newly created files retain the FIT grammar") {
    const std::string text = "FITini\n[MechCommander2]\nST PlayerName0 = \"Before\"\n[Keyboard]\nl Key0 = 7\nFITend\n";
    Preferences settings; RenderOptions render;
    load(text, settings, render);
    auto before = mc2::options::preferenceSnapshot(settings, render);
    std::strcpy(settings.playerName[0], "After");
    auto updated = mc2::options::rewritePreferences(text, before, mc2::options::preferenceSnapshot(settings, render));
    CHECK(updated.find("st PlayerName0 = \"After\"") != std::string::npos);
    CHECK(updated.find("Before") == std::string::npos);
    Preferences reloaded; RenderOptions next;
    load(updated, reloaded, next);
    CHECK(std::string(reloaded.playerName[0]) == "After");
    auto created = mc2::options::rewritePreferences("", before, before);
    load(created, reloaded, next);
    CHECK(reloaded.DigitalMasterVolume == settings.DigitalMasterVolume);
    CHECK(created.find("l DigitalMasterVolume") < created.find("FITend"));
}
TEST_CASE("GameLog/long lines are untruncated and unused channels do not leak") {
    auto* output = std::tmpfile(); REQUIRE(output != nullptr);
    mc2::log::setStreamOverrideForTest(mc2::log::Stream::Err, output);
    const auto previousLive = mc2::log::detail::g_live.exchange(true);
    const auto previousDecorate = mc2::log::detail::g_decorate.exchange(false);
    const auto previousLevel = mc2::log::detail::g_threshold[static_cast<int>(mc2::log::Cat::Sim)].exchange(mc2::log::Level::Info);
    struct RestoreLog {
        bool live, decorate; mc2::log::Level level; std::FILE* file;
        ~RestoreLog() {
            mc2::log::setStreamOverrideForTest(mc2::log::Stream::Err, nullptr);
            mc2::log::detail::g_live.store(live);
            mc2::log::detail::g_decorate.store(decorate);
            mc2::log::detail::g_threshold[static_cast<int>(mc2::log::Cat::Sim)].store(level);
            std::fclose(file);
        }
    } restore{previousLive, previousDecorate, previousLevel, output};
    GameLog::cleanup();
    auto* log = GameLog::getNewFile(); REQUIRE(log != nullptr);
    REQUIRE(log->open("combat.log") == 0);
    const std::string payload(512, 'x');
    log->write(payload.c_str());
    std::fflush(output); std::rewind(output);
    char line[1024]{}; REQUIRE(std::fgets(line, sizeof(line), output) != nullptr);
    CHECK(std::string(line) == "combat.log: " + payload + "\n");
    GameLog::cleanup();
    CHECK_FALSE(log->inUse);
    CHECK(GameLog::getNewFile() == log);
    for (int i = 0; i < MAX_GAMELOGS; ++i) {
        auto* channel = GameLog::getNewFile(); REQUIRE(channel != nullptr);
        channel->open("test");
    }
    CHECK(GameLog::getNewFile() == nullptr);
    GameLog::cleanup();
}

TEST_CASE("Preferences/real CPrefs load-save is byte identical and publishes startup volumes") {
    namespace fs = std::filesystem;
    const char* source = std::getenv("MC2_PREFS_TEST_CFG");
    const std::string text = source ? mc2::options::cfg::readTextFile(source) :
        "FITini\r\n[MechCommander2]\r\nl MusicVolume = 73\r\nb Shadows = FALSE\r\n"
        "st ModSetting = \"kept\"\r\n[Keyboard]\r\nl Key0 = 123\r\nFITend\r\n";
    REQUIRE_FALSE(text.empty());
    const auto originalDirectory = fs::current_path();
    const auto directory = fs::temp_directory_path() / ("mc2-prefs-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(directory));
    const auto originalRuntime = mc2::options::runtimePreferences();
    const CPrefs originalPrefs = prefs;
    struct Restore {
        fs::path original, scratch;
        mc2::options::Preferences runtime;
        CPrefs previous;
        ~Restore() { prefs = previous; mc2::options::runtimePreferences() = runtime; fs::current_path(original); fs::remove_all(scratch); }
    } restore{originalDirectory, directory, originalRuntime, originalPrefs};
    fs::current_path(directory);
    { std::ofstream file("options.cfg", std::ios::binary); file << text; REQUIRE(file.good()); }
    REQUIRE(prefs.load() == 0);
    CHECK(mc2::options::runtimePreferences().MusicVolume == prefs.MusicVolume);
    REQUIRE(prefs.save().has_value());
    CHECK(mc2::options::cfg::readTextFile("options.cfg") == text);
    CHECK_FALSE(fs::exists("options.cfg.old"));
    prefs.MusicVolume = prefs.MusicVolume == 101 ? 102 : 101;
    REQUIRE(prefs.save().has_value());
    CHECK(mc2::options::cfg::readTextFile("options.cfg.old") == text);
    CPrefs reloaded; REQUIRE(reloaded.load() == 0);
    CHECK(reloaded.MusicVolume == prefs.MusicVolume);
    const auto updated = mc2::options::cfg::readTextFile("options.cfg");
    REQUIRE(reloaded.save().has_value());
    CHECK(mc2::options::cfg::readTextFile("options.cfg") == updated);
    std::printf("CPrefs round-trip: %zu bytes identical; edited value reloaded; backup identical\n", text.size());
}

TEST_CASE("Preferences/fresh options.cfg writes no GameRules key until one differs from the default") {
    namespace fs = std::filesystem;
    const auto originalDirectory = fs::current_path();
    const auto directory = fs::temp_directory_path() / ("mc2-prefs-rules-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(directory));
    const auto originalRuntime = mc2::options::runtimePreferences();
    const CPrefs originalPrefs = prefs;
    struct Restore {
        fs::path original, scratch;
        mc2::options::Preferences runtime;
        CPrefs previous;
        ~Restore() { prefs = previous; mc2::options::runtimePreferences() = runtime; fs::current_path(original); fs::remove_all(scratch); }
    } restore{originalDirectory, directory, originalRuntime, originalPrefs};
    fs::current_path(directory);
    CPrefs fresh; REQUIRE(fresh.load() == 0);   // no options.cfg: the create path
    CHECK(!mc2::mods::selected(fresh.gameRules.mods, "magic-ballistic-weapons"));   // vanilla component table by default (owner 12-11)
    CHECK(!mc2::mods::selected(fresh.gameRules.mods, "magic-gamesys-tweaks"));
    CHECK(mc2::mods::selected(fresh.gameRules.mods, "compat-core"));   // models only, no compbas
    CHECK(fresh.gameRules.ai == 0);   // the stock AI: fully vanilla (owner 12-11; mod campaigns pick Magic at New Campaign)
    REQUIRE(fresh.save().has_value());
    CHECK(mc2::options::cfg::readTextFile("options.cfg").find("GameRules") == std::string::npos);
    fresh.gameRules.heat = mc2::rules::kHeatHarsh;
    REQUIRE(fresh.save().has_value());
    const auto text = mc2::options::cfg::readTextFile("options.cfg");
    CHECK(text.find("GameRulesHeat") != std::string::npos);
    CHECK(text.find("GameRulesSalvage") == std::string::npos);
    fresh.gameRules.heat = mc2::rules::kHeatMC2;   // revert to the default: the stored key follows
    REQUIRE(fresh.save().has_value());
    CPrefs reloaded; REQUIRE(reloaded.load() == 0);
    CHECK(reloaded.gameRules.heat == mc2::rules::kHeatMC2);
    fresh.gameRules.mods = "@purchase-all";
    REQUIRE(fresh.save().has_value());
    fresh.gameRules.mods.clear();   // the player turned the packs off: stored, never re-defaulted
    REQUIRE(fresh.save().has_value());
    CPrefs off; REQUIRE(off.load() == 0);
    CHECK(off.gameRules.mods.empty());
    // Content keys written through saveStrings survive a later save that rewrites the file.
    REQUIRE(fresh.saveStrings({{"ActiveMod", "exodus"}, {"ModDeps", ""}, {"StartOnBoot", "launch:campaign"}}).has_value());
    fresh.gameRules.heat = mc2::rules::kHeatHarsh;
    REQUIRE(fresh.save().has_value());
    const auto content = mc2::options::cfg::readTextFile("options.cfg");
    CHECK(mc2::options::cfg::get(content, "ActiveMod") == std::optional<std::string>("\"exodus\""));
    CHECK(mc2::options::cfg::get(content, "ModDeps") == std::optional<std::string>("\"-\""));
    CHECK(mc2::options::cfg::get(content, "StartOnBoot") == std::optional<std::string>("\"launch:campaign\""));
    CHECK(content.find("GameRulesHeat") != std::string::npos);
    fresh.gameRules.heat = mc2::rules::kHeatMC2;
    fs::remove("options.cfg");   // no stored rules: the environment's toggles preselect on top of the new-campaign defaults
    mc2::gate::ScopedOverride<"MC2_CHEAT_INFINITE_MONEY"> money("1");
    CPrefs preselected; REQUIRE(preselected.load() == 0);
    CHECK(mc2::mods::selected(preselected.gameRules.mods, "@infinite-money"));
    CHECK_FALSE(mc2::mods::selected(preselected.gameRules.mods, "@purchase-all"));
    fresh.gameRules.mods = "-";
    fresh.gameRules.ai = 1; // An explicit Magic AI survives the new-campaign baseline.
    REQUIRE(fresh.save().has_value());
    CPrefs stockChoice; REQUIRE(stockChoice.load() == 0);
    CHECK(stockChoice.gameRules.ai == 1);

    CHECK(mc2::mods::selected(preselected.gameRules.mods, "compat-core"));   // the preselection adds to the defaults
}

TEST_CASE("Preferences/explicit empty indexed names override the legacy fallback") {
    const std::string text = "FITini\n[MechCommander2]\nST PlayerName0 = \"\"\nst PlayerName = \"Legacy\"\nFITend\n";
    Preferences settings; RenderOptions render;
    load(text, settings, render);
    CHECK(std::string(settings.playerName[0]).empty());
}

TEST_CASE("Preferences/UI saves preserve unknown keys and active overrides") {
    bool active = false;
    CHECK_FALSE(mc2::options::cfg::editCommitted(true, true, active));
    CHECK_FALSE(mc2::options::cfg::editCommitted(true, true, active));
    CHECK(mc2::options::cfg::editCommitted(false, false, active));
    CHECK_FALSE(mc2::options::cfg::editCommitted(false, false, active)); // failed save is not retried each frame
    CHECK(mc2::options::cfg::editCommitted(true, false, active)); // checkbox/keyboard commit
    const auto oldOverrides = mc2::options::g_activeOverrides;
    const auto oldCurrent = mc2::options::g_current;
    const auto oldPublished = mc2::options::g_published;
    const auto oldChanged = mc2::options::g_publishChanged;
    mc2::options::g_activeOverrides = "ShadowQuality=0";
    RenderOptions draft;
    draft.shadowQuality = 2;
    const std::string text = "FITini\n[MechCommander2]\nst FutureModKey = untouched\nFITend\n";
    const auto saved = mc2::options::rewritePreferences(text, {}, mc2::options::preferenceSnapshot(Preferences{}, draft));
    CHECK(saved.find("st FutureModKey = untouched") != std::string::npos);
    RenderOptions reloaded;
    mc2::options::cfg::loadFromText(reloaded, saved);
    CHECK(reloaded.shadowQuality == 2);
    mc2::options::publish(reloaded);
    CHECK(mc2::options::current().shadowQuality == 0);
    mc2::options::g_activeOverrides = oldOverrides;
    mc2::options::g_current = oldCurrent;
    mc2::options::g_published = oldPublished;
    mc2::options::g_publishChanged = oldChanged;
}

// ---- Atomic writes: the Save ruleset seam and the options.cfg commit (production code, real disk, interrupted at the replace) ----
#include "code/atomic_text_write.h"
#include "code/game_rules.h"

namespace {
namespace fs = std::filesystem;
struct ScratchDirectory {
    fs::path original = fs::current_path(), directory;
    ScratchDirectory() {
        directory = fs::temp_directory_path() / ("mc2-atomic-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directory(directory);
        fs::current_path(directory);
    }
    ~ScratchDirectory() { mc2::io::stagedWriter() = &mc2::platform::WriteStagedFile; fs::current_path(original); fs::remove_all(directory); }
};
std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
int countFiles(const fs::path& dir) { int n = 0; for (const auto& e : fs::directory_iterator(dir)) { (void)e; ++n; } return n; }
// An interrupted commit: the replace never happened (the writer fails before touching the target), or it failed after staging.
const char* failBefore(const fs::path&, std::span<const unsigned char>) { return "file_create"; }
const char* failAfterStaging(const fs::path& path, std::span<const unsigned char>) {
    std::ofstream(path.string() + ".pending.x", std::ios::binary) << "half";
    std::error_code ignored; fs::remove(path.string() + ".pending.x", ignored);   // the production writer removes its scratch on failure
    return "file_replace";
}
}

TEST_CASE("Atomic write/ruleset seam writes today's bytes and never touches the old file on failure") {
    ScratchDirectory scratch;
    mc2::rules::GameRules rules = mc2::rules::newCampaignDefaults();
    const std::string text = mc2::rules::rulesetText(rules);
    REQUIRE_FALSE(text.empty());
    CHECK(mc2::io::writeRulesetFile("ruleset.cfg", text) == nullptr);
    CHECK(slurp("ruleset.cfg") == text);   // byte-identical to the old ofstream output
    CHECK(countFiles(".") == 1);
    // Create failure: the folder is missing; nothing appears.
    CHECK(mc2::io::writeRulesetFile("missing/ruleset.cfg", text) != nullptr);
    CHECK_FALSE(fs::exists("missing"));
    // Replace failure: the destination is a directory; the scratch file is removed.
    fs::create_directory("blocked.cfg");
    CHECK(mc2::io::writeRulesetFile("blocked.cfg", text) != nullptr);
    CHECK(fs::is_directory("blocked.cfg"));
    CHECK(countFiles(".") == 2);
    // An injected failure before and after staging keeps the existing file's bytes.
    CHECK(mc2::io::writeRulesetFile("ruleset.cfg", "new", &failBefore) != nullptr);
    CHECK(slurp("ruleset.cfg") == text);
    CHECK(mc2::io::writeRulesetFile("ruleset.cfg", "new", &failAfterStaging) != nullptr);
    CHECK(slurp("ruleset.cfg") == text);
    CHECK(countFiles(".") == 2);
}

TEST_CASE("Atomic write/CPrefs an unreadable file cannot be replaced with defaults") {
    ScratchDirectory scratch;
    fs::create_directory("options.cfg");
    CPrefs settings;
    CHECK(settings.load() != 0);
    fs::rename("options.cfg", "unreadable");
    std::ofstream("options.cfg") << "original";
    CHECK_FALSE(settings.save().has_value());
    CHECK(slurp("options.cfg") == "original");
}

TEST_CASE("Atomic write/CPrefs commit keeps options.cfg through an interrupted replace and retries cleanly") {
    ScratchDirectory scratch;
    const auto originalRuntime = mc2::options::runtimePreferences();
    const CPrefs originalPrefs = prefs;
    struct Restore { mc2::options::Preferences runtime; CPrefs previous; ~Restore() { prefs = previous; mc2::options::runtimePreferences() = runtime; } } restore{originalRuntime, originalPrefs};
    const std::string text = "FITini\r\n[MechCommander2]\r\nl MusicVolume = 73\r\nst ModSetting = \"kept\"\r\nFITend\r\n";
    { std::ofstream file("options.cfg", std::ios::binary); file << text; }
    REQUIRE(prefs.load() == 0);
    const int before = prefs.MusicVolume;
    prefs.MusicVolume = before == 101 ? 102 : 101;

    for (auto* writer : {&failBefore, &failAfterStaging}) {
        mc2::io::stagedWriter() = writer;
        CHECK_FALSE(prefs.save().has_value());
        CHECK(slurp("options.cfg") == text);        // never a moment with a damaged or missing options.cfg
        for (const auto& e : fs::directory_iterator(".")) CHECK(e.path().filename().string().find(".pending") == std::string::npos);
    }
    // saveStrings fails the same way and stays retryable (its unchanged-text shortcut must not report success).
    mc2::io::stagedWriter() = &failBefore;
    CHECK_FALSE(prefs.saveStrings({{"ModSetting", "next"}}).has_value());
    CHECK(slurp("options.cfg") == text);
    mc2::io::stagedWriter() = &mc2::platform::WriteStagedFile;
    CHECK(prefs.saveStrings({{"ModSetting", "next"}}).has_value());
    CHECK(slurp("options.cfg").find("next") != std::string::npos);
    CHECK(slurp("options.cfg.old") == text);
    // After a failed save() the retry still writes (loadedValues_ and sourceText_ did not advance).
    prefs.MusicVolume = prefs.MusicVolume == 55 ? 56 : 55;
    mc2::io::stagedWriter() = &failAfterStaging;
    CHECK_FALSE(prefs.save().has_value());
    mc2::io::stagedWriter() = &mc2::platform::WriteStagedFile;
    CHECK(prefs.save().has_value());
    CPrefs reloaded; REQUIRE(reloaded.load() == 0);
    CHECK(reloaded.MusicVolume == prefs.MusicVolume);
}

// Astra #146: a failed restore must not adopt the opening baseline, or the retry sees "nothing to restore" and the changed file stays on disk.
TEST_CASE("Atomic write/CPrefs restore keeps its baseline when the write fails so a retry still restores") {
    ScratchDirectory scratch;
    const auto originalRuntime = mc2::options::runtimePreferences();
    const CPrefs originalPrefs = prefs;
    struct Restore { mc2::options::Preferences runtime; CPrefs previous; ~Restore() { prefs = previous; mc2::options::runtimePreferences() = runtime; } } restore{originalRuntime, originalPrefs};
    mc2::io::stagedWriter() = &mc2::platform::WriteStagedFile;
    const std::string text = "FITini\r\n[MechCommander2]\r\nl MusicVolume = 73\r\nFITend\r\n";
    { std::ofstream file("options.cfg", std::ios::binary); file << text; }
    REQUIRE(prefs.load() == 0);
    const CPrefs opened = prefs;
    prefs.MusicVolume = opened.MusicVolume == 101 ? 102 : 101;
    REQUIRE(prefs.save().has_value());
    const std::string changed = slurp("options.cfg");
    REQUIRE(changed != text);

    mc2::io::stagedWriter() = &failBefore;
    CHECK_FALSE(prefs.restore(opened).has_value());
    CHECK(slurp("options.cfg") == changed);
    mc2::io::stagedWriter() = &mc2::platform::WriteStagedFile;
    CHECK(prefs.restore(opened).has_value());   // the retry must write the opening text
    CHECK(slurp("options.cfg") == text);
}

TEST_CASE("Preferences/engine-row keys round-trip and a default file is left byte-identical") {
    using namespace mc2::options;
    const std::string text = "FITini\n[MechCommander2]\nst FutureModKey = untouched\nl AudioInBackground = 1\nst AudioDevice = \"Speakers (USB DAC)\"\nst GpuUuid = \"0a1b2c\"\nst Monitor = \"DELL U2723QE\"\nst GamepadBindings = \"FIRE1=X;VIEW=B\"\nl Autosave = 2\nl Upscaler = 1\nFITend\n";
    Preferences p; RenderOptions render;
    load(text, p, render);
    CHECK(p.audioInBackground == 1);
    CHECK(std::string(p.audioDevice) == "Speakers (USB DAC)");
    CHECK(std::string(p.gpuUuid) == "0a1b2c");
    CHECK(std::string(p.monitor) == "DELL U2723QE");
    CHECK(std::string(p.gamepadBindings) == "FIRE1=X;VIEW=B");
    CHECK(render.autosave == 2);
    CHECK(render.upscaler == 1);
    // Nothing changed: the file is not rewritten.
    const auto snap = preferenceSnapshot(p, render);
    CHECK(rewritePreferences(text, snap, snap) == text);
    // One change rewrites only that key.
    Preferences q = p; q.audioInBackground = 0;
    const auto saved = rewritePreferences(text, snap, preferenceSnapshot(q, render));
    CHECK(saved.find("st FutureModKey = untouched") != std::string::npos);
    Preferences r2; RenderOptions render2;
    load(saved, r2, render2);
    CHECK(r2.audioInBackground == 0);
    CHECK(std::string(r2.audioDevice) == "Speakers (USB DAC)");
    // An old file without the keys loads the defaults and loading plus saving it again changes no byte.
    const std::string old = "FITini\n[MechCommander2]\nl MusicVolume = 40\nFITend\n";
    Preferences o; RenderOptions oldRender;
    load(old, o, oldRender);
    CHECK(o.audioInBackground == 0);
    CHECK(o.audioDevice[0] == '\0');
    CHECK(o.gpuUuid[0] == '\0');
    CHECK(o.monitor[0] == '\0');
    CHECK(o.gamepadBindings[0] == '\0');
    CHECK(oldRender.autosave == 0);
    CHECK(oldRender.upscaler == 0);
    const auto oldSnap = preferenceSnapshot(o, oldRender);
    CHECK(rewritePreferences(old, oldSnap, oldSnap) == old);
}

// FULLSCREEN-RES: the saved resolution through the real CPrefs load, save and reload, and the production fullscreen transitions over a model of SDL.
#include "fullscreen_model.h"
#include "early_cfg.h"
namespace {
namespace fsm = mc2::present;
using mc2::present::model::FakeSdl;

// A scratch install: options.cfg in a temporary directory and the real global prefs, restored on exit.
struct FsInstall {
    std::filesystem::path original, scratch;
    mc2::options::Preferences runtime;
    CPrefs previous;
    explicit FsInstall(const std::string& cfgText)
        : original(std::filesystem::current_path()), runtime(mc2::options::runtimePreferences()), previous(prefs) {
        scratch = std::filesystem::temp_directory_path() / ("mc2-fsres-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directory(scratch);
        std::filesystem::current_path(scratch);
        write(cfgText);
        prefs = CPrefs{};
        REQUIRE(prefs.load() == 0);
    }
    ~FsInstall() { prefs = previous; mc2::options::runtimePreferences() = runtime; std::filesystem::current_path(original); std::filesystem::remove_all(scratch); }
    static void write(const std::string& text) { std::ofstream file("options.cfg", std::ios::binary); file << text; }
    static std::string readText() { return mc2::options::cfg::readTextFile("options.cfg"); }
    static CPrefs reload() { CPrefs p; REQUIRE(p.load() == 0); return p; }
};

std::string cfgWith(const char* body) { return std::string("FITini\r\n[MechCommander2]\r\n") + body + "FITend\r\n"; }

TEST_CASE("Preferences/Options and startup agree on the first quoted audio device") {
    FsInstall install(cfgWith("st AudioDevice = \"Desk \"USB\"\"\r\nst AudioDevice = \"\"\r\n"));
    CHECK(std::string(prefs.audioDevice) == "Desk \"USB\"");
    CHECK(mc2::earlycfg::parseStartup(FsInstall::readText()).audioDevice == prefs.audioDevice);
}

// One process lifetime over FakeSdl. The renderer's whole fullscreen state is the production FsState (what gos_render.cpp's g_fs is): create, show,
// resize, toggle, deferred entry, hook and saved size are calls on it, as in the renderer. CPrefs::modeFailed / savedFullscreenSize are the hook's
// body and the saved size, early_cfg.h's setStartupPick the startup pick. What the unit binary cannot run (the SDL ops, and the one-line calls from
// gos_render.cpp, gameos_graphics_capi.cpp, prefs.cpp and gameosmain_init.cpp into the pieces above) is pinned by the source-text cases at the end.
struct FsRun {
    FakeSdl sdl;
    fsm::FsState fs;
    bool envFull = false;
    int reports = 0;
    int previousStartupW = mc2::earlycfg::g_startupSavedW, previousStartupH = mc2::earlycfg::g_startupSavedH;
    static inline FsRun* current = nullptr;

    FsRun() { current = this; }
    ~FsRun() { current = nullptr; mc2::earlycfg::g_startupSavedW = previousStartupW; mc2::earlycfg::g_startupSavedH = previousStartupH; }
    struct Sink {
        FsRun& run;
        void report(unsigned rw, unsigned rh, unsigned dw, unsigned dh) { run.fs.reportFailure(rw, rh, dw, dh); }
        void setEnvironmentFullscreen(bool on) { run.envFull = on; }
        void log(const char*, unsigned, unsigned, const fsm::FsResult&) {}
    };
    static void hook(unsigned rw, unsigned rh, unsigned dw, unsigned dh) {   // prefs.cpp modeFailureHook
        ++current->reports;
        prefs.onModeFailure(rw, rh, dw, dh, &FsRun::saveSize);
    }
    static void saveSize(unsigned w, unsigned h) { current->fs.setSavedSize(w, h); }   // gos_SetSavedResolution
    template <class F> auto controlled(F&& f) { Sink sink{*this}; auto c = fs.controller(sdl, sink); return f(c); }

    // create_window + show_window: the options.cfg text exactly as initResolutionFromConfig reads it, then the first show
    void boot(bool windowedHint = false) {
        const auto cfg = mc2::earlycfg::parseStartup(FsInstall::readText());
        mc2::earlycfg::setStartupPick(cfg, false, static_cast<int>(cfg.width), static_cast<int>(cfg.height));
        const auto startup = mc2::earlycfg::startupSavedSize();
        const bool createdFullscreen = cfg.fullscreen && !windowedHint;
        sdl.full = createdFullscreen; sdl.shown = false;
        sdl.createW = cfg.width > 0 ? static_cast<unsigned>(cfg.width) : 800; sdl.createH = cfg.height > 0 ? static_cast<unsigned>(cfg.height) : 600;
        fs.createWindow(sdl, createdFullscreen, startup.first, startup.second);
        bool judged = false;
        fs.showWindow(sdl, judged);
        envFull = createdFullscreen;
    }
    // CPrefs::applyPrefs: the hook is set first (the held startup failure is delivered), then the saved size is handed to the renderer
    void installHook() {
        fs.setModeFailureHook(&FsRun::hook);
        prefs.handSavedSize(&FsRun::saveSize);
    }
    // ... and set_window_fullscreen replays FullScreen
    void applyPrefs() { installHook(); if (prefs.fullScreen) toggle(true); }
    // OptionsXScreen YES: the pick is saved first, then the live apply: handleEvents runs resize_window and then set_window_fullscreen
    bool optionsApply(unsigned w, unsigned h, bool fullScreen) {
        prefs.resolutionPicked = true; prefs.resolutionX = static_cast<long>(w); prefs.resolutionY = static_cast<long>(h); prefs.fullScreen = fullScreen;
        REQUIRE(prefs.save().has_value());
        fs.setSavedSize(w, h);   // gos_ApplyOptionsResolution
        const bool applied = controlled([&](auto& c) { return c.resize(w, h, true); });
        toggle(fullScreen);
        return applied;
    }
    void toggle(bool want) { envFull = want; controlled([&](auto& c) { return c.setFullscreen(want); }); }
    // OptionsGraphics::end() and the YES handler for a list entry: the saved fields through selectedSize, the live apply only when optionsApplyNeeded
    bool optionsAccept(int selected, int shown, unsigned w, unsigned h) {
        const auto before = prefs.sizeFields();
        prefs.selectResolution(selected, shown, static_cast<long>(w), static_cast<long>(h));
        REQUIRE(prefs.save().has_value());
        if (!mc2::earlycfg::optionsApplyNeeded(before, prefs.sizeFields())) return true;
        return optionsApply(w, h, prefs.fullScreen);
    }
    unsigned drawW() { unsigned w, h; sdl.drawable(&w, &h); return w; }
    unsigned drawH() { unsigned w, h; sdl.drawable(&w, &h); return h; }
};
}

TEST_CASE("FullscreenRes/a fresh install's file (FullScreen, no size) starts at desktop size, in no exclusive mode, and writes no size") {
    const std::string hiprefs = cfgWith("b FullScreen = TRUE\r\n");
    FsInstall in(hiprefs);
    const auto cfg = mc2::earlycfg::parseStartup(hiprefs);
    CHECK(cfg.fullscreen); CHECK(cfg.width == 0); CHECK(cfg.height == 0);
    FsRun run; run.boot(); run.applyPrefs();
    CHECK(run.sdl.exactCalls == 0);
    CHECK_FALSE(run.sdl.hasMode);
    CHECK(run.drawW() == 3840u); CHECK(run.drawH() == 2160u); CHECK(run.sdl.full);
    CHECK(run.reports == 0);
    CHECK(FsInstall::readText() == hiprefs);   // nothing written: the desktop size is not a pick
}

TEST_CASE("FullscreenRes/the pick rule through the real load and save: absent, 800x600 without the mark, 800x600 marked, 1920x1080 unmarked") {
    struct Row { const char* body; long x, y; bool picked; long wantW, wantH; };
    const Row rows[] = {
        {"b FullScreen = TRUE\r\n", 800, 600, false, 0, 0},                                                   // no key: the built-in default
        {"l ResolutionX = 800\r\nl ResolutionY = 600\r\nb FullScreen = TRUE\r\n", 800, 600, false, 0, 0},     // what v0.4-beta wrote on every save
        {"l ResolutionX = 800\r\nl ResolutionY = 600\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n", 800, 600, true, 800, 600},
        {"l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb FullScreen = TRUE\r\n", 1920, 1080, false, 1920, 1080},   // harness installs store sizes without the mark
        {"l ResolutionX = 1024\r\nb FullScreen = TRUE\r\n", 1024, 600, false, 1024, 600},                            // the writer omits the value equal to its default
        {"l ResolutionY = 480\r\nb FullScreen = TRUE\r\n", 800, 480, false, 800, 480},
    };
    for (const Row& row : rows) {
        INFO(row.body);
        const std::string text = cfgWith(row.body);
        FsInstall in(text);
        CHECK(prefs.resolutionX == row.x); CHECK(prefs.resolutionY == row.y); CHECK(prefs.resolutionPicked == row.picked);
        const auto early = mc2::earlycfg::parseStartup(text);                 // the reader before the window exists
        const auto a = mc2::earlycfg::savedPick(early.width, early.height, early.picked);
        const auto b = mc2::earlycfg::savedPick(prefs.resolutionX, prefs.resolutionY, prefs.resolutionPicked);   // the reader in CPrefs::applyPrefs
        CHECK(a.w == row.wantW); CHECK(a.h == row.wantH); CHECK(b.w == a.w); CHECK(b.h == a.h);
        REQUIRE(prefs.save().has_value());                                     // load, save, load again: the same size and the same file
        CHECK(FsInstall::readText() == text);
        const CPrefs again = FsInstall::reload();
        const auto c = mc2::earlycfg::savedPick(again.resolutionX, again.resolutionY, again.resolutionPicked);
        CHECK(c.w == a.w); CHECK(c.h == a.h);
    }
}

TEST_CASE("FullscreenRes/a stored 800x600 starts at desktop size and a picked 800x600 starts at 800x600") {
    {
        FsInstall in(cfgWith("l ResolutionX = 800\r\nl ResolutionY = 600\r\nb FullScreen = TRUE\r\n"));
        FsRun run; run.boot(); run.applyPrefs();
        CHECK(run.drawW() == 3840u); CHECK(run.reports == 0);
    }
    {
        FsInstall in(cfgWith("l ResolutionX = 800\r\nl ResolutionY = 600\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
        FsRun run; run.boot(); run.applyPrefs();
        CHECK(run.drawW() == 800u); CHECK(run.drawH() == 600u); CHECK(run.reports == 0);
    }
}

TEST_CASE("FullscreenRes/BH-2a: a picked fullscreen resolution survives a restart") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();      // the window is created fullscreen: the replay is not where the mode gets applied
    CHECK(run.drawW() == 1920u); CHECK(run.drawH() == 1080u); CHECK(run.sdl.full); CHECK(run.envFull);
}

TEST_CASE("FullscreenRes/BH-2b: resolution and FULLSCREEN picked together reach the display, and survive the restart") {
    FsInstall in(cfgWith("b FullScreen = FALSE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();
    run.optionsApply(1920, 1080, true);
    CHECK(run.drawW() == 1920u); CHECK(run.drawH() == 1080u); CHECK(run.sdl.full); CHECK(run.envFull);
    prefs = CPrefs{}; REQUIRE(prefs.load() == 0);   // restart
    FsRun again; again.boot(); again.applyPrefs();
    CHECK(again.drawW() == 1920u); CHECK(again.drawH() == 1080u); CHECK(again.sdl.full);
}

TEST_CASE("FullscreenRes/BH-2c: re-entering fullscreen does not use the previous exclusive size") {
    FsInstall in(cfgWith("b FullScreen = FALSE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();
    run.optionsApply(1920, 1080, true);
    CHECK(run.drawW() == 1920u);
    run.optionsApply(1920, 1080, false);
    run.optionsApply(2560, 1440, true);
    CHECK(run.drawW() == 2560u); CHECK(run.drawH() == 1440u); CHECK(run.sdl.full);
}

TEST_CASE("FullscreenRes/a saved size missing from the mode list: the boot shows desktop size and options.cfg stops holding the refused size") {
    FsInstall in(cfgWith("l ResolutionX = 1600\r\nl ResolutionY = 900\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.boot();
    CHECK(run.fs.relay.startup.pending);        // the hidden window reported 1600x900; the verify after the show read the real desktop size
    run.applyPrefs();                        // the replay finds the window already fullscreen and skips the entry; the hook delivers the held failure
    CHECK_FALSE(run.fs.relay.startup.pending);
    CHECK(run.reports == 1);
    CHECK(prefs.resolutionX == 3840); CHECK(prefs.resolutionY == 2160);
    const CPrefs onDisk = FsInstall::reload();
    CHECK(onDisk.resolutionX == 3840); CHECK(onDisk.resolutionY == 2160);   // the saved file no longer holds the refused size
    CHECK(run.drawW() == 3840u);
}

TEST_CASE("FullscreenRes/a listed size the driver refuses when the window is shown: desktop fullscreen, the refused size is not kept") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.sdl.refuseExclusiveOnShow = true; run.boot(); run.applyPrefs();
    CHECK(run.sdl.full); CHECK(run.drawW() == 3840u);
    CHECK(FsInstall::reload().resolutionX == 3840);
}

TEST_CASE("FullscreenRes/a mode SDL refuses is restored in preferences and in options.cfg, also after a restart") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();
    run.sdl.refuseSet = true;
    CHECK_FALSE(run.optionsApply(2560, 1440, true));
    CHECK(run.drawW() == 1920u); CHECK(prefs.resolutionX == 1920);
    CHECK(FsInstall::reload().resolutionX == 1920); CHECK(FsInstall::reload().resolutionY == 1080);
    prefs = CPrefs{}; REQUIRE(prefs.load() == 0);
    FsRun restart; restart.boot(); restart.applyPrefs();
    CHECK(restart.drawW() == 1920u);
}

TEST_CASE("FullscreenRes/an advertised mode the driver rejects: still fullscreen at the working size, and the next entry retries the working size") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();
    run.sdl.rejectsWidth = 2560;
    CHECK_FALSE(run.optionsApply(2560, 1440, true));
    CHECK(run.sdl.full); CHECK(run.drawW() == 1920u); CHECK(run.drawH() == 1080u);
    CHECK(prefs.resolutionX == 1920); CHECK(FsInstall::reload().resolutionX == 1920);
    run.sdl.rejectsWidth = 0;
    run.toggle(false); run.toggle(true);
    CHECK(run.drawW() == 1920u); CHECK(run.sdl.full);
}

TEST_CASE("FullscreenRes/a failed entry never saves the window's size as the resolution, and the saved FullScreen setting stays") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.sdl.refuseFullscreen = true; run.sdl.winW = 1412; run.sdl.winH = 803;
    run.boot(true); run.applyPrefs();        // windowed start, the replay asks for fullscreen and the display refuses
    CHECK_FALSE(run.sdl.full); CHECK_FALSE(run.envFull);
    CHECK(prefs.resolutionX == 1920); CHECK(prefs.resolutionY == 1080);
    const CPrefs onDisk = FsInstall::reload();
    CHECK(onDisk.resolutionX == 1920); CHECK(onDisk.resolutionY == 1080); CHECK(onDisk.fullScreen);
}

TEST_CASE("FullscreenRes/a deferred entry (apply_pending_fullscreen) enters at the saved size; one that fails reconciles Environment.fullScreen") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    {
        FsRun run;
        run.boot(true); run.installHook(); run.envFull = true;   // a windowed start whose fullscreen request waits for the foreground
        CHECK_FALSE(run.sdl.full);
        CHECK(run.controlled([](auto& c) { return c.applyPending(); }));
        CHECK(run.sdl.full); CHECK(run.drawW() == 1920u); CHECK(run.drawH() == 1080u); CHECK(run.envFull);
    }
    {
        FsRun run; run.sdl.refuseFullscreen = true;
        run.boot(true); run.installHook(); run.envFull = true;
        CHECK_FALSE(run.controlled([](auto& c) { return c.applyPending(); }));
        CHECK_FALSE(run.envFull);
        CHECK(prefs.resolutionX == 1920);
    }
}

TEST_CASE("FullscreenRes/a size the display does not offer enters at the desktop size and is not kept") {
    FsInstall in(cfgWith("b FullScreen = FALSE\r\n"));
    FsRun run; run.sdl.has1440 = false; run.boot(); run.applyPrefs();
    run.optionsApply(2560, 1440, true);
    CHECK(run.drawW() == 3840u);
    CHECK(prefs.resolutionX == 3840); CHECK(FsInstall::reload().resolutionX == 3840);
}

TEST_CASE("FullscreenRes/a canvas request never reaches the fullscreen surface or the saved size") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();
    const fsm::ScreenModePlan p = fsm::planScreenMode(true, false, 800, 600, 800, 600);   // the 800x600 canvas the menus send: no physical request, so no resize_window
    CHECK(p.physW == 0);
    CHECK(run.drawW() == 1920u); CHECK(prefs.resolutionX == 1920);
}

TEST_CASE("FullscreenRes/a refused size is dropped only while the setting still holds it") {
    FsInstall in(cfgWith("l ResolutionX = 2560\r\nl ResolutionY = 1440\r\nb ResolutionPicked = TRUE\r\n"));
    CHECK_FALSE(prefs.dropRefusedSize(1920, 1080, 3840, 2160));   // a later pick is not overwritten
    CHECK(prefs.resolutionX == 2560);
    CHECK_FALSE(prefs.dropRefusedSize(2560, 1440, 0, 0));         // a window that is not fullscreen reports no size
    CHECK(FsInstall::reload().resolutionX == 2560);
    CHECK(prefs.dropRefusedSize(2560, 1440, 1920, 1080));
    CHECK(FsInstall::reload().resolutionX == 1920);
}

TEST_CASE("FullscreenRes/an options apply the driver rejects, whose rollback cannot re-enter fullscreen, reports no window size and keeps no leave size") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();
    run.sdl.winW = 1412; run.sdl.winH = 803;
    run.sdl.rejectsWidth = 2560; run.sdl.refuseFullscreen = true;   // the apply fails and the rollback cannot put the window back
    CHECK_FALSE(run.optionsApply(2560, 1440, true));
    CHECK_FALSE(run.sdl.full);
    CHECK(prefs.resolutionX == 2560); CHECK(prefs.resolutionY == 1440);               // the pick stays (no size is known); never the window's 1412x803
    CHECK(FsInstall::reload().resolutionX == 2560);
    CHECK(run.fs.leaveW == 0); CHECK(run.fs.leaveH == 0);                                    // the refused size is not kept for the next leave
    run.sdl.refuseFullscreen = false; run.sdl.rejectsWidth = 0;
    run.toggle(true); run.toggle(false);
    CHECK(run.sdl.winW != 2560u);
}

TEST_CASE("FullscreenRes/a size picked while fullscreen reaches the window when it leaves fullscreen, and only then") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.boot(); run.applyPrefs();
    run.sdl.winW = 1000; run.sdl.winH = 500;
    CHECK(run.optionsApply(1280, 720, true));
    CHECK(run.fs.leaveW == 1280u); CHECK(run.sdl.winW != 1280u);        // still fullscreen: SDL would drop a size set now
    run.toggle(false);
    CHECK(run.sdl.winW == 1280u); CHECK(run.sdl.winH == 720u);
    CHECK(run.fs.leaveW == 0u);
}

TEST_CASE("FullscreenRes/a display size the mode list lacks is reported to the saved-setting hook by the controller's own request") {
    FsInstall in(cfgWith("l ResolutionX = 1920\r\nl ResolutionY = 1080\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n"));
    FsRun run; run.sdl.has1440 = false; run.boot(); run.applyPrefs();
    CHECK_FALSE(run.optionsApply(2560, 1440, true));
    CHECK(run.reports == 1);
    CHECK(prefs.resolutionX == 1920);
}

// The unit binary cannot link the renderer or the game's prefs.cpp, so the lines that connect them to the code above are pinned in the source text.
namespace {
std::string sourceOf(const char* rel) {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/" + rel, std::ios::binary);
    REQUIRE(in.good());
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string out; out.reserve(text.size());
    for (char c : text) if (c != '\r') out += c;
    return out;
}
std::string bodyOf(const std::string& text, const char* signature) {
    const size_t at = text.find(signature);
    REQUIRE(at != std::string::npos);
    const size_t end = text.find("\n}\n", at);
    REQUIRE(end != std::string::npos);
    return text.substr(at, end - at);
}
bool has(const std::string& text, const char* needle) { return text.find(needle) != std::string::npos; }
}

TEST_CASE("FullscreenRes/the game wires the tested controller and hook: the renderer's three entry points run it, the hook is installed first, the sink reports") {
    const std::string render = sourceOf("GameOS/gameos/gos_render.cpp");
    CHECK(has(bodyOf(render, "bool resize_window("), "const bool applied = ctl.resize(static_cast<unsigned>(width), static_cast<unsigned>(height), fullscreenMode);"));
    CHECK(has(bodyOf(render, "bool set_window_fullscreen("), "const bool ok = ctl.setFullscreen(wantFullscreen);"));
    CHECK(has(bodyOf(render, "void apply_pending_fullscreen("), "ctl.applyPending();"));
    CHECK(has(bodyOf(render, "HostWindow* create_window("), "if (!g_show_deferred) show_and_verify_boot(sdlWin);"));
    CHECK(has(sourceOf("GameOS/gameos/gameos_graphics_draw.cpp"), "fullscreenOk = graphics::set_window_fullscreen(win_h_, reqGotoFullscreen);"));
    CHECK(has(bodyOf(render, "void report_mode_failure("), "g_fs.reportFailure(refusedW, refusedH, drawW, drawH);"));
    CHECK(has(bodyOf(render, "void set_mode_failure_hook("), "g_fs.setModeFailureHook(hook);"));   // setHook delivers the held creation-time refusal
    CHECK(has(bodyOf(render, "void show_window("), "show_and_verify_boot("));
    CHECK(has(bodyOf(render, "HostWindow* create_window("), "show_and_verify_boot("));
    CHECK(has(bodyOf(render, "HostWindow* create_window("), "begin_fullscreen_state(sdlWin, (flags & SDL_WINDOW_FULLSCREEN) != 0, startupSize.first, startupSize.second);"));
    CHECK(has(bodyOf(render, "static void begin_fullscreen_state(SDL_Window* win, bool createdFullscreen, unsigned startupW, unsigned startupH)\n{"),
              "g_fs.createWindow(ops, createdFullscreen, startupW, startupH);"));
    CHECK(has(bodyOf(render, "void set_saved_fullscreen_size("), "g_fs.setSavedSize(w, h);"));
    CHECK(has(bodyOf(render, "static void show_and_verify_boot(SDL_Window* win)\n{"), "g_fs.showWindow(ops, createdFullscreen);"));
    // every entry point builds its controller from the one state
    CHECK(has(bodyOf(render, "bool resize_window("), "auto ctl = g_fs.controller(ops, sink);"));
    CHECK(has(bodyOf(render, "bool set_window_fullscreen("), "auto ctl = g_fs.controller(ops, sink);"));
    CHECK(has(bodyOf(render, "void apply_pending_fullscreen("), "auto ctl = g_fs.controller(ops, sink);"));
    // and no second copy of the state exists
    CHECK_FALSE(has(render, "g_savedFsW")); CHECK_FALSE(has(render, "g_windowedSizeAfterLeave")); CHECK_FALSE(has(render, "g_failures"));
    const size_t sink = render.find("struct RenderSink");
    REQUIRE(sink != std::string::npos);
    const std::string sinkText = render.substr(sink, 700);
    CHECK(has(sinkText, "void report(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH) { report_mode_failure(refusedW, refusedH, drawW, drawH); }"));
    CHECK(has(sinkText, "void setEnvironmentFullscreen(bool on) { Environment.fullScreen = on ? 1 : 0; }"));
    CHECK(has(bodyOf(render, "bool set_window_fullscreen("), "\n    return ok;"));
    CHECK(has(sourceOf("GameOS/gameos/gameos_graphics_draw.cpp"), "if (!fullscreenOk) Environment.fullScreen = graphics::is_window_fullscreen(win_h_) ? 1 : 0;"));
    const std::string prefsCpp = sourceOf("code/prefs.cpp");
    const std::string apply = bodyOf(prefsCpp, "int CPrefs::applyPrefs(");
    CHECK(apply.find("gos_SetModeFailureHook(modeFailureHook)") < apply.find("soundSystem"));   // before anything that can request a mode
    const std::string hook = bodyOf(prefsCpp, "void modeFailureHook(");
    CHECK(has(hook, "prefs.onModeFailure(refusedW, refusedH, drawW, drawH, saveSizeInRenderer);"));
    CHECK(has(prefsCpp, "void saveSizeInRenderer(unsigned w, unsigned h) { gos_SetSavedResolution(static_cast<DWORD>(w), static_cast<DWORD>(h)); }"));
    CHECK(has(apply, "handSavedSize(saveSizeInRenderer);"));   // the size every later entry applies
    const std::string capi = sourceOf("GameOS/gameos/gameos_graphics_capi.cpp");
    CHECK(has(bodyOf(capi, "gos_ApplyOptionsResolution("), "gos_SetSavedResolution(Width, Height)"));
    CHECK(has(bodyOf(capi, "void __stdcall gos_SetSavedResolution("), "graphics::set_saved_fullscreen_size(Width, Height);"));
    CHECK(has(bodyOf(capi, "void __stdcall gos_SetModeFailureHook("), "graphics::set_mode_failure_hook(hook);"));
    CHECK(has(sourceOf("GameOS/gameos/gameosmain_init.cpp"), "mc2::earlycfg::setStartupPick(cfg, envSize, Environment.screenWidth, Environment.screenHeight);"));
}

TEST_CASE("FullscreenRes/alt-tab hands the desktop its own mode back: the minimize hint is auto, not off") {
    const std::string create = bodyOf(sourceOf("GameOS/gameos/gos_render.cpp"), "HostWindow* create_window(");
    CHECK(has(create, "SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, \"auto\")"));
    CHECK_FALSE(has(create, "SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, \"0\")"));
}

TEST_CASE("FullscreenRes/the draw path does not report a mode failure itself: the controller does") {
    CHECK_FALSE(has(sourceOf("GameOS/gameos/gameos_graphics_draw.cpp"), "report_mode_failure"));
}

TEST_CASE("FullscreenRes/Options ACCEPT: the listed 800x600 chosen on a fresh install is saved with the mark and applied; accepting unchanged writes and applies nothing") {
    const std::string hiprefs = cfgWith("b FullScreen = TRUE\r\n");
    {   // the shipped file: nothing saved, the screen shows desktop size, the player picks the listed 800x600 (a different entry)
        FsInstall in(hiprefs);
        FsRun run; run.boot(); run.applyPrefs();
        CHECK(run.drawW() == 3840u);
        CHECK(run.optionsAccept(/*selected*/ 7, /*shown*/ 3, 800, 600));
        CHECK(run.drawW() == 800u); CHECK(run.drawH() == 600u);
        CHECK(prefs.resolutionPicked);
        const CPrefs onDisk = FsInstall::reload();
        CHECK(onDisk.resolutionX == 800); CHECK(onDisk.resolutionPicked);
        const auto early = mc2::earlycfg::parseStartup(FsInstall::readText());   // the writer omits values equal to the default: the mark alone is the size
        CHECK(early.width == 800); CHECK(early.height == 600);
        FsRun restart; restart.boot(); restart.applyPrefs();             // the next start honours it
        CHECK(restart.drawW() == 800u);
    }
    {   // ACCEPT with nothing changed
        FsInstall in(hiprefs);
        FsRun run; run.boot(); run.applyPrefs();
        const int modeCalls = run.sdl.setModeCalls;
        CHECK(run.optionsAccept(3, 3, 3840, 2160));
        CHECK(run.sdl.setModeCalls == modeCalls);
        CHECK(FsInstall::readText() == hiprefs);                          // no size, no mark written
    }
    {   // a v0.4-beta windowed file: its 800x600 is the window, ACCEPT unchanged leaves the window alone
        FsInstall in(cfgWith("l ResolutionX = 800\r\nl ResolutionY = 600\r\nb FullScreen = FALSE\r\n"));
        FsRun run; run.boot(); run.applyPrefs();
        const std::string text = FsInstall::readText();
        CHECK(run.optionsAccept(5, 5, 800, 600));
        CHECK(FsInstall::readText() == text);
        CHECK_FALSE(prefs.resolutionPicked);
    }
}

TEST_CASE("FullscreenRes/Options shows and compares the size in effect: desktop size only in fullscreen") {
    using mc2::earlycfg::effectivePick; using mc2::earlycfg::selectionIsPick;
    CHECK(effectivePick(0, 0, false, 3840, 2160, true).w == 3840);        // fresh install, fullscreen
    CHECK(effectivePick(800, 600, false, 3840, 2160, true).h == 2160);    // the v0.4-beta default in fullscreen
    CHECK(effectivePick(800, 600, false, 3840, 2160, false).w == 800);    // the same file windowed: the window is 800x600, not desktop size
    CHECK(effectivePick(0, 0, false, 3840, 2160, false).w == 0);          // a windowed fresh install shows no size of its own
    CHECK(effectivePick(800, 600, true, 3840, 2160, true).w == 800);
    CHECK(effectivePick(1920, 1080, false, 3840, 2160, true).w == 1920);
    CHECK(effectivePick(0, 0, false, 0, 0, true).w == 0);                 // the display is unknown: nothing to show
    CHECK_FALSE(selectionIsPick(4, 4));
    CHECK(selectionIsPick(5, 4));
    const std::string options = sourceOf("code/optionsarea.cpp");
    CHECK(has(bodyOf(options, "void OptionsGraphics::reset("), "effectivePick(newPrefs.resolutionX, newPrefs.resolutionY, newPrefs.resolutionPicked, desktopW, desktopH, newPrefs.fullScreen)"));
    CHECK(has(bodyOf(options, "void OptionsGraphics::reset("), "shownIndex ="));
    CHECK(has(bodyOf(options, "void OptionsGraphics::end("), "prefs.selectResolution(sel, shownIndex, resolutionModes[sel].xRes, resolutionModes[sel].yRes);"));
    const std::string yes = bodyOf(options, "OptionsXScreen::handleMessage(");
    CHECK(has(yes, "const auto sizeBefore = prefs.sizeFields();"));
    CHECK(has(yes, "if (static_cast<OptionsGraphics*>(tabAreas[0].get())->sizePicked || mc2::earlycfg::optionsApplyNeeded(sizeBefore, prefs.sizeFields()))\n\t\t\t\t\tgos_ApplyOptionsResolution(prefs.resolutionX, prefs.resolutionY);"));
    CHECK(has(bodyOf(options, "void OptionsGraphics::end("), "sizePicked = sel > -1 && mc2::earlycfg::selectionIsPick(sel, shownIndex);"));
    CHECK_FALSE(mc2::earlycfg::optionsApplyNeeded({1280, 800, true}, mc2::earlycfg::selectedSize({1280, 800, true}, 2, 5, 1280, 800)));
    CHECK(has(bodyOf(options, "void OptionsGraphics::reset("), "shownIndex = index;"));
    CHECK(has(bodyOf(options, "void OptionsGraphics::reset("), "resolutionList.SelectItem(index);"));
}

TEST_CASE("FullscreenRes/Options ACCEPT with nothing changed keeps a saved pick the list cannot show (2560x1440 picked, 1920x1080 display)") {
    const std::string picked = cfgWith("l ResolutionX = 2560\r\nl ResolutionY = 1440\r\nb ResolutionPicked = TRUE\r\nb FullScreen = TRUE\r\n");
    FsInstall in(picked);
    FsRun run; run.sdl.dW = 1920; run.sdl.dH = 1080; run.boot(); run.applyPrefs();
    CHECK(run.drawW() == 1920u);                       // larger than the display: desktop fullscreen, the pick is not applied or dropped
    CHECK(run.reports == 0); CHECK(prefs.resolutionX == 2560);
    const int modeCalls = run.sdl.setModeCalls;
    CHECK(run.optionsAccept(/*selected*/ 4, /*shown: the 1920x1080 entry reset() fell back to*/ 4, 1920, 1080));
    CHECK(run.sdl.setModeCalls == modeCalls);
    CHECK(prefs.resolutionX == 2560); CHECK(prefs.resolutionY == 1440);
    CHECK(FsInstall::reload().resolutionX == 2560);
}

TEST_CASE("FullscreenRes/Options: when no list entry is the size in effect, any selection is a pick (entry 0 too)") {
    using mc2::earlycfg::selectionIsPick;
    CHECK(selectionIsPick(0, -1));     // reset() found no entry: shownIndex stays -1 although entry 0 is highlighted
    CHECK_FALSE(selectionIsPick(0, 0));
    FsInstall in(cfgWith("l ResolutionX = 1000\r\nl ResolutionY = 700\r\nb FullScreen = FALSE\r\n"));   // a stored window size the display's list lacks
    FsRun run; run.boot(); run.applyPrefs();
    const std::string text = FsInstall::readText();
    CHECK(run.optionsAccept(/*selected: nothing is highlighted*/ -1, /*shown*/ -1, 0, 0));   // an unchanged ACCEPT saves and applies nothing
    CHECK(FsInstall::readText() == text); CHECK_FALSE(prefs.resolutionPicked);
    CHECK(run.optionsAccept(/*the player clicks entry 0*/ 0, /*shown*/ -1, 800, 600));
    CHECK(prefs.resolutionX == 800); CHECK(prefs.resolutionPicked);
    CHECK(FsInstall::reload().resolutionPicked);
}

TEST_CASE("Preferences/legacy renderer selects the expected bit depth")
{
    ScratchDirectory scratch;
    for (int renderer : {-1, 0, 1, 2, 3, 4}) {
        const std::string text = "FITini\n[MechCommander2]\nl Rasterizer = " +
            std::to_string(renderer) + "\nFITend\n";
        { std::ofstream file("g13_depth.cfg", std::ios::binary); file << text; REQUIRE(file.good()); }
        CPrefs settings;
        REQUIRE(settings.load("g13_depth") == 0);
        CHECK(settings.bitDepth == (renderer == 3 ? 16 : 32));
    }
}

TEST_CASE("Options/1591: a failed options.cfg save keeps the page open and says so") {
    const std::string options = sourceOf("code/optionsarea.cpp");
    const std::string yes = bodyOf(options, "OptionsXScreen::handleMessage(");
    const size_t failed = yes.find("if (!prefs.save())");
    REQUIRE(failed != std::string::npos);
    const size_t applied = yes.find("prefs.applyPrefs(0);", failed);
    REQUIRE(applied != std::string::npos);
    const std::string branch = yes.substr(failed, applied - failed);
    CHECK(has(branch, "Could not save options.cfg"));
    CHECK(has(branch, "bSaveError = true;"));
    CHECK(has(branch, "return 1;"));
    CHECK_FALSE(has(branch, "bDone = true;"));
    // What end() changed outside prefs (AI rule, live hotkeys) goes back, so a retry and CANCEL start from the opening state.
    CHECK(has(branch, "prefs = prefsBefore;"));
    CHECK(has(branch, "LogisticsData::instance->setRules(rulesBefore);"));
    CHECK(has(branch, "std::copy(commandsBefore.begin(), commandsBefore.end(), MissionInterfaceManager::getCommands());"));
    CHECK(has(branch, "tabAreas[3]->begin();"));
    CHECK(branch.find("std::copy(") < branch.find("tabAreas[3]->begin();"));   // the hotkey list is rebuilt from the player's restored keys
    CHECK(has(branch, "play.restorePreview();"));
    CHECK_FALSE(has(branch, "tabArea->begin();"));
    CHECK(has(bodyOf(options, "void OptionsXScreen::update()"), "if ( bShowWarning || bSaveError || bDone )"));
    CHECK(has(bodyOf(options, "void OptionsXScreen::update()"), "if (bSaveError) bSaveError = false;\n\t\t\telse bDone = true;"));
    CHECK(has(bodyOf(options, "void OptionsXScreen::render()"), "if ( bShowWarning || bSaveError )"));
}

TEST_CASE("Options/1591: BitDepth 0 loads as 32 and the added desktop size takes the listed modes' depth") {
    ScratchDirectory scratch;
    { std::ofstream file("g13_zero_depth.cfg", std::ios::binary); file << "FITini\n[MechCommander2]\nc BitDepth = 0\nFITend\n"; REQUIRE(file.good()); }
    CPrefs settings; REQUIRE(settings.load("g13_zero_depth") == 0); CHECK(settings.bitDepth == 32);
    { std::ofstream file("g13_24_depth.cfg", std::ios::binary); file << "FITini\n[MechCommander2]\nc BitDepth = 24\nFITend\n"; REQUIRE(file.good()); }
    CPrefs depth24; REQUIRE(depth24.load("g13_24_depth") == 0); CHECK(depth24.bitDepth == 32);
    const std::string init = bodyOf(sourceOf("code/optionsarea.cpp"), "void OptionsGraphics::init(");
    CHECK_FALSE(has(init, "{ deskW, deskH, 0 }"));
    CHECK(has(init, "resolutionModes[unique] = { deskW, deskH, listedDepth > 0 ? listedDepth : 32 };"));
    CHECK(has(init, "m.bitDepth = listed[i].bpp > 16 ? 32 : (listed[i].bpp > 0 ? 16 : 0);"));
    const std::string options = sourceOf("code/optionsarea.cpp");
    CHECK(has(bodyOf(options, "void OptionsGraphics::end("), "if (sizePicked && selectedResolution.bitDepth > 0)"));
}

TEST_CASE("Options/1591: the AI button sits under the check boxes at every size") {
    const std::string layout = bodyOf(sourceOf("code/optionsarea.cpp"), "void OptionsGamePlay::layoutSmallPage()");
    const size_t smallAt = layout.find("if (p.isSmall)"), blockEnd = layout.find("\n\t}\n", smallAt);
    REQUIRE(smallAt != std::string::npos); REQUIRE(blockEnd != std::string::npos);
    CHECK_FALSE(has(layout.substr(smallAt, blockEnd - smallAt), "button.ai"));
    CHECK(has(layout.substr(blockEnd), "relayout(*this, pre + \"button.ai\", false, [&](rl::IRect r) { r.y = 84; return r; });"));
    CHECK(has(layout.substr(blockEnd), "relayout(*this, pre + \"button.ai\", true, [&](rl::IRect r) { r.y = 84; return r; });"));
}

TEST_CASE("Options Graphics/the DEFAULT confirm box hides the ImGui panel so its buttons take clicks") {
    const std::string render = bodyOf(sourceOf("code/optionsarea.cpp"), "void OptionsGraphics::render()");
    CHECK(has(render, "else if (!resetPrompt)\n\t\tdrawPanel();"));
    CHECK(has(render, "if (resetPrompt)\n\t\tLogisticsOKDialog::instance()->render();"));
}

TEST_CASE("Options/1576: Escape in the DEFAULT question or a list, a pad rebind, a changed hotkey") {
    const std::string options = sourceOf("code/optionsarea.cpp");
    const std::string screen = bodyOf(options, "void OptionsXScreen::update()");
    CHECK(has(screen, "escapeInTab = ( curTab == 0 && static_cast<OptionsGraphics*>(tabAreas[0].get())->ownsEscape() )"));
    CHECK(has(screen, "gos_GetKeyStatus( KEY_ESCAPE ) == KEY_RELEASED && !escapeInTab"));
    CHECK(has(sourceOf("code/optionsarea.h"), "return resetPrompt || listOpen || resolutionList.IsExpanded();"));
    CHECK(has(bodyOf(options, "void OptionsGraphics::drawPanel()"), "listOpen = ImGui::IsPopupOpen("));
    CHECK(has(bodyOf(options, "void OptionsGraphics::drawPanel()"), "gpad::g_capturing = padRebind >= 0 || (gpad::g_capturing && gpad::g_heldSource >= 0);"));
    CHECK(has(options, "void OptionsGraphics::cancelCapture()"));
    CHECK(has(bodyOf(options, "OptionsXScreen::handleMessage("), "->cancelCapture();"));
    CHECK(has(bodyOf(options, "void OptionsGraphics::drawPanel()"), "accessPage = false;\n\t\t\t\t\tcancelCapture();\n\t\t\t\t}"));   // BACK ends a capture inside its braces
    CHECK(has(bodyOf(options, "void OptionsHotKeys::refreshHotKeyList()"), "setDefsListKeyboard(kListKey, false, true);"));
}

TEST_CASE("One-button dialog/its own button label survives setting only the message text") {
    const std::string dlg = sourceOf("code/logisticsdialog.cpp");
    CHECK(has(bodyOf(dlg, "LogisticsOneButtonDialog::setText( int textID, int CancelButton, int OKButton )"), "buttonLabelSet = true;"));
    CHECK(has(bodyOf(dlg, "LogisticsOneButtonDialog::setText( mc2::czstring mainText )"), "if ( !buttonLabelSet )"));
    CHECK(has(bodyOf(dlg, "void LogisticsOneButtonDialog::begin()"), "buttonLabelSet = false;"));
}

TEST_CASE("UiDefs relayout remembers and restores hasTextRect") {
    const std::string ui = sourceOf("gui/UiDefs.cpp");
    CHECK(has(ui, "e.hasTextRect0 = e.hasTextRect;"));
    CHECK(has(ui, "e.hasTextRect = e.hasTextRect0;"));
}

TEST_CASE("Options hotkeys warn that a bare digit already selects a unit group") {
    const std::string update = bodyOf(sourceOf("code/optionsarea.cpp"), "void OptionsHotKeys::update()");
    CHECK(has(update, "bareKey >= KEY_0 && bareKey <= KEY_9"));
    CHECK(has(update, "This digit already selects a unit group. Bind it anyway?"));
}

TEST_CASE("Options hotkeys refuse a hidden-alias duplicate before the swap question, and the first launch keeps saved object toggles") {
    const std::string update = bodyOf(sourceOf("code/optionsarea.cpp"), "void OptionsHotKeys::update()");
    const auto alias = update.find("hiddenAliasDuplicates"), ask = update.find("Swap the two keys?");
    REQUIRE((alias != std::string::npos && ask != std::string::npos));
    CHECK(alias < ask);   // the swap dialog cannot commit a duplicate action and chord
    // Pause on B, Select Visible on P, then Select Visible to B: the swap sends Pause to its free default, so only that one destination is checked.
    CHECK(has(update, "swapPartnerDestinationOf( MissionInterfaceManager::getOldKeys()[pOther->getCommand()], pItem->getHotKey(), rowKeys )"));
    CHECK_FALSE(has(update, "|| hiddenAliasDuplicates( pOther->getCommand(), MissionInterfaceManager::getOldKeys()"));
    const std::string options = sourceOf("code/optionsarea.cpp");
    const auto dest = bodyOf(options, "static long swapPartnerDestinationOf(");
    CHECK(has(dest, "return partnerDefault;"));
    CHECK(has(dest, "return editedKey;"));
    const std::string pick = bodyOf(sourceOf("code/prefs_io.cpp"), "void CPrefs::autoPickGraphics()");
    CHECK(has(pick, "cfg::get(sourceText_, \"Shadows\")"));   // Options ACCEPT writes a toggle with no render key: the pick must not undo it
    const std::string apply = bodyOf(sourceOf("code/prefs.cpp"), "int CPrefs::applyPrefs(");
    CHECK(has(apply, "prefs.sourceText_.empty()"));   // a Video-card-only first save creates options.cfg without the graphics keys
}

TEST_CASE("Options/1674: page layout runs only when size, text size or elements change") {
    const std::string options = sourceOf("code/optionsarea.cpp");
    CHECK(has(bodyOf(options, "void OptionsAudio::render()"), "if (layoutCacheNeeds(*this, cache, p))"));
    CHECK(has(bodyOf(options, "void OptionsGamePlay::render()"), "if (layoutCacheNeeds(*this, cache, p))"));
    CHECK(has(bodyOf(options, "void OptionsHotKeys::render()"), "if (layoutCacheNeeds(*this, cache, p))"));
    const std::string needs = bodyOf(options, "bool layoutCacheNeeds(");
    CHECK(has(needs, "c.textScale != ts"));
    CHECK(has(needs, "c.drawW != p.drawW"));
    CHECK(has(needs, "getDefsElementPageRect(c.stampKey"));
    CHECK(has(needs, "getDefsElementBaseRect(c.stampKey"));
}

TEST_CASE("Options text keys: unquotedText keeps a typed hyphen and an inner quote") {
    std::string out;
    CHECK(mc2::options::unquotedText("\"-\"", out)); CHECK(out == "-");
    CHECK(mc2::options::unquotedText(" \"DELL 27\"\" \r\n", out)); CHECK(out == "DELL 27\"");
    CHECK(mc2::options::unquotedText("\"\"", out)); CHECK(out.empty());
    CHECK_FALSE(mc2::options::unquotedText("plain", out));
}

