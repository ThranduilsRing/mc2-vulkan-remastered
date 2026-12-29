#pragma once
// The campaign menu's save sequence behind a seam so it is testable without GUI state. `file` is a FitIniFile in production
// (createWithCase / close / writeFailed); save(file) is LogisticsData::save and returns 0 on success. The footer is written
// at close, so the replace happens only when writeFailed() is still false after it.
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>
#include <string_view>
#include "save_staged.h"
#include "logistics_save_version.h"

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
    if ( name.size() > maxLen ) name.resize( maxLen );
    const auto first = name.find_first_not_of( ' ' );
    if ( first == std::string::npos ) return {};
    name.erase( 0, first );
    name.erase( name.find_last_not_of( ' ' ) + 1 );
    return name;
}

struct AutosaveOwner { std::string campaign, mod; bool present = false, marked = false, error = false; };

struct AutosaveTarget { std::string name; bool overwrite = false; };

template <class ReadOwner>
AutosaveTarget autosaveName(std::string base, bool won, std::string_view runningCampaign, std::string_view runningMod, ReadOwner&& readOwner)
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
        if ( o.marked && !o.mod.empty() && o.mod == runningMod && stemOf( o.campaign ) == runningStem )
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

// Main menu CONTINUE: the newest campaign save LOAD GAME itself offers, read from its header without loading it.
// The scan reads the head of each .fit in the save folder (the same version window as the Load dialog); quick saves inside a
// mission have another extension and are never candidates.
struct CampaignSaveInfo
{
    std::string path;       // full path of the save file
    std::string name;       // bare stem (what LOAD GAME puts in its list and load uses)
    std::string campaign;   // [General] CampaignName, or the CampaignFile stem
    std::string mission;    // [General] MissionName
    std::string activeMod;  // [General] ActiveMod as recorded ("-" / empty = stock, absent = "" too)
    bool hasActiveMod = false;  // the save has an ActiveMod record at all
    std::string modDeps;    // [General] ModDeps
    long cbills = 0;
    std::time_t time = 0;   // modified time
    std::filesystem::file_time_type stamp{};
};

namespace continue_save_detail {

inline bool asciiIStartsWith(std::string_view text, std::string_view prefix)
{
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i)
    {
        const unsigned char a = static_cast<unsigned char>(text[i]);
        const unsigned char b = static_cast<unsigned char>(prefix[i]);
        if (std::tolower(a) != std::tolower(b)) return false;
    }
    return true;
}

inline std::string_view trimLeft(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    return text;
}

inline std::string_view trimRight(std::string_view text)
{
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n')) text.remove_suffix(1);
    return text;
}

// Same line match as FitIniFile::readIdLong / readIdString: "<kind> <name>" (case-insensitive), spaces, then '='.
inline std::optional<std::string_view> afterKey(std::string_view line, std::string_view kind, std::string_view name)
{
    std::string key;
    key.reserve(kind.size() + 1 + name.size());
    key.append(kind);
    key.push_back(' ');
    key.append(name);
    if (!asciiIStartsWith(line, key)) return std::nullopt;
    std::string_view rest = trimLeft(line.substr(key.size()));
    if (rest.empty() || rest.front() != '=') return std::nullopt;
    rest.remove_prefix(1);
    return trimLeft(rest);
}

inline std::string quoted(std::string_view value)
{
    const auto open = value.find('"');
    if (open == std::string_view::npos) return {};
    value.remove_prefix(open + 1);
    const auto close = value.find('"');
    if (close == std::string_view::npos) value = trimRight(value);
    else value = value.substr(0, close);
    return std::string(value);
}

inline long number(std::string_view value)
{
    const std::string text(value);
    return std::atol(text.c_str());
}

struct HeadScan
{
    bool versionFound = false;
    long version = 0;
    bool generalFound = false;
    bool generalClosed = false;   // another block follows [General]: its fields were all inside the read window
    std::string campaign, campaignFile, mission, missionFile, activeMod, modDeps;
    bool hasActiveMod = false;
    long cbills = 0;
};

inline HeadScan scanHead(std::string_view text)
{
    HeadScan out;
    bool inVersion = false, inGeneral = false;
    size_t pos = 0;
    while (pos < text.size())
    {
        size_t end = pos;
        while (end < text.size() && text[end] != '\r' && text[end] != '\n') ++end;
        const std::string_view line = text.substr(pos, end - pos);
        pos = end;
        while (pos < text.size() && (text[pos] == '\r' || text[pos] == '\n')) ++pos;
        if (!line.empty() && line.front() == '[')
        {
            if (inGeneral) out.generalClosed = true;
            const auto close = line.find(']');
            const std::string_view block = close == std::string_view::npos ? std::string_view() : line.substr(1, close - 1);
            inVersion = block == "Version";
            inGeneral = block == "General";
            if (inGeneral) out.generalFound = true;
            continue;
        }
        if (inVersion)
        {
            if (const auto value = afterKey(line, "l", "VersionNumber"))
            {
                out.version = number(*value);
                out.versionFound = true;
            }
        }
        else if (inGeneral)
        {
            if (const auto value = afterKey(line, "st", "CampaignName")) out.campaign = quoted(*value);
            else if (const auto value = afterKey(line, "st", "CampaignFile")) out.campaignFile = quoted(*value);
            else if (const auto value = afterKey(line, "st", "MissionName")) out.mission = quoted(*value);
            else if (const auto value = afterKey(line, "st", "MissionFileName")) out.missionFile = quoted(*value);
            else if (const auto value = afterKey(line, "st", "ActiveMod")) { out.activeMod = quoted(*value); out.hasActiveMod = true; }
            else if (const auto value = afterKey(line, "st", "ModDeps")) out.modDeps = quoted(*value);
            else if (const auto value = afterKey(line, "l", "CBills")) out.cbills = number(*value);
        }
    }
    return out;
}

inline std::optional<std::string> readHeadText(const std::filesystem::path& path)
{
    constexpr size_t kWindow = 64 * 1024, kRescanMax = 4 * 1024 * 1024;
    std::ifstream in(path, std::ios::binary);   // path-audit: loose-only; the player's save folder
    if (!in) return std::nullopt;
    std::string head(kWindow, '\0');
    in.read(head.data(), static_cast<std::streamsize>(kWindow));
    size_t length = static_cast<size_t>(in.gcount());
    if (length < 6 || head.compare(0, 6, "FITini") != 0) return std::nullopt;
    const bool wholeFile = length < kWindow || in.peek() == std::char_traits<char>::eof();
    if (length == kWindow && !wholeFile)
        while (length > 0 && head[length - 1] != '\r' && head[length - 1] != '\n') --length;   // never accept a cut value
    head.resize(length);
    const HeadScan first = scanHead(head);
    if (first.versionFound && first.generalFound && (first.generalClosed || wholeFile)) return head;
    // Old saves can put [Version] after an arbitrarily large variant section; same 4 MB cap as the Load dialog.
    in.clear();
    in.seekg(0, std::ios::beg);
    std::string whole(kRescanMax, '\0');
    in.read(whole.data(), static_cast<std::streamsize>(kRescanMax));
    whole.resize(static_cast<size_t>(in.gcount()));
    return whole;
}

inline std::string utf8(const std::filesystem::path& path)
{
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

inline std::string stemOf(std::string_view path)
{
    const auto slash = path.find_last_of("/\\");
    std::string_view leaf = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const auto dot = leaf.rfind('.');
    if (dot != std::string_view::npos) leaf = leaf.substr(0, dot);
    return std::string(leaf);
}

inline bool hasFitExtension(const std::filesystem::path& path)
{
    // native() never throws (string()/u8string() can on a name the code page cannot hold); LOAD GAME's glob ignores case on Windows only.
    const auto ext = path.extension().native();
    constexpr std::string_view kFit = ".fit";
    if (ext.size() != kFit.size()) return false;
    for (size_t i = 0; i < kFit.size(); ++i)
    {
        const auto c = static_cast<unsigned>(ext[i]);
#ifdef _WIN32
        if (c > 127 || std::tolower(static_cast<int>(c)) != kFit[i]) return false;
#else
        if (c != static_cast<unsigned char>(kFit[i])) return false;
#endif
    }
    return true;
}

} // namespace continue_save_detail

// A save the Load list offers: a loose .fit with a readable [Version] (a missing [General] only leaves the second line short). Missing mods still count: the load
// path gives the player the same message LOAD GAME does. A newer unreadable file falls back to the next readable save.
inline std::optional<CampaignSaveInfo> readCampaignSaveInfo(const std::filesystem::path& path)
{
    if (!continue_save_detail::hasFitExtension(path)) return std::nullopt;
    const auto text = continue_save_detail::readHeadText(path);
    if (!text) return std::nullopt;
    const auto scan = continue_save_detail::scanHead(*text);
    if (!scan.versionFound || !logistics_save::saveVersionReadable(scan.version)) return std::nullopt;
    std::error_code ec;
    const auto stamp = std::filesystem::last_write_time(path, ec);
    if (ec) return std::nullopt;
    CampaignSaveInfo info;
    try { info.path = continue_save_detail::utf8(path); }
    catch (const std::exception&) { return std::nullopt; }   // a name that is not valid text is never offered
    info.name = continue_save_detail::stemOf(info.path);
    if (info.name.empty()) return std::nullopt;
    info.campaign = scan.campaign;
    if (info.campaign.empty() && !scan.campaignFile.empty()) info.campaign = continue_save_detail::stemOf(scan.campaignFile);
    info.mission = scan.mission;
    info.activeMod = scan.activeMod;
    info.hasActiveMod = scan.hasActiveMod;
    info.modDeps = scan.modDeps;
    info.cbills = scan.cbills;
    info.stamp = stamp;
    // libc++ has no clock_cast: move the file clock's time to the system clock by the difference of the two "now"s.
    const auto when = std::chrono::system_clock::now() + (stamp - std::filesystem::file_time_type::clock::now());
    info.time = std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::system_clock::duration>(when));
    return info;
}

// The newest readable save in `directory` (the save folder), by file time; ties go to the greater name so the result is stable.
inline std::optional<CampaignSaveInfo> newestCampaignSave(const std::filesystem::path& directory)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(directory, ec)) return std::nullopt;
    std::optional<CampaignSaveInfo> best;
    for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec))
    {
        std::error_code typeEc;
        if (!it->is_regular_file(typeEc) || typeEc) continue;
        auto info = readCampaignSaveInfo(it->path());
        if (!info) continue;
        if (!best || info->stamp > best->stamp || (info->stamp == best->stamp && info->name > best->name)) best = std::move(info);
    }
    return best;
}

// 123,000: thousands separators, locale-independent.
inline std::string groupedCbills(long value)
{
    const bool negative = value < 0;
    const unsigned long long magnitude = value < 0 ? 0ull - static_cast<unsigned long long>(value) : static_cast<unsigned long long>(value);
    std::string digits = std::to_string(magnitude);
    std::string out;
    for (size_t i = 0; i < digits.size(); ++i)
    {
        if (i != 0 && (digits.size() - i) % 3 == 0) out.push_back(',');
        out.push_back(digits[i]);
    }
    return negative ? "-" + out : out;
}

// A catalog line that carries one integer ("C-BILLS : %ld"): the number gets the thousands separators.
inline std::string groupedNumberIn(std::string_view pattern, long value)
{
    const std::string digits = groupedCbills(value);
    std::string text(pattern);
    for (const char* spec : {"%ld", "%d", "%li", "%i"})
        if (const auto at = text.find(spec); at != std::string::npos) { text.replace(at, std::char_traits<char>::length(spec), digits); return text; }
    return text.empty() ? digits : text + " " + digits;
}

// The save timestamp in one form for CONTINUE and LOAD GAME: 2026-12-29 09:09.
inline std::string formatSaveStamp(std::time_t time)
{
    if (time == 0) return {};
    std::tm local{};
#ifdef _WIN32
    const bool ok = localtime_s(&local, &time) == 0;
#else
    const bool ok = localtime_r(&time, &local) != nullptr;
#endif
    char text[32] = {};
    if (!ok || !std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local)) return {};
    return text;
}

// The author line above the dialog's list: one line, or two cut at the comma (never three ragged wrapped lines).
inline std::vector<std::string> authorLines(std::string_view author)
{
    std::string first = "Author: ";
    const auto comma = author.find(',');
    if (comma == std::string_view::npos || comma + 1 >= author.size()) { first.append(author); return {first}; }
    first.append(author.substr(0, comma + 1));
    const std::string_view rest = author.substr(comma + 1);
    const auto start = rest.find_first_not_of(" \t");
    if (start == std::string_view::npos) return {first};
    return {first, std::string(rest.substr(start))};
}

// The CONTINUE second line: campaign, mission, C-Bills and the save's date and time (only what the save header holds).
// When the line is longer than maxChars (0 = no limit), the money goes first, then the campaign.
inline std::string formatContinueSaveInfo(const CampaignSaveInfo& info, size_t maxChars = 0)
{
    const std::string money = groupedCbills(info.cbills) +
        (saveShowsResourcePoints({}, saveLabelMod(info.activeMod, info.hasActiveMod, {})) ? " Resource Points" : " C-Bills");
    const std::string date = formatSaveStamp(info.time);
    const auto compose = [&](bool withCampaign, bool withMoney)
    {
        std::string line;
        const auto add = [&](std::string_view part)
        {
            if (part.empty()) return;
            if (!line.empty()) line += " | ";
            line.append(part);
        };
        if (withCampaign) add(info.campaign);
        add(info.mission);
        if (withMoney) add(money);
        add(date);
        return line;
    };
    std::string line = compose(true, true);
    if (maxChars && line.size() > maxChars)
    {
        line = compose(true, false);
        if (line.size() > maxChars) line = compose(false, false);
    }
    return line;
}

} // namespace mc2
