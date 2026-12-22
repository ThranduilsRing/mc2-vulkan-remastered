// rig_blob_cache.h -- PRECOOK-03 S5a: the MC2PSKN1 rig blob in the shared cook cache (Assimp-free; the importer passes the extractor in).
//
// WHAT: loadRig() returns the rig for a GLB. Mode 1 reads the cached blob and extracts only on a miss, a stale key or an invalid blob (then writes it).
// Mode 2 (verify) reads AND extracts, compares the complete rig, and returns the extracted one. The key is a content hash of every dependency file
// the import opened, the Assimp version, the post-process flags and the blob schema, so any of them changing misses.
#pragma once

#include "skin_rig.h"

#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mc2::skin {

inline constexpr std::string_view kRigCacheDir = "cache/rig";

struct RigKeyInputs {
    uint32_t assimpMajor = 0, assimpMinor = 0, assimpRevision = 0, postProcessFlags = 0;
    std::vector<std::pair<std::string, uint64_t>> dependencies;  // ContentIO (path, digest); order does not matter
};
uint64_t rigCacheKey(const RigKeyInputs& in);

// Every field, bit for bit (floats by bit pattern): equal exactly when both encode to the same blob.
bool rigEqual(const Rig& a, const Rig& b);

struct RigLoad {
    Rig rig;
    bool hit = false;        // a valid blob existed for the key
    bool fromBlob = false;   // `rig` is the decoded blob (mode 1 hit only)
    bool equal = true;       // mode 2: blob == extraction
    bool wrote = false;
    size_t bytes = 0;
    double readMs = 0, extractMs = 0;
};
// mode 1 or 2 (callers handle 0). `extract` runs at most once, and never on a valid mode 1 hit.
RigLoad loadRig(std::string_view dir, uint64_t key, int mode, const std::function<Rig()>& extract);

}  // namespace mc2::skin
