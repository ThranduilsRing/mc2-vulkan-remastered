#pragma once
// The campaign menu's save sequence behind a seam so it is testable without GUI state. `file` is a FitIniFile in production
// (createWithCase / close / writeFailed); save(file) is LogisticsData::save and returns 0 on success. The footer is written
// at close, so the replace happens only when writeFailed() is still false after it.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <random>
#include <string>
#include <vector>
#include <string_view>
#include "save_staged.h"

namespace mc2 {

inline std::string saveFileName(std::string name)
{
    if (name.find_first_of("\\/") != std::string::npos) return {};
    std::erase_if(name, [](unsigned char c) { return c < 32 || std::string_view(":*?\"<>|").find(c) != std::string_view::npos; });
    name.erase(0, name.find_first_not_of(' '));
    for (;;) {
        name.erase(name.find_last_not_of(". ") + 1);
        if (name.size() < 4 || !std::equal(name.end() - 4, name.end(), ".fit",
            [](unsigned char c, char lower) { return std::tolower(c) == lower; })) break;
        name.resize(name.size() - 4);
    }
    return name.empty() ? name : name + ".fit";
}

inline std::vector<std::string> saveLeaves(std::vector<std::string> files)
{
    std::erase_if(files, [](const std::string& leaf) {
        return leaf.size() <= 4 || !std::equal(leaf.end() - 4, leaf.end(), ".fit",
            [](unsigned char c, char lower) { return std::tolower(c) == lower; });
    });
    return files;
}

inline std::string saveLeaf(const std::vector<std::string>& files, const std::string& stem)
{
    const std::string canonical = stem + ".fit";
    const std::string* match = nullptr;
    for (const auto& leaf : files) {
        if (leaf.size() != canonical.size() || !leaf.starts_with(stem)) continue;
        if (leaf == canonical) return leaf;
        if (!match) match = &leaf;
    }
    return match ? *match : canonical;
}

// A leaf from the save listing: only the trailing ".fit" goes, so "Alpha.2.fit" stays "Alpha.2".
inline std::string listedSaveStem(const std::string& leaf)
{
    return leaf.size() > 4 ? leaf.substr(0, leaf.size() - 4) : std::string{};
}

// The campaign shell keeps bare names: its save list and savePathOf add ".fit" themselves.
inline std::string saveStem(std::string name)
{
    name = saveFileName(std::move(name));
    if (!name.empty()) name.resize(name.size() - 4);
    return name;
}

inline std::optional<bool> saveExists(const std::string& path)
{
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(std::filesystem::u8path(path), ec);
    if (status.type() == std::filesystem::file_type::not_found) return false;
    if (ec || !std::filesystem::is_regular_file(status)) return std::nullopt;
    return true;
}

// Campaign lists hide incompatible saves. Only the path in the question may be replaced.
enum class SaveDecision { create, ask, replace, failed };
inline SaveDecision companySaveDecision(const std::string& path, std::string_view confirmedPath)
{
    const auto exists = saveExists(path);
    if (!exists) return SaveDecision::failed;
    if (!*exists) return SaveDecision::create;
    return path == confirmedPath ? SaveDecision::replace : SaveDecision::ask;
}

// The mod that names a save's money label: the save's own ActiveMod record ("-" or empty = the stock game); a save from before
// the record ran under the mounted mod (same rule as PlayerFrontEnd::saveLoadMod).
inline std::string_view saveLabelMod(std::string_view recordedActiveMod, bool hasActiveMod, std::string_view runningMod)
{
    if (!hasActiveMod) return runningMod;
    return !recordedActiveMod.empty() && recordedActiveMod != "-" ? recordedActiveMod : std::string_view();
}

// A campaign of MechCommander 1 shows Resource Points where MechCommander 2 and MechWarrior 4 show C-Bills.
inline bool saveShowsResourcePoints(std::string_view group, std::string_view modId = {})
{
    return group == "MechCommander 1" || (group.empty() && modId == "mc1_campaign");
}

// A typed mech-lab variant name: a trailing ".fit" goes first, then the characters the name may not carry, then blanks at both ends
// (so "Enfield Prime T.fit" is "Enfield Prime T", and a cut at `maxLen` never leaves a stock name plus a blank).
inline std::string variantName(std::string_view typed, size_t maxLen, const std::vector<std::string>& listed = {})
{
    for ( const std::string& l : listed )   // a name that stands in the list comes back as it is: clicking it must reach that design
        if ( l.size() == typed.size() && std::equal( l.begin(), l.end(), typed.begin(), []( char x, char y ) { return std::tolower( static_cast<unsigned char>( x ) ) == std::tolower( static_cast<unsigned char>( y ) ); } ) ) return l;
    std::string name( typed );
    if ( name.size() >= 4 ) {
        std::string ext = name.substr( name.size() - 4 );
        for ( char& c : ext ) if ( c >= 'A' && c <= 'Z' ) c = static_cast<char>( c - 'A' + 'a' );
        if ( ext == ".fit" ) name.erase( name.size() - 4 );
    }
    std::erase_if( name, []( char c ) { return std::string_view( "\\/:*'.,<>?\"|%" ).find( c ) != std::string_view::npos || static_cast<unsigned char>( c ) < 32; } );
    if ( name.size() > maxLen ) {
        while ( maxLen && (static_cast<unsigned char>( name[maxLen] ) & 0xc0) == 0x80 ) --maxLen;
        name.resize( maxLen );
    }
    const auto first = name.find_first_not_of( ' ' );
    if ( first == std::string::npos ) return {};
    name.erase( 0, first );
    name.erase( name.find_last_not_of( ' ' ) + 1 );
    return name;
}

// The playthrough the running campaign belongs to, kept in the "Playthrough" key of its saves' [General] block. A new campaign gets a new
// id, a load takes the save's. A save from before the key has none until its first after-mission save: it cannot prove that it owns an
// existing one, so that save takes a free name, and loading alone changes nothing in the next save.
inline std::string campaignPlaythrough;

inline std::string newPlaythroughId()
{
    std::random_device device;
    const auto now = static_cast<std::uint64_t>( std::chrono::system_clock::now().time_since_epoch().count() );
    return std::format( "{:016x}", ( static_cast<std::uint64_t>( device() ) << 32 | device() ) ^ now );
}

inline const std::string& playthroughForAutosave()
{
    if ( campaignPlaythrough.empty() ) campaignPlaythrough = newPlaythroughId();
    return campaignPlaythrough;
}

struct AutosaveOwner { std::string campaign, mod; bool present = false, marked = false, error = false; std::string playthrough; };

struct AutosaveTarget { std::string name; bool overwrite = false; };

// An after-mission save is replaced only by the playthrough that wrote it; another start of the same campaign takes the next free name.
template <class ReadOwner>
AutosaveTarget autosaveName(std::string base, bool won, std::string_view runningCampaign, std::string_view runningMod, ReadOwner&& readOwner,
    std::string_view runningPlaythrough = {})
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
    if ( runningStem.empty() || base.find_first_of( "\\/" ) != std::string::npos ) return {};
    std::string mod( runningMod == "-" ? std::string_view() : runningMod );
    std::erase_if( mod, []( char c ) { return std::string_view( "\\/:*?\"<>|" ).find( c ) != std::string_view::npos || static_cast<unsigned char>( c ) < 32; } );
    const std::string suffixed = base + ( mod.empty() ? "_" : "_" + mod + "_" ) + runningStem;
    std::string name = base;
    for ( int n = 1; ; ++n ) {
        const AutosaveOwner o = readOwner( name );
        if ( o.error ) return {};
        if ( !o.present ) return { name, false };
        if ( !runningPlaythrough.empty() && o.marked && !o.mod.empty() && o.mod == runningMod && stemOf( o.campaign ) == runningStem && o.playthrough == runningPlaythrough )
            return { name, true };
        name = n == 1 ? suffixed : suffixed + "_" + std::to_string( n );
    }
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
std::string saveMissionResult(std::string base, bool won);

// The save after a mission: the same staged sequence, and a failure fills `notice`.
template <class F, class Save, class Replace, class Remove>
bool saveAfterMission(std::string_view name, F& file, Save&& save, Replace&& replace, Remove&& remove, std::string& notice)
{
    const bool saved = saveLogisticsFile( name, file, save, replace, remove );
    if (!saved) notice = kSaveFailedText;
    return saved;
}

} // namespace mc2
