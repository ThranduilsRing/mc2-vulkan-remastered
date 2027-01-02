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
#include <iterator>
#include <sstream>
#include <string>
#include "file.h"
#include "inifile.h"
#include "packet.h"

namespace {
namespace fs = std::filesystem;
namespace wf = mc2::write_fault;

std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream o; o << f.rdbuf(); return o.str(); }

struct Fixture {
    fs::path dir = fs::temp_directory_path() / ("mc2_write_fault_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::string target = (dir / "keep.fit").string();
    Fixture() { fs::create_directories(dir); std::ofstream(target, std::ios::binary) << "PREVIOUS"; }
    ~Fixture() { wf::clear(); std::error_code ec; fs::remove_all(dir, ec); }
    bool onlyTargetLeft() const { return std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 1; }
    bool replace(const std::string& from, const std::string& to) { return mc2::platform::ReplaceNativeFile(from, to); }
    void expectUntouched() { wf::clear(); CHECK(slurp(target) == "PREVIOUS"); CHECK(onlyTargetLeft()); }
};

constexpr unsigned char kPayload[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};

enum class Arm { Never, BeforePayload, InsidePayload, BeforeClose };

// Fault points: before any payload byte, one byte short of the payload, and after the payload (the seek table write at close).
void armPayload(Arm arm) {
    if (arm == Arm::BeforePayload) wf::failAfter(0);
    if (arm == Arm::InsidePayload) wf::failAfter(sizeof(kPayload) - 1);
}
void armClose(Arm arm) { if (arm == Arm::BeforeClose) wf::failAfter(0); }

bool writeOnePacket(const std::string& path, Arm arm) {
    PacketFile pf;
    REQUIRE(pf.create(path.c_str()) == NO_ERR);
    pf.reserve(2);
    armPayload(arm);
    unsigned char copy[sizeof(kPayload)];
    std::memcpy(copy, kPayload, sizeof(copy));
    pf.writePacket(0, copy, sizeof(copy), STORAGE_TYPE_RAW);
    if (arm == Arm::BeforeClose) CHECK_FALSE(pf.writeFailed());
    armClose(arm);
    pf.close();
    return pf.writeFailed();
}
}

TEST_CASE("write fault/the latch trips at 0 bytes, inside a packet and in the seek table; after clear a fresh file reads back") {
    Fixture fx;
    for (const auto arm : {Arm::BeforePayload, Arm::InsidePayload, Arm::BeforeClose}) {
        CHECK(writeOnePacket((fx.dir / "f.pak").string(), arm));
        wf::clear();
        fs::remove(fx.dir / "f.pak");
    }
    const std::string path = (fx.dir / "ok.pak").string();
    CHECK_FALSE(writeOnePacket(path, Arm::Never));
    PacketFile back;
    REQUIRE(back.open(path.c_str()) == NO_ERR);
    REQUIRE(back.seekPacket(0) == NO_ERR);
    REQUIRE(back.getPacketSize() == sizeof(kPayload));
    unsigned char got[sizeof(kPayload)] = {};
    back.readPacket(0, got);
    CHECK(std::memcmp(got, kPayload, sizeof(kPayload)) == 0);
}

TEST_CASE("write fault/saveStaged over a PacketFile (the mission save) keeps the old bytes and leaves no scratch") {
    for (const auto arm : {Arm::BeforePayload, Arm::InsidePayload, Arm::BeforeClose}) {
        Fixture fx;
        PacketFile pf;
        unsigned char copy[sizeof(kPayload)];
        std::memcpy(copy, kPayload, sizeof(copy));
        CHECK_FALSE(mc2::saveStaged(fx.target,
            [&](const std::string& s) { return pf.createWithCase(s.c_str()) == NO_ERR; },
            [&]() -> long { pf.reserve(2); armPayload(arm); pf.writePacket(0, copy, sizeof(copy), STORAGE_TYPE_RAW); armClose(arm); return 0; },
            [&]() { pf.close(); return !pf.writeFailed(); },
            [&](const std::string& from, const std::string& to) { return fx.replace(from, to); },
            [&](const std::string& s) { mc2::platform::RemovePath(s.c_str()); }));
        fx.expectUntouched();
    }
}

// The campaign menu, career autosave and after-mission save run a FitIniFile through this sequence; LogisticsData::save and the
// overwrite-consent and owner hooks are replaced by a fixed body and a plain replace.
TEST_CASE("write fault/saveLogisticsFile and saveAfterMission over a FitIniFile keep the old bytes and leave no scratch") {
    Fixture fx;
    const auto body = [](bool fault) { return [fault](FitIniFile& f) { if (fault) wf::failAfter(0); f.writeBlock("General"); f.writeIdLong("Key", 1); return 0L; }; };
    const auto replace = [&](const std::string& from, const std::string& to) { return fx.replace(from, to); };
    const auto remove = [](const std::string& s) { mc2::platform::RemovePath(s.c_str()); };
    FitIniFile file, after, ok;
    std::string notice;
    CHECK_FALSE(mc2::saveLogisticsFile(fx.target, file, body(true), replace, remove));
    fx.expectUntouched();
    CHECK_FALSE(mc2::saveAfterMission(fx.target, after, body(true), replace, remove, notice));
    CHECK_FALSE(notice.empty());
    fx.expectUntouched();
    CHECK(mc2::saveLogisticsFile(fx.target, ok, body(false), replace, remove));
    CHECK(slurp(fx.target) != "PREVIOUS");
    CHECK(fx.onlyTargetLeft());
}
