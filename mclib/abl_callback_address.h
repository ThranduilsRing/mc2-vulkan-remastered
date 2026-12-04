#pragma once
#include "../Platform/Process.hpp"

// Null slots use the dispatcher's separate undefined-routine diagnostic.
inline bool ablCallbackIsBogus(void (*callback)())
{
    return callback && mc2::platform::IsBogusCallbackAddress(reinterpret_cast<std::uintptr_t>(callback));
}
