#pragma once

#include <cstdio>
#include <filesystem>

inline std::FILE* openPlayerLog(const char* current, const char* previous)
{
    std::error_code ignored;
    std::filesystem::rename(current, previous, ignored);
    return std::fopen(current, "w");
}
