#pragma once
// The campaign menu's save sequence behind a seam so it is testable without GUI state. `file` is a FitIniFile in production
// (createWithCase / close / writeFailed); save(file) is LogisticsData::save and returns 0 on success. The footer is written
// at close, so the replace happens only when writeFailed() is still false after it.
#include <string>
#include <string_view>
#include "save_staged.h"

namespace mc2 {

// What the player is told when a save does not complete (the same line as the campaign menu's own save).
inline constexpr const char* kSaveFailedText = "The game could not be saved. Any earlier save is unchanged.";

template <class F, class Save, class Replace, class Remove>
bool saveLogisticsFile(std::string_view name, F& file, Save&& save, Replace&& replace, Remove&& remove)
{
    return saveStaged( name,
        [&]( std::string_view scratch ) { return 0 == file.createWithCase( std::string( scratch ).c_str() ); },
        [&]() { return save( file ); },
        [&]() { file.close(); return !file.writeFailed(); },
        replace, remove );
}

// The save after a mission: the same staged sequence, and a failure fills `notice` for the screen that comes next.
template <class F, class Save, class Replace, class Remove>
bool saveAfterMission(std::string_view name, F& file, Save&& save, Replace&& replace, Remove&& remove, std::string& notice)
{
    const bool saved = saveLogisticsFile( name, file, save, replace, remove );
    if (!saved) notice = kSaveFailedText;
    return saved;
}

} // namespace mc2
