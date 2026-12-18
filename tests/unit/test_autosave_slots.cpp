// Rotating autosave slots: rotation order, a failed or throwing writer leaves older slots byte-identical, manual names never chosen (offline).
#include "doctest.h"
#include "../../code/autosave.h"
#include "../../code/save_staged.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
namespace fs = std::filesystem;
std::string slurp(const fs::path& p) { std::ifstream f(p, std::ios::binary); std::ostringstream o; o << f.rdbuf(); return o.str(); }

struct Dir {
    fs::path dir = fs::temp_directory_path() / "mc2_autosave_slots_test";
    Dir() { fs::remove_all(dir); fs::create_directories(dir); }
    ~Dir() { std::error_code ec; fs::remove_all(dir, ec); }
    // Staged write of `content` to the slot path; mode: 0 ok, 1 writer fails, 2 writer throws.
    bool write(const std::string& content, int mode = 0) {
        return autosave::writeNext(dir, [&](std::string_view path) {
            std::ofstream out;
            return mc2::saveStaged(path,
                [&](const std::string& s) { out.open(s, std::ios::binary); return out.is_open(); },
                [&]() -> long { out << content.substr(0, content.size() / 2); if (mode == 2) throw std::runtime_error("boom"); if (mode == 1) return 1L; out << content.substr(content.size() / 2); return 0L; },
                [&]() { out.close(); return true; },
                [](const std::string& a, const std::string& b) { std::error_code ec; fs::rename(a, b, ec); return !ec; },
                [](const std::string& s) { std::error_code ec; fs::remove(s, ec); });
        });
    }
    void age(int slot, int secondsAgo) {   // make slot mtimes distinct and deterministic
        fs::last_write_time(dir / autosave::slotFileName(slot), fs::file_time_type::clock::now() - std::chrono::seconds(secondsAgo));
    }
};
}

TEST_CASE("autosave: slots fill 1,2,3 then the oldest is overwritten") {
    Dir d;
    CHECK(d.write("AAAA")); d.age(1, 300);
    CHECK(d.write("BBBB")); d.age(2, 200);
    CHECK(d.write("CCCC")); d.age(3, 100);
    CHECK(slurp(d.dir / "Autosave1.ims") == "AAAA");
    CHECK(d.write("DDDD"));                       // oldest = slot 1
    CHECK(slurp(d.dir / "Autosave1.ims") == "DDDD");
    CHECK(slurp(d.dir / "Autosave2.ims") == "BBBB");
    CHECK(slurp(d.dir / "Autosave3.ims") == "CCCC");
    const auto list = autosave::listNewestFirst(d.dir);
    REQUIRE(list.size() == 3);
    CHECK(list[0].filename() == "Autosave1.ims");
    CHECK(list[1].filename() == "Autosave3.ims");
    CHECK(list[2].filename() == "Autosave2.ims");
}

TEST_CASE("autosave: a failing or throwing writer leaves every older slot byte-identical and no scratch") {
    Dir d;
    d.write("AAAA"); d.age(1, 300);
    d.write("BBBB"); d.age(2, 200);
    d.write("CCCC"); d.age(3, 100);
    CHECK_FALSE(d.write("XXXX", 1));
    CHECK_FALSE(d.write("YYYY", 2));
    CHECK(slurp(d.dir / "Autosave1.ims") == "AAAA");
    CHECK(slurp(d.dir / "Autosave2.ims") == "BBBB");
    CHECK(slurp(d.dir / "Autosave3.ims") == "CCCC");
    for (const auto& e : fs::directory_iterator(d.dir)) CHECK(e.path().extension() == ".ims");
}

TEST_CASE("autosave: a failed first write creates no slot; manual save names are never chosen") {
    Dir d;
    { std::ofstream(d.dir / "quicksave.ims") << "MANUAL"; std::ofstream(d.dir / "Autosave.fit") << "RESULTS"; }
    CHECK_FALSE(d.write("XXXX", 1));
    CHECK(autosave::listNewestFirst(d.dir).empty());
    for (int i = 0; i < 7; ++i) { CHECK(d.write("DATA" + std::to_string(i))); d.age(1 + i % 3, 100 - i); }
    CHECK(slurp(d.dir / "quicksave.ims") == "MANUAL");
    CHECK(slurp(d.dir / "Autosave.fit") == "RESULTS");
    CHECK(autosave::isSlotName("autosave2.IMS"));
    CHECK_FALSE(autosave::isSlotName("quicksave.ims"));
    CHECK_FALSE(autosave::isSlotName("Autosave4.ims"));
    CHECK_FALSE(autosave::isSlotName("Autosave.fit"));
}

TEST_CASE("autosave: triggers - off by default, start once, timed period, blocked states skip") {
    using autosave::Mode;
    autosave::Trigger t;
    CHECK_FALSE(autosave::due(t, Mode::Off, 0.0, 300.0, false));
    CHECK_FALSE(autosave::due(t, Mode::MissionStart, 0.0, 300.0, true));   // cutscene: not consumed
    CHECK(autosave::due(t, Mode::MissionStart, 1.0, 300.0, false));
    CHECK_FALSE(autosave::due(t, Mode::MissionStart, 9999.0, 300.0, false));
    t.reset();
    CHECK(autosave::due(t, Mode::Timed, 1.0, 300.0, false));
    CHECK_FALSE(autosave::due(t, Mode::Timed, 200.0, 300.0, false));
    CHECK_FALSE(autosave::due(t, Mode::Timed, 400.0, 300.0, true));        // paused by menu: skipped, still due after
    CHECK(autosave::due(t, Mode::Timed, 401.0, 300.0, false));
    CHECK_FALSE(autosave::due(t, Mode::Timed, 500.0, 300.0, false));
}

TEST_CASE("autosave: the options row maps to a mode and a period") {
    CHECK(autosave::modeFromOption(0) == autosave::Mode::Off);
    CHECK(autosave::modeFromOption(1) == autosave::Mode::MissionStart);
    CHECK(autosave::modeFromOption(2) == autosave::Mode::Timed);
    CHECK(autosave::modeFromOption(3) == autosave::Mode::Timed);
    CHECK(autosave::modeFromOption(9) == autosave::Mode::Off);
    CHECK(autosave::intervalFromOption(2) == 300.0);
    CHECK(autosave::intervalFromOption(3) == 600.0);
    autosave::applyOption(3);
    CHECK(autosave::currentMode() == autosave::Mode::Timed);
    CHECK(autosave::currentIntervalSeconds() == 600.0);
    autosave::applyOption(0);
    CHECK(autosave::currentMode() == autosave::Mode::Off);
}
