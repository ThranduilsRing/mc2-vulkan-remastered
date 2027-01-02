// Session sentinel (crash_session_sentinel.h): a session that died with no handler is found at the next launch, and a live or
// reused pid is not misreported.
// Trigger paths: GameOS/gameos/crash_session_sentinel.h, GameOS/gameos/gos_crashbundle.cpp.
#include "doctest.h"
#include "crash_session_sentinel.h"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

using namespace mc2::crash;

TEST_CASE("session sentinel: round trip, CRLF and junk") {
    const SessionSentinel s{38760, 134388056540495114ull, "MC2FP1|520a0976dacc|0|claude/stage-1125c|FP1END"};
    const auto back = parseSentinel(formatSentinel(s));
    REQUIRE(back);
    CHECK(back->pid == s.pid);
    CHECK(back->created == s.created);
    CHECK(back->build == s.build);
    CHECK(parseSentinel("pid=12\r\ncreated=34\r\n")->created == 34);
    CHECK_FALSE(parseSentinel(""));
    CHECK_FALSE(parseSentinel("pid=12\n"));            // truncated write
    CHECK_FALSE(parseSentinel("pid=x\ncreated=1\n"));
    CHECK_FALSE(parseSentinel("pid=0\ncreated=1\n"));
}

TEST_CASE("session sentinel: orphaned only when the session's process is gone") {
    const SessionSentinel s{38760, 1000, ""};
    CHECK(sentinelOrphaned(s, false, 0));       // pid gone: died silently
    CHECK(sentinelOrphaned(s, true, 2000));     // pid reused by another process
    CHECK_FALSE(sentinelOrphaned(s, true, 1000)); // still running (a second instance in the same install)
}

TEST_CASE("session sentinel: failed record is retried and only a matching harness stop suppresses it") {
    const SessionSentinel s{38760, 1000, "build"};
    int writes = 0;
    auto failed = [&] { ++writes; return false; };
    CHECK_FALSE(retireOrphanedSentinel(s, std::nullopt, failed));
    CHECK_FALSE(retireOrphanedSentinel(s, std::nullopt, failed)); // next launch retries
    CHECK(writes == 2);
    CHECK(retireOrphanedSentinel(s, std::nullopt, [] { return true; }));
    CHECK(retireOrphanedSentinel(s, s, failed));
    CHECK(writes == 2);
    CHECK_FALSE(retireOrphanedSentinel(s, SessionSentinel{38760, 999, ""}, failed)); // reused PID
    CHECK_FALSE(retireOrphanedSentinel(s, SessionSentinel{1, 1000, ""}, failed));
    CHECK_FALSE(retireOrphanedSentinel(s, parseSentinel("truncated"), failed));
    CHECK_FALSE(retireOrphanedSentinel({38760, 0, ""}, SessionSentinel{38760, 0, ""}, failed));
    CHECK(writes == 6);
}

TEST_CASE("last Vulkan state: fields default to none, a change reports true, an unknown key or same value does not") {
    VkLastState v;
    CHECK(formatVkState(v) == "present=none\nalloc=none\ndevice=none\n");
    CHECK(setVkState(v, "present", "-1000001004 at acquire"));
    CHECK_FALSE(setVkState(v, "present", "-1000001004 at acquire"));
    CHECK(setVkState(v, "alloc", "VK_ERROR_OUT_OF_DEVICE_MEMORY (-2) sky.hdri bytes=1073741824"));
    CHECK(setVkState(v, "device", "VK_ERROR_DEVICE_LOST latched"));
    CHECK_FALSE(setVkState(v, "bogus", "x"));
    CHECK(formatVkState(v) == "present=-1000001004 at acquire\nalloc=VK_ERROR_OUT_OF_DEVICE_MEMORY (-2) sky.hdri bytes=1073741824\n"
                              "device=VK_ERROR_DEVICE_LOST latched\n");
}

TEST_CASE("system notes: only known fields, empty ones left out, a repeat reports no change") {
    SystemNotes s;
    CHECK(formatSystemNotes(s).empty());
    CHECK(setSystemNote(s, "card", "Card A, driver 1"));
    CHECK_FALSE(setSystemNote(s, "card", "Card A, driver 1"));
    CHECK_FALSE(setSystemNote(s, "user", "x"));
    CHECK(setSystemNote(s, "windows", "10.0.19045"));
    CHECK(formatSystemNotes(s) == "windows=10.0.19045\ncard=Card A, driver 1\n");
    CHECK(setSystemNote(s, "mods", "none"));
    CHECK(formatSystemNotes(s) == "windows=10.0.19045\ncard=Card A, driver 1\nmods=none\n");
}

TEST_CASE("vk record close: the filter path never waits on a held lock and still removes the file") {
    std::mutex m;
    std::atomic<bool> closed{false};
    int removed = 0;
    {
        // Another thread holds it (a faulting thread died holding it); try_lock on the owning thread would be UB.
        std::atomic<bool> held{false}, release{false};
        std::thread holder([&] {
            std::lock_guard<std::mutex> g(m);
            held = true;
            while (!release) std::this_thread::yield();
        });
        while (!held) std::this_thread::yield();
        closeVkRecord(m, closed, false, [&] { ++removed; });
        release = true;
        holder.join();
    }
    CHECK(closed.load());
    CHECK(removed == 1);
    closed = false;
    closeVkRecord(m, closed, true, [&] { ++removed; });   // normal path takes the lock and releases it
    CHECK(closed.load());
    CHECK(removed == 2);
    CHECK(m.try_lock());
    m.unlock();
}

TEST_CASE("battle file copy: byte-equal, too large, missing, and nothing outside replays/") {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / ("mc2-unit-battle-copy-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "replays");
    const auto dest = root / "out.mc2replay";
    std::string body(1024, 'x');
    for (size_t i = 0; i < body.size(); ++i) body[i] = static_cast<char>('a' + i % 23);
    { std::ofstream(root / "replays" / "battle-1.mc2replay", std::ios::binary) << body; }
    { std::ofstream(root / "secret.mc2replay", std::ios::binary) << body; }
    CHECK(copyBattleFile(root, "replays/battle-1.mc2replay", dest, 8 << 20) == "copied");
    std::ifstream in(dest, std::ios::binary);
    CHECK(std::string(std::istreambuf_iterator<char>(in), {}) == body);
    in.close();
    fs::remove(dest);
    CHECK(copyBattleFile(root, "replays/battle-1.mc2replay", dest, 100) == "too large");
    CHECK_FALSE(fs::exists(dest));
    CHECK(copyBattleFile(root, "replays/battle-2.mc2replay", dest, 8 << 20) == "none");
    for (const char* bad : {"C:/Windows/battle-1.mc2replay", "/etc/battle-1.mc2replay", "replays/../secret.mc2replay",
                            "replays/battle-1.mc2replay/..", "replays\\battle-1.mc2replay", "replays/battle-x.mc2replay"}) {
        CAPTURE(bad);
        CHECK(copyBattleFile(root, bad, dest, 8 << 20) == "none");
        CHECK_FALSE(battleNoteValid(bad));
    }
    CHECK_FALSE(fs::exists(dest));
    fs::remove_all(root);
}

TEST_CASE("battle note: round trip, profile binding, checkpoint step of a cut file") {
    const BattleNote note{"replays/battle-3.mc2replay", profileTag("C:/Users/A/AppData")};
    const auto back = parseBattleNote("present=none\n" + formatBattleNote(note));
    CHECK(back.name == note.name);
    CHECK(back.profile == note.profile);
    CHECK(back.profile != profileTag("C:/Users/B/AppData"));
    CHECK(parseBattleNote("battle_file=C:/x/battle-3.mc2replay\nbattle_profile=1\n").name.empty());
    CHECK(lastCheckpointStep("C 1 ab\nH 30 1 2\nH 60 1 2\nH 90 1 2") == 60);   // the row without its line end is cut off
    CHECK(lastCheckpointStep("C 1 ab\n") == -1);
}

TEST_CASE("orphan report text carries no battle_profile") {
    const BattleNote note{"replays/battle-3.mc2replay", profileTag("C:/Users/Name/.mechcommander2")};
    const std::string shown = reportedVkState("present=none\nalloc=none\ndevice=none\n" + formatBattleNote(note));
    CHECK(shown == "present=none\nalloc=none\ndevice=none\n");
    CHECK(shown.find(std::to_string(note.profile)) == std::string::npos);
    CHECK(reportedVkState("present=x") == "present=x");
}
