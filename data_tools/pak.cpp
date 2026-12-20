// pak: pack a response-file list of files into a packet file, or unpack a
// packet file into packet_<n> files. Written from the command-line contract.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "gameos.hpp"
#include "toolos.hpp"

#include "mclib.h"

#include "common.hpp"

// NS3: systemHeap defined in mclib/heap.cpp (engine boundary).
// NS3: fastFiles/numFastFiles/maxFastFiles defined in mclib/fastfile.cpp (engine boundary).

namespace {

const char kNullMarker[] = "<NULL>";

struct Options
{
    const char* pakPath = nullptr;
    const char* rspPath = nullptr;
    const char* outDir = ".";
    bool unpackMode = false;
};

void printUsage(const char* program)
{
    std::printf("%s [-d] [-c] <-f pak_file> [-r rsp_file] [-p path]\n", program);
    std::printf("\\t-d - unpack\n");
    std::printf("\\t-c - compress (when packing)\n");
    std::printf("\\t-r - rsp file with file list\n");
}

char asciiLower(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// One packet slot of the output: a path to load, or none for a NUL packet.
struct Entry
{
    bool isNull;
    std::string path;
};

// Turns one rsp line (newline already removed) into an entry.
Entry makeEntry(std::string line, const std::string& baseDir)
{
    if (line.compare(0, sizeof(kNullMarker) - 1, kNullMarker) == 0)
        return Entry{true, std::string()};

    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\n'))
        line.pop_back();

    std::string full = baseDir + PATH_SEPARATOR + line;
    for (char& c : full) {
        if (c == '\\')
            c = PATH_SEPARATOR_AS_CHAR;
        c = asciiLower(c);
    }
    return Entry{false, full};
}

bool readWholeFile(const std::string& path, std::vector<uint8_t>& bytes)
{
    FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp)
        return false;
    std::fseek(fp, 0, SEEK_END);
    const long size = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    bytes.assign(size > 0 ? static_cast<size_t>(size) : 0, 0);
    const size_t got = bytes.empty() ? 0 : std::fread(bytes.data(), 1, bytes.size(), fp);
    std::fclose(fp);
    return got == bytes.size();
}

int unpackPacketFile(const char* pakPath, const char* outDir)
{
    if (!pakPath || !outDir)
        return -1;

    PacketFile packets;
    if (NO_ERR != packets.open(pakPath, READ, 50, true)) { // true: keep name case
        PAUSE(("Error opening packet file\n"));
        return -1;
    }
    if (create_path(outDir))
        return -1;

    std::vector<uint8_t> scratch;
    const int count = packets.getNumPackets();
    for (int n = 0; n < count; ++n) {
        if (NO_ERR != packets.seekPacket(n))
            continue;
        const size_t size = static_cast<size_t>(packets.getPacketSize());
        if (scratch.size() < size)
            scratch.resize(size);
        packets.readPacket(n, scratch.data());

        char target[1024];
        S_snprintf(target, sizeof(target), "%s" PATH_SEPARATOR "packet_%d", outDir, n);
        FILE* out = std::fopen(target, "wb");
        if (!out) {
            SPEW(("unpack: ", "Failed to open packet_%d file for writing\n", n));
            continue;
        }
        if (std::fwrite(scratch.data(), 1, size, out) != size)
            SPEW(("unpack: ", "Failed to write data to packet_%d file\n", n));
        std::fclose(out);
    }
    return 0;
}

int packFromList(const char* pakPath, const char* rspPath, bool compress)
{
    if (!pakPath || !rspPath)
        return -1;

    PacketFile packets;
    if (NO_ERR != packets.create(pakPath)) {
        SPEW(("pack: ", "Failed to create new pack file %s\n", pakPath));
        return -1;
    }

    // Entries are relative to the directory holding the rsp file.
    std::string baseDir = ".";
    {
        std::string rsp(rspPath);
        for (char& c : rsp) {
            if (c == '\\')
                c = PATH_SEPARATOR_AS_CHAR;
        }
        const size_t cut = rsp.rfind(PATH_SEPARATOR_AS_CHAR);
        if (cut != std::string::npos)
            baseDir = rsp.substr(0, cut);
    }

    FILE* rsp = std::fopen(rspPath, "r");
    if (!rsp) {
        SPEW(("pack: ", "Failed to open rsp file %s\n", rspPath));
        return -1;
    }

    std::vector<Entry> entries;
    char raw[1024];
    while (std::fgets(raw, sizeof(raw), rsp)) {
        std::string line(raw);
        const bool hadNewline = !line.empty() && line.back() == '\n';
        if (hadNewline)
            line.pop_back();
        if (hadNewline && !line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            continue;
        entries.push_back(makeEntry(line, baseDir));
    }
    std::fclose(rsp);

    packets.reserve(static_cast<unsigned int>(entries.size()));

    const int storage = compress ? STORAGE_TYPE_ZLIB : STORAGE_TYPE_RAW;
    std::vector<uint8_t> content;
    int slot = 0;
    for (const Entry& entry : entries) {
        const bool usable = !entry.isNull && gos_FileExists(entry.path.c_str());
        if (!usable) {
            if (!entry.isNull)
                SPEW(("DBG", "File %s does not exists though present in .rsp file, will be insluded as NULL packet instead\n", entry.path.c_str()));
            packets.writePacket(slot++, nullptr, 0, STORAGE_TYPE_NUL);
            continue;
        }
        SPEW(("DBG", "File: %s\n", entry.path.c_str()));
        if (!readWholeFile(entry.path, content)) {
            STOP(("Cannot open file: %s\n", entry.path.c_str()));
            continue;
        }
        packets.writePacket(slot++, content.data(), content.size(), storage);
    }

    packets.close();
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc < 2) {
        printUsage(argv[0]);
        return 1;
    }

    Environment.checkCDForFiles = false;

    Options opt;
    for (int i = 1; i < argc; ++i) {
        const bool hasValue = i + 1 < argc;
        if (0 == std::strcmp(argv[i], "-d")) {
            opt.unpackMode = true;
        } else if (0 == std::strcmp(argv[i], "-f") && hasValue) {
            opt.pakPath = argv[++i];
        } else if (0 == std::strcmp(argv[i], "-p") && hasValue) {
            opt.outDir = argv[++i];
        } else if (0 == std::strcmp(argv[i], "-r") && hasValue) {
            opt.rspPath = argv[++i];
        }
    }

    if (!opt.pakPath) {
        SPEW(("DBG", "No pack file given\n"));
        printUsage(argv[0]);
        return 1;
    }
    if (!opt.rspPath && !opt.unpackMode) {
        SPEW(("DBG", "No rsp file given\n"));
        printUsage(argv[0]);
        return 1;
    }

    if (opt.unpackMode)
        return unpackPacketFile(opt.pakPath, opt.outDir);
    // Always compressed: the fast-file reader has no raw-packet path.
    return packFromList(opt.pakPath, opt.rspPath, true);
}
