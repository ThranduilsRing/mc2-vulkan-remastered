#include "libmain.h"

#if defined(_WIN32)
#define MC2_RESOURCE_EXPORT extern "C" __declspec(dllexport)
#define MC2_RESOURCE_CALL __cdecl
#else
#define MC2_RESOURCE_EXPORT extern "C" __attribute__((visibility("default")))
#define MC2_RESOURCE_CALL
#endif

MC2_RESOURCE_EXPORT void MC2_RESOURCE_CALL initStringResources()
{
    mc2::resources::indexStrings();
}

MC2_RESOURCE_EXPORT void MC2_RESOURCE_CALL freeStringResources()
{
    mc2::resources::discardIndex();
}

MC2_RESOURCE_EXPORT const char* MC2_RESOURCE_CALL getStringById(unsigned int id)
{
    return mc2::resources::findString(id);
}
