// player_screenshot.h - names for the F12 picture file and the words of the waiting room's connection line.
//
// WHAT: the file name of a saved picture (date, time, a counter when two fall in one second) and the connection line from a round trip.
// WHY: both are plain text rules the player sees; they live here, header-only, so a test pins them without the window or the session.
#pragma once

#include <cstdint>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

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

// The game's paths are UTF-8 text; std::filesystem and the file opens must read them as UTF-8, not as the legacy code page of Windows.
inline std::filesystem::path pathFromUtf8(const std::string& text) {
    const auto* first = reinterpret_cast<const char8_t*>(text.data());
    return std::filesystem::path(std::u8string(first, first + text.size()));
}
inline std::string utf8Of(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

enum class Claim { created, exists, failed };

// Tries the names path, -2, -3 ... until `create` makes one: a name that exists (also one taken between a check and the create) moves on to
// the next; a real failure (disk, rights) stops. Returns the name made, empty when none.
template <class Create>
std::string claimName(const std::string& path, Create&& create) {
    for (unsigned n = 1; n <= 20; ++n) {
        const std::string candidate = nthName(path, n);
        const Claim result = create(candidate);
        if (result == Claim::created) return candidate;
        if (result == Claim::failed) return {};
    }
    return {};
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

// Runs the picture writes off the frame and lets the end of the game wait for them a little. The threads are detached from the start, so no
// static destructor can meet a joinable one; what they share with the waiter is a counted state that lives until the last of them is done.
class Writer {
public:
    // Starts `job` on a thread of its own; false (job not run) when no thread can be had. Several may run at once: a job can start while the
    // thread of the one before it, whose `done` already cleared the caller's busy flag, is still ending.
    // A job that ends by an exception (an allocation that fails) calls `onThrow` instead, so whoever waits for its report is not left waiting.
    bool start(std::function<void()> job, std::function<void()> onThrow = {}) {
        const std::shared_ptr<State> st = state_;
        {
            std::lock_guard<std::mutex> lock(st->m);
            ++st->live;
            st->abandoned = false;
        }
        try {
            std::thread([st, job = std::move(job), onThrow = std::move(onThrow)]() mutable {
                try { job(); } catch (...) {
                    try { if (onThrow) onThrow(); } catch (...) {}
                }
                job = nullptr;   // what the job captured is released before the count drops
                onThrow = nullptr;
                {
                    std::lock_guard<std::mutex> lock(st->m);
                    --st->live;
                }
                st->cv.notify_all();
            }).detach();
        } catch (const std::system_error&) {
            std::lock_guard<std::mutex> lock(st->m);
            --st->live;
            return false;
        }
        return true;
    }
    bool running() const {
        std::lock_guard<std::mutex> lock(state_->m);
        return state_->live > 0;
    }
    // Waits at most `limit` for every job to end. True when none runs. After a wait that hit its limit, later waits return false at once
    // until a new job starts: the time is given once.
    bool waitFor(std::chrono::milliseconds limit) {
        std::unique_lock<std::mutex> lock(state_->m);
        if (state_->live == 0) return true;
        if (state_->abandoned) return false;
        if (state_->cv.wait_for(lock, limit, [&] { return state_->live == 0; })) return true;
        state_->abandoned = true;
        return false;
    }
private:
    struct State {
        std::mutex m;
        std::condition_variable cv;
        int live = 0;
        bool abandoned = false;
    };
    std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace mc2::player_screenshot
