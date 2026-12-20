// rig_blob_cache.cpp -- see rig_blob_cache.h.
#include "rig_blob_cache.h"
#include "fast_hash.h"
#include "../GameOS/gameos/cook_cache.h"

#include <algorithm>
#include <chrono>

namespace mc2::skin {
namespace {
constexpr mc2cache::CacheKind kKind{"rig-", ".psk", 256, 1ull << 30};
double msSince(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
}  // namespace

uint64_t rigCacheKey(const RigKeyInputs& in) {
    std::vector<uint8_t> bytes;
    for (uint32_t v : {kSchemaVersion, in.assimpMajor, in.assimpMinor, in.assimpRevision, in.postProcessFlags})
        mc2cache::putLE(bytes, v, 4);
    auto deps = in.dependencies;
    std::sort(deps.begin(), deps.end());
    mc2cache::putLE(bytes, deps.size(), 8);
    for (const auto& [path, digest] : deps) {
        mc2cache::putLE(bytes, path.size(), 4);
        bytes.insert(bytes.end(), path.begin(), path.end());
        mc2cache::putLE(bytes, digest, 8);
    }
    return mc2::content::fastHash(bytes);
}

bool rigEqual(const Rig& a, const Rig& b) {
    const auto x = detail::encodeRigUnchecked(a), y = detail::encodeRigUnchecked(b);
    return x && y && *x == *y;
}

RigLoad loadRig(std::string_view dir, uint64_t key, int mode, const std::function<Rig()>& extract) {
    RigLoad out;
    auto t0 = std::chrono::steady_clock::now();
    std::optional<Rig> blobRig;
    if (auto bytes = mc2cache::readEntry(dir, kKind, key)) {
        out.bytes = bytes->size();
        blobRig = readRig(*bytes);
    }
    out.readMs = msSince(t0);
    out.hit = blobRig.has_value();
    if (out.hit && mode != 2) {
        out.rig = std::move(*blobRig);
        out.fromBlob = true;
        return out;
    }
    t0 = std::chrono::steady_clock::now();
    out.rig = extract();
    out.extractMs = msSince(t0);
    if (out.hit) {
        out.equal = rigEqual(*blobRig, out.rig);
        return out;
    }
    out.equal = false;
    if (auto bytes = writeRig(out.rig)) {
        out.bytes = bytes->size();
        out.wrote = mc2cache::writeEntry(dir, kKind, key, *bytes);
    }
    return out;
}

}  // namespace mc2::skin
