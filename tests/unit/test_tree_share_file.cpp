// tests/unit/test_tree_share_file.cpp
// WHAT: the stored tree shadow file reader refuses a cut-off file, a wrong key, a wrong version, a wrong chunk count and a damaged payload (it then
// returns nothing and the game keeps today's live tree shadow).
#include "doctest.h"
#include "../../GameOS/gameos/tree_share_file.h"
#include <cstring>

namespace
{
std::filesystem::path writeFile(const char* name, uint32_t version, uint32_t chunks, uint64_t key, size_t payload, size_t cut = 0)
{
    const auto path = std::filesystem::temp_directory_path() / name;
    uint32_t h[7] = {kShareMagic, version, chunks, static_cast<uint32_t>(key), static_cast<uint32_t>(key >> 32), 0, 4096};
    std::vector<char> bytes(sizeof h + payload, 0x5A);
    std::memcpy(bytes.data(), h, sizeof h);
    std::ofstream(path, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size() - cut));
    return path;
}
}

TEST_CASE("tree share file: anything but a whole matching file is refused")
{
    CHECK(readShare(writeFile("ts_ok_shape.tsz", kShareVersion, 25, 7, 64), 25, 7, 1000).empty());   // right header, damaged payload
    CHECK(readShare(writeFile("ts_version.tsz", kShareVersion + 1, 25, 7, 64), 25, 7, 1000).empty());
    CHECK(readShare(writeFile("ts_key.tsz", kShareVersion, 25, 8, 64), 25, 7, 1000).empty());
    CHECK(readShare(writeFile("ts_chunks.tsz", kShareVersion, 24, 7, 64), 25, 7, 1000).empty());
    CHECK(readShare(writeFile("ts_cut.tsz", kShareVersion, 25, 7, 0, 10), 25, 7, 1000).empty());   // cut off inside the header
    CHECK(readShare("ts_missing_file.tsz", 25, 7, 1000).empty());
}
