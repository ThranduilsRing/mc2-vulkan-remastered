// GameOS debug entry points (STOP / PAUSE / SPEW / ErrorHandler), black-box.
// Standalone binary (own main): the debugger text sink is replaced by a capture,
// so the test sees exactly what a developer would see in the debugger output.
#include "gameos.hpp"
#include "Platform/Process.hpp"
#include "mc2_stop_count.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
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

    // STOP with two plain strings: stderr once, counted.
    mc2::stops::reset();
    const std::string stop2Err = captureStderr([] { DBG_CHECK(InternalFunctionStop("text %s\n", "x") == kDebuggerRequest); });
    DBG_CHECK(stop2Err == "STOP: text x\n");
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

    // ErrorHandler returns the debugger request.
    DBG_CHECK(ErrorHandler(0, "error text\n") == kDebuggerRequest);

    std::printf(g_failures ? "gameos_debugging: %d FAILED\n" : "gameos_debugging: all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
