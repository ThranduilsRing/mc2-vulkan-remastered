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
    int m = 0;
    autosave::Trigger t;
    // A write that succeeds, as Mission::updateTickClock does it.
    auto tick = [&](Mode mode, double s, bool blocked) { const bool w = autosave::beginTick(t, &m, mode, s, 300.0, blocked, false); if (w) autosave::endTick(t, s, true); return w; };
    CHECK_FALSE(tick(Mode::Off, 0.0, false));
    CHECK_FALSE(tick(Mode::MissionStart, 0.0, true));   // cutscene: not consumed
    CHECK(tick(Mode::MissionStart, 1.0, false));
    CHECK_FALSE(tick(Mode::MissionStart, 9999.0, false));
    t.reset();
    CHECK(tick(Mode::Timed, 1.0, false));
    CHECK_FALSE(tick(Mode::Timed, 200.0, false));
    CHECK_FALSE(tick(Mode::Timed, 400.0, true));        // paused by menu: skipped, still due after
    CHECK(autosave::wouldWrite(t, &m, Mode::Timed, 401.0, 300.0, false));   // the peek does not consume
    CHECK(tick(Mode::Timed, 401.0, false));
    CHECK_FALSE(tick(Mode::Timed, 500.0, false));
    CHECK_FALSE(autosave::wouldWrite(t, &m, Mode::Timed, 500.0, 300.0, false));
    t.reset(&m, 120.0);   // a quickload back to 120 s: not a new mission, the next timed save is 300 s on
    CHECK_FALSE(autosave::wouldWrite(t, &m, Mode::Timed, 120.0, 300.0, false));
    CHECK_FALSE(tick(Mode::Timed, 419.0, false));
    CHECK(tick(Mode::Timed, 420.0, false));
}

// Astra HIGH 12-19 #5: a failed write must not consume the trigger (Mission::save returns early below 5 MiB free).
TEST_CASE("autosave: a failed write leaves the trigger armed and retries later") {
    using autosave::Mode;
    int mission = 0;
    autosave::Trigger t;
    REQUIRE(autosave::beginTick(t, &mission, Mode::MissionStart, 0.0, 300.0, false, false));
    autosave::endTick(t, 0.0, false);
    CHECK_FALSE(autosave::beginTick(t, &mission, Mode::MissionStart, 0.05, 300.0, false, false));   // no retry every tick
    CHECK(autosave::beginTick(t, &mission, Mode::MissionStart, 60.0, 300.0, false, false));         // space freed: retried
    autosave::endTick(t, 60.0, true);
    CHECK_FALSE(autosave::beginTick(t, &mission, Mode::MissionStart, 120.0, 300.0, false, false));  // written once

    autosave::Trigger timed;
    REQUIRE(autosave::beginTick(timed, &mission, Mode::Timed, 0.0, 300.0, false, false));
    autosave::endTick(timed, 0.0, true);
    REQUIRE(autosave::beginTick(timed, &mission, Mode::Timed, 300.0, 300.0, false, false));
    autosave::endTick(timed, 300.0, false);
    CHECK(autosave::beginTick(timed, &mission, Mode::Timed, 360.0, 300.0, false, false));   // not pushed to 600
}

// #5: Mission::save reports nothing; a slot that already existed and was not rewritten is not a successful autosave.
TEST_CASE("autosave: writeNext fails when the saver left the old slot file in place") {
    Dir d;
    d.write("AAAA"); d.age(1, 300);
    d.write("BBBB"); d.age(2, 200);
    d.write("CCCC"); d.age(3, 100);
    CHECK_FALSE(autosave::writeNext(d.dir, [](std::string_view) { return true; }));   // save aborted early, no file written
    CHECK(slurp(d.dir / "Autosave1.ims") == "AAAA");
}

// #6: missions reuse one Mission object and each starts at mission time 0.
TEST_CASE("autosave: every mission gets its mission-start save, even when the last write was at time 0") {
    using autosave::Mode;
    int mission = 0;
    for (Mode mode : {Mode::MissionStart, Mode::Timed}) {
        autosave::Trigger t;
        REQUIRE(autosave::beginTick(t, &mission, mode, 0.0, 300.0, false, false));
        autosave::endTick(t, 0.0, true);
        CHECK_FALSE(autosave::beginTick(t, &mission, mode, 0.05, 300.0, false, false));
        CHECK(autosave::beginTick(t, &mission, mode, 0.0, 300.0, false, false));   // next mission, same object
    }
}

// #100: the save touches presentation, mouse and progress state, so it never runs on the overlap worker; Main takes it.
TEST_CASE("autosave: never written on the sim overlap worker, and the worker does not consume the trigger") {
    using autosave::Mode;
    int mission = 0;
    autosave::Trigger t;
    CHECK_FALSE(autosave::beginTick(t, &mission, Mode::MissionStart, 0.0, 300.0, false, true));
    CHECK(autosave::wouldWrite(t, &mission, Mode::MissionStart, 0.0, 300.0, false));   // the kick hands this tick to Main
    CHECK(autosave::beginTick(t, &mission, Mode::MissionStart, 0.0, 300.0, false, false));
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

TEST_CASE("autosave: a running mission writes no slot while no menu loads them") {
    autosave::applyOption(2);
    CHECK(autosave::currentMode() == autosave::Mode::Timed);   // the option still holds
    CHECK(autosave::missionMode() == autosave::Mode::Off);
    autosave::applyOption(0);
}
