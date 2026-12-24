#pragma once
// The campaign menu's save sequence behind a seam so it is testable without GUI state. `file` is a FitIniFile in production
// (createWithCase / close / writeFailed); save(file) is LogisticsData::save and returns 0 on success. The footer is written
// at close, so the replace happens only when writeFailed() is still false after it.
#include <string>
#include <string_view>
#include "save_staged.h"

namespace mc2 {

// A typed save name without the characters Windows refuses in a file name; a UTF-8 name stays as it is.
inline std::string saveFileName(std::string name)
{
    std::erase_if( name, []( char c ) { return std::string_view( "\\/:*?\"<>|" ).find( c ) != std::string_view::npos || static_cast<unsigned char>( c ) < 32; } );
    if ( name.size() >= 4 ) {
        std::string ext = name.substr( name.size() - 4 );
        for ( char& c : ext ) if ( c >= 'A' && c <= 'Z' ) c = static_cast<char>( c - 'A' + 'a' );
        if ( ext == ".fit" ) name.erase( name.size() - 4 );
    }
    return name;
}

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

// A failed save after a mission leaves its line here; Logistics::update shows it in a one-button dialog (once, after any
// video) on the first screen after the save, whichever screen that is.
inline std::string pendingSaveNotice;

// The save after a mission: the same staged sequence, and a failure fills `notice`.
template <class F, class Save, class Replace, class Remove>
bool saveAfterMission(std::string_view name, F& file, Save&& save, Replace&& replace, Remove&& remove, std::string& notice)
{
    const bool saved = saveLogisticsFile( name, file, save, replace, remove );
    if (!saved) notice = kSaveFailedText;
    return saved;
}

} // namespace mc2
