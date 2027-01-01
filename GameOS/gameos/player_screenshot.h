// player_screenshot.h - names for the F12 picture file and the words of the waiting room's connection line.
//
// WHAT: the file name of a saved picture (date, time, a counter when two fall in one second) and the connection line from a round trip.
// WHY: both are plain text rules the player sees; they live here, header-only, so a test pins them without the window or the session.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace mc2::player_screenshot {

struct Stamp {
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    bool operator==(const Stamp&) const = default;
};

// "mc2-2027-01-01-113501.png"; a second picture in the same second is "mc2-2027-01-01-113501-2.png", and so on. Digits and dashes only.
inline std::string fileName(const Stamp& t, unsigned sameSecond = 1) {
    char text[48];
    std::snprintf(text, sizeof(text), "mc2-%04d-%02d-%02d-%02d%02d%02d", t.year, t.month, t.day, t.hour, t.minute, t.second);
    std::string name = text;
    if (sameSecond > 1) name += "-" + std::to_string(sameSecond);
    return name + ".png";
}

// The path with the counter n put before ".png": n 1 is the path itself, n 2 "<stem>-2.png". Used when a name is taken at the last moment.
inline std::string nthName(const std::string& path, unsigned n) {
    if (n <= 1 || path.size() < 4) return path;
    return path.substr(0, path.size() - 4) + "-" + std::to_string(n) + path.substr(path.size() - 4);
}

// Hands out the names in order and counts the pictures of one second.
class Namer {
public:
    // taken: true for a name that already exists in the folder; such a name is never handed out (a clock set back, a second game).
    template <class Taken>
    std::string next(const Stamp& now, Taken&& taken) {
        count_ = (started_ && now == last_) ? count_ + 1 : 1;
        started_ = true;
        last_ = now;
        while (taken(fileName(now, count_))) ++count_;
        return fileName(now, count_);
    }
    std::string next(const Stamp& now) { return next(now, [](const std::string&) { return false; }); }
private:
    Stamp last_;
    unsigned count_ = 0;
    bool started_ = false;
};

// Up to 100 ms good, up to 200 fair, above slow.
inline const char* connectionWord(std::uint32_t ms) { return ms <= 100 ? "good" : ms <= 200 ? "fair" : "slow"; }

// "Connection: 42 ms (good)"; empty while nothing has been measured (0).
inline std::string connectionLine(std::uint32_t ms) {
    if (ms == 0) return {};
    return "Connection: " + std::to_string(ms) + " ms (" + connectionWord(ms) + ")";
}

}  // namespace mc2::player_screenshot
