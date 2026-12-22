// vfs_internal.h -- the mod layer's state as seen by the mc2::vfs index (vfs_index.cpp). Defined in vfs.cpp.
#pragma once
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct ModFileEntry {
    std::string path;   // absolute path to real file
    std::string modId;  // owning mod id (for logging)
};

namespace mc2::vfs::internal {
const std::unordered_map<std::string, ModFileEntry>& modIndex();                      // priority-resolved winner per key
const std::unordered_map<std::string, std::vector<std::string>>& modShadowedBy();     // key -> mod ids that lost
const std::unordered_map<std::string, int>& modPriority();
bool allowsPackedModEntry(std::string_view modId, std::string_view key);
bool refusesPackedStockProp(std::string_view modId, std::string_view key, const std::function<bool(std::string_view)>& inPack,
                            const std::function<bool(std::string_view)>& inStock);
const std::string& modsAbsRoot();                                                     // absolute mods root, trailing '/'
bool shouldSearchMods(std::string_view fileName);
bool isAbsolutePath(std::string_view p);
// Swap a freshly built mod layer into the state above while holding the index lock, then invalidate the index (defined in vfs_index.cpp).
void publishModLayers(const std::function<void()>& swap);
// The same lock, for a lookup into the mod layer's globals from any thread (never taken while it is already held).
[[nodiscard]] std::unique_lock<std::mutex> lockModLayers();
} // namespace mc2::vfs::internal
