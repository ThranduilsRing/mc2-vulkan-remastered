#pragma once
// Scripted resource string table; gos_GetResourceString / gos_ResourceStringLength read it (defined once in session_stubs.cpp).
#include "utilities.h"
#include "gameos_resource.hpp"


// A scripted provider boundary; both public loaders link from the production TU.
struct gos_StringRes {
    const char* text = "";
    unsigned int calls = 0;
    DWORD lastId = 0;
    bool present = true;
};
