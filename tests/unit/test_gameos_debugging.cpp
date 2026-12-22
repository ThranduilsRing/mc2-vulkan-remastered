// GameOS debug entry points (STOP / PAUSE / SPEW / ErrorHandler), black-box.
// Standalone binary (own main): the debugger text sink is replaced by a capture,
// so the test sees exactly what a developer would see in the debugger output.
#include "gameos.hpp"
#include "Platform/Process.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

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
}  // namespace

int main()
{
    using mc2::platform::g_captured;

    // STOP: tagged, formatted, returns the debugger request.
    g_captured.clear();
    DBG_CHECK(InternalFunctionStop("value %d and %s", 42, "text") == kDebuggerRequest);
    DBG_CHECK(contains(g_captured, "STOP"));
    DBG_CHECK(contains(g_captured, "value 42 and text"));

    // STOP with two plain strings writes to stderr instead: nothing reaches the debugger.
    g_captured.clear();
    DBG_CHECK(InternalFunctionStop("text %s\n", "x") == kDebuggerRequest);
    DBG_CHECK(g_captured.empty());

    // PAUSE: same shape, its own tag.
    g_captured.clear();
    DBG_CHECK(InternalFunctionPause("paused %d", 7) == kDebuggerRequest);
    DBG_CHECK(contains(g_captured, "PAUSE"));
    DBG_CHECK(contains(g_captured, "paused 7"));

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
