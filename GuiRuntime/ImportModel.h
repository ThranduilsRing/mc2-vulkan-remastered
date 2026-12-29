#pragma once
// UI-free model behind the Mods window's "Import from another game" page: the importer's command line, its progress lines and
// the ModDeps edit. The importer itself is modkit/tools/import_game.py.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include "../mclib/campaign_mods.h"

namespace PlayerFrontEnd::importmodel {
// mods: the mod ids it writes, comma separated. A row with shown = false stays in the table and is not drawn.
struct Game { const char* key; const char* title; const char* mods; bool shown; };
inline const std::vector<Game>& games() {
    static const std::vector<Game> g = {
        {"mc1", "MechCommander 1 (Gold)", "mc1_campaign", true},
        {"mw4", "MechWarrior 4: Mercenaries", "mw4_campaign,mw4_mechs,mw4_objects,mw4_vehicles", true},
        {"bt2018", "BattleTech (2018)", "bt2018_mechs", true},
        {"mw5", "MechWarrior 5: Mercenaries", "mw5_mechs", false}};
    return g;
}
// The command: python (one or more words), the front, the game key, the two folders. `find` lists installs instead.
// Every folder is one argument, so spaces and non-ASCII letters reach the importer unchanged.
inline std::vector<std::string> command(const std::vector<std::string>& python, const std::string& front, std::string_view key,
                                        const std::string& from, const std::string& install, bool find) {
    auto args = python;
    args.push_back(front);
    args.emplace_back(key);
    if (find) args.emplace_back("--find");
    else { args.emplace_back("--from"); args.push_back(from); args.emplace_back("--install"); args.push_back(install); }
    return args;
}
struct Line { int percent = -1; std::string text; bool done = false, error = false; };
// "42% the 43 missions" -> {42, text}; "DONE x" / "ERROR x" -> the flags; anything else -> text only (percent -1).
inline Line parseLine(std::string_view s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ')) s.remove_suffix(1);
    Line l;
    if (s.rfind("DONE", 0) == 0) { l.done = true; l.percent = 100; l.text = std::string(s.substr(s.size() > 4 ? 5 : 4)); return l; }
    if (s.rfind("ERROR", 0) == 0) { l.error = true; l.text = std::string(s.substr(s.size() > 5 ? 6 : 5)); return l; }
    size_t i = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
    if (i > 0 && i <= 3 && i < s.size() && s[i] == '%') {
        l.percent = std::min(100, std::atoi(std::string(s.substr(0, i)).c_str()));
        l.text = std::string(s.substr(i + 1));
        while (!l.text.empty() && l.text.front() == ' ') l.text.erase(0, 1);
    } else l.text = std::string(s);
    return l;
}
// The last non-empty line of a log text.
inline std::string lastLine(std::string_view log) {
    while (!log.empty() && (log.back() == '\n' || log.back() == '\r' || log.back() == ' ')) log.remove_suffix(1);
    const auto cut = log.find_last_of('\n');
    return std::string(cut == std::string_view::npos ? log : log.substr(cut + 1));
}
enum class Sweep { Gone, Busy, NotOurs };
// Removes modsRoot/_converting_<key>, only a real folder (no link or junction) that holds our mark file. The mark goes last, so
// a retry after a half finished run (a dying importer still holds a file) still finds the folder to be ours.
// Gone: no such folder is left. Busy: ours, but something is still held. NotOurs: a folder we will not touch.
inline Sweep sweepWork(const std::filesystem::path& modsRoot, std::string_view key) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto work = modsRoot / (std::string("_converting_") + std::string(key));
    const auto gone = [&] { return fs::symlink_status(work, ec).type() == fs::file_type::not_found; };
    if (gone()) return Sweep::Gone;
    const auto mark = work / "made-by-convert_game.txt";
    if (fs::symlink_status(work, ec).type() != fs::file_type::directory || fs::symlink_status(mark, ec).type() != fs::file_type::regular)
        return Sweep::NotOurs;
    std::vector<fs::path> entries;
    for (fs::directory_iterator i(work, ec), end; !ec && i != end; i.increment(ec))
        if (i->path() != mark) entries.push_back(i->path());
    if (ec) return Sweep::Busy;   // the listing failed: do not take the folder for empty
    for (const auto& entry : entries) fs::remove_all(entry, ec);   // a link inside is removed, never followed
    if (entries.empty() || std::all_of(entries.begin(), entries.end(), [&](const fs::path& p) { return fs::symlink_status(p, ec).type() == fs::file_type::not_found; })) {
        fs::remove(mark, ec);
        fs::remove(work, ec);
    }
    return gone() ? Sweep::Gone : Sweep::Busy;
}
// ModDeps (split on "," and ";" like the game's own readers) with `id` added (on) or removed (off); the others keep their order, no double entry.
inline std::string depsToggled(std::string_view deps, std::string_view id, bool on) {
    std::string out;
    size_t pos = 0;
    while (pos <= deps.size()) {
        auto next = deps.find_first_of(",;", pos);
        if (next == std::string_view::npos) next = deps.size();
        const auto item = deps.substr(pos, next - pos);
        if (!item.empty() && item != id) { if (!out.empty()) out += ','; out += item; }
        pos = next + 1;
    }
    if (on) { if (!out.empty()) out += ','; out += id; }
    return out;
}
// The switch of a pack the game mounts by itself (mods::autoPack: BattleTech, MechWarrior 5): on when named, or when the selection has no
// kChosenPacks (then every installed one mounts, as purchase_catalog.h and campaign_choices.h read it).
inline bool switchedOn(std::string_view deps, std::string_view id) {
    return mc2::mods::selected(deps, id) || (mc2::mods::autoPack(id) && !mc2::mods::selected(deps, mc2::mods::kChosenPacks));
}
// The ModDeps after the switch: an automatically mounted pack first gets kChosenPacks and the other installed automatic packs named,
// so that switching one off leaves the others on; the choice is then written out like any other.
inline std::string switchedDeps(std::string_view deps, std::string_view id, bool on, const std::vector<std::string>& installed) {
    std::string out(deps);
    if (mc2::mods::autoPack(id) && !mc2::mods::selected(out, mc2::mods::kChosenPacks)) {
        out = depsToggled(out, mc2::mods::kChosenPacks, true);
        for (const auto& other : installed) if (mc2::mods::autoPack(other)) out = depsToggled(out, other, true);
    }
    return depsToggled(out, id, on);
}
}
