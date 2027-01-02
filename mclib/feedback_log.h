#pragma once
// One stderr line for each voice, sound, message and box the game really gives the player, so a robot player can check
// that an action brought its answer. Off unless MC2_DIAG_TAGS asks for FEEDBACK.
#include <cstdio>
#include <string>
#include <string_view>
#include "../GameOS/gameos/diagnostic_trace.h"

namespace mc2::feedback {

inline constexpr std::size_t kFeedbackTextMax = 60;

// Spaces and line breaks become '_' so each line stays one whitespace-separated record.
inline std::string feedbackLine(std::string_view kind, long id, std::string_view text)
{
    std::string line = "[FEEDBACK v1] kind=";
    line += kind;
    line += " id=";
    line += std::to_string(id);
    line += " text=";
    const std::string_view cut = text.substr(0, kFeedbackTextMax);
    for (const char c : cut)
        line += (c == ' ' || c == '\n' || c == '\r' || c == '\t') ? '_' : c;
    return line;
}

inline void note(std::string_view kind, long id, std::string_view text = {})
{
    static const bool on = mc2_diag::tagRequested("FEEDBACK");
    if (!on)
        return;
    const std::string line = feedbackLine(kind, id, text);
    std::fprintf(stderr, "%s\n", line.c_str());
}

} // namespace mc2::feedback
