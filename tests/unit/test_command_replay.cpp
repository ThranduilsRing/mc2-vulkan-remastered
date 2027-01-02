#include "doctest.h"
#include "command_replay.h"
#include "appearance_rng.h"
#include "sim_code_identity.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/own/MC2_REPLAY_KEEP.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

// The platform RNG is not linked into the standalone tier.
std::uint32_t mc2GetSimRngState() { return 123; }

namespace {
struct ReplayEnvironment {
    std::filesystem::path path = std::filesystem::temp_directory_path() / "mc2-unit-command-replay.txt";
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_RECORD"> emptyRecord{""};
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_PLAY"> emptyPlay{""};
    mc2::gate::ScopedOverride<"MC2_REPLAY_CONTENT"> content{"unit-mission-mod-fingerprint"};
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> ticks{"2"};
    std::optional<mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_RECORD">> recorder;
    std::optional<mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_PLAY">> player;
    ReplayEnvironment() {
        mc2_anim_rng::reseed(123);
    }
    void recording() { recorder.emplace(path.string().c_str()); }
    void playing() { recorder.reset(); player.emplace(path.string().c_str()); }
    ~ReplayEnvironment() {
        recorder.reset(); player.reset();
        mc2::replay::setIdentity({});
        mc2::replay::begin("unit", 123);
        std::filesystem::remove(path);
    }
};
struct Permit : mc2::sim::OrderAdmissionValidator {
    bool permitted(const mc2::sim::OrderSource&, const mc2::sim::OrderEnvelope&) const override { return true; }
};
}

TEST_CASE("command replay blocks fixture mutations only during recording") {
    for (const auto command : {"teleport 512 -2450 -5500", "spawn clone 0 0", "freeze_movers on",
                               "freeze_movers", "force_state 512 sensor 4", "time_scale 2", "end_mission win",
                               "equipment_probe 0 0 0 1 0", "bench_freeze 1", "animate 512 damaged",
                               "airstrike 0 0", "support repair", "tree_fall 0 0", "bench_attack",
                               "toggle_pause", "press dialog.YES", "future_fixture 1"}) {
        CAPTURE(command);
        CHECK(mc2::replay::blocksFixtureMutation(command, true));
        CHECK_FALSE(mc2::replay::blocksFixtureMutation(command, false));
    }
    for (const auto command : {"select all", "order move 0 0", "order attack 513", "order jump 0 0",
                               "order hold_fire", "order powerup", "order powerdown", "order withdraw", "status",
                               "list", "unit 512", "mission_status", "light_state", "camera 0 0",
                               "camera_follow 512", "debugview off", "screenshot proof"}) {
        CAPTURE(command);
        CHECK_FALSE(mc2::replay::blocksFixtureMutation(command, true));
    }
}

TEST_CASE("command replay fixture refusal permanently fails recording without a success footer") {
    ReplayEnvironment fixture;
    fixture.recording();
    mc2::replay::begin("unit", 123);
    mc2::replay::hashes(1, {1,2,3,4,5});
    mc2::replay::failRecording("equipment_probe");
    mc2::replay::hashes(2, {1,2,3,4,5});
    CHECK(mc2::replay::failed());
    CHECK_FALSE(mc2::replay::complete());
    CHECK(mc2::replay::active()); // Subsequent fixtures remain guarded until shutdown.
    std::ifstream file(fixture.path);
    const std::string text{std::istreambuf_iterator<char>(file), {}};
    CHECK(text.find("\nE ") == std::string::npos);
    CHECK(text.find("\nH 2 ") == std::string::npos);
}

TEST_CASE("command replay preserves accepted ingress tick identity and detects subsystem divergence") {
    using namespace mc2::sim;
    ReplayEnvironment fixture;
    fixture.recording();
    mc2::replay::begin("unit", 123);
    TacticalOrderQueue original;
    REQUIRE(original.registerSource({7, SourceKind::UI}));
    OrderEnvelope command;
    command.sourceId = 7;
    command.issuer = CommanderId{0};
    command.recipients = {{42, 3}};
    command.payload.kind = OrderKind::Stop;
    command.payload.orderId = 1;
    Permit permit;
    REQUIRE(mc2::replay::submit(original, command, permit));
    CHECK_FALSE(mc2::replay::submit(original, command, permit)); // rejected duplicates are absent from the recording
    const std::array<std::uint64_t, 5> first{11,22,33,44,55}, second{12,23,34,45,56};
    mc2::replay::hashes(1, first);
    CHECK_FALSE(mc2::replay::complete());
    mc2::replay::hashes(2, second);
    CHECK(mc2::replay::complete());
    fixture.playing();
    mc2::replay::begin("unit", 123);
    TacticalOrderQueue replay;
    mc2::replay::pump(replay, permit);
    const auto batch = replay.beginTick(1);
    REQUIRE(batch);
    REQUIRE(batch->size() == 1);
    CHECK(batch->front().recipients == command.recipients);
    CHECK(batch->front().sourceId == 7);
    CHECK(batch->front().applyTick == 1);
    mc2::replay::hashes(1, first);
    mc2::replay::hashes(2, second);
    CHECK(mc2::replay::complete());
    CHECK_FALSE(mc2::replay::failed());
    mc2::replay::begin("unit", 123);
    mc2::replay::hashes(1, first);
    auto changed = second; changed[3] ^= 1;
    mc2::replay::hashes(2, changed);
    CHECK(mc2::replay::failed());
    CHECK_FALSE(mc2::replay::complete());
    mc2::gate::ScopedOverride<"MC2_REPLAY_CONTENT"> changedContent{"different-mod"};
    CHECK_THROWS(mc2::replay::begin("unit", 123));
}

TEST_CASE("command replay rejects truncated recordings") {
    ReplayEnvironment fixture;
    { std::ofstream file(fixture.path); file << "MC2REPLAY 3 \"unit\" 123 123 " << mc2_anim_rng::state()
        << " \"unit-mission-mod-fingerprint\" " << MC2_SIM_CODE_HASH << "\nH 1 1 2 3 4 5\n"; }
    fixture.playing();
    CHECK_THROWS(mc2::replay::begin("unit", 123));
}

TEST_CASE("command replay rejects previous and unknown versions with a specific diagnostic") {
    ReplayEnvironment fixture;
    fixture.playing();
    for (unsigned version : {1u, 2u, 5u}) {
        { std::ofstream file(fixture.path); file << "MC2REPLAY " << version << " \"unit\" 123 123 "
            << mc2_anim_rng::state() << " \"unit-mission-mod-fingerprint\"\n"; }
        CHECK_THROWS_WITH(mc2::replay::begin("unit", 123),
            ("unsupported replay format version " + std::to_string(version) + "; expected 3 or 4").c_str());
    }
}

TEST_CASE("command replay rejects a different simulation build before admitting commands") {
    ReplayEnvironment fixture;
    { std::ofstream file(fixture.path); file << "MC2REPLAY 3 \"unit\" 123 123 " << mc2_anim_rng::state()
        << " \"unit-mission-mod-fingerprint\" " << std::string(64, '0') << "\nH 1 1 2 3 4 5\nE 0 1\n"; }
    fixture.playing();
    CHECK_THROWS_WITH(mc2::replay::begin("unit", 123), "replay simulation-code fingerprint mismatch");
    CHECK_FALSE(mc2::replay::active());
}

TEST_CASE("command replay journals pilot input rows and plays them back by tick") {
    ReplayEnvironment fixture;
    fixture.recording();
    mc2::replay::begin("unit", 123);
    mc2::replay::journalPilot(7, "11 1 3f800000 0 0 0 0");
    mc2::replay::journalPilot(9, "0 0 0 0 0 bd23d70a 0");
    mc2::replay::hashes(1, {1,2,3,4,5});
    mc2::replay::hashes(2, {1,2,3,4,6});
    CHECK(mc2::replay::complete());
    fixture.playing();
    mc2::replay::begin("unit", 123);
    REQUIRE(mc2::replay::pilotPlayback(7));
    CHECK(*mc2::replay::pilotPlayback(7) == "11 1 3f800000 0 0 0 0");
    CHECK(*mc2::replay::pilotPlayback(9) == "0 0 0 0 0 bd23d70a 0");
    CHECK_FALSE(mc2::replay::pilotPlayback(8));   // no row = idle input
}

namespace {
std::string readAll(const std::filesystem::path& path) {
    std::ifstream file(path);
    return {std::istreambuf_iterator<char>(file), {}};
}
std::string replayHeader(unsigned version) {
    std::ostringstream text;
    text << "MC2REPLAY " << version << " \"unit\" 123 123 " << mc2_anim_rng::state()
         << " \"unit-mission-mod-fingerprint\" " << MC2_SIM_CODE_HASH << '\n';
    return text.str();
}
std::array<std::uint64_t, 5> valuesAt(std::uint64_t tick) { return {tick, tick + 1, tick + 2, tick + 3, tick + 4}; }
}

TEST_CASE("command replay with no tick limit ends with the mission and a cut file still plays") {
    ReplayEnvironment fixture;
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};
    fixture.recording();
    mc2::replay::begin("unit", 123);
    for (std::uint64_t tick = 1; tick <= 3; ++tick) mc2::replay::hashes(tick, valuesAt(tick));
    CHECK_FALSE(mc2::replay::complete());
    mc2::replay::end();
    CHECK(mc2::replay::complete());
    const auto text = readAll(fixture.path);
    CHECK(text.starts_with("MC2REPLAY 4 "));
    CHECK(text.ends_with("\nE 0 3\n"));
    mc2::replay::end();
    CHECK(readAll(fixture.path) == text);
    // A crash leaves no footer and half of the last row.
    const auto last = text.rfind("H 3 ");
    { std::ofstream file(fixture.path, std::ios::trunc); file << text.substr(0, last + 6); }
    fixture.playing();
    mc2::replay::begin("unit", 123);
    mc2::replay::hashes(1, valuesAt(1));
    mc2::replay::hashes(2, valuesAt(2));
    CHECK(mc2::replay::complete());
    CHECK_FALSE(mc2::replay::failed());
    CHECK(mc2::replay::endedTruncated());
}

TEST_CASE("command replay with sparse hashes asks for those steps only") {
    constexpr std::uint64_t every = 30;
    ReplayEnvironment fixture;
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_HASH_EVERY"> sparse{"30"};
    const auto run = [&] {
        std::vector<std::uint64_t> wanted;
        for (std::uint64_t tick = 1; tick <= 2 * every; ++tick)
            if (mc2::replay::wantsHashes(tick)) { wanted.push_back(tick); mc2::replay::hashes(tick, valuesAt(tick)); }
        return wanted;
    };
    const std::vector<std::uint64_t> expected{every, 2 * every};
    CHECK_FALSE(mc2::replay::wantsHashes(every));   // no session
    fixture.recording();
    mc2::replay::begin("unit", 123);
    CHECK(run() == expected);
    mc2::replay::end();
    fixture.playing();
    mc2::replay::begin("unit", 123);
    CHECK(run() == expected);
    CHECK(mc2::replay::complete());
    CHECK_FALSE(mc2::replay::failed());
    mc2::replay::begin("unit", 123);
    CHECK(mc2::replay::wantsHashes(every));
    CHECK_FALSE(mc2::replay::wantsHashes(every + 1));   // the checkpoint step went by without a hash
    CHECK(mc2::replay::failed());
}

TEST_CASE("command replay at the default gates writes the version 3 bytes") {
    ReplayEnvironment fixture;
    fixture.recording();
    mc2::replay::begin("unit", 123);
    mc2::replay::hashes(1, {11, 22, 33, 44, 55});
    mc2::replay::hashes(2, {12, 23, 34, 45, 56});
    CHECK(readAll(fixture.path) == replayHeader(3) + "H 1 b 16 21 2c 37\nH 2 c 17 22 2d 38\nE 0 2\n");
}

TEST_CASE("command replay version 4 skips unknown metadata rows and refuses unknown row kinds") {
    ReplayEnvironment fixture;
    fixture.playing();
    { std::ofstream file(fixture.path); file << replayHeader(4) << "H 1 1 2 3 4 5\nX 1\nE 0 1\n"; }
    CHECK_THROWS(mc2::replay::begin("unit", 123));
    { std::ofstream file(fixture.path); file << replayHeader(4) << "M future thing\nH 1 1 2 3 4 5\nE 0 1\n"; }
    CHECK_NOTHROW(mc2::replay::begin("unit", 123));
    mc2::replay::hashes(1, {1, 2, 3, 4, 5});
    CHECK(mc2::replay::complete());
    CHECK_FALSE(mc2::replay::endedTruncated());
}

namespace {
// A file recorded with marks: checkpoints 6..9, "support" three times (twice at 7, once at 9).
void recordMarked(ReplayEnvironment& fixture) {
    fixture.recording();
    mc2::replay::begin("unit", 123);
    mc2::replay::hashes(6, valuesAt(6));
    mc2::replay::hashes(7, valuesAt(7));
    mc2::replay::unrecorded("support");
    mc2::replay::unrecorded("support");
    mc2::replay::hashes(8, valuesAt(8));
    mc2::replay::hashes(9, valuesAt(9));
    mc2::replay::unrecorded("support");
}
void playMarked(ReplayEnvironment& fixture, std::uint64_t changedAt) {
    fixture.playing();
    mc2::replay::begin("unit", 123);
    for (std::uint64_t tick = 6; tick <= 9 && !mc2::replay::complete() && !mc2::replay::failed(); ++tick) {
        auto values = valuesAt(tick);
        if (tick == changedAt) ++values[1];
        mc2::replay::hashes(tick, values);
    }
}
}

TEST_CASE("command replay writes one row per unrecorded word and counts the calls") {
    ReplayEnvironment fixture;
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};
    mc2::replay::unrecorded("support");   // no session: nothing
    CHECK(mc2::replay::unrecordedSummary() == "none");
    recordMarked(fixture);
    CHECK(mc2::replay::unrecordedSummary() == "support:3");
    mc2::replay::end();
    const auto text = readAll(fixture.path);
    const auto row = text.find("U 7 support\n");
    REQUIRE(row != std::string::npos);
    CHECK(text.find("U ", row + 1) == std::string::npos);
    CHECK(row > text.find("H 7 "));
}

TEST_CASE("command replay is exact up to the first unrecorded action") {
    ReplayEnvironment fixture;
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};
    recordMarked(fixture);
    mc2::replay::end();
    playMarked(fixture, 6);
    CHECK(mc2::replay::failed());
    CHECK_FALSE(mc2::replay::inexact());
    playMarked(fixture, 8);
    CHECK_FALSE(mc2::replay::failed());
    CHECK(mc2::replay::inexact());
    CHECK(mc2::replay::complete());
    playMarked(fixture, 0);
    CHECK_FALSE(mc2::replay::failed());
    CHECK_FALSE(mc2::replay::inexact());
    CHECK(mc2::replay::complete());
}

TEST_CASE("command replay playback is not marked") {
    ReplayEnvironment fixture;
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};
    recordMarked(fixture);
    mc2::replay::end();
    const auto before = readAll(fixture.path);
    fixture.playing();
    mc2::replay::begin("unit", 123);
    mc2::replay::unrecorded("debug");
    CHECK(mc2::replay::unrecordedSummary() == "none");
    for (std::uint64_t tick = 6; tick <= 9; ++tick) mc2::replay::hashes(tick, valuesAt(tick));
    CHECK(mc2::replay::complete());
    CHECK_FALSE(mc2::replay::failed());
    CHECK(readAll(fixture.path) == before);
}

TEST_CASE("every action the recording cannot repeat holds its call") {
    struct Site { const char* file; const char* definition; const char* word; };
    const Site sites[] = {
        {"missiongui_orders.cpp", "int MissionInterfaceManager::bigAirStrike()", "airstrike"},
        {"missiongui_orders.cpp", "int MissionInterfaceManager::smlAirStrike()", "airstrike"},
        {"missiongui_orders.cpp", "int MissionInterfaceManager::snsAirStrike()", "airstrike"},
        {"missiongui_orders.cpp", "bool MissionInterfaceManager::makePatrolPath()", "patrol"},
        {"missiongui_orders.cpp", "void MissionInterfaceManager::makeForceGroup(", "group"},
        {"missiongui_support.cpp", "bool MissionInterfaceManager::requestPlayerSupport(", "support"},
        {"controlgui_vehicle.cpp", "void ControlGui::handleVehicleClick(", "vehicle"},
        {"controlgui_vehicle.cpp", "void ControlGui::setVehicleCommand(", "vehicle"},
        {"missiongui_debugkeys.cpp", "void MissionInterfaceManager::doGuardTower()", "tower"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::rotateObjectLeft", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::rotateObjectRight", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::cullPathAreas", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::zeroHPrime", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::calcValidAreaTable", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::teleport", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::brainDead", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::goalPlan", "debug"},
        {"missiongui_debugkeys.cpp", "int MissionInterfaceManager::enemyGoalPlan", "debug"},
        {"missiongui_debugkeys.cpp", "void damageObject (", "debug"},
        {"ablmc2_camera.cpp", "void execGetCameraPosition", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraGoalPosition", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraRotation", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraGoalRotation", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraZoom", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraGoalZoom", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraVelocity", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraGoalVelocity", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execGetCameraLookObject", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execAnimationCallout", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execInCallout", "scriptcamera"},
        {"ablmc2_camera.cpp", "void execIsPlayingVoiceOver", "scriptcamera"},
        {"ablmc2_objects.cpp", "void execGetCurrentMusicId", "scriptcamera"},
    };
    for (const auto& site : sites) {
        INFO(site.file << ": " << site.definition);
        const auto text = readAll(std::filesystem::path(MC2_REPO_ROOT) / "code" / site.file);
        const auto start = text.find(site.definition);
        REQUIRE(start != std::string::npos);
        const auto end = text.find("\n}", start);
        REQUIRE(end != std::string::npos);
        CHECK(text.substr(start, end - start).find(std::string("unrecorded(\"") + site.word + "\")") != std::string::npos);
    }
}

namespace {
struct Here { std::string rules = "1", settings = "none", match = "difficulty=1 ammo=0"; std::filesystem::path directory; };
void useIdentity(const Here& here) {
    mc2::replay::Identity identity;
    identity.content = [] { return std::string("engine-digest"); };
    identity.rows = [here] {
        return std::vector<std::pair<std::string, std::string>>{{"release", "0.1"}, {"commit", "abcdef012345"},
            {"rules", here.rules}, {"family", "1"}, {"settings", here.settings}, {"match", here.match}};
    };
    identity.directory = [here] { return here.directory; };
    mc2::replay::setIdentity(identity);
}
// Records two steps with the identity of `Here{}` and returns the file's text.
std::string recordBattle(ReplayEnvironment& fixture, std::string_view start = "mission") {
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};
    useIdentity({});
    fixture.recording();
    mc2::replay::begin("unit", 123, start);
    for (std::uint64_t tick = 1; tick <= 2; ++tick) mc2::replay::hashes(tick, valuesAt(tick));
    mc2::replay::end();
    return readAll(fixture.path);
}
void replaceRow(std::string& text, std::string_view from, std::string_view to) {
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
}
void playText(ReplayEnvironment& fixture, const std::string& text) {
    { std::ofstream file(fixture.path, std::ios::trunc); file << text; }
    fixture.playing();
    mc2_anim_rng::reseed(123);
}
}

TEST_CASE("command replay writes the seven header rows and names the first difference on playback") {
    ReplayEnvironment fixture;
    const auto text = recordBattle(fixture);
    for (const auto key : {"M release ", "M commit ", "M rules ", "M family ", "M settings ", "M match ", "M start mission\n"})
        CHECK(text.find(key) != std::string::npos);
    playText(fixture, text);
    CHECK_NOTHROW(mc2::replay::begin("unit", 123));
    auto changed = text;
    replaceRow(changed, "M rules 1", "M rules 2");
    playText(fixture, changed);
    CHECK_THROWS_WITH(mc2::replay::begin("unit", 123), "replay not comparable: rules recorded=2 here=1");
    // Settings and match differ together: the fixed order names settings.
    changed = text;
    replaceRow(changed, "M settings none", "M settings MC2_X=1;");
    replaceRow(changed, "M match difficulty=1", "M match difficulty=2");
    playText(fixture, changed);
    CHECK_THROWS_WITH(mc2::replay::begin("unit", 123), "replay not comparable: settings recorded=MC2_X=1; here=none");
    // Release and commit are shown, never compared.
    changed = text;
    replaceRow(changed, "M release 0.1", "M release 9.9");
    playText(fixture, changed);
    CHECK_NOTHROW(mc2::replay::begin("unit", 123));
}

TEST_CASE("command replay plays a file that says unknown-company") {
    ReplayEnvironment fixture;
    const auto text = recordBattle(fixture, "unknown-company");
    playText(fixture, text);
    REQUIRE_NOTHROW(mc2::replay::begin("unit", 123));
    mc2::replay::hashes(1, valuesAt(1));
    mc2::replay::hashes(2, valuesAt(2));
    CHECK(mc2::replay::complete());
    CHECK_FALSE(mc2::replay::failed());
}

TEST_CASE("command replay writer refuses a header value that holds a path") {
    ReplayEnvironment fixture;
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};   // version 4 is the file that has header rows
    for (const auto* value : {"C:\\Users\\x", "a/b", "C:/x", "one\ntwo"}) {
        CAPTURE(value);
        Here here; here.settings = value;
        useIdentity(here);
        fixture.recording();
        CHECK_THROWS_AS(mc2::replay::begin("unit", 123), std::logic_error);
    }
}

TEST_CASE("command replay battle recorder keeps the newest files and leaves others alone") {
    ReplayEnvironment fixture;
    const auto root = std::filesystem::temp_directory_path() /
        ("mc2-unit-battles-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto directory = root / "replays";
    std::filesystem::create_directories(directory);
    const auto now = std::filesystem::file_time_type::clock::now();
    const auto slurp = [](const std::filesystem::path& file) {
        std::ifstream in(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto battle = [&](int k) { return directory / ("battle-" + std::to_string(k) + ".mc2replay"); };
    Here here; here.directory = directory;
    useIdentity(here);
    {
        // Three battles this recorder wrote and closed, then one that never got its footer (a running or paused game).
        mc2::gate::ScopedOverride<"MC2_REPLAY_KEEP"> many{"10"};
        for (int i : {1, 2, 3}) {
            mc2::replay::begin("unit", 123);
            REQUIRE(mc2::replay::active());
            mc2::replay::end();
            REQUIRE(std::filesystem::exists(battle(i)));
        }
        mc2::replay::begin("unit", 123);
        REQUIRE(std::filesystem::exists(battle(4)));
        std::filesystem::last_write_time(battle(4), now - std::chrono::hours(200));
    }
    { std::ofstream out(directory / "notes.txt"); out << "mine"; }
    // A closed version 4 file of another recorder copied in under a battle name, the oldest of all.
    const auto friendText = slurp(battle(1));
    {
        auto text = friendText;
        const auto seed = text.find(" 123 ");
        REQUIRE(seed != std::string::npos);
        text.replace(seed, 5, " 999 ");
        std::ofstream out(battle(7), std::ios::binary);
        out << text;
    }
    std::filesystem::last_write_time(battle(7), now - std::chrono::hours(100));
    mc2::gate::ScopedOverride<"MC2_REPLAY_KEEP"> keep{"2"};
    mc2::replay::begin("unit", 123);
    CHECK(mc2::replay::active());
    CHECK(std::filesystem::exists(battle(5)));
    CHECK(std::filesystem::exists(battle(3)));
    CHECK_FALSE(std::filesystem::exists(battle(1)));
    CHECK_FALSE(std::filesystem::exists(battle(2)));
    CHECK(std::filesystem::exists(battle(4)));   // no footer
    CHECK(std::filesystem::exists(battle(7)));   // not written here
    CHECK(std::filesystem::exists(directory / "notes.txt"));
    // A battle nobody asked to record lets a fixture verb through and notes it as unrecorded.
    CHECK_FALSE(mc2::replay::blocksFixtureMutation("teleport 512 -2450 -5500", mc2::replay::active()));
    CHECK(mc2::replay::unrecordedSummary() == "fixture:1");
    mc2::replay::end();
    // A friend's battle-1 of the same mission, byte for byte what this game once wrote under that name, copied in after the
    // name was rotated away: the same header, still not ours.
    {
        std::ofstream out(battle(1), std::ios::binary);
        out << friendText;
    }
    mc2::replay::begin("unit", 123);
    REQUIRE(mc2::replay::active());
    mc2::replay::end();
    CHECK(slurp(battle(1)) == friendText);
    CHECK_FALSE(std::filesystem::exists(battle(3)));   // the oldest of this recorder's own went instead
    CHECK(std::filesystem::exists(battle(5)));
    std::filesystem::remove_all(root);
}

TEST_CASE("command replay battle recorder leaves files that came with a copied list") {
    ReplayEnvironment fixture;
    const auto stamp = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto friends = std::filesystem::temp_directory_path() / ("mc2-unit-friend-" + stamp);
    const auto mine = std::filesystem::temp_directory_path() / ("mc2-unit-mine-" + stamp);
    std::filesystem::create_directories(friends / "replays");
    std::filesystem::create_directories(mine / "replays");
    {
        // The friend's PC: three closed battles and its list.
        Here here; here.directory = friends / "replays";
        useIdentity(here);
        mc2::gate::ScopedOverride<"MC2_REPLAY_KEEP"> many{"10"};
        for (int i = 0; i < 3; ++i) {
            mc2::replay::begin("unit", 123);
            REQUIRE(mc2::replay::active());
            mc2::replay::end();
        }
    }
    // The friend's replays folder copied over, times kept, with the friend's list put in it too.
    for (const auto& entry : std::filesystem::directory_iterator(friends / "replays"))
        std::filesystem::copy_file(entry.path(), mine / "replays" / entry.path().filename(),
            std::filesystem::copy_options::overwrite_existing);
    std::filesystem::copy_file(friends / "battle-recorder.own", mine / "replays" / "battle-recorder.own");
    std::filesystem::copy_file(friends / "battle-recorder.own", mine / "replays" / "battles.own");
    Here here; here.directory = mine / "replays";
    useIdentity(here);
    mc2::gate::ScopedOverride<"MC2_REPLAY_KEEP"> keep{"2"};
    for (int i = 0; i < 3; ++i) {
        mc2::replay::begin("unit", 123);
        REQUIRE(mc2::replay::active());
        mc2::replay::end();
    }
    for (int i : {1, 2, 3})
        CHECK(std::filesystem::exists(mine / "replays" / ("battle-" + std::to_string(i) + ".mc2replay")));
    std::filesystem::remove_all(friends);
    std::filesystem::remove_all(mine);
}

TEST_CASE("command replay tells the crash module which battle file is open") {
    ReplayEnvironment fixture;
    const auto directory = std::filesystem::temp_directory_path() /
        ("mc2-unit-battle-note-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())) / "replays";
    std::filesystem::create_directories(directory);
    std::vector<std::pair<std::string, std::string>> notes;
    Here here; here.directory = directory;
    useIdentity(here);
    auto identity = mc2::replay::Identity{};
    identity.content = [] { return std::string("engine-digest"); };
    identity.directory = [directory] { return directory; };
    identity.note = [&notes](std::string_view key, std::string_view value) { notes.emplace_back(key, value); };
    mc2::replay::setIdentity(identity);
    {
        mc2::gate::ScopedOverride<"MC2_REPLAY_KEEP"> keep{"3"};
        mc2::replay::begin("unit", 123);
        REQUIRE(mc2::replay::active());
        REQUIRE(notes.size() == 1);
        CHECK(notes[0] == std::pair<std::string, std::string>{"battle_file", "replays/battle-1.mc2replay"});
        mc2::replay::end();
        REQUIRE(notes.size() == 2);
        CHECK(notes[1] == std::pair<std::string, std::string>{"battle_file", ""});
    }
    // A tool's own recording is not a player's battle: no report file.
    notes.clear();
    mc2::gate::ScopedOverride<"MC2_COMMAND_REPLAY_TICKS"> openEnd{"0"};
    fixture.recording();
    mc2::replay::begin("unit", 123);
    REQUIRE(mc2::replay::active());
    mc2::replay::end();
    CHECK(notes.empty());
    std::filesystem::remove_all(directory.parent_path());
}
