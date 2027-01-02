#pragma once
// The small file a player can send: what the last internet meeting did, as fixed labels and counters. Header-only so the unit
// test can write it to a scratch folder; InternetMatch itself stays free of files.
#include "../atomic_text_write.h"
#include <filesystem>
#include <string>
#include <vector>

namespace mc2::net {

// nullptr on success, else the failing step. A failure leaves the file as it was.
inline const char* writeInternetCheck(const std::filesystem::path& path, const std::string& rulesSettings, const std::vector<std::string>& notes)
{
    std::string text = "MechCommander 2 internet check, rules/settings " + rulesSettings + "\n";
    for (const auto& line : notes) text += line + "\n";
    return mc2::io::writeTextFileAtomic(path, text);
}

}
