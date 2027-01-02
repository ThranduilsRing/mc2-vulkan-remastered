// A failing disk under the real File/PacketFile/FitIniFile writers: the latch trips, and every staged save path keeps the old file (offline).
#include "doctest.h"
#include "../../code/menu_save.h"
#include "../../code/save_staged.h"
#include "../../Platform/FileSystem.hpp"
#include "../../Platform/NativeFile.hpp"
#include "../../mclib/write_fault.h"
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include "file.h"
#include "inifile.h"
#include "packet.h"

namespace {
namespace fs = std::filesystem;

std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream o; o << f.rdbuf(); return o.str(); }

// Clears the seam on every exit so a failing row cannot poison the next one.
struct Disarm { ~Disarm() { mc2::write_fault::clear(); } };

struct Fixture {
    fs::path dir;
    std::string target;
    Fixture() {
        dir = fs::temp_directory_path() / ("mc2_write_fault_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(dir);
        target = (dir / "keep.fit").string();
        std::ofstream(target, std::ios::binary) << "PREVIOUS";
    }
    ~Fixture() { std::error_code ec; fs::remove_all(dir, ec); }
    // Only the destination may remain: no scratch of the save, no half file.
    bool onlyTargetLeft() const {
        int n = 0;
        for (const auto& e : fs::directory_iterator(dir)) { (void)e; ++n; }
        return n == 1;
    }
    bool replace(const std::string& from, const std::string& to) { return mc2::platform::ReplaceNativeFile(from, to); }
};

constexpr unsigned char kPayload[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};

enum class Arm { Never, BeforePayload, InsidePayload, BeforeClose };

// Writes one RAW packet; the fault is armed at the named point. Returns the latch after close.
bool writeOnePacket(const std::string& path, Arm arm) {
    PacketFile pf;
    REQUIRE(pf.create(path.c_str()) == NO_ERR);
    pf.reserve(2);
    if (arm == Arm::BeforePayload) mc2::write_fault::failAfter(0);
    if (arm == Arm::InsidePayload) mc2::write_fault::failAfter(sizeof(kPayload) - 1);
    unsigned char copy[sizeof(kPayload)];
    std::memcpy(copy, kPayload, sizeof(copy));
    pf.writePacket(0, copy, sizeof(copy), STORAGE_TYPE_RAW);
    const bool latchedAfterPayload = pf.writeFailed();
    if (arm == Arm::BeforeClose) { CHECK_FALSE(latchedAfterPayload); mc2::write_fault::failAfter(0); }
    pf.close();
    return pf.writeFailed();
}
}

TEST_CASE("write fault/the latch trips at 0 bytes, inside a packet and in the seek table write; unarmed it stays clear") {
    Disarm guard;
    Fixture fx;
    const std::string path = (fx.dir / "a.pak").string();
    CHECK_FALSE(writeOnePacket(path, Arm::Never));
    PacketFile back;
    REQUIRE(back.open(path.c_str()) == NO_ERR);
    REQUIRE(back.seekPacket(0) == NO_ERR);
    REQUIRE(back.getPacketSize() == sizeof(kPayload));
    unsigned char got[sizeof(kPayload)] = {};
    back.readPacket(0, got);
    CHECK(std::memcmp(got, kPayload, sizeof(kPayload)) == 0);
    back.close();
    fs::remove(path);

    CHECK(writeOnePacket(path, Arm::BeforePayload));
    mc2::write_fault::clear();
    fs::remove(path);
    CHECK(writeOnePacket(path, Arm::InsidePayload));
    mc2::write_fault::clear();
    fs::remove(path);
    CHECK(writeOnePacket(path, Arm::BeforeClose));
}

TEST_CASE("write fault/clear leaves no state behind: a fresh file written after a fault reads back") {
    Disarm guard;
    Fixture fx;
    CHECK(writeOnePacket((fx.dir / "b.pak").string(), Arm::BeforePayload));
    mc2::write_fault::clear();
    const std::string path = (fx.dir / "c.pak").string();
    CHECK_FALSE(writeOnePacket(path, Arm::Never));
    PacketFile back;
    REQUIRE(back.open(path.c_str()) == NO_ERR);
    REQUIRE(back.seekPacket(0) == NO_ERR);
    CHECK(back.getPacketSize() == sizeof(kPayload));
    back.close();
}

TEST_CASE("write fault/saveStaged over a PacketFile (the mission save) keeps the old bytes and leaves no scratch") {
    Disarm guard;
    for (const auto arm : {Arm::BeforePayload, Arm::InsidePayload, Arm::BeforeClose}) {
        Fixture fx;
        PacketFile pf;
        unsigned char copy[sizeof(kPayload)];
        std::memcpy(copy, kPayload, sizeof(copy));
        const bool saved = mc2::saveStaged(fx.target,
            [&](const std::string& s) { return pf.createWithCase(s.c_str()) == NO_ERR; },
            [&]() -> long {
                pf.reserve(2);
                if (arm == Arm::BeforePayload) mc2::write_fault::failAfter(0);
                if (arm == Arm::InsidePayload) mc2::write_fault::failAfter(sizeof(kPayload) - 1);
                pf.writePacket(0, copy, sizeof(copy), STORAGE_TYPE_RAW);
                if (arm == Arm::BeforeClose) mc2::write_fault::failAfter(0);
                return 0; },
            [&]() { pf.close(); return !pf.writeFailed(); },
            [&](const std::string& from, const std::string& to) { return fx.replace(from, to); },
            [&](const std::string& s) { mc2::platform::RemovePath(s.c_str()); });
        mc2::write_fault::clear();
        CHECK_FALSE(saved);
        CHECK(slurp(fx.target) == "PREVIOUS");
        CHECK(fx.onlyTargetLeft());
    }
}

// The campaign menu, the career autosave and the after-mission save all run a FitIniFile through this sequence; the game-specific
// writers (LogisticsData::save, the overwrite-consent and owner checks in the replace hook) are replaced by a fixed body and a plain replace.
TEST_CASE("write fault/saveLogisticsFile and saveAfterMission over a FitIniFile keep the old bytes and leave no scratch") {
    Disarm guard;
    Fixture fx;
    FitIniFile file;
    CHECK_FALSE(mc2::saveLogisticsFile(fx.target, file,
        [](FitIniFile& f) { mc2::write_fault::failAfter(0); f.writeBlock("General"); f.writeIdLong("Key", 1); return 0L; },
        [&](const std::string& from, const std::string& to) { return fx.replace(from, to); },
        [](const std::string& s) { mc2::platform::RemovePath(s.c_str()); }));
    mc2::write_fault::clear();
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK(fx.onlyTargetLeft());

    FitIniFile after;
    std::string notice;
    CHECK_FALSE(mc2::saveAfterMission(fx.target, after,
        [](FitIniFile& f) { mc2::write_fault::failAfter(0); f.writeBlock("General"); f.writeIdLong("Key", 1); return 0L; },
        [&](const std::string& from, const std::string& to) { return fx.replace(from, to); },
        [](const std::string& s) { mc2::platform::RemovePath(s.c_str()); }, notice));
    mc2::write_fault::clear();
    CHECK_FALSE(notice.empty());
    CHECK(slurp(fx.target) == "PREVIOUS");
    CHECK(fx.onlyTargetLeft());

    FitIniFile ok;
    CHECK(mc2::saveLogisticsFile(fx.target, ok,
        [](FitIniFile& f) { f.writeBlock("General"); f.writeIdLong("Key", 1); return 0L; },
        [&](const std::string& from, const std::string& to) { return fx.replace(from, to); },
        [](const std::string& s) { mc2::platform::RemovePath(s.c_str()); }));
    CHECK(slurp(fx.target) != "PREVIOUS");
    CHECK(fx.onlyTargetLeft());
}
