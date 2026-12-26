// Native view of mc2-content-ir/1 after selecting one condition/state/LOD.
// TG corner UVs and vertex order survive lowering (stock animation and rigid skins depend on them).
// Frontends own CPU data only; runtime handles belong exclusively to the cooker/consumer.
#pragma once
#include "tgl.h"
#include "fast_hash.h"
#include "content_socket.h"
#include <string>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace mc2::content {
// 5: fastHash replaces byte-wise FNV in keys and digests.
// 6: padded ASE vertex numbers read from the token end (0.2.0 skipped token length + 1 and read the wrong coordinate).
// First start after upgrade: each cached model misses once and is re-cooked from its source on first load (one lazy cook
// per model; shipped precook packs are rebuilt with the release and version-mismatched packs are rejected whole).
inline constexpr uint32_t cookerVersion = 6;
struct Material {
    std::string textureName;
    bool alpha = false;
};
struct Node {
    std::string name, parent = "None";
    glm::vec3 center{0}, relativeCenter{0};
    bool helper = false;
    std::vector<TG_TypeVertex> vertices;
    std::vector<TG_TypeTriangle> triangles;
};
struct Asset {
    std::vector<Node> nodes;
    std::vector<Material> materials;
    std::vector<Socket> sockets;
    // Compatibility bounding policy is independent of the render override: pathing/LOS
    // continue to consume the original stock payload, never replacement triangles.
    bool legacyBounds = false;
    int ground = 0;
    std::string parameters;
    // Set by loadCached on a digest-verified cache hit: the cache key this payload was read under. cook() skips
    // re-serializing, re-hashing and re-reading the entry it just came from when it still derives the same key.
    uint64_t verifiedCacheKey = 0;
    // Set by loadCached when the payload came from a shipped pre-cooked pack (precooked.mc2pc): cook() has nothing to
    // validate or write for it, and no source digest was ever computed.
    bool precooked = false;
};

// Validate and publish a content-addressed CPU recipe. Input identity includes resolved
// source bytes, the complete IR payload and the cooker version. No simulation state/RNG.
bool cook(Asset& asset, std::string_view source);
bool loadCached(Asset& asset, std::string_view source);
// Digest of a source file's bytes (fastHash of the content; equals vfs::contentDigest for the same bytes).
// One [LOAD_LAPS v1] line per call (and resets the accumulators): where a load stage spent its time.
void reportLoadLaps(std::string_view stage, double stageMs, std::string_view mission);
// Pre-cooked packs (tools/precook/precook_pack.py builds them). A pack is ONE file, mods/<id>/precooked.mc2pc for a mod's sources or
// precooked.mc2pc beside the exe for base content, holding the exact blobs cook() would write to the user cache. loadCached
// reads it before the user cache and before any source digest; a pack with the wrong version/layout, a missing entry or a source
// whose size changed since packing is ignored and the content is cooked as before.
// Pack-build mode: with an emit directory set, loadCached never hits and cook() writes every blob it produces to
// <dir>/<key>.bin plus one line per blob in <dir>/index.tsv (tools/precook/precook_pack.py assembles the pack).
void setPrecookEmitDir(std::string_view dir);
// True when a usable pre-cooked pack (precooked.mc2pc beside the exe, or mods/<id>/precooked.mc2pc for a mods/<id>/ path) lists this
// model source: fileExists answers yes for it although the raw GLB/OBJ is not installed (the pack is the virtual manifest).
bool precookHasSource(std::string_view path);
// The source's current stamp. size 0 skips the "source changed since packing" check (sources inside a pak/FST).
// Otherwise a pack entry with a recorded size must match it, and unless the mtime equals the packed one the content digest of
// digestPath (vfs::contentDigest, persisted per path/size/mtime) must equal the packed digest: a same-size edit is a miss.
struct PrecookSource { uint64_t size = 0; int64_t mtime = 0; std::string digestPath; };
// Entry lookup, exposed for the unit test: the decompressed blob for (pack file, source-relative path, cook parameters), or nothing.
std::optional<std::vector<uint8_t>> precookRead(std::string_view packPath, std::string_view rel, uint64_t paramHash, const PrecookSource& source);
void precookForgetPacksForTest();
// Hash of the cook parameters that, with the source-relative path, name a pack entry.
uint64_t precookParamHash(const Asset& asset);
// Stage laps added to the next reportLoadLaps line: name is one of "assimp", "convert", "build".
void addLap(std::string_view name, uint64_t ns);
uint64_t sourceBytesDigest(std::string_view sourcePath, std::span<const uint8_t> bytes);
}
