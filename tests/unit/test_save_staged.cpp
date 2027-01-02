// Staged save: a failed create, write or replace leaves the previous save byte-identical and no scratch file behind (offline).
#include "doctest.h"
#include "../../code/save_staged.h"
#include "../../code/save_intermediate.h"
#include "../../code/save_prizes.h"
#include "../../code/save_exactness.h"
#include "../../code/field_guide.h"
#include "../../Platform/FileSystem.hpp"
#include "../../Platform/NativeFile.hpp"
#include <algorithm>
#include <cstring>
#include <iterator>
#include <new>
#include <stdexcept>
#include <vector>
#include "file.h"
#include "inifile.h"
#include "packet.h"
#include "timing.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {
namespace fs = std::filesystem;

std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream o; o << f.rdbuf(); return o.str(); }

struct Fixture {
    fs::path dir = fs::temp_directory_path() / "mc2_save_staged_test";
    std::string target;
    Fixture() {
        fs::remove_all(dir);
        fs::create_directories(dir);
        target = (dir / "auto.fit").string();
        std::ofstream(target, std::ios::binary) << "PREVIOUS";
    }
    ~Fixture() { std::error_code ec; fs::remove_all(dir, ec); }

    bool run(bool canCreate, long writeRc, bool canReplace, bool closeOk = true) {
        std::ofstream out;
        return mc2::saveStaged(target,
            [&](const std::string& s) { if (!canCreate) return false; out.open(s, std::ios::binary); return out.is_open(); },
            [&]() { out << "NEWDATA"; return writeRc; },
            [&]() { out.close(); return closeOk; },
            [&](const std::string& from, const std::string& to) {
                if (!canReplace) return false;
                std::error_code ec; fs::rename(from, to, ec); return !ec; },
            [&](const std::string& s) { std::error_code ec; fs::remove(s, ec); });
    }
    bool scratchExists() const { return fs::exists(target + ".tmp"); }
};
}

TEST_CASE("save staged/write failure keeps the previous file and removes the scratch") {
    Fixture fx;
    CHECK_FALSE(fx.run(true, -1, true));
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("save staged/restore of a set-aside original: success removes the .old copy, failure keeps both") {
    Fixture fx;
    const std::string bak = fx.target + ".old";
    const auto mv = [](bool ok) { return [ok](const std::string& from, const std::string& to) {
        if (!ok) return false;
        std::error_code ec; fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec); return !ec; }; };   // copy: only remove() takes .old away
    const auto rm = [](const std::string& s) { std::error_code ec; fs::remove(s, ec); };
    fs::rename(fx.target, bak);                      // set aside, then the new file is written and fails
    std::ofstream(fx.target, std::ios::binary) << "PARTIAL";
    CHECK_FALSE(mc2::restoreSetAside(bak, fx.target, mv(false), rm));
    CHECK(slurp(fx.target) == "PARTIAL");
    CHECK(slurp(bak) == "PREVIOUS");                 // both copies stay
    CHECK(mc2::restoreSetAside(bak, fx.target, mv(true), rm));
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fs::exists(bak));
}

TEST_CASE("save staged/success replaces the target and leaves no scratch") {
    Fixture fx;
    CHECK(fx.run(true, 0, true));
    CHECK(slurp(fx.target) == "NEWDATA");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("save staged/scratch that cannot be created leaves the previous file") {
    Fixture fx;
    CHECK_FALSE(fx.run(false, 0, true));
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("save staged/replace failure keeps the previous file and removes the scratch") {
    Fixture fx;
    CHECK_FALSE(fx.run(true, 0, false));
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("save staged/close failure keeps the previous file even when write returned 0") {
    Fixture fx;
    CHECK_FALSE(fx.run(true, 0, true, false));
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

TEST_CASE("file write latch/a refused write sets writeFailed; a good create+write clears it and stays clear") {
    const std::string name = (fs::temp_directory_path() / "mc2_latch_test.fit").string();
    {
        File ro;
        unsigned char image[4] = {'a', 'b', 'c', 'd'};
        REQUIRE(ro.open(reinterpret_cast<const char*>(image), static_cast<int>(sizeof(image))) == NO_ERR);
        CHECK_FALSE(ro.writeFailed());
        CHECK(ro.write(image, 1) != 1);   // a read-only image refuses writes
        CHECK(ro.writeFailed());
        ro.close();
        CHECK(ro.writeFailed());   // sticky across close: a save reads it after close()
    }
    FitIniFile out;
    REQUIRE(out.createWithCase(name.c_str()) == NO_ERR);
    out.writeBlock("General");
    out.writeIdLong("Key", 1);
    CHECK_FALSE(out.writeFailed());
    out.close();
    CHECK_FALSE(out.writeFailed());
    std::error_code ec; fs::remove(name, ec);
}

TEST_CASE("file write latch/a write on a closed file latches and re-create resets it") {
    const std::string name = (fs::temp_directory_path() / "mc2_latch_test2.fit").string();
    FitIniFile f;
    f.writeIdLong("Key", 1);   // never opened
    CHECK(f.writeFailed());
    REQUIRE(f.createWithCase(name.c_str()) == NO_ERR);
    CHECK_FALSE(f.writeFailed());
    f.close();
    std::error_code ec; fs::remove(name, ec);
}

TEST_CASE("save staged/packet file: the staged quicksave replaces the target with decodable RAW and ZLIB packets and leaves no scratch") {
    Fixture fx;
    unsigned char raw[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    unsigned char zlibData[64];
    for (int i = 0; i < 64; ++i) zlibData[i] = static_cast<unsigned char>(i % 7);
    PacketFile pf;
    CHECK(mc2::saveStaged(fx.target,
        [&](const std::string& s) { return pf.create(s.c_str()) == NO_ERR; },
        [&]() -> long {
            pf.reserve(4);
            pf.writePacket(0, raw, sizeof(raw), STORAGE_TYPE_RAW);
            pf.writePacket(1, zlibData, sizeof(zlibData), STORAGE_TYPE_ZLIB);
            return 0; },
        [&]() { pf.close(); return !pf.writeFailed(); },
        [&](const std::string& from, const std::string& to) { return mc2::platform::ReplaceNativeFile(from, to); },
        [&](const std::string& s) { mc2::platform::RemovePath(s.c_str()); }));
    CHECK_FALSE(fx.scratchExists());
    PacketFile back;
    REQUIRE(back.open(fx.target.c_str()) == NO_ERR);
    REQUIRE(back.getNumPackets() >= 2);
    unsigned char got[64] = {};
    REQUIRE(back.seekPacket(0) == NO_ERR);
    REQUIRE(back.getPacketSize() == sizeof(raw));
    back.readPacket(0, got);
    CHECK(std::memcmp(got, raw, sizeof(raw)) == 0);
    REQUIRE(back.seekPacket(1) == NO_ERR);
    REQUIRE(back.getPacketSize() == sizeof(zlibData));
    back.readPacket(1, got);
    CHECK(std::memcmp(got, zlibData, sizeof(zlibData)) == 0);
    back.close();
}

namespace {
// Drives the production seam the way saveload.cpp does: the writer builds one intermediate, returns nonzero when it fails.
struct Fault {
    bool createFails = false, closeFails = false, reopenFails = false, shortRead = false, allocFails = false, allocThrows = false, fillThrows = false;
};

struct IntermediateRun {
    bool saved = false;
    int replaceCalls = 0;
    std::string scratchPath;
};

IntermediateRun runIntermediate(Fixture& fx, const Fault& f) {
    IntermediateRun r;
    const std::string inter = (fx.dir / "inter.fti").string();
    r.scratchPath = inter;
    std::ofstream out;
    mc2::IntermediateHooks hooks;
    if (f.allocFails) hooks.allocOk = [](std::size_t) { return false; };
    if (f.allocThrows) hooks.allocOk = [](std::size_t) -> bool { throw std::bad_alloc(); };
    if (f.reopenFails) hooks.open = [](File&, const char*) { return -1L; };
    if (f.shortRead) hooks.read = [](File& file, unsigned char* b, long n) { return file.read(b, n > 1 ? n - 1 : 0); };
    std::ofstream scratch;
    r.saved = mc2::saveStaged(fx.target,
        [&](const std::string& s) { out.open(s, std::ios::binary); return out.is_open(); },
        [&]() -> long {
            const std::string path = inter;
            auto bytes = mc2::writeIntermediate(path,
                [&] { scratch.open(inter, std::ios::binary); return !f.createFails && scratch.is_open(); },
                [&] { if (f.fillThrows) throw std::runtime_error("fill"); scratch << "INTERMEDIATE-PAYLOAD"; },
                [&] { scratch.close(); return !f.closeFails; }, hooks);
            if (!bytes) return 1;
            out << std::string(bytes->begin(), bytes->end());
            return 0; },
        [&]() { out.close(); return true; },
        [&](const std::string& from, const std::string& to) { ++r.replaceCalls; std::error_code ec; fs::rename(from, to, ec); return !ec; },
        [&](const std::string& s) { std::error_code ec; fs::remove(s, ec); });
    return r;
}

void expectRejected(const Fault& f) {
    Fixture fx;
    const auto r = runIntermediate(fx, f);
    CHECK_FALSE(r.saved);
    CHECK(r.replaceCalls == 0);
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
    CHECK_FALSE(fs::exists(r.scratchPath));
}
}

TEST_CASE("save intermediate/success writes the scratch bytes verbatim and removes both scratch files") {
    Fixture fx;
    const auto r = runIntermediate(fx, {});
    CHECK(r.saved);
    CHECK(slurp(fx.target) == "INTERMEDIATE-PAYLOAD");
    CHECK_FALSE(fx.scratchExists());
    CHECK_FALSE(fs::exists(r.scratchPath));
}
TEST_CASE("save intermediate/create failure fails the save") { expectRejected({.createFails = true}); }
TEST_CASE("save intermediate/write or close failure after close fails the save") { expectRejected({.closeFails = true}); }
TEST_CASE("save intermediate/reopen failure fails the save") { expectRejected({.reopenFails = true}); }
TEST_CASE("save intermediate/short read fails the save") { expectRejected({.shortRead = true}); }
TEST_CASE("save intermediate/allocation failure fails the save") { expectRejected({.allocFails = true}); }
TEST_CASE("save intermediate/allocation exception fails the save") { expectRejected({.allocThrows = true}); }
TEST_CASE("save intermediate/a throwing fill fails the save and removes scratch") { expectRejected({.fillThrows = true}); }

TEST_CASE("save staged/a throwing writer closes, removes the scratch and returns false") {
    Fixture fx;
    bool closed = false;
    std::ofstream out;
    bool saved = true;
    CHECK_NOTHROW(saved = mc2::saveStaged(fx.target,
        [&](const std::string& s) { out.open(s, std::ios::binary); return out.is_open(); },
        [&]() -> long { throw std::runtime_error("boom"); },
        [&]() { out.close(); closed = true; return true; },
        [&](const std::string&, const std::string&) { return true; },
        [&](const std::string& s) { std::error_code ec; fs::remove(s, ec); }));
    CHECK_FALSE(saved);
    CHECK(closed);
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK_FALSE(fx.scratchExists());
}

// Pin: Mission::save's .fti fill must keep every mission-state block. 128's first cut dropped ResourcePoints..objectives when it
// wrapped the fill in writeIntermediate, so the resaved game loaded with no parts/interface and hung (saveload:mc2_10).
TEST_CASE("save intermediate/Mission::save fti fill keeps every mission-state block") {
    const std::string src = slurp(fs::path(__FILE__).parent_path() / ".." / ".." / "code" / "saveload.cpp");
    const auto fillBeg = src.find("const auto ftiBytes = mc2::writeIntermediate");
    REQUIRE(fillBeg != std::string::npos);
    const auto fillEnd = src.find("if ( !ftiBytes )", fillBeg);
    REQUIRE(fillEnd != std::string::npos);
    const std::string fill = src.substr(fillBeg, fillEnd - fillBeg);
    for (const char* needle : {"\"MissionSettings\"", "\"ResourcePoints\"", "\"scenarioTuneNum\"", "\"OperationId\"", "\"MissionId\"",
             "\"ABLScriptHandle\"", "\"ActualTime\"", "\"RunningTime\"", "\"ScenarioTime\"", "\"DropZoneZ\"", "\"Parts\"", "\"NumParts\"",
             "parts[i].Save", "missionInterface->Save", "weather->save", "\"TheSky\"", "objectives.Save", "\"Script\""})
        CHECK_MESSAGE(fill.find(needle) != std::string::npos, "fti fill lost ", needle);
}

namespace {
// A save as PacketFile shows it to the load: packet bytes by index; a listed packet reads one byte short.
struct FakeSave {
    std::vector<std::vector<unsigned char>> packets;
    std::vector<int> shortReads;
    int current = -1;
    int getNumPackets() const { return static_cast<int>(packets.size()); }
    long seekPacket(int p) { if (p < 0 || p >= getNumPackets()) return -1; current = p; return NO_ERR; }
    long getPacketSize() const { return current < 0 ? 0 : static_cast<long>(packets[current].size()); }
    long readPacket(int p, unsigned char* out) {
        const auto& bytes = packets[p];
        std::copy(bytes.begin(), bytes.end(), out);
        const bool isShort = std::find(shortReads.begin(), shortReads.end(), p) != shortReads.end();
        return static_cast<long>(bytes.size()) - (isShort ? 1 : 0);
    }
};

std::vector<unsigned char> bytesOf(const std::string& s) { return {s.begin(), s.end()}; }

constexpr long kScriptPacket = 5;
const std::string kScript = "ABL-ENVIRONMENT";

// v1: stamp, campaign, mission .fti, clock, a move packet, ABL, logistics, mission number, END and a legacy R2 packet.
// v2: the same through END, then the section container.
FakeSave savedGame(bool v2) {
    FakeSave save;
    save.packets = {bytesOf(v2 ? "v2" : "v1"), bytesOf("campaign"), bytesOf("[MissionSettings]"), bytesOf("clock"), bytesOf("move"),
        bytesOf(kScript), bytesOf("[General]"), {1, 0, 0, 0}, {'E', 'N', 'D', 0}, bytesOf(v2 ? "sections" : "R2")};
    return save;
}

long logisticsOf(FakeSave& save, bool v2) { return v2 ? save.getNumPackets() - 1 - 3 : mc2::savedLogisticsPacket(save).value_or(-1); }

struct LoadRun { bool running = true; bool refused = false; };

// Mission::load's order on a fake running mission: stage the packets, then tear the mission down.
LoadRun runLoad(FakeSave& save, bool v2, const std::string& scratch, const mc2::IntermediateHooks& hooks = {}) {
    LoadRun r;
    mc2::stageBeforeTeardown(
        [&] { return mc2::stageLoadPackets(save, {2, kScriptPacket, logisticsOf(save, v2)}, scratch, 1u << 20, hooks).has_value(); },
        [&] { r.running = false; },
        [&] { std::error_code ec; fs::remove(scratch, ec); r.refused = true; });
    return r;
}

void expectLoadRefused(bool v2, FakeSave save, const mc2::IntermediateHooks& hooks = {}, std::string scratch = {}) {
    Fixture fx;
    if (scratch.empty()) scratch = (fx.dir / "load.abl").string();
    const auto r = runLoad(save, v2, scratch, hooks);
    CHECK(r.refused);
    CHECK(r.running);   // the running mission is still there
    CHECK_FALSE(fs::exists(scratch));
    CHECK(std::distance(fs::directory_iterator(fx.dir), fs::directory_iterator{}) == 1);   // only the fixture's own file
}

mc2::IntermediateHooks shortWrite() {
    mc2::IntermediateHooks h;
    h.write = [](File& file, const unsigned char* b, long n) {
        return file.write(const_cast<unsigned char*>(b), static_cast<size_t>(n > 1 ? n - 1 : 0)); };
    return h;
}
mc2::IntermediateHooks fullDisk() {
    mc2::IntermediateHooks h;
    h.write = [](File&, const unsigned char*, long) { return -1L; };
    return h;
}
}

TEST_CASE("MW4 route, moving focus and group orders survive FIT reload without new ABL variables") {
    Fixture fx;
    FitIniFile fit;
    mc2::FieldGuide guide;
    guide.setPoint(32, 10.25f, -75, -1, true, "Bridge");
    guide.setPoint(32, 10.25f, -75, 5, false, "Bridge");
    guide.setPoint(2, -300, 120, 2, false, "Later");
    guide.focus(32, 0);
    guide.focus(-1, 750);
    guide.modes[63] = 4002;
    REQUIRE(fit.createWithCase(fx.target.c_str()) == NO_ERR);
    guide.save(fit);
    fit.close();
    guide = {};
    REQUIRE(fit.open(fx.target.c_str(), READ, 50, true) == NO_ERR);
    guide.load(fit);
    fit.close();
    CHECK(guide.modes[63] == 4002);
    CHECK(guide.selected == 32);
    CHECK(guide.target == 750);
    CHECK_FALSE(guide.revealed(2));
    REQUIRE(guide.revealed(32));
    CHECK(guide.points.at(31).number == 5);
    CHECK(guide.points.at(31).x == 10.25f);
    CHECK(guide.points.at(31).label == "Bridge");
    REQUIRE(fit.createWithCase(fx.target.c_str()) == NO_ERR);
    fit.writeBlock("Script");
    fit.close();
    REQUIRE(fit.open(fx.target.c_str(), READ, 50, true) == NO_ERR);
    guide.load(fit);
    fit.close();
    CHECK(guide.revealed(2));
    CHECK(guide.points.empty());
    CHECK(guide.modes[63] == 0);
}

TEST_CASE("mission save keeps a one-shot prize and its original team across roster reordering") {
    struct Side { long getId() const { return 1; } } enemy;
    Side* teams[]{nullptr, &enemy};
    struct Unit {
        int id;
        bool prizeWreck = false;
        Side* prizeLossTeam = nullptr;
        int getHandle() const { return id; }
        bool isDisabled() const { return true; }
        bool isDestroyed() const { return false; }
    } prize{7, true, &enemy}, other{5};
    struct Pool {
        Unit* units[2];
        long numMechs = 2;
        Unit* getMech(long i) { return units[i]; }
    } pool{{&prize, &other}};
    Fixture fx;
    FitIniFile fit;
    REQUIRE(fit.createWithCase(fx.target.c_str()) == NO_ERR);
    mc2::save::writePrizes(fit, pool);
    fit.close();
    prize = {7};
    std::swap(pool.units[0], pool.units[1]);
    REQUIRE(fit.open(fx.target.c_str(), READ, 50, true) == NO_ERR);
    mc2::save::restorePrizes(fit, pool, teams);
    CHECK(prize.prizeWreck);
    CHECK(prize.prizeLossTeam == &enemy);
    CHECK_FALSE(other.prizeWreck);
    fit.close();
    prize = {7};
    REQUIRE(fit.createWithCase(fx.target.c_str()) == NO_ERR);
    mc2::save::writePrizes(fit, pool);
    fit.close();
    CHECK(slurp(fx.target).find("PrizeWrecks") == std::string::npos);
}

TEST_CASE("mission load staged/the logistics packet: v1 two before END past a legacy R2 packet, v2 three before the sections") {
    auto v1 = savedGame(false);
    CHECK(mc2::savedLogisticsPacket(v1) == 6);
    v1.packets.pop_back();
    CHECK(mc2::savedLogisticsPacket(v1) == 6);
    auto v2 = savedGame(true);
    CHECK(logisticsOf(v2, true) == 6);
    FakeSave none;
    none.packets = {bytesOf("v1"), bytesOf("campaign"), bytesOf("mission")};
    CHECK_FALSE(mc2::savedLogisticsPacket(none).has_value());
}

TEST_CASE("mission load staged/a good save stages every packet before teardown and writes the script whole") {
    for (const bool v2 : {false, true}) {
        Fixture fx;
        fs::create_directory(fx.dir / "SaveDir");
        const std::string scratch = (fx.dir / "SaveDir" / "load.abl").string();
        auto save = savedGame(v2);
        const auto staged = mc2::stageLoadPackets(save, {2, kScriptPacket, logisticsOf(save, v2)}, scratch, 1u << 20);
        REQUIRE(staged.has_value());
        CHECK(std::string(staged->mission.begin(), staged->mission.end()) == "[MissionSettings]");
        CHECK(std::string(staged->logistics.begin(), staged->logistics.end()) == "[General]");
        CHECK(slurp(scratch) == kScript);
        auto script = mc2::openScriptScratch(scratch.c_str());
        REQUIRE(script);
        CHECK(std::string_view(script->getFilename()).ends_with("SaveDir/load.abl"));
        script.reset();
        const auto r = runLoad(save, v2, scratch);
        CHECK_FALSE(r.refused);
        CHECK_FALSE(r.running);
    }
}

TEST_CASE("mission load staged/a short script write refuses the load before teardown, v1 and v2") {
    expectLoadRefused(false, savedGame(false), shortWrite());
    expectLoadRefused(true, savedGame(true), shortWrite());
}

TEST_CASE("mission load staged/a full disk refuses the load before teardown, v1 and v2") {
    expectLoadRefused(false, savedGame(false), fullDisk());
    expectLoadRefused(true, savedGame(true), fullDisk());
}

TEST_CASE("mission load staged/a save folder that cannot be written refuses the load before teardown, v1 and v2") {
    for (const bool v2 : {false, true}) {
        Fixture fx;
        const std::string scratch = (fx.dir / "missing" / "load.abl").string();
        expectLoadRefused(v2, savedGame(v2), {}, scratch);
    }
}

TEST_CASE("mission load staged/a short or empty packet refuses the load before teardown, v1 and v2") {
    for (const bool v2 : {false, true}) {
        for (const int packet : {2, static_cast<int>(kScriptPacket), 6}) {
            auto save = savedGame(v2);
            save.shortReads = {packet};
            expectLoadRefused(v2, save);
            save = savedGame(v2);
            save.packets[packet].clear();
            expectLoadRefused(v2, save);
        }
    }
}

namespace {
// A FIT text written by the real save helpers and read back through a FitIniFile.
struct FitRoundTrip {
    std::filesystem::path path = std::filesystem::temp_directory_path() / "mc2_1755_roundtrip.fit";
    FitIniFile out;
    FitIniFile in;
    FitRoundTrip() { REQUIRE(out.create(path.string().c_str()) == NO_ERR); out.writeBlock("MissionSettings"); }
    void reopen() { out.close(); REQUIRE(in.open(path.string().c_str()) == NO_ERR); in.seekBlock("MissionSettings"); }
    ~FitRoundTrip() { in.close(); std::error_code ec; std::filesystem::remove(path, ec); }
};
}

TEST_CASE("campaign script variables round-trip in all sixteen slots, and an older save reads all zeros") {
    int vars[16];
    for (int i = 0; i < 16; ++i) vars[i] = (i + 1) * 1000 - 7 * i;
    vars[3] = -42;
    {
        FitRoundTrip f;
        mc2::save::writeCampaignVars(f.out, vars);
        f.reopen();
        int back[16];
        std::fill(std::begin(back), std::end(back), 99);
        mc2::save::readCampaignVars(f.in, back);
        for (int i = 0; i < 16; ++i) CHECK(back[i] == vars[i]);
    }
    {
        FitRoundTrip f;   // no CampaignGlobalVars block
        f.reopen();
        int back[16];
        std::fill(std::begin(back), std::end(back), 99);
        mc2::save::readCampaignVars(f.in, back);
        for (int i = 0; i < 16; ++i) CHECK(back[i] == 0);
    }
}

TEST_CASE("scenario script state round-trips alarm, every mission value and all eight timers, and an older save keeps the live values") {
    float values[50];
    for (int i = 0; i < 50; ++i) values[i] = 0.1f * static_cast<float>(i) + 1.0f / 3.0f;
    Timer::State timers[8];
    for (int t = 0; t < 8; ++t) timers[t] = {50.1f + static_cast<float>(t) / 7.0f, 20.3f - static_cast<float>(t), t % 2 == 0, t % 3 == 0};
    timers[5].currentTime = -0.25f;
    {
        FitRoundTrip f;
        mc2::save::writeScriptState<FitIniFile, Timer::State>(f.out, true, std::span<const float>(values), std::span<const Timer::State>(timers));
        f.reopen();
        float backValues[50];
        std::fill(std::begin(backValues), std::end(backValues), -5.0f);
        Timer::State backTimers[8];
        bool alarm = false;
        REQUIRE(mc2::save::readScriptState<FitIniFile, Timer::State>(f.in, alarm, backValues, backTimers));
        CHECK(alarm);
        for (int i = 0; i < 50; ++i) CHECK(backValues[i] == values[i]);
        for (int t = 0; t < 8; ++t) {
            CHECK(backTimers[t].startTime == timers[t].startTime);
            CHECK(backTimers[t].currentTime == timers[t].currentTime);
            CHECK(backTimers[t].expired == timers[t].expired);
            CHECK(backTimers[t].updateWhilePaused == timers[t].updateWhilePaused);
        }
    }
    {
        FitRoundTrip f;   // a legacy save: no ScriptStateSaved
        f.reopen();
        float live[50];
        std::fill(std::begin(live), std::end(live), 7.5f);
        Timer::State liveTimers[8];
        liveTimers[2].currentTime = 12.0f;
        bool alarm = true;
        CHECK_FALSE(mc2::save::readScriptState<FitIniFile, Timer::State>(f.in, alarm, live, liveTimers));
        CHECK(alarm);
        CHECK(live[49] == 7.5f);
        CHECK(liveTimers[2].currentTime == 12.0f);
    }
}

TEST_CASE("scenario timer snapshot restores every field, expired, paused-updating and running alike") {
    Timer running, expired, paused;
    running.setTimer(50.1f);
    expired.setTimer(0.0f);
    paused.setTimer(12.25f);
    paused.setUpdateWhilePaused(true);
    const Timer::State a = running.snapshot(), b = expired.snapshot(), c = paused.snapshot();
    running.setTimer(1.0f);
    expired.setTimer(99.5f);
    paused.init();
    running.restore(a);
    expired.restore(b);
    paused.restore(c);
    CHECK(running.getCurrentTime() == 50.1f);
    CHECK(running.snapshot().startTime == 50.1f);
    CHECK(expired.isExpired() == b.expired);
    CHECK(running.isExpired() == a.expired);
    CHECK(expired.getCurrentTime() == 0.0f);
    CHECK(paused.getCurrentTime() == 12.25f);
    CHECK(paused.snapshot().updateWhilePaused);
    CHECK(Timer().snapshot().expired);   // a legacy save's default timer
}

TEST_CASE("Save As: raid.v2 becomes raid.v2.pak, so its .fit is raid.v2.fit; a typed .pak stays")
{
    CHECK(mc2::finalPakName("raid.v2") == "raid.v2.pak");
    CHECK(mc2::finalPakName("raid") == "raid.pak");
    CHECK(mc2::finalPakName("raid.PAK") == "raid.PAK");
}

TEST_CASE("group undo and redo: each object gets its own saved state after an overlapping move")
{
    struct Obj { std::uint64_t id; float x; std::uint64_t instanceId() const { return id; } };
    Obj a{1, -256.f}, b{2, 0.f};            // A and B after a group drag of -256 (A was at 0, B at 256)
    std::vector<float> saved{0.f, 256.f};   // the states before the move, one per object, in action order
    const std::vector<std::uint64_t> ids{1, 2};
    const auto swapAll = [&]
    {
        const auto t = mc2::targetsByInstanceId<Obj>(ids, std::vector<std::vector<Obj*>>{ { &a, &b } });
        mc2::applyToTargets(t, [&](Obj* o, size_t n) { std::swap(o->x, saved[n]); });
    };
    swapAll();   // undo
    CHECK(a.x == 0.f);
    CHECK(b.x == 256.f);
    swapAll();   // redo
    CHECK(a.x == -256.f);
    CHECK(b.x == 0.f);
    CHECK(mc2::targetsByInstanceId<Obj>({3}, std::vector<std::vector<Obj*>>{ { &a, &b } })[0] == nullptr);
}


TEST_CASE("Save As asks about a lone .fit even when the typed name was already a .pak name")
{
    CHECK(mc2::saveAsAsks(false, false, true, false));    // mc2_09.biome.pak typed, only mc2_09.biome.fit on disk
    CHECK(!mc2::saveAsAsks(false, true, false, true));   // the file dialog asked about the .pak itself
    CHECK(mc2::saveAsAsks(true, true, false, false));     // name was extended: the dialog never saw this .pak
    CHECK(mc2::saveAsAsks(false, false, false, true));   // new raid.pak, but raid.height.tga of mission raid.height is on disk
    CHECK(!mc2::saveAsAsks(false, false, false, false));
}

TEST_CASE("Save As refuses a stem ending in .tga, in any case, and nothing near it")
{
    CHECK(mc2::saveAsStemRefused("raid.height.tga"));
    CHECK(mc2::saveAsStemRefused("raid.TGA"));
    CHECK(!mc2::saveAsStemRefused("raid.tga."));
    CHECK(!mc2::saveAsStemRefused("raidtga"));
}

TEST_CASE("the .fit follows the file name's last extension, never a .pak inside the path")
{
    CHECK(mc2::finalFitName("raid.pak2.pak") == "raid.pak2.fit");
    CHECK(mc2::finalFitName("maps.pak\\raid.pak") == "maps.pak\\raid.fit");
    CHECK(mc2::finalFitName("maps.pak\\raid") == "maps.pak\\raid.fit");
}

TEST_CASE("save export/adds .fit only when no file of that name is there") {
    Fixture f;
    const fs::path bare = f.dir / "stick";
    CHECK(mc2::exportTargetFor(bare) == f.dir / "stick.fit");
    { std::ofstream(f.dir / "stick.fit", std::ios::binary) << "older"; }
    CHECK(mc2::exportTargetFor(bare).empty());
    CHECK(mc2::exportTargetFor(f.dir / "stick.fit") == f.dir / "stick.fit");
    CHECK(mc2::exportTargetFor(f.dir / "stick.sav") == f.dir / "stick.sav");
}

TEST_CASE("save export/copy is byte for byte, replaces a target whole, refuses the save itself and leaves no scratch on failure") {
    Fixture f;
    const fs::path src = f.dir / "campaign.fit";
    const std::string bytes("FITini\r\n\0binary\xff\x01", 17);
    { std::ofstream(src, std::ios::binary) << bytes; }
    const fs::path dst = f.dir / "stick.fit";
    { std::ofstream(dst, std::ios::binary) << "an older and much longer export that must go whole"; }
    CHECK(mc2::exportSaveCopy(src, dst).empty());
    CHECK(slurp(dst) == bytes);
    CHECK(slurp(src) == bytes);
    CHECK_FALSE(mc2::exportSaveCopy(src, src).empty());
    CHECK_FALSE(mc2::exportSaveCopy(src, f.dir / "." / "campaign.fit").empty());
    CHECK(slurp(src) == bytes);
    CHECK_FALSE(mc2::exportSaveCopy(src, f.dir / "missing" / "x.fit").empty());
    CHECK_FALSE(fs::exists(f.dir / "missing"));
    size_t files = 0;
    for (const auto& e : fs::directory_iterator(f.dir)) { (void)e; ++files; }
    CHECK(files == 3);   // auto.fit, campaign.fit, stick.fit: no .tmp
}

TEST_CASE("save export/a write that fails leaves no scratch") {
    Fixture f;
    const fs::path src = f.dir / "campaign.fit";
    { std::ofstream(src, std::ios::binary) << "some save bytes"; }
    const fs::path dst = f.dir / "stick.fit";
    CHECK_FALSE(mc2::exportSaveCopy(src, dst, [](std::ofstream& out) { out.setstate(std::ios::badbit); }).empty());
    CHECK_FALSE(fs::exists(dst));
    CHECK_FALSE(fs::exists(fs::path(dst) += ".mc2-export.tmp"));
}
