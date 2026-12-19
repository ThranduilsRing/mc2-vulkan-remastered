#include "autosave.h"
#include "utils/mc2log.h"
#include <algorithm>
#include <cctype>
#include <exception>
#include <string_view>
#include <system_error>

namespace autosave {
namespace fs = std::filesystem;

std::string slotFileName(int slot) { return "Autosave" + std::to_string(slot) + ".ims"; }

namespace {
std::string lowered(std::string_view in)
{
    std::string s(in);
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}
struct Entry { fs::path path; fs::file_time_type time; int slot; };
std::vector<Entry> existing(const fs::path& dir)
{
    std::vector<Entry> out;
    for (int s = 1; s <= kSlotCount; ++s) {
        std::error_code ec;
        const fs::path p = dir / slotFileName(s);
        if (!fs::is_regular_file(p, ec)) continue;
        const auto t = fs::last_write_time(p, ec);
        if (ec) continue;
        out.push_back({p, t, s});
    }
    return out;
}
}

bool isSlotName(std::string_view fileName)
{
    const std::string lower = lowered(fileName);
    for (int s = 1; s <= kSlotCount; ++s)
        if (lower == lowered(slotFileName(s))) return true;
    return false;
}

std::vector<fs::path> listNewestFirst(const fs::path& dir)
{
    auto e = existing(dir);
    std::sort(e.begin(), e.end(), [](const Entry& a, const Entry& b) { return a.time != b.time ? a.time > b.time : a.slot > b.slot; });
    std::vector<fs::path> out;
    for (const auto& x : e) out.push_back(x.path);
    return out;
}

fs::path nextSlotPath(const fs::path& dir)
{
    const auto e = existing(dir);
    for (int s = 1; s <= kSlotCount; ++s) {
        const bool have = std::any_of(e.begin(), e.end(), [s](const Entry& x) { return x.slot == s; });
        if (!have) return dir / slotFileName(s);
    }
    const auto oldest = std::min_element(e.begin(), e.end(), [](const Entry& a, const Entry& b) { return a.time != b.time ? a.time < b.time : a.slot < b.slot; });
    return oldest->path;
}

bool writeNext(const fs::path& dir, const std::function<bool(std::string_view)>& saver)
{
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path target = nextSlotPath(dir);
    // A saver that returns early (Mission::save below 5 MiB free) leaves a rotated slot's old file: only a new or rewritten file counts.
    const bool existed = fs::is_regular_file(target, ec);
    const auto before = existed ? fs::last_write_time(target, ec) : fs::file_time_type{};
    bool ok = false;
    try { ok = saver(target.string()); }
    catch (const std::exception& e) { MC2_LOG(Io, Error, "autosave: writer threw ({}); other slots untouched", e.what()); }
    catch (...) { MC2_LOG(Io, Error, "autosave: writer threw; other slots untouched"); }
    if (!ok || !fs::is_regular_file(target, ec)) return false;
    const auto after = fs::last_write_time(target, ec);
    return !ec && (!existed || after != before);
}

bool due(const Trigger& t, Mode mode, double missionSeconds, double intervalSeconds, bool blocked)
{
    if (mode == Mode::Off || blocked) return false;
    if (t.retryAt >= 0.0 && missionSeconds < t.retryAt) return false;
    if (t.lastWriteTime < 0.0) return true;   // mission start
    return mode == Mode::Timed && intervalSeconds > 0.0 && missionSeconds - t.lastWriteTime >= intervalSeconds;
}

namespace {
void rearm(Trigger& t, const void* mission, double missionSeconds)
{
    if (t.mission != mission || missionSeconds <= t.lastAttemptTime) { t.reset(); t.mission = mission; }
}
}

bool beginTick(Trigger& t, const void* mission, Mode mode, double missionSeconds, double intervalSeconds, bool blocked, bool onSimWorker)
{
    rearm(t, mission, missionSeconds);
    if (onSimWorker || !due(t, mode, missionSeconds, intervalSeconds, blocked)) return false;
    t.lastAttemptTime = missionSeconds;
    return true;
}

void endTick(Trigger& t, double missionSeconds, bool wrote)
{
    if (wrote) { t.lastWriteTime = missionSeconds; t.retryAt = -1.0; }
    else t.retryAt = missionSeconds + kRetrySeconds;
}

bool wouldWrite(const Trigger& t, const void* mission, Mode mode, double missionSeconds, double intervalSeconds, bool blocked)
{
    Trigger probe = t;
    rearm(probe, mission, missionSeconds);
    return due(probe, mode, missionSeconds, intervalSeconds, blocked);
}

namespace { Mode g_mode = Mode::Off; }   // static setting, default Off; the options row (lane H) sets it

Mode currentMode() { return g_mode; }
void setMode(Mode m) { g_mode = m; }
namespace { double g_intervalSeconds = 300.0; }
double currentIntervalSeconds() { return g_intervalSeconds; }   // mission time between timed saves
void setIntervalSeconds(double seconds) { g_intervalSeconds = seconds; }

Mode modeFromOption(int option) { return option == 1 ? Mode::MissionStart : (option == 2 || option == 3) ? Mode::Timed : Mode::Off; }
double intervalFromOption(int option) { return option == 3 ? 600.0 : 300.0; }
void applyOption(int option) { setMode(modeFromOption(option)); setIntervalSeconds(intervalFromOption(option)); }

} // namespace autosave
