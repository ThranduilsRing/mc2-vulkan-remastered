// pak: pack a response-file list of files into a packet file, or unpack a
// packet file into packet_<n> files. Written from the command-line contract.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "toolos.hpp"
#include "mclib.h"
#include "common.hpp"

// NS3: systemHeap defined in mclib/heap.cpp (engine boundary).
// NS3: fastFiles/numFastFiles/maxFastFiles defined in mclib/fastfile.cpp (engine boundary).

namespace {

constexpr std::string_view kNullTag = "<NULL>";

struct Settings {
    const char* packPath = nullptr;
    const char* listPath = nullptr;
    const char* destDir = ".";
    bool extract = false;
};

// A requested packet: the file to store, or nothing when the list asked for a NUL packet.
struct Item {
    std::string file;
    bool blank = false;
};

void showUsage(const char* exeName) {
    std::printf("%s [-d] [-c] <-f pak_file> [-r rsp_file] [-p path]\n", exeName);
    std::printf("\\t-d - unpack\n");
    std::printf("\\t-c - compress (when packing)\n");
    std::printf("\\t-r - rsp file with file list\n");
}

// Fills settings from argv; flags that are unknown or lack their value are skipped.
void readArguments(int argc, char** argv, Settings& settings) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view flag = argv[i];
        const bool valueFollows = i + 1 < argc;
        if (flag == "-d") {
            settings.extract = true;
        } else if (valueFollows && flag == "-f") {
            settings.packPath = argv[++i];
        } else if (valueFollows && flag == "-p") {
            settings.destDir = argv[++i];
        } else if (valueFollows && flag == "-r") {
            settings.listPath = argv[++i];
        }
    }
}

// Lower-cases ASCII and swaps foreign separators for the local one.
std::string localizePath(std::string text) {
    for (char& ch : text) {
        if (ch == '\\')
            ch = PATH_SEPARATOR_AS_CHAR;
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch + ('a' - 'A'));
    }
    return text;
}

Item itemFromListLine(std::string_view text, const std::string& listDir) {
    Item item;
    if (text.substr(0, kNullTag.size()) == kNullTag) {
        item.blank = true;
        return item;
    }
    const size_t keep = text.find_last_not_of("\r\n ") + 1;   // npos + 1 wraps to 0: all blanks
    item.file = localizePath(listDir + PATH_SEPARATOR + std::string(text.substr(0, keep)));
    return item;
}

// The rsp format is read in records of at most 1023 bytes: a longer line goes on as
// further records, each its own packet slot. A record keeps its '\n' when it reached
// one, and its text stops at the first NUL byte.
constexpr size_t kListRecordMax = 1023;

std::string_view takeListRecord(std::string_view& rest) {
    const size_t lineEnd = rest.find('\n');
    const size_t used = std::min(lineEnd == std::string_view::npos ? rest.size() : lineEnd + 1, kListRecordMax);
    std::string_view record = rest.substr(0, used);
    rest.remove_prefix(used);
    return record.substr(0, record.find('\0'));
}

// Directory part of the list path, with '.' standing in when it has none.
std::string directoryOf(const char* listPath) {
    std::string path = listPath;
    for (char& ch : path) {
        if (ch == '\\')
            ch = PATH_SEPARATOR_AS_CHAR;
    }
    const size_t last = path.rfind(PATH_SEPARATOR_AS_CHAR);
    return last == std::string::npos ? std::string(".") : path.substr(0, last);
}

bool slurp(const std::string& path, std::vector<uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in)
        return false;
    const std::streamoff length = in.tellg();
    out.assign(length > 0 ? static_cast<size_t>(length) : 0, 0);
    in.seekg(0);
    if (!out.empty())
        in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return static_cast<size_t>(in.gcount()) == out.size();
}

int extractAll(const Settings& settings) {
    PacketFile packFile;
    if (packFile.open(settings.packPath, READ, 50, true) != NO_ERR) {
        PAUSE(("Cannot open pack file %s\n", settings.packPath));
        return -1;
    }

    if (create_path(settings.destDir) != 0) {
        SPEW(("pak", "Cannot create folder %s\n", settings.destDir));
        packFile.close();
        return -1;
    }

    std::vector<unsigned char> buffer;
    const int count = static_cast<int>(packFile.getNumPackets());
    for (int number = 0; number < count; ++number) {
        if (packFile.seekPacket(number) != NO_ERR)
            continue;   // unreadable packet: skipped, its number stays unused

        const size_t size = static_cast<size_t>(packFile.getPacketSize());
        buffer.assign(size, 0);
        if (size > 0)
            packFile.readPacket(number, buffer.data());

        const std::string outPath = std::string(settings.destDir) + PATH_SEPARATOR + "packet_" + std::to_string(number);
        std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            SPEW(("pak", "Cannot create file %s\n", outPath.c_str()));
            continue;
        }
        if (size > 0)
            out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(size));
        out.close();
        if (!out)
            SPEW(("pak", "Cannot write file %s fully\n", outPath.c_str()));
    }

    packFile.close();
    return 0;
}

int buildFromList(const Settings& settings, bool deflate) {
    PacketFile packFile;
    if (packFile.create(settings.packPath) != NO_ERR) {
        SPEW(("pack: ", "Failed to create new pack file %s\n", settings.packPath));
        return -1;
    }

    std::ifstream list(settings.listPath);
    if (!list) {
        SPEW(("pack: ", "Failed to open rsp file %s\n", settings.listPath));
        return -1;
    }

    const std::string listDir = directoryOf(settings.listPath);
    const std::string listText{std::istreambuf_iterator<char>(list), std::istreambuf_iterator<char>()};
    std::vector<Item> items;
    for (std::string_view rest = listText; !rest.empty();) {
        std::string_view record = takeListRecord(rest);
        if (record.ends_with('\n')) {
            record.remove_suffix(1);
            if (record.ends_with('\r'))
                record.remove_suffix(1);
        }
        if (!record.empty())
            items.push_back(itemFromListLine(record, listDir));
    }

    packFile.reserve(static_cast<unsigned int>(items.size()));

    const int method = deflate ? STORAGE_TYPE_ZLIB : STORAGE_TYPE_RAW;
    std::vector<uint8_t> bytes;
    int next = 0;
    for (const Item& item : items) {
        if (item.blank || !gos_FileExists(item.file.c_str())) {
            if (!item.blank)
                SPEW(("DBG", "File %s does not exists though present in .rsp file, will be insluded as NULL packet instead\n", item.file.c_str()));
            packFile.writePacket(next++, nullptr, 0, STORAGE_TYPE_NUL);
            continue;
        }
        SPEW(("DBG", "File: %s\n", item.file.c_str()));
        if (!slurp(item.file, bytes)) {
            STOP(("Cannot open file: %s\n", item.file.c_str()));
            continue;
        }
        packFile.writePacket(next++, bytes.data(), bytes.size(), method);
    }

    packFile.close();
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc <= 1) {
        showUsage(argv[0]);
        return 1;
    }

    // Must be off before any file is opened, or the engine goes looking for a CD.
    Environment.checkCDForFiles = false;

    Settings settings;
    readArguments(argc, argv, settings);

    if (settings.packPath == nullptr) {
        SPEW(("pak", "No pack file given (-f)\n"));
        showUsage(argv[0]);
        return 1;
    }
    if (settings.listPath == nullptr && !settings.extract) {
        SPEW(("pak", "No rsp file given (-r) and not unpacking (-d)\n"));
        showUsage(argv[0]);
        return 1;
    }

    if (settings.extract)
        return extractAll(settings);
    // Always compressed: the fast-file reader cannot read raw packets.
    return buildFromList(settings, true);
}
