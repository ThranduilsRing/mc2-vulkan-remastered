// Crash-bundle in-memory trace ring: the one piece of gos_crashbundle.cpp that the sim and the logging facade call during normal
// play (crashbundle_append). Split out so it builds into the small mc2_core_diag library (no dbghelp, no crashpad, no renderer).
// Linux has no in-process bundle writer (crashpad owns the fatal path), so the append is a no-op there.
#include "mc2_czstring.h"
#include "Platform/Crash.hpp"



extern "C" void crashbundle_append(mc2::czstring) {}
