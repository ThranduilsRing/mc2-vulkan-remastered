// gui/screen_reader.h -- ACCESS-11 screen reader prototype: what is said for the keyboard-focused menu item, and when.
//
// WHAT: labelFor (a button's text, else the readable last part of its defs key) and AnnounceQueue (the newest line replaces the pending one,
// at most one line per kMinGapMs, the same line again within kRepeatMs is dropped). WHY: ACCESS-10 gives the front end a "current item";
// a screen reader needs that item named without flooding speech while Tab is held. gui/UiDefs.cpp pushes on a focus change and drains once
// per page update into the output: today a log line (`[A11Y_SPEAK]`), later a speech backend (plans/ACCESS-11-1217c.md: SAPI, then a
// screen-reader bridge). Pure and header-only; the option (ScreenReader) defaults off: no pushes, no drains.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace mc2::screenreader {

inline constexpr std::uint64_t kMinGapMs = 150;    // Tab held down: one line per gap, always the newest
inline constexpr std::uint64_t kRepeatMs = 1500;   // the same line again inside this is not repeated

// The button's own text trimmed; empty text (label baked into the art) falls back to the key's last '.' segment with '_' read as a space.
inline std::string labelFor(std::string_view text, std::string_view key) {
    const auto trim = [](std::string_view s) {
        const auto b = s.find_first_not_of(" \t\r\n");
        if (b == std::string_view::npos) return std::string_view{};
        return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
    };
    std::string_view t = trim(text);
    if (t.empty()) {
        const auto dot = key.rfind('.');
        t = trim(dot == std::string_view::npos ? key : key.substr(dot + 1));
    }
    std::string out(t);
    for (char& c : out) if (c == '_') c = ' ';
    return out;
}

class AnnounceQueue {
public:
    void push(std::string_view text, std::uint64_t nowMs) {
        if (text.empty()) return;
        if (spokeAny_ && text == lastSpoken_ && nowMs - spokenAt_ < kRepeatMs) {   // focus is back on the line just said: nothing newer to say
            hasPending_ = false;
            return;
        }
        pending_.assign(text);
        hasPending_ = true;
    }
    // The line to say now, if any.
    bool pop(std::uint64_t nowMs, std::string& out) {
        if (!hasPending_ || (spokeAny_ && nowMs - spokenAt_ < kMinGapMs)) return false;
        out = pending_;
        lastSpoken_ = pending_;
        spokenAt_ = nowMs;
        spokeAny_ = true;
        hasPending_ = false;
        return true;
    }

    // Option turned off: drop anything pending and forget the history, so re-enabling never speaks a stale line.
    void clear() { pending_.clear(); lastSpoken_.clear(); hasPending_ = false; spokeAny_ = false; }

private:
    std::string pending_, lastSpoken_;
    std::uint64_t spokenAt_ = 0;
    bool hasPending_ = false, spokeAny_ = false;
};

}  // namespace mc2::screenreader
