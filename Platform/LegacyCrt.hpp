#pragma once

// Keep the legacy spellings for the callers shared with the mission editor.
#ifndef _WIN32
#include <strings.h>
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _snprintf snprintf
#endif
