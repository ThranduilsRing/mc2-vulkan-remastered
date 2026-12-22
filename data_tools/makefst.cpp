#include "gameos.hpp"
#include "ffile.h"
#include "common.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace
{
namespace fs = std::filesystem;

struct Arguments
{
    fs::path archive;
    fs::path directory = ".";
    fs::path response;
    fs::path mount;
    bool extract = false;
    bool compress = false;
};

fs::path memberPath(std::string name)
{
    std::replace(name.begin(), name.end(), '\\', '/');
    return fs::path(name).lexically_normal();
}

bool isRelativeMember(const fs::path& name)
{
    return !name.empty() && !name.has_root_path() && *name.begin() != "..";
}

// names holds each member as listed: response lines keep their separators, because the archive stores and hashes that spelling.
bool collectMembers(const Arguments& arguments, std::vector<fs::path>& members, std::vector<std::string>& names)
{
    if (!arguments.response.empty())
    {
        std::ifstream response(arguments.response);
        std::string line;
        while (std::getline(response, line))
        {
            while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
                line.pop_back();
            if (!line.empty())
            {
                auto member = memberPath(line);
                if (!isRelativeMember(member))
                    return false;
                members.push_back(std::move(member));
                names.push_back(line);
            }
        }
        return response.eof();
    }

    std::error_code error;
    const auto archive = fs::absolute(arguments.archive, error).lexically_normal();
    if (error)
        return false;

    fs::recursive_directory_iterator entries(arguments.directory, error);
    for (; !error && entries != fs::recursive_directory_iterator{}; entries.increment(error))
    {
        if (entries->is_regular_file(error))
        {
            const auto file = fs::absolute(entries->path(), error).lexically_normal();
            if (!error && file != archive)
                members.push_back(entries->path().lexically_relative(arguments.directory));
        }
    }
    std::sort(members.begin(), members.end());
    for (const auto& member : members)
        names.push_back(member.generic_string());
    return !error;
}

bool packArchive(const Arguments& arguments)
{
    std::vector<fs::path> members;
    std::vector<std::string> names;
    if (!collectMembers(arguments, members, names) || members.size() > std::numeric_limits<int>::max())
        return false;

    FastFile archive;
    const std::string archivePath = arguments.archive.string();
    if (archive.create(archivePath.c_str(), arguments.compress) != NO_ERR ||
        archive.reserve(static_cast<int>(members.size())) != NO_ERR)
        return false;

    for (std::size_t index = 0; index < members.size(); ++index)
    {
        const auto& member = members[index];
        const auto source = arguments.directory / member;
        std::error_code error;
        const auto size = fs::file_size(source, error);
        if (error || size > std::numeric_limits<int>::max())
            return false;

        std::ifstream input(source, std::ios::binary);
        std::vector<char> payload(static_cast<std::size_t>(size));
        if (!input || (!payload.empty() && !input.read(payload.data(), static_cast<std::streamsize>(size))))
            return false;

        auto name = arguments.mount.empty() ? names[index] : arguments.mount.generic_string() + "/" + names[index];
        for (char& character : name)
        {
            if (character >= 'A' && character <= 'Z')
                character = static_cast<char>(character + ('a' - 'A'));
        }
        if (name.size() >= MAX_FILENAME_SIZE ||
            archive.writeFast(name.c_str(), payload.data(), static_cast<int>(size)) != NO_ERR)
            return false;
    }

    return true;
}

bool extractArchive(const Arguments& arguments)
{
    FastFile archive;
    const auto archivePath = arguments.archive.string();
    if (archive.open(archivePath.c_str()) != NO_ERR)
        return false;

    const auto* entries = archive.getFilesInfo();
    for (long index = 0; index < archive.getNumFiles(); ++index)
    {
        const auto& entry = *entries[index].pfe;
        const auto nameEnd = std::find(std::begin(entry.name), std::end(entry.name), '\0');
        if (nameEnd == std::end(entry.name))
            return false;

        const auto member = memberPath(std::string(entry.name, nameEnd));
        if (!isRelativeMember(member))
            return false;

        const long handle = archive.openFast(entry.hash, entry.name);
        if (handle < 0)
            return false;

        std::vector<char> payload(entry.realSize);
        const long count = archive.readFast(static_cast<DWORD>(handle), payload.data(), entry.realSize);
        archive.closeFast(static_cast<DWORD>(handle));
        if (count < 0 || static_cast<std::size_t>(count) != payload.size())
            return false;

        const auto outputPath = arguments.directory / member;
        if (create_path(outputPath.parent_path()) != 0)
            return false;
        std::ofstream output(outputPath, std::ios::binary);
        if (!output || (!payload.empty() && !output.write(payload.data(), static_cast<std::streamsize>(payload.size()))))
            return false;
        output.close();
        if (!output)
            return false;
    }

    return true;
}
}

int main(int argc, char** argv)
{
    Arguments arguments;
    for (int index = 1; index < argc; ++index)
    {
        const std::string_view flag = argv[index];
        if (flag == "-d")
            arguments.extract = true;
        else if (flag == "-c")
            arguments.compress = true;
        else if (index + 1 < argc)
        {
            const std::string_view value = argv[++index];
            if (flag == "-f")
                arguments.archive = value;
            else if (flag == "-p")
                arguments.directory = value;
            else if (flag == "-m")
                arguments.mount = memberPath(std::string(value));
            else if (flag == "-rsp")
                arguments.response = value;
            else
                return -1;
        }
        else
            return -1;
    }

    if (arguments.archive.empty())
    {
        std::printf("Usage: %s [-d] [-c] -f <archive> [-p <directory>] [-m <mount>] [-rsp <file>]\n", argv[0]);
        return -1;
    }

    // Archives are always written compressed: readers cannot load uncompressed fast files yet.
    arguments.compress = true;

    const bool success = arguments.extract ? extractArchive(arguments) : packArchive(arguments);
    if (!success)
        std::fprintf(stderr, "Could not %s the FST archive.\n", arguments.extract ? "extract" : "create");
    return success ? 0 : -1;
}
