// early_cfg.h - options.cfg string values the engine needs before CPrefs exists (it reads the file text itself at startup).
#pragma once
#include <string>
#include <string_view>

namespace mc2::earlycfg {

// The text after '=' of a cfg line without the surrounding blanks and one pair of double quotes; "-" (what the game writes for an empty string) is empty.
inline std::string stringValue(std::string_view afterEq)
{
    while (!afterEq.empty() && (afterEq.front() == ' ' || afterEq.front() == '\t')) afterEq.remove_prefix(1);
    while (!afterEq.empty() && (afterEq.back() == ' ' || afterEq.back() == '\t' || afterEq.back() == '\r' || afterEq.back() == '\n')) afterEq.remove_suffix(1);
    if (afterEq.size() >= 2 && afterEq.front() == '"' && afterEq.back() == '"') afterEq = afterEq.substr(1, afterEq.size() - 2);
    return afterEq == "-" ? std::string() : std::string(afterEq);
}

// Playback device name from options.cfg AudioDevice; read by gos_CreateAudioOn at startup. Empty = the system default.
inline std::string g_audioDevice;

}  // namespace mc2::earlycfg
