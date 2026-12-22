#pragma once
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
// Pure pick of a playback device by NAME: the index into names, or nullopt for the default
// device (empty wanted name, or a name that is not present).
inline std::optional<size_t> audioPickDevice(const std::vector<std::string>& names, std::string_view wanted) {
    if (wanted.empty()) return std::nullopt;
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == wanted) return i;
    return std::nullopt;
}
