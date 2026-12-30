#include "doctest.h"
#include "content_ir.h"
#include "gameos/cook_cache.h"
#include "fast_hash.h"
#include "vfs.h"
#include <cstring>
#include <filesystem>
#include <fstream>

TEST_CASE("content_ir decode copies cooked node blocks byte for byte and refuses truncation") {
    namespace fs = std::filesystem;
    const fs::path old = fs::current_path(), dir = fs::temp_directory_path() / "mc2_content_ir_decode";
    fs::remove_all(dir); fs::create_directories(dir); fs::current_path(dir);
    struct Restore { fs::path old, dir; ~Restore() { fs::current_path(old); std::error_code ec; fs::remove_all(dir, ec); } } restore{old, dir};
    const std::string source = "model.tgl";
    std::ofstream(source, std::ios::binary) << "source";
    mc2::content::Asset original;
    original.parameters = "axis:2";
    original.materials.push_back({"tex", true});
    mc2::content::Node node;
    node.name = "body"; node.parent = "root"; node.center = {1, 2, 3}; node.relativeCenter = {-1, -2, -3};
    node.vertices.resize(7); node.triangles.resize(5);
    for (size_t i = 0; i < node.vertices.size(); ++i) {
        node.vertices[i].position = {float(i), 1, 2};
        node.vertices[i].normal = {0, 1, 0};
        node.vertices[i].aRGBLight = 0xff00ff00u + static_cast<DWORD>(i);
    }
    for (size_t i = 0; i < node.triangles.size(); ++i) {
        node.triangles[i].Vertices[0] = 0; node.triangles[i].Vertices[1] = 1; node.triangles[i].Vertices[2] = 2;
        node.triangles[i].localTextureHandle = static_cast<DWORD>(i + 3);
        node.triangles[i].renderStateFlags = static_cast<DWORD>(i + 4);
        node.triangles[i].uvdata = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f};
        node.triangles[i].faceNormal = {0, 0, 1};
    }
    original.nodes.push_back(std::move(node));
    REQUIRE(mc2::content::cook(original, source));
    mc2::content::Asset loaded;
    loaded.parameters = "axis:2";
    REQUIRE(mc2::content::loadCached(loaded, source));
    REQUIRE(loaded.nodes.size() == 1);
    REQUIRE(loaded.materials.size() == 1);
    const auto& a = original.nodes[0]; const auto& b = loaded.nodes[0];
    REQUIRE(a.vertices.size() == b.vertices.size());
    REQUIRE(a.triangles.size() == b.triangles.size());
    CHECK(std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(TG_TypeVertex)) == 0);
    CHECK(std::memcmp(a.triangles.data(), b.triangles.data(), a.triangles.size() * sizeof(TG_TypeTriangle)) == 0);
    const uint64_t digest = mc2::vfs::contentDigest(source);
    uint8_t digestBytes[8];
    std::memcpy(digestBytes, &digest, sizeof(digest));
    const uint64_t key = mc2::content::fastHash(std::span<const uint8_t>(digestBytes, 8), mc2::content::precookParamHash(original));
    const mc2cache::CacheKind kind{"model-", ".mci", 4096, 512ull << 20};
    auto blob = mc2cache::readEntry("cache/content-model", kind, key);
    REQUIRE(blob.has_value());
    blob->resize(blob->size() - 4);
    const uint64_t h = mc2::content::fastHash(std::span<const uint8_t>(*blob).subspan(8));
    std::memcpy(blob->data(), &h, 8);
    REQUIRE(mc2cache::writeEntry("cache/content-model", kind, key, *blob));
    mc2::content::Asset broken; broken.parameters = "axis:2";
    CHECK_FALSE(mc2::content::loadCached(broken, source));
}

TEST_CASE("content_ir cook keeps a valid asset when the cache directory cannot be written") {
    namespace fs = std::filesystem;
    const fs::path old = fs::current_path(), dir = fs::temp_directory_path() / "mc2_content_ir_unwritable";
    fs::remove_all(dir); fs::create_directories(dir); fs::current_path(dir);
    struct Restore { fs::path old, dir; ~Restore() { fs::current_path(old); std::error_code ec; fs::remove_all(dir, ec); } } restore{old, dir};
    std::ofstream("cache", std::ios::binary) << "a file where the cache folder should be";
    std::ofstream("unwritable.tgl", std::ios::binary) << "source";
    mc2::content::Asset asset;
    mc2::content::Node node;
    node.name = "body"; node.vertices.resize(3); node.triangles.resize(1);
    for (auto& v : node.vertices) v.normal = {0, 1, 0};
    node.triangles[0].Vertices[1] = 1; node.triangles[0].Vertices[2] = 2;
    node.triangles[0].faceNormal = {0, 0, 1};
    asset.nodes.push_back(std::move(node));
    CHECK(mc2::content::cook(asset, "unwritable.tgl"));
}
