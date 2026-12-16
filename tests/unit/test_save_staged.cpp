// Staged save: a failed create, write or replace leaves the previous save byte-identical and no scratch file behind (offline).
#include "doctest.h"
#include "../../code/save_staged.h"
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

    bool run(bool canCreate, long writeRc, bool canReplace) {
        std::ofstream out;
        return mc2::saveStaged(target,
            [&](const std::string& s) { if (!canCreate) return false; out.open(s, std::ios::binary); return out.is_open(); },
            [&]() { out << "NEWDATA"; return writeRc; },
            [&]() { out.close(); },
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
