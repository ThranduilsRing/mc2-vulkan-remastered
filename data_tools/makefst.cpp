// makefst: build a fast-file (FST) archive from a directory or a response list, or extract one.
#include "gameos.hpp"
#include "ffile.h"
#include "common.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr auto kIntMax = static_cast<std::uintmax_t>(std::numeric_limits<int>::max());

struct Command {
    fs::path archivePath;
    fs::path sourceDir = ".";
    fs::path listFile;
    fs::path mountPoint;
    bool unpack = false;
};

// One archive member: where it lives under the source directory, and the spelling stored in the archive.
struct Member {
    fs::path relative;
    std::string label;
};

fs::path cleanRelative(std::string text) {
    std::ranges::replace(text, '\\', '/');
    return fs::path(text).lexically_normal();
}

// A member may not be empty, rooted, or climb out of its base directory.
bool staysInside(const fs::path& candidate) {
    if (candidate.empty() || candidate.has_root_path())
        return false;
    return *candidate.begin() != "..";
}

// Response lines keep their own separators as the label: the archive stores and hashes that spelling.
std::optional<std::vector<Member>> membersFromList(const fs::path& listFile) {
    std::ifstream list(listFile);
    std::vector<Member> found;
    std::string text;
    while (std::getline(list, text)) {
        const auto lastText = text.find_last_not_of(" \t\n\v\f\r");
        text.erase(lastText == std::string::npos ? 0 : lastText + 1);
        if (text.empty())
            continue;
        fs::path relative = cleanRelative(text);
        if (!staysInside(relative))
            return std::nullopt;
        found.push_back({std::move(relative), text});
    }
    if (!list.eof())
        return std::nullopt;
    return found;
}

std::optional<std::vector<Member>> membersFromTree(const fs::path& root, const fs::path& archivePath) {
    std::error_code ec;
    const fs::path self = fs::absolute(archivePath, ec).lexically_normal();
    if (ec)
        return std::nullopt;

    std::vector<fs::path> paths;
    fs::recursive_directory_iterator walk(root, ec);
    for (const fs::recursive_directory_iterator stop; !ec && walk != stop; walk.increment(ec)) {
        if (!walk->is_regular_file(ec))
            continue;
        const fs::path whole = fs::absolute(walk->path(), ec).lexically_normal();
        if (!ec && whole != self)
            paths.push_back(walk->path().lexically_relative(root));
    }
    if (ec)
        return std::nullopt;

    std::ranges::sort(paths);
    std::vector<Member> found;
    for (auto& path : paths) {
        std::string label = path.generic_string();
        found.push_back({std::move(path), std::move(label)});
    }
    return found;
}

std::string lowered(std::string text) {
    for (char& ch : text) {
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
    }
    return text;
}

bool buildArchive(const Command& cmd) {
    auto members = cmd.listFile.empty() ? membersFromTree(cmd.sourceDir, cmd.archivePath)
                                        : membersFromList(cmd.listFile);
    if (!members || members->size() > kIntMax)
        return false;

    FastFile out;
    const std::string target = cmd.archivePath.string();
    // Archives are always written compressed: readers cannot load uncompressed fast files yet.
    if (out.create(target.c_str(), true) != NO_ERR)
        return false;
    if (out.reserve(static_cast<int>(members->size())) != NO_ERR)
        return false;

    const std::string prefix = cmd.mountPoint.empty() ? std::string() : cmd.mountPoint.generic_string() + "/";
    for (const Member& member : *members) {
        const fs::path source = cmd.sourceDir / member.relative;
        std::error_code ec;
        const std::uintmax_t length = fs::file_size(source, ec);
        if (ec || length > kIntMax)
            return false;

        std::vector<char> bytes(static_cast<std::size_t>(length));
        std::ifstream in(source, std::ios::binary);
        if (!in)
            return false;
        if (!bytes.empty() && !in.read(bytes.data(), static_cast<std::streamsize>(length)))
            return false;

        const std::string stored = lowered(prefix + member.label);
        if (stored.size() >= MAX_FILENAME_SIZE)
            return false;
        if (out.writeFast(stored.c_str(), bytes.data(), static_cast<int>(length)) != NO_ERR)
            return false;
    }
    return true;
}

bool writeOut(const fs::path& where, const std::vector<char>& bytes) {
    if (create_path(where.parent_path()) != 0)
        return false;
    std::ofstream sink(where, std::ios::binary);
    if (!sink)
        return false;
    if (!bytes.empty() && !sink.write(bytes.data(), static_cast<std::streamsize>(bytes.size())))
        return false;
    sink.close();
    return static_cast<bool>(sink);
}

bool unpackArchive(const Command& cmd) {
    FastFile in;
    const std::string source = cmd.archivePath.string();
    if (in.open(source.c_str()) != NO_ERR)
        return false;

    const auto* table = in.getFilesInfo();
    const long count = in.getNumFiles();
    for (long i = 0; i < count; ++i) {
        const auto& info = *table[i].pfe;
        const std::string_view stored(info.name, strnlen(info.name, std::size(info.name)));
        if (stored.size() == std::size(info.name))
            return false;

        const fs::path relative = cleanRelative(std::string(stored));
        if (!staysInside(relative))
            return false;

        const long handle = in.openFast(info.hash, info.name);
        if (handle < 0)
            return false;
        std::vector<char> bytes(info.realSize);
        const long got = in.readFast(static_cast<DWORD>(handle), bytes.data(), info.realSize);
        in.closeFast(static_cast<DWORD>(handle));
        if (got < 0 || static_cast<std::size_t>(got) != bytes.size())
            return false;

        if (!writeOut(cmd.sourceDir / relative, bytes))
            return false;
    }
    return true;
}

// Returns false when the command line is malformed.
bool parseCommand(int argc, char** argv, Command& cmd) {
    int i = 1;
    while (i < argc) {
        const std::string_view flag = argv[i++];
        if (flag == "-d") {
            cmd.unpack = true;
            continue;
        }
        if (flag == "-c")
            continue;
        if (i == argc)
            return false;
        const std::string_view value = argv[i++];
        if (flag == "-f")
            cmd.archivePath = value;
        else if (flag == "-p")
            cmd.sourceDir = value;
        else if (flag == "-m")
            cmd.mountPoint = cleanRelative(std::string(value));
        else if (flag == "-rsp")
            cmd.listFile = value;
        else
            return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    Command cmd;
    if (!parseCommand(argc, argv, cmd))
        return -1;
    if (cmd.archivePath.empty()) {
        std::printf("Usage: %s [-d] [-c] -f <archive> [-p <directory>] [-m <mount>] [-rsp <file>]\n", argv[0]);
        return -1;
    }

    const bool ok = cmd.unpack ? unpackArchive(cmd) : buildArchive(cmd);
    if (!ok)
        std::fprintf(stderr, "Could not %s the FST archive.\n", cmd.unpack ? "extract" : "create");
    return ok ? 0 : -1;
}
