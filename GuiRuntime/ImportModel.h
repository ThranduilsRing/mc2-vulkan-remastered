#pragma once
// UI-free model behind the Mods window's "Import from another game" page: the importer's command line, its progress lines and
// the ModDeps edit. The importer itself is modkit/tools/import_game.py.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "../3rdparty/include/nlohmann/json.hpp"

namespace PlayerFrontEnd::importmodel {
// mods: the mod ids it writes, comma separated. A row with shown = false stays in the table and is not drawn.
// brings: "campaign" or "mechs".
struct Game { std::string key, title, mods, brings; bool shown; };
// The table of the kit's modkit/tools/games.json. The importer scripts read the same file and stop without it, so a table that
// is missing or bad in any row gives no rows at all (damaged() is true): never a half table, never a guessed one.
struct GameTable { std::vector<Game> rows; bool damaged = false; };
inline GameTable& gameTable() {
    static GameTable table;
    return table;
}
inline const std::vector<Game>& games() { return gameTable().rows; }
inline bool damaged() { return gameTable().damaged; }
// One row as the importer scripts' games_table.py takes it: every field of its FIELDS, and those its MORE names for the row's
// brings, with the type there; the key by the pattern [a-z0-9][a-z0-9_-]* (it names a log and a work folder). Else the kit is damaged.
inline bool checkRow(const nlohmann::json& row) {
    if (!row.is_object()) return false;
    const auto has = [&](const char* name, bool (*is)(const nlohmann::json&)) {
        const auto found = row.find(name);
        return found != row.end() && is(*found);
    };
    const auto text = [](const nlohmann::json& v) { return v.is_string(); };
    const auto textList = [](const nlohmann::json& v) { return v.is_array() && std::all_of(v.begin(), v.end(), [](const nlohmann::json& s) { return s.is_string(); }); };
    for (const char* name : {"key", "title", "script", "minutes", "brings"}) if (!has(name, text)) return false;
    if (!has("files", textList) || !has("mods", textList) || !has("needs_gb", [](const nlohmann::json& v) { return v.is_number_integer(); }) ||
        !has("shown", [](const nlohmann::json& v) { return v.is_boolean(); })) return false;
    const auto brings = row["brings"].get<std::string>();
    if (brings == "campaign") { if (!has("converter", text)) return false; }
    else if (brings != "mechs" || !has("flag", text) || !has("kind", text)) return false;
    const auto key = row["key"].get<std::string>();
    const auto plain = [](unsigned char c) { return std::islower(c) || std::isdigit(c); };
    return !key.empty() && plain(key[0]) && std::all_of(key.begin(), key.end(), [&](unsigned char c) { return plain(c) || c == '_' || c == '-'; });
}
inline void loadGames(const std::filesystem::path& file) {
    GameTable table;
    std::ifstream in(file, std::ios::binary);   // data-path-seam: the kit's own table next to the importer
    const auto json = in.is_open() ? nlohmann::json::parse(in, nullptr, false) : nlohmann::json();   // parse skips one byte order mark, as the scripts do
    bool good = json.is_array() && !json.empty();
    std::vector<Game> rows;
    if (good) for (const auto& row : json) {
        if (!checkRow(row) || std::any_of(rows.begin(), rows.end(), [&](const Game& g) { return g.key == row["key"].get<std::string>(); })) { good = false; break; }
        std::string mods;
        for (const auto& id : row["mods"]) mods += (mods.empty() ? "" : ",") + id.get<std::string>();
        rows.push_back({row["key"], row["title"], mods, row["brings"], row["shown"]});
    }
    if (good) table.rows = std::move(rows);
    else table.damaged = true;
    gameTable() = std::move(table);
}
// The command: python (one or more words), the front, the game key, the two folders. `find` lists installs instead.
// Every folder is one argument, so spaces and non-ASCII letters reach the importer unchanged. paint: "mw5" asks a MechWarrior 5
// import for each chassis' own colours; empty = the camouflage default, nothing is passed.
inline std::vector<std::string> command(const std::vector<std::string>& python, const std::string& front, std::string_view key,
                                        const std::string& from, const std::string& install, bool find, std::string_view paint = {}) {
    auto args = python;
    args.push_back(front);
    args.emplace_back(key);
    if (find) args.emplace_back("--find");
    else { args.emplace_back("--from"); args.push_back(from); args.emplace_back("--install"); args.push_back(install); }
    if (!find && key == "mw5" && paint == "mw5") { args.emplace_back("--paint"); args.emplace_back(paint); }
    return args;
}
// A folder chosen in the window is checked again, also the same path as before (the player may have repaired it since).
inline void chooseFolder(std::string& folder, std::string& checked, std::string picked) { folder = std::move(picked); checked.clear(); }
inline bool checkDue(std::string_view folder, std::string_view checked) { return !folder.empty() && folder != checked; }
// The window's last line after a finished run: the importer's own result (a partial run says what was not made), the time, what to do next.
inline std::string finishText(const Game& game, int minutes, std::string_view result) {
    std::string text(result);
    if (!text.empty()) text += ' ';
    text += "Took " + std::to_string(std::max(1, minutes)) + " minutes. ";
    text += game.brings == "campaign" ?"Open New Campaign and choose the new campaign. " : "Switch the new mechs on in the list below. ";
    return text + "These folders are for you alone.";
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
}
