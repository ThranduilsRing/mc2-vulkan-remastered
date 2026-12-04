#pragma once

#ifdef LINUX_BUILD
struct DDSURFACEDESC2 {};
#else
#include <ddraw.h>
#endif
