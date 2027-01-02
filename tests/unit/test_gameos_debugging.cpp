// GameOS debug entry points (STOP / PAUSE / SPEW / ErrorHandler), black-box.
// Standalone binary (own main): the debugger text sink is replaced by a capture,
// so the test sees exactly what a developer would see in the debugger output.
#include "gameos.hpp"
#include "Platform/Process.hpp"
#include "mc2_stop_count.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#ifdef _WIN32
#include <io.h>
#define MC2T_DUP _dup
#define MC2T_DUP2 _dup2
#define MC2T_CLOSE _close
#define MC2T_FILENO _fileno
#else
#include <unistd.h>
#define MC2T_DUP dup
#define MC2T_DUP2 dup2
#define MC2T_CLOSE close
#define MC2T_FILENO fileno
#endif

namespace mc2::platform {
std::string g_captured;
bool EmitNativeDebugText(const char* text) noexcept
{
    g_captured += text ? text : "";
    return true;
}
bool EmitNativeDebugText(std::string_view text) noexcept
{
    g_captured.append(text);
    return true;
}
}  // namespace mc2::platform

namespace {
int g_failures = 0;
#define DBG_CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++g_failures; } } while (0)

#ifdef _DEBUG
constexpr int kDebuggerRequest = 1;
#else
constexpr int kDebuggerRequest = 0;
#endif

bool contains(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

// Runs fn with stderr redirected to a temp file and returns what it wrote.
template <class Fn>
std::string captureStderr(Fn fn)
{
    std::fflush(stderr);
    std::FILE* tmp = std::tmpfile();
    const int saved = MC2T_DUP(2);
    MC2T_DUP2(MC2T_FILENO(tmp), 2);
    fn();
    std::fflush(stderr);
    MC2T_DUP2(saved, 2);
    MC2T_CLOSE(saved);
    std::rewind(tmp);
    std::string out;
    char buf[512];
    for (size_t got; (got = std::fread(buf, 1, sizeof buf, tmp)) > 0;)
        out.append(buf, got);
    std::fclose(tmp);
    return out;
}
}  // namespace

int main()
{
    using mc2::platform::g_captured;

    // STOP: tagged, formatted, on stderr once, returns the debugger request and is counted.
    g_captured.clear();
    mc2::stops::reset();
    const std::string stopErr = captureStderr([] { DBG_CHECK(InternalFunctionStop("value %d and %s", 42, "text") == kDebuggerRequest); });
    DBG_CHECK(contains(g_captured, "STOP"));
    DBG_CHECK(contains(g_captured, "value 42 and text"));
    DBG_CHECK(stopErr == "STOP: value 42 and text\n");
    DBG_CHECK(mc2::stops::count() == 1);

    // STOP with two plain strings: stderr once, counted, and the debugger sink too unless stderr is the only sink.
    g_captured.clear();
    mc2::stops::reset();
    const std::string stop2Err = captureStderr([] { DBG_CHECK(InternalFunctionStop("text %s\n", "x") == kDebuggerRequest); });
    DBG_CHECK(stop2Err == "STOP: text x\n");
#ifdef LINUX_BUILD
    DBG_CHECK(g_captured.empty());
#else
    DBG_CHECK(g_captured == "STOP: text x\n");
#endif
    DBG_CHECK(mc2::stops::count() == 1);

    // PAUSE: same shape, its own tag, on stderr, not counted.
    g_captured.clear();
    mc2::stops::reset();
    const std::string pauseErr = captureStderr([] { DBG_CHECK(InternalFunctionPause("paused %d", 7) == kDebuggerRequest); });
    DBG_CHECK(contains(g_captured, "PAUSE"));
    DBG_CHECK(contains(g_captured, "paused 7"));
    DBG_CHECK(pauseErr == "PAUSE: paused 7\n");
    DBG_CHECK(mc2::stops::count() == 0);

    // More stops than are kept: the newest ones stay, a long line is cut to the line limit.
    mc2::stops::reset();
    captureStderr([] {
        for (int i = 1; i <= 5; ++i)
            InternalFunctionStop("n%d", i);
        const std::string longLine(500, 'y');
        InternalFunctionStop("%s", longLine.c_str());
    });
    DBG_CHECK(mc2::stops::count() == 6);
    char kept[1024];
    const std::string keptText(kept, mc2::stops::last(kept));
    DBG_CHECK(!contains(keptText, "STOP: n1\n") && !contains(keptText, "STOP: n2\n"));
    DBG_CHECK(contains(keptText, "STOP: n3\n") && contains(keptText, "STOP: n4\n") && contains(keptText, "STOP: n5\n"));
    const std::string cutLine = std::string("STOP: ") + std::string(mc2::stops::kLineMax - 6, 'y') + "\n";
    DBG_CHECK(keptText.size() >= cutLine.size() && keptText.compare(keptText.size() - cutLine.size(), cutLine.size(), cutLine) == 0);

    // reset clears the count and the kept lines.
    mc2::stops::reset();
    DBG_CHECK(mc2::stops::count() == 0);
    DBG_CHECK(mc2::stops::last(kept) == 0);

    // SPEW: group is named in the line, no return value.
    g_captured.clear();
    InternalFunctionSpew("Audio", "spew %s", "line");
    DBG_CHECK(contains(g_captured, "SPEW"));
    DBG_CHECK(contains(g_captured, "Audio"));
    DBG_CHECK(contains(g_captured, "spew line"));

    // A null group is tolerated.
    g_captured.clear();
    InternalFunctionSpew(nullptr, "no group %d", 1);
    DBG_CHECK(contains(g_captured, "no group 1"));

    // An empty format produces no output at all.
    g_captured.clear();
    InternalFunctionPause("");
    DBG_CHECK(g_captured.empty());

    // Neither does a null format, and the answer stays the same.
    DBG_CHECK(InternalFunctionPause(nullptr) == kDebuggerRequest);
    DBG_CHECK(g_captured.empty());

    // An over-long message is cut below the 1024-byte line limit, never overrun.
    g_captured.clear();
    const std::string big(5000, 'x');
    InternalFunctionPause("%s", big.c_str());
    DBG_CHECK(!g_captured.empty() && g_captured.size() < 1024);
    DBG_CHECK(contains(g_captured, "PAUSE"));

    // concurrent_slot_publication: writers that overlap each other and reset() never publish a mixed or stale line.
    // Each line is one letter repeated, so a mixed record shows as two letters in one line.
    mc2::stops::reset();
    {
        std::atomic<bool> go{false};
        std::atomic<int> badLines{0};
        std::atomic<bool> done{false};
        std::vector<std::thread> writers;
        for (int t = 0; t < 4; ++t)
            writers.emplace_back([t, &go] {
                const std::string line(100 + t * 10, static_cast<char>('a' + t));
                while (!go.load()) {}
                for (int i = 0; i < 20000; ++i)
                    mc2::stops::note(line);
            });
        std::thread resetter([&] {
            while (!go.load()) {}
            for (int i = 0; i < 200; ++i)
                mc2::stops::reset();
        });
        std::thread reader([&] {
            char snap[1024];
            while (!done.load()) {
                const std::string text(snap, mc2::stops::last(snap));
                size_t at = 0;
                while (at < text.size()) {
                    const size_t end = text.find('\n', at);
                    if (end == std::string::npos || end == at ||
                        text.find_first_not_of(text[at], at) < end)
                        ++badLines;
                    at = (end == std::string::npos ? text.size() : end + 1);
                }
            }
        });
        go = true;
        for (auto& w : writers) w.join();
        resetter.join();
        done = true;
        reader.join();
        DBG_CHECK(badLines.load() == 0);
    }
    // After the writers are done, a serial run wraps the slots cleanly and the newest lines are all there.
    mc2::stops::reset();
    for (int i = 1; i <= 9; ++i)
        mc2::stops::note(std::string(5, static_cast<char>('0' + i)));
    const std::string afterWrap(kept, mc2::stops::last(kept));
    DBG_CHECK(afterWrap == "66666\n77777\n88888\n99999\n");

    // ErrorHandler returns the debugger request.
    DBG_CHECK(ErrorHandler(0, "error text\n") == kDebuggerRequest);

    std::printf(g_failures ? "gameos_debugging: %d FAILED\n" : "gameos_debugging: all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
