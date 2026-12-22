#pragma once

#include <algorithm>
#include <cstddef>
#include <deque>
#include <string>
#include <utility>

// ACCESS-13 (ACCESS-SUBTITLES-1): the caption queue for radio, Betty and briefing speech. Pure data, no rendering and
// no audio: the speech sources push a line, the HUD overlay (a later slice) shows current() while the Captions option
// (options.cfg Captions, default FALSE) is on. One line is on screen at a time, in the order it was spoken.
namespace mc2::captions {

inline constexpr float kMinSeconds = 1.5f;        // shortest time a line stays up
inline constexpr float kMaxSeconds = 12.f;        // longest
inline constexpr float kSecondsPerChar = 0.06f;   // reading time when the source gives no duration (~17 chars/s)
inline constexpr std::size_t kMaxPending = 8;     // waiting lines; the oldest waiting line is dropped past this

struct Caption {
    std::string speaker;   // "Betty", a pilot name, "" for unattributed speech
    std::string text;
    float seconds = 0.f;   // <= 0 means derive from the text length
};

// Time a line stays on screen: the given duration, else the reading time, clamped to [kMinSeconds, kMaxSeconds].
inline float displaySeconds(const Caption& caption) {
    const float wanted = caption.seconds > 0.f ? caption.seconds
        : static_cast<float>(caption.text.size() + caption.speaker.size()) * kSecondsPerChar;
    return std::clamp(wanted, kMinSeconds, kMaxSeconds);
}

// "Speaker: text", or the text alone when there is no speaker.
inline std::string label(const Caption& caption) {
    return caption.speaker.empty() ? caption.text : caption.speaker + ": " + caption.text;
}

class Queue {
public:
    // Empty text is ignored. Returns false when the line was ignored.
    bool push(Caption caption) {
        if (caption.text.empty()) return false;
        caption.seconds = displaySeconds(caption);
        if (!active_) {
            current_ = std::move(caption);
            remaining_ = current_.seconds;
            active_ = true;
            return true;
        }
        if (pending_.size() >= kMaxPending) { pending_.pop_front(); ++dropped_; }
        pending_.push_back(std::move(caption));
        return true;
    }
    // Advance by dt seconds (a paused game passes 0). Time left over from a finished line carries into the next one,
    // so a long frame never stretches the total.
    void update(float dt) {
        if (!(dt > 0.f)) return;
        while (active_ && dt > 0.f) {
            if (dt < remaining_) { remaining_ -= dt; return; }
            dt -= remaining_;
            if (pending_.empty()) { active_ = false; remaining_ = 0.f; current_ = Caption{}; return; }
            current_ = std::move(pending_.front());
            pending_.pop_front();
            remaining_ = current_.seconds;
        }
    }
    // The line on screen, or nullptr.
    const Caption* current() const { return active_ ? &current_ : nullptr; }
    float remaining() const { return remaining_; }
    std::size_t pending() const { return pending_.size(); }
    std::size_t dropped() const { return dropped_; }
    void clear() { pending_.clear(); active_ = false; remaining_ = 0.f; current_ = Caption{}; }

private:
    Caption current_;
    std::deque<Caption> pending_;
    float remaining_ = 0.f;
    std::size_t dropped_ = 0;
    bool active_ = false;
};

}  // namespace mc2::captions
