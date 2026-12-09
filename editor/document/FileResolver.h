#pragma once

#include "MissionDocument.h"

#include <functional>
#include <memory>

namespace editor::document {

struct ResolvedFile {
    std::vector<std::byte> bytes;
    std::string key, layer;
    std::filesystem::path source;
};

// Files the resolver cannot index from disk: the game's mounted .mc2pak archives (a release install ships its stock data only
// inside paks/*.mc2pak, with no loose data/ and no FST). The host supplies the lookups so the portable editor stays free of the
// archive reader. Keys are normalized (lower case, '/').
struct ExternalFiles {
    std::function<std::optional<std::vector<std::byte>>(std::string_view key)> read;
    std::function<std::vector<std::string>(std::string_view prefix)> keys;
};

struct ResolverConfig {
    std::filesystem::path base, mods;
    std::string activeMod;
    // Launcher dependencies follow manifest dependencies, highest priority first.
    std::vector<std::string> dependencies;
    // Consulted for a key no mod or loose file provides, and ahead of the base FST layer (the packs sit above the FST in the game's VFS).
    std::shared_ptr<const ExternalFiles> external;
};

class FileResolver {
public:
    static std::expected<FileResolver, LoadError> mount(ResolverConfig config);
    std::expected<ResolvedFile, LoadError> read(std::string_view key) const;
    static std::string normalize(std::string_view key);
    std::vector<std::string> keys(std::string_view prefix) const;
    const ResolverConfig& config() const { return config_; }
private:
    struct Location {
        std::filesystem::path path;
        std::string layer;
        std::uint32_t offset{}, encoded{}, decoded{};
        bool archive{}, lzw{};
    };
    ResolverConfig config_;
    std::unordered_map<std::string, Location> files_;
};

} // namespace editor::document
