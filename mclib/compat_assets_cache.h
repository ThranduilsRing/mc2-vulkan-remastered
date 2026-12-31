#pragma once
// The stock-mode compat-kit scan (vfs.cpp compatMechAssets: every compat mech's appearance INI and multishape headers)
// costs ~1.5K small reads, 3-4 s on a busy host, on every mount. Its result is a pure function of the compat layers'
// files, so it is cached in mods/<first compat layer>/.compat-assets-cache keyed by each layer's mod-index signature
// (count + max mtime, the same proof of "unchanged" the mod index cache uses). Pure text format, doctest-covered.
#include "mod_cache_sig.h"

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

struct CompatAssetsLayer {
    std::string modId;
    ModCacheSignature sig;
    bool operator==(const CompatAssetsLayer& o) const { return modId == o.modId && modCacheSignatureMatches(sig, o.sig); }
};
struct CompatAssets {
    std::unordered_set<std::string> models;    // index keys the compat layers serve in stock mode
    std::unordered_set<std::string> textures;  // stock-size texture leaf names those models reference
};

inline constexpr const char* kCompatAssetsHeader = "MC2COMPATASSETS 2";

inline std::string formatCompatAssetsCache(const std::vector<CompatAssetsLayer>& layers, const CompatAssets& assets) {
    std::string out = std::string(kCompatAssetsHeader) + "\n";
    char line[96];
    for (const auto& layer : layers) {
        std::snprintf(line, sizeof(line), " %llu %llu %llu\n", layer.sig.fileCount, layer.sig.maxMtime, layer.sig.treeHash);
        out += "layer " + layer.modId + line;
    }
    const auto section = [&](const char* name, const std::unordered_set<std::string>& items) {
        out += std::string(name) + " " + std::to_string(items.size()) + "\n";
        for (const auto& item : items) out += item + "\n";
    };
    section("models", assets.models);
    section("textures", assets.textures);
    return out + "end\n";   // a cut-off file loses this line, so it never yields a shortened last name
}

// The cached assets when text was written for exactly these layers (same ids, order and signatures) and is complete.
inline std::optional<CompatAssets> parseCompatAssetsCache(const std::string& text, const std::vector<CompatAssetsLayer>& layers) {
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || line != kCompatAssetsHeader) return std::nullopt;
    std::vector<CompatAssetsLayer> stored;
    while (std::getline(in, line) && line.rfind("layer ", 0) == 0) {
        std::istringstream fields(line.substr(6));
        CompatAssetsLayer layer;
        if (!(fields >> layer.modId >> layer.sig.fileCount >> layer.sig.maxMtime >> layer.sig.treeHash)) return std::nullopt;
        stored.push_back(std::move(layer));
    }
    if (stored != layers) return std::nullopt;
    CompatAssets assets;
    const auto section = [&](const char* name, std::unordered_set<std::string>& items) {
        const std::string tag = std::string(name) + " ";
        if (line.rfind(tag, 0) != 0) return false;
        char* end = nullptr;
        const unsigned long long count = std::strtoull(line.c_str() + tag.size(), &end, 10);
        if (end == line.c_str() + tag.size() || *end != '\0') return false;
        for (unsigned long long i = 0; i < count; ++i) {
            if (!std::getline(in, line) || line.empty()) return false;
            items.insert(line);
        }
        return true;
    };
    if (!section("models", assets.models) || !std::getline(in, line) || !section("textures", assets.textures)) return std::nullopt;
    if (!std::getline(in, line) || line != "end" || in.peek() != std::char_traits<char>::eof()) return std::nullopt;
    return assets;
}
