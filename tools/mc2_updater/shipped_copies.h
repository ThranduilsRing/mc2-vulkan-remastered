// The settings and mod files every release shipped, by size and CRC-32 (from the base zips of 0.2.1 to 0.2.4 and the tags). Shared by the helper
// (apply.h: a game unpacked by hand has no .mc2-factory record) and the game (update_check.cpp: it puts right what an older helper laid aside).
// Add the new copy of every setting or mod file a release changes; the release cut checks the previous release's copy is in here.
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <system_error>

namespace mc2::updater {

inline std::uint32_t crc32Bytes(std::string_view data) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char c : data) {
        crc ^= c;
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// The three settings and the shipped mods (mods/magic-*): the files the table below may know.
inline bool isFactoryName(std::string_view lowerName) {
    return lowerName == "system.cfg" || lowerName == "hiprefs.cfg" || lowerName == "minprefs.cfg" || lowerName.rfind("mods/magic-", 0) == 0;
}

// `lowerName` is the name in the game folder, in lower case ("system.cfg", "mods/magic-brain-1.45/mod.json").
inline bool isShippedCopy(const std::filesystem::path& file, std::string_view lowerName) {
    static const struct { const char* name; std::uint64_t size; std::uint32_t sum; } copies[] = {
        {"system.cfg", 1356, 0xa1f93a3cu},   // 0.2.1
        {"system.cfg", 1205, 0x14781e35u},   // 0.2.2 to 0.2.4
        {"hiprefs.cfg", 3028, 0x865ac5bfu},  // 0.2.1 to 0.2.4
        {"minprefs.cfg", 3207, 0xb2f1bee1u}, // 0.2.1 to 0.2.4
        {"mods/magic-ballistic-weapons/readme.txt", 1311, 0xa6ec2699u},
        {"mods/magic-ballistic-weapons/data/objects/compbas.csv", 28352, 0xb0c3e667u},
        {"mods/magic-ballistic-weapons/data/objects/effects.csv", 5032, 0xe190cedbu},
        {"mods/magic-ballistic-weapons/mod.json", 490, 0x873e9b2eu},
        {"mods/magic-brain-1.45/data/missions/corebrain.abx", 43212, 0x4f796592u},
        {"mods/magic-brain-1.45/mod.json", 309, 0xc6589a4au},
        {"mods/magic-gamesys-tweaks/readme.txt", 944, 0x31a271eeu},
        {"mods/magic-gamesys-tweaks/data/missions/gamesys.fit", 39248, 0xe362eaadu},
        {"mods/magic-gamesys-tweaks/mod.json", 571, 0x0a132116u}};
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return false;
    bool candidate = false;
    for (const auto& c : copies) candidate = candidate || (lowerName == c.name && size == c.size);
    if (!candidate) return false;
    std::ifstream in(file, std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (in.bad() || data.size() != size) return false;
    const auto sum = crc32Bytes(data);
    for (const auto& c : copies)
        if (lowerName == c.name && size == c.size && sum == c.sum) return true;
    return false;
}

}   // namespace mc2::updater
