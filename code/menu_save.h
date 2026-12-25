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

// Who wrote an autosave: the [General] CampaignFile and ActiveMod of the file; present = the file exists.
struct AutosaveOwner { std::string campaign, mod; bool present = false; };

// The autosave name. A file of the same campaign and mod (or no file) is the target; a file of another owner stays untouched and
// the save goes to "<name>[_<mod>]_<campaign stem>", then "_2", "_3"... until a free or own file. An older file without ActiveMod has an unknown owner and stays.
// `readOwner(name)` returns the AutosaveOwner of the file saved under `name`.
template <class ReadOwner>
std::string autosaveName(std::string base, bool won, std::string_view runningCampaign, std::string_view runningMod, ReadOwner&& readOwner)
{
    const auto stemOf = []( std::string_view path ) {
        if ( const auto slash = path.find_last_of( "/\\" ); slash != std::string_view::npos ) path.remove_prefix( slash + 1 );
        if ( const auto dot = path.rfind( '.' ); dot != std::string_view::npos ) path = path.substr( 0, dot );
        std::string stem( path );
        for ( char& c : stem ) if ( c >= 'A' && c <= 'Z' ) c = static_cast<char>( c - 'A' + 'a' );
        return stem;
    };
    if ( !won ) base += "_retry";	// a loss never replaces the save of the win
    const std::string runningStem = stemOf( runningCampaign );
    if ( runningStem.empty() ) return base;
    const auto owns = [&]( const std::string& name ) {
        const AutosaveOwner o = readOwner( name );
        // A file that exists but names no campaign or no ActiveMod has an unknown owner and is never replaced.
        return !o.present || ( !o.mod.empty() && o.mod == runningMod && stemOf( o.campaign ) == runningStem );
    };
    if ( owns( base ) ) return base;
    std::string mod( runningMod == "-" ? std::string_view() : runningMod );
    std::erase_if( mod, []( char c ) { return std::string_view( "\\/:*?\"<>|" ).find( c ) != std::string_view::npos || static_cast<unsigned char>( c ) < 32; } );
    const std::string suffixed = base + ( mod.empty() ? "_" : "_" + mod + "_" ) + runningStem;
    std::string name = suffixed;
    for ( int n = 2; !owns( name ); ++n ) name = suffixed + "_" + std::to_string( n );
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
