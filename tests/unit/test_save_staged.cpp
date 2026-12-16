// Staged save: a failed create, write or replace leaves the previous save byte-identical and no scratch file behind (offline).
#include "doctest.h"
#include "../../code/save_staged.h"
#include "file.h"
#include "inifile.h"
#include "packet.h"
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

TEST_CASE("save staged/packet file: the staged quicksave writes the same bytes as a direct create and leaves no scratch") {
    Fixture fx;
    const unsigned char data[16] = {1, 2, 3};
    auto writePackets = [&](PacketFile& pf) {
        pf.reserve(4);
        pf.writePacket(0, const_cast<unsigned char*>(data), sizeof(data), STORAGE_TYPE_RAW);
        pf.writePacket(1, const_cast<unsigned char*>(data), sizeof(data), STORAGE_TYPE_ZLIB);
    };
    const std::string direct = (fx.dir / "direct.pak").string();
    {
        PacketFile pf;
        REQUIRE(pf.createWithCase(direct.c_str()) == NO_ERR);
        writePackets(pf);
        pf.close();
        CHECK_FALSE(pf.writeFailed());
    }
    PacketFile pf;
    CHECK(mc2::saveStaged(fx.target,
        [&](const std::string& s) { return pf.createWithCase(s.c_str()) == NO_ERR; },
        [&]() -> long { writePackets(pf); return 0; },
        [&]() { pf.close(); return !pf.writeFailed(); },
        [&](const std::string& from, const std::string& to) { std::error_code ec; fs::rename(from, to, ec); return !ec; },
        [&](const std::string& s) { std::error_code ec; fs::remove(s, ec); }));
    CHECK(slurp(fx.target) == slurp(direct));
    CHECK_FALSE(fx.scratchExists());
}
