#include "mc2_czstring.h"
#include "gameos.hpp"
#include "mc2fmt.h"
#include "mc2_debug_out.h"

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

// Writes "<tag>: <formatted message>" as one line, cut to fit kLineCapacity.
void emitTagged(mc2::czstring tag, mc2::czstring format, std::va_list args)
{
    if (!format || !*format)
        return;

    char line[kLineCapacity] = {};
    mc2::fmt::to_buf(line, "{}: ", mc2::fmt::safe(tag));
    const size_t used = std::strlen(line);
    std::vsnprintf(line + used, kLineCapacity - used, format, args);
    emitText(line);
}

} // namespace

auto __cdecl InternalFunctionStop(const char* fmt, ...) -> int
{
    std::va_list args;
    va_start(args, fmt);
    emitTagged("STOP", fmt, args);
    va_end(args);
    return kBreakIntoDebugger;
}

int __cdecl InternalFunctionStop(mc2::czstring Message, mc2::czstring value)
{
    if (Message && *Message)
    {
        char line[kLineCapacity] = {};
        std::snprintf(line, kLineCapacity, "STOP: ");
        const size_t used = std::strlen(line);
        std::snprintf(line + used, kLineCapacity - used, Message, value ? value : "");
        emitText(line);
    }
    return kBreakIntoDebugger;
}

auto __cdecl InternalFunctionPause(const char* fmt, ...) -> int
{
    std::va_list args;
    va_start(args, fmt);
    emitTagged("PAUSE", fmt, args);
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
