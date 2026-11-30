#include "doctest.h"
#include <zlib.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

TEST_CASE("zlib/real archive and save streams match the 1.2.3 decoder") {
    CHECK(std::string(zlibVersion()) == "1.3.1");
    CHECK(std::string(ZLIB_VERSION) == zlibVersion());
    const auto root = std::filesystem::path(MC2_REPO_ROOT) / "tests/fixtures/zlib";
    auto load = [&](const std::string& name) {
        std::ifstream f(root / name, std::ios::binary);
        REQUIRE(f.good());
        return std::vector<unsigned char>(std::istreambuf_iterator<char>(f), {});
    };
    for (const auto* name : {"fst", "pak", "save", "mod"}) {
        CAPTURE(name);
        const auto compressed = load(std::string(name) + ".z");
        const auto expected = load(std::string(name) + ".raw");
        std::vector<unsigned char> decoded(expected.size());
        uLongf size = static_cast<uLongf>(decoded.size());
        REQUIRE(uncompress(decoded.data(), &size, compressed.data(),
                           static_cast<uLong>(compressed.size())) == Z_OK);
        CHECK(size == expected.size());
        CHECK(decoded == expected);
    }
}
