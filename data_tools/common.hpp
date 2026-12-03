#pragma once

#include <filesystem>
#include <system_error>

inline int create_path(const std::filesystem::path& output_file)
{
    const auto directory = output_file.parent_path();
    if (directory.empty())
        return 0;

    std::error_code error;
    std::filesystem::create_directories(directory, error);
    return error ? -1 : 0;
}
