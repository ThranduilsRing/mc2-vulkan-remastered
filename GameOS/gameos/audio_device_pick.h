#pragma once
#include <string>
#include <vector>
// Pure pick of a playback device by NAME. Returns the index into names, or -1 for the default
// device (empty wanted name, or a name that is not present).
inline int audioPickDevice(const std::vector<std::string>& names, const std::string& wanted) {
    if (wanted.empty()) return -1;
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == wanted) return static_cast<int>(i);
    return -1;
}
