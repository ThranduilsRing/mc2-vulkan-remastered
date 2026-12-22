#include "platform_windows.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

int main(int argc, char* argv[]) {
    std::filesystem::path base;
    std::filesystem::path response;
    std::vector<std::string_view> patterns;

    for (int index = 1; index + 1 < argc; index += 2)
    {
        const std::string_view flag = argv[index];
        const std::string_view value = argv[index + 1];
        if (flag == "-p")
            base = value;
        else if (flag == "-rsp")
            response = value;
        else if (flag == "-w")
            patterns.push_back(value);
        else
            return -1;
    }

    if (argc % 2 == 0 || base.empty() || response.empty() || patterns.empty())
    {
        std::printf("Usage: %s -rsp <file> -p <directory> -w <pattern> [-w <pattern> ...]\n", argv[0]);
        return -1;
    }

    std::ofstream list(response);
    if (!list)
    {
        std::fprintf(stderr, "Cannot write response file: %s\n", response.string().c_str());
        return -1;
    }

    for (const auto pattern : patterns)
    {
        const auto separator = pattern.find_last_of("/\\");
        const auto relativeDirectory = separator == std::string_view::npos
            ? std::string_view{} : pattern.substr(0, separator + 1);
        const auto search = (base / pattern).string();

        WIN32_FIND_DATAA match{};
        const HANDLE files = FindFirstFileA(search.c_str(), &match);
        if (files == INVALID_HANDLE_VALUE)
            continue;

        do
        {
            if ((match.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
                list << relativeDirectory << match.cFileName << '\n';
        }
        while (FindNextFileA(files, &match));
        FindClose(files);
    }

    list.close();
    return list ? 0 : -1;
}
