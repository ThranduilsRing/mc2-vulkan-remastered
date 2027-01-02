#include "mc2_czstring.h"
#include "gameos.hpp"
#include "mc2fmt.h"
#include "mc2_debug_out.h"
#include "mc2_stop_count.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace {

// Whether STOP / PAUSE / ErrorHandler ask the caller to break into the debugger: yes in a Debug build, never elsewhere.
constexpr int kBreakIntoDebugger =
#if defined(_DEBUG)
    1;
#else
    0;
#endif  // _DEBUG

constexpr size_t kLineCapacity = 1024;

void emitText(mc2::czstring text)
{
#ifdef LINUX_BUILD
    std::fputs(text, stderr);
#else
    mc2::fmt::debug_out(text);
#endif
}

// Writes "<tag>: <formatted message>" as one line, cut to fit kLineCapacity. STOP and PAUSE lines also go to stderr
// (the log) on every system; the debugger sink stays on Windows. A counted line is also kept by mc2::stops.
void emitTagged(mc2::czstring tag, mc2::czstring format, std::va_list args, bool toLog = false, bool counted = false)
{
    if (!format || !*format)
        return;

    char line[kLineCapacity] = {};
    mc2::fmt::to_buf(line, "{}: ", mc2::fmt::safe(tag));
    const size_t used = std::strlen(line);
    std::vsnprintf(line + used, kLineCapacity - used, format, args);
    if (toLog) {
        std::fputs(line, stderr);
        std::fputc('\n', stderr);
#ifndef LINUX_BUILD
        emitText(line);
#endif
    } else {
        emitText(line);
    }
    if (counted)
        mc2::stops::note(line);
}

// STOP_LINE_BEGIN
// "STOP: <message with value>" plus a newline into line; false (line empty) when there is no message.
bool formatStopLine(char* line, size_t capacity, mc2::czstring Message, mc2::czstring value)
{
    line[0] = '\0';
    if (!Message || !*Message)
        return false;
    std::snprintf(line, capacity, "STOP: ");
    const size_t used = std::strlen(line);
    std::snprintf(line + used, capacity - used, Message, value ? value : "");
    size_t length = std::strlen(line);
    if (length + 1 >= capacity)
        length = capacity - 2;
    if (line[length - 1] != '\n')
        line[length++] = '\n';
    line[length] = '\0';
    return true;
}
// STOP_LINE_END

} // namespace

auto __cdecl InternalFunctionStop(const char* fmt, ...) -> int
{
    std::va_list args;
    va_start(args, fmt);
    emitTagged("STOP", fmt, args, true, true);
    va_end(args);
    return kBreakIntoDebugger;
}

int __cdecl InternalFunctionStop(mc2::czstring Message, mc2::czstring value)
{
    char line[kLineCapacity] = {};
    if (formatStopLine(line, sizeof line, Message, value))
    {
        std::fputs(line, stderr);   // the captured log is stderr; the debugger sink below is extra on Windows
#ifndef LINUX_BUILD
        emitText(line);
#endif
        mc2::stops::note(line);
    }
    return kBreakIntoDebugger;
}

auto __cdecl InternalFunctionPause(const char* fmt, ...) -> int
{
    std::va_list args;
    va_start(args, fmt);
    emitTagged("PAUSE", fmt, args, true);
    va_end(args);
    return kBreakIntoDebugger;
}

auto __cdecl InternalFunctionSpew(const char* Group, const char* fmt, ...) -> void
{
    char tag[256];
    std::snprintf(tag, sizeof tag, "SPEW: <%s>", Group ? Group : "");

    std::va_list args;
    va_start(args, fmt);
    emitTagged(tag, fmt, args);
    va_end(args);
}

int __stdcall ErrorHandler(int Flags, mc2::czstring Text)
{
    std::fputs(Text, stderr);
    return kBreakIntoDebugger;
}
