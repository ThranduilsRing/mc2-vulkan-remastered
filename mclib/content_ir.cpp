#include <cmath>
#include "content_ir.h"
#include "content_source_digest.h"
#include "file.h"
#include "vfs.h"
#include "../GameOS/gameos/cook_cache.h"
#include "../GameOS/gameos/load_scope.h"
#include "../GameOS/gameos/diagnostic_trace.h"
#include "mc2fmt.h"
#include "../3rdparty/basisu/zstd/zstd.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <atomic>
#include <chrono>
#include "Platform/DataPath.hpp"

namespace mc2::content {
namespace {
// [LOAD_LAPS v1] accumulators (nanoseconds), summed over every shape load in a mission load.
struct Laps { std::atomic<uint64_t> digest{0}, read{0}, decode{0}, cookTotal{0}, cookRead{0}, loads{0}, hits{0}, cooks{0},
    precookHits{0}, precookStale{0}, assimp{0}, convert{0}, build{0}; } g_laps;
uint64_t nowNs() { return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()); }

// The deployed jacaranda LOD0 recipe is 303 MiB; keep it readable instead of recooking on every load.
constexpr mc2cache::CacheKind kind{"model-", ".mci", 4096, 512ull << 20};
constexpr std::string_view directory = "cache/content-model";
uint64_t hash(std::span<const uint8_t> bytes, uint64_t h = 14695981039346656037ull) { return fastHash(bytes, h); }
template<class T> void append(std::vector<uint8_t>& bytes, const T& value) {
    const auto* p = reinterpret_cast<const uint8_t*>(&value);
    bytes.insert(bytes.end(), p, p + sizeof(T));
}
void text(std::vector<uint8_t>& bytes, std::string_view s) {
    append(bytes, static_cast<uint32_t>(s.size()));
    bytes.insert(bytes.end(), s.begin(), s.end());
}
bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

uint64_t sourceKey(const Asset& asset, std::string_view sourcePath, std::vector<uint8_t>* sourceBytes = nullptr) {
    const std::string sourceStorage(sourcePath);
    const char* source = sourceStorage.empty() ? nullptr : sourceStorage.c_str();
    if (!source) return 0;
    uint64_t key = precookParamHash(asset);
    // Content identity comes from the VFS: the digest of the bytes the winning candidate serves, memoised by
    // (path, size, mtime) and cleared on every VFS rebuild; never by path+size alone.
    const uint64_t digest = mc2::vfs::contentDigest(sourceStorage, false, sourceBytes);
    if (!digest) return 0;
    key = hash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(&digest), sizeof(digest)), key);
    return key ? key : 1;
}

// Bounded reader for this cooker's private cache; never deserialize native pointers/handles.
struct Reader {
    std::span<const uint8_t> data;
    size_t pos = 0;
    bool ok = true;
    template<class T> T get() {
        T v{};
        if (!ok || sizeof(T) > data.size() - pos) { ok = false; return v; }
        const size_t before = pos;
        std::memcpy(&v, data.data() + pos, sizeof(T)); pos += sizeof(T);
        if ((before >> 16) != (pos >> 16) && mc2::load::checkpoint) mc2::load::checkpoint();
        return v;
    }
    std::string string() {
        const auto count = get<uint32_t>();
        if (!ok || count > 8192 || count > data.size() - pos) { ok = false; return {}; }
        std::string value(reinterpret_cast<const char*>(data.data() + pos), count); pos += count; return value;
    }
};
}

uint64_t sourceBytesDigest(std::string_view, std::span<const uint8_t> bytes) {
    // The bytes are already in memory: hash them (a path+size memo here was a stale-digest hazard for a
    // same-size edit). Same value as vfs::contentDigest for the same bytes.
    return fastHash(bytes);
}

namespace {
// Decodes one cooked blob (cook()'s recipe prefixed by its hash). Rejects any layout/version mismatch or truncation.
std::optional<Asset> decodeBlob(std::span<const uint8_t> bytes, const Asset& want) {
    if (bytes.size() < 8) return std::nullopt;
    Reader r{bytes};
    const auto digest = r.get<uint64_t>();
    if (hash(r.data.subspan(8)) != digest || r.get<uint32_t>() != cookerVersion ||
        r.get<uint32_t>() != sizeof(TG_TypeVertex) || r.get<uint32_t>() != sizeof(TG_TypeTriangle)) return std::nullopt;
    const auto nodes = r.get<uint32_t>(), materials = r.get<uint32_t>();
    const auto sockets = r.get<uint32_t>();
    if (!nodes || nodes > kMaxMultiShapeNodes || materials > kMaxShapeTextures || sockets > kMaxMultiShapeNodes) return std::nullopt;
    Asset decoded;
    decoded.legacyBounds = r.get<bool>(); decoded.ground = r.get<int>(); decoded.parameters = want.parameters;
    for (uint32_t i = 0; i < materials && r.ok; ++i) {
        Material m; m.textureName = r.string(); m.alpha = r.get<bool>(); decoded.materials.push_back(std::move(m));
    }
    for (uint32_t i = 0; i < sockets && r.ok; ++i) {
        Socket s; s.name = r.string(); s.kind = r.string(); s.parent = r.string();
        s.type = r.string(); s.intensityClass = r.string();
        s.position = r.get<glm::vec3>(); s.direction = r.get<glm::vec3>(); s.colour = r.get<glm::vec3>();
        s.range = r.get<float>(); s.outerConeDegrees = r.get<float>();
        s.active = r.get<bool>(); s.lightsOutOnDestroy = r.get<bool>();
        decoded.sockets.push_back(std::move(s));
    }
    for (uint32_t i = 0; i < nodes && r.ok; ++i) {
        Node n; n.name = r.string(); n.parent = r.string();
        n.center = r.get<glm::vec3>(); n.relativeCenter = r.get<glm::vec3>(); n.helper = r.get<bool>();
        const auto nv = r.get<uint32_t>(), nt = r.get<uint32_t>();
        if (!r.ok || nv > kMaxShapeVertices || nt > kMaxShapeTriangles) return std::nullopt;
        constexpr size_t vertexBytes = sizeof(glm::vec3) * 2 + sizeof(DWORD);
        constexpr size_t triangleBytes = sizeof(DWORD) * 5 + sizeof(TG_UVData) + sizeof(glm::vec3);
        static_assert(sizeof(TG_TypeVertex) == vertexBytes && sizeof(TG_TypeTriangle) == triangleBytes);
        const size_t vertexBlock = static_cast<size_t>(nv) * vertexBytes;
        const size_t triangleBlock = static_cast<size_t>(nt) * triangleBytes;
        if (vertexBlock + triangleBlock > r.data.size() - r.pos) return std::nullopt;
        const size_t blockStart = r.pos;
        n.vertices.resize(nv); n.triangles.resize(nt);
        if (vertexBlock) std::memcpy(n.vertices.data(), r.data.data() + r.pos, vertexBlock);
        r.pos += vertexBlock;
        if (triangleBlock) std::memcpy(n.triangles.data(), r.data.data() + r.pos, triangleBlock);
        r.pos += triangleBlock;
        if ((blockStart >> 16) != (r.pos >> 16) && mc2::load::checkpoint) mc2::load::checkpoint();
        decoded.nodes.push_back(std::move(n));
    }
    if (!r.ok || r.pos != r.data.size()) return std::nullopt;
    return decoded;
}

// ---- pre-cooked packs -------------------------------------------------------------------------------------------------
// Layout (little endian): "MC2PCK01" | u32 packVersion | u32 cookerVersion | u32 sizeof(TG_TypeVertex) | u32 sizeof(TG_TypeTriangle)
// | u32 count | u32 codec (1 = one zstd frame per blob) | count x {u64 key, u64 offset, u64 size (stored), u64 rawSize, u64 sourceSize,
// i64 sourceMtime, u64 sourceDigest} sorted by key | stored blobs.
// Mod keys include the pack path to separate blobs in a shared emit directory. Older keys remain readable.
// A header that does not match this build rejects the whole pack. A stale source or corrupt blob is a miss.
// Never a wrong load. Source staleness: size, then (mtime == packed mtime -> hit) else the source's content digest must equal sourceDigest.
constexpr char packMagic[8] = {'M', 'C', '2', 'P', 'C', 'K', '0', '1'};
constexpr uint32_t packVersion = 2, packCodecZstd = 1;
constexpr size_t packHeaderBytes = 32, packEntryBytes = 56, packNamesFooterBytes = 24;
constexpr char packNamesMagic[8] = {'M', 'C', '2', 'P', 'N', 'A', 'M', '1'};
struct PackEntry { uint64_t key, offset, size, rawSize, sourceSize; int64_t sourceMtime; uint64_t sourceDigest; };
struct Pack {
    std::mutex mutex;
    std::ifstream file;  // path-audit: loose-only (pre-cooked pack beside the content cache, never in the VFS)
    std::vector<PackEntry> index;
    std::unordered_set<std::string> names;   // source-relative keys of every packed source (names trailer; empty for a pack without one)
    bool usable = false;
};
std::mutex g_packsMutex;
std::unordered_map<std::string, std::shared_ptr<Pack>> g_packs;
std::atomic<bool> g_emitting{false};
std::mutex g_emitMutex;
std::string g_emitDir;

std::shared_ptr<Pack> openPack(std::string_view pathView) {
    const std::string path(pathView);
    std::lock_guard lock(g_packsMutex);
    auto& slot = g_packs[path];
    if (slot) return slot;
    slot = std::make_shared<Pack>();
    if (mc2::platform::LoosePathSureAbsent(path)) return slot;
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(path, ec);
    if (ec || size < packHeaderBytes) return slot;
    slot->file.open(path, std::ios::binary);
    uint8_t header[packHeaderBytes];
    if (!slot->file.read(reinterpret_cast<char*>(header), packHeaderBytes) || std::memcmp(header, packMagic, 8) != 0) return slot;
    const auto word = [&](size_t at) { return mc2cache::getLE(std::span<const uint8_t>(header), at, 4); };
    if (word(8) != packVersion || word(12) != cookerVersion || word(16) != sizeof(TG_TypeVertex) || word(20) != sizeof(TG_TypeTriangle) ||
        word(28) != packCodecZstd) {
        mc2::fmt::print_err("[PRECOOK] pack={} status=rejected reason=version pack={}/{} build={}/{}\n", path, word(8), word(12), packVersion, cookerVersion);
        return slot;
    }
    const uint64_t count = word(24);
    if (count > (size - packHeaderBytes) / packEntryBytes) return slot;
    std::vector<uint8_t> raw(static_cast<size_t>(count) * packEntryBytes);
    if (!raw.empty() && !slot->file.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(raw.size()))) return slot;
    const std::span<const uint8_t> view(raw);
    slot->index.reserve(static_cast<size_t>(count));
    for (uint64_t i = 0; i < count; ++i) {
        const size_t at = static_cast<size_t>(i) * packEntryBytes;
        const PackEntry e{mc2cache::getLE(view, at, 8), mc2cache::getLE(view, at + 8, 8), mc2cache::getLE(view, at + 16, 8),
                          mc2cache::getLE(view, at + 24, 8), mc2cache::getLE(view, at + 32, 8),
                          static_cast<int64_t>(mc2cache::getLE(view, at + 40, 8)), mc2cache::getLE(view, at + 48, 8)};
        if (e.offset < packHeaderBytes + raw.size() || e.size > size || e.offset > size - e.size || e.rawSize > (1ull << 31) ||
            (i && e.key <= slot->index.back().key)) {
            slot->index.clear();
            return slot;
        }
        slot->index.push_back(e);
    }
    // Optional names trailer (written by tools/precook_pack.py): zstd frame of "\n"-joined source keys, then {u64 offset, u64 stored, "MC2PNAM1"}.
    // It lets a source-free install answer "does a cooked copy of this source exist" without the source on disk.
    if (size >= packHeaderBytes + raw.size() + packNamesFooterBytes) {
        uint8_t footer[packNamesFooterBytes];
        slot->file.clear();
        slot->file.seekg(static_cast<std::streamoff>(size - packNamesFooterBytes));
        if (slot->file.read(reinterpret_cast<char*>(footer), packNamesFooterBytes) && std::memcmp(footer + 16, packNamesMagic, 8) == 0) {
            const std::span<const uint8_t> f(footer);
            const uint64_t at = mc2cache::getLE(f, 0, 8), stored = mc2cache::getLE(f, 8, 8);
            if (at >= packHeaderBytes + raw.size() && stored <= size && at <= size - packNamesFooterBytes - stored && at + stored == size - packNamesFooterBytes) {
                std::vector<uint8_t> frame(static_cast<size_t>(stored));
                slot->file.clear();
                slot->file.seekg(static_cast<std::streamoff>(at));
                const unsigned long long rawNames = slot->file.read(reinterpret_cast<char*>(frame.data()), static_cast<std::streamsize>(frame.size()))
                    ? ZSTD_getFrameContentSize(frame.data(), frame.size()) : ZSTD_CONTENTSIZE_ERROR;
                if (rawNames != ZSTD_CONTENTSIZE_ERROR && rawNames != ZSTD_CONTENTSIZE_UNKNOWN && rawNames <= (64ull << 20)) {
                    std::string text(static_cast<size_t>(rawNames), '\0');
                    const size_t got = ZSTD_decompress(text.data(), text.size(), frame.data(), frame.size());
                    if (!ZSTD_isError(got) && got == text.size()) {
                        size_t from = 0;
                        while (from < text.size()) {
                            size_t to = text.find('\n', from);
                            if (to == std::string::npos) to = text.size();
                            if (to > from) slot->names.emplace(text, from, to - from);
                            from = to + 1;
                        }
                    }
                }
            }
        }
    }
    slot->usable = true;
    mc2::fmt::print_err("[PRECOOK] pack={} status=ok entries={} bytes={}\n", path, count, size);
    return slot;
}

struct Location { std::string pack, rel, physical; bool checkSize = false; };
bool packListsSource(std::string_view packPath, std::string_view rel) {
    const auto pack = openPack(packPath);
    return pack->usable && pack->names.count(std::string(rel)) != 0;
}
// Which pack a source belongs to: the mod that serves it (explicit mods/<id>/ paths, or the VFS winner when it is a mod), else
// the base pack. A source shadowed by another provider than the pack's own never reaches the wrong pack.
std::optional<Location> locate(std::string_view sourcePath) {
    const std::string k = mc2::vfs::key(sourcePath);
    Location l;
    if (k.starts_with("mods/")) {
        const auto slash = k.find('/', 5);
        if (slash == std::string::npos) return {};
        l.pack = (std::filesystem::path(k.substr(0, slash)) / "precooked.mc2pc").generic_string();
        l.rel = k.substr(slash + 1);
        l.physical = std::string(sourcePath);
        l.checkSize = true;
        return l;
    }
    const auto e = mc2::vfs::lookup(k);
    if (!e) {
        // Source-free: a shipped base pack that lists this source serves it with no raw file (no stamp to check, nothing to go stale).
        if (!packListsSource("precooked.mc2pc", k)) return {};
        l.pack = "precooked.mc2pc";
        l.rel = k;
        return l;
    }
    l.rel = e->key;
    if (e->provider == mc2::vfs::Provider::Mod) {
        if (e->mountName.empty() || e->mountName.find('#') != std::string::npos) return {};
        l.pack = (std::filesystem::path("mods") / e->mountName / "precooked.mc2pc").generic_string();
    } else {
        l.pack = "precooked.mc2pc";
    }
    if (e->provider == mc2::vfs::Provider::Mod || e->provider == mc2::vfs::Provider::Loose) {
        l.physical = e->physicalPath;
        l.checkSize = !l.physical.empty();
    }
    return l;
}

uint64_t packKey(std::string_view pack, uint64_t key) {
    if (!pack.starts_with("mods/")) return key;
    return hash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(pack.data()), pack.size()), key);
}

void emitBlob(const Asset& asset, std::string_view sourcePath, const std::vector<uint8_t>& blob) {
    const auto loc = locate(sourcePath);
    if (!loc) return;
    const uint64_t key = packKey(loc->pack, hash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(loc->rel.data()), loc->rel.size()), precookParamHash(asset)));
    std::error_code ec;
    uint64_t size = 0;
    int64_t mtime = 0;
    if (!loc->physical.empty() && !mc2::platform::LoosePathSureAbsent(loc->physical)) {
        size = std::filesystem::file_size(loc->physical, ec);
        if (!ec) {
            const auto mt = std::filesystem::last_write_time(loc->physical, ec);
            if (!ec) mtime = static_cast<int64_t>(mt.time_since_epoch().count());
        }
    }
    const uint64_t digest = mc2::vfs::contentDigest(std::string(sourcePath));
    std::lock_guard lock(g_emitMutex);
    const auto dir = std::filesystem::path(g_emitDir);
    std::error_code dirEc;   // not `ec`: a successful create_directories would clear a failed file_size and record the size as -1
    std::filesystem::create_directories(dir, dirEc);
    char hex[20];
    mc2::fmt::to_buf(hex, "{:016x}", key);
    std::ofstream out(dir / (std::string(hex) + ".bin"), std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(blob.data()), static_cast<std::streamsize>(blob.size()));
    std::ofstream index(dir / "index.tsv", std::ios::app);
    index << loc->pack << '\t' << loc->rel << '\t' << hex << '\t' << (ec ? 0 : size) << '\t' << digest << '\t' << mtime << '\n';
}
}

uint64_t precookParamHash(const Asset& asset) {
    std::vector<uint8_t> params;
    append(params, cookerVersion); append(params, asset.legacyBounds); append(params, asset.ground);
    text(params, asset.parameters);
    return hash(params);
}

bool precookHasSource(std::string_view path) {
    const std::string k = mc2::vfs::key(path);
    if (k.starts_with("mods/")) {
        const auto slash = k.find('/', 5);
        if (slash == std::string::npos) return false;
        return packListsSource((std::filesystem::path(k.substr(0, slash)) / "precooked.mc2pc").generic_string(), k.substr(slash + 1));
    }
    return packListsSource("precooked.mc2pc", k);
}

namespace {
// fileExists (mclib/file.cpp, which does not link this TU in every tool) reaches precookHasSource through the VFS hook.
const bool g_virtualProbeRegistered = (mc2::vfs::setVirtualSourceProbe(&precookHasSource), true);
}

void setPrecookEmitDir(std::string_view dir) {
    std::lock_guard lock(g_emitMutex);
    g_emitDir = std::string(dir);
    g_emitting.store(!g_emitDir.empty());
}

void precookForgetPacksForTest() {
    std::lock_guard lock(g_packsMutex);
    g_packs.clear();
}

std::optional<std::vector<uint8_t>> precookRead(std::string_view packPath, std::string_view rel, uint64_t paramHash, const PrecookSource& source) {
    const auto pack = openPack(std::string(packPath));
    if (!pack->usable) return {};
    const uint64_t legacy = hash(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(rel.data()), rel.size()), paramHash);
    const auto find = [&](uint64_t k) {
        return std::lower_bound(pack->index.begin(), pack->index.end(), k, [](const PackEntry& e, uint64_t value) { return e.key < value; });
    };
    auto key = packKey(packPath, legacy);
    auto it = find(key);
    if (key != legacy && (it == pack->index.end() || it->key != key)) {
        key = legacy;
        it = find(key);
    }
    if (it == pack->index.end() || it->key != key) return {};
    if (it->sourceSize && source.size) {
        // Same size and same mtime as at pack time: the same file, no read. Otherwise the content digest (persisted by
        // path/size/mtime, so only the first sight of a changed or freshly installed file reads it) must match the packed one.
        bool fresh = it->sourceSize == source.size;
        if (fresh && !(it->sourceMtime && it->sourceMtime == source.mtime) && it->sourceDigest && !source.digestPath.empty()) {
            const uint64_t t0 = nowNs();
            fresh = mc2::vfs::contentDigest(source.digestPath) == it->sourceDigest;
            g_laps.digest += nowNs() - t0;
        }
        if (!fresh) { g_laps.precookStale++; return {}; }
    }
    std::vector<uint8_t> stored(static_cast<size_t>(it->size));
    {
        std::lock_guard lock(pack->mutex);
        pack->file.clear();
        pack->file.seekg(static_cast<std::streamoff>(it->offset));
        if (!pack->file.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(stored.size()))) return {};
    }
    // One decoder context per thread (a ZSTD_DCtx costs ~100 KB to create).
    struct Dctx { ZSTD_DCtx* p = ZSTD_createDCtx(); ~Dctx() { ZSTD_freeDCtx(p); p = nullptr; } };
    thread_local Dctx dctx;
    if (!dctx.p) return {};
    // A pack entry's rawSize is only a claim: the frame header states the real size, so a tiny hostile frame cannot make us allocate 2 GiB first.
    const unsigned long long frameSize = ZSTD_getFrameContentSize(stored.data(), stored.size());
    if (frameSize == ZSTD_CONTENTSIZE_ERROR || (frameSize != ZSTD_CONTENTSIZE_UNKNOWN && frameSize != it->rawSize)) return {};
    std::vector<uint8_t> bytes(static_cast<size_t>(it->rawSize));
    const size_t got = ZSTD_decompressDCtx(dctx.p, bytes.data(), bytes.size(), stored.data(), stored.size());
    if (ZSTD_isError(got) || got != bytes.size()) return {};
    return bytes;
}

void addLap(std::string_view name, uint64_t ns) {
    if (name == "assimp") g_laps.assimp += ns;
    else if (name == "convert") g_laps.convert += ns;
    else if (name == "build") g_laps.build += ns;
}

bool loadCached(Asset& asset, std::string_view sourcePath) {
    mc2::vfs::clearOpenedBytes();
    const std::string sourceStorage(sourcePath);
    const char* source = sourceStorage.empty() ? nullptr : sourceStorage.c_str();
    // glTF may have external buffers: its decoded IR contributes to the key after
    // resolving them. The self-contained formats can bypass decoding on a cache hit.
    if (!source || std::string_view(source).ends_with(".gltf") || std::string_view(source).ends_with(".fbx")) return false;
    g_laps.loads++;
    if (g_emitting.load()) return false;   // pack-build mode cooks everything so every blob is emitted
    const uint64_t t0 = nowNs();
    // Shipped pre-cooked blob first: no source digest, no per-entry file open.
    if (const auto loc = locate(sourcePath)) {
        PrecookSource stamp;
        std::error_code ec;
        if (loc->checkSize && (mc2::platform::LoosePathSureAbsent(loc->physical) || !std::filesystem::exists(loc->physical, ec))) {
            ec.clear();   // the raw source is not installed: a pack entry (stamped at pack time) is the only copy there is
        } else if (loc->checkSize) {
            stamp.size = std::filesystem::file_size(loc->physical, ec);
            const auto mt = ec ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(loc->physical, ec);
            stamp.mtime = static_cast<int64_t>(mt.time_since_epoch().count());
            stamp.digestPath = std::string(sourcePath);
        }
        if (!ec) {
            if (const auto blob = precookRead(loc->pack, loc->rel, precookParamHash(asset), stamp)) {
                const uint64_t t1 = nowNs();
                g_laps.read += t1 - t0;
                struct DecodeTimer { uint64_t t; ~DecodeTimer() { g_laps.decode += nowNs() - t; } } decodeTimer{t1};
                if (auto decoded = decodeBlob(*blob, asset)) {
                    decoded->precooked = true;
                    asset = std::move(*decoded);
                    g_laps.hits++; g_laps.precookHits++;
                    return true;
                }
            }
        }
    }
    const uint64_t t1 = nowNs();
    std::vector<uint8_t> sourceBytes;
    const auto key = sourceKey(asset, sourcePath, &sourceBytes);
    const uint64_t t2 = nowNs();
    g_laps.digest += t2 - t1;
    if (!key) return false;
    auto bytes = mc2cache::readEntry(directory, kind, key);
    if (!bytes) bytes = mc2cache::readEntry("data/model_overrides/cooked", kind, key);
    const uint64_t t3 = nowNs();
    g_laps.read += t3 - t2;
    if (!bytes) {
        if (!sourceBytes.empty()) mc2::vfs::provideOpenedBytes(sourcePath, std::move(sourceBytes));
        return false;
    }
    struct DecodeTimer { uint64_t t; ~DecodeTimer() { g_laps.decode += nowNs() - t; } } decodeTimer{t3};
    auto decoded = decodeBlob(*bytes, asset);
    if (!decoded) {
        if (!sourceBytes.empty()) mc2::vfs::provideOpenedBytes(sourcePath, std::move(sourceBytes));
        return false;
    }
    decoded->verifiedCacheKey = key;
    asset = std::move(*decoded);
    g_laps.hits++;
    return true;
}

bool cook(Asset& asset, std::string_view sourcePath) {
    mc2::vfs::clearOpenedBytes();
    g_laps.cooks++;
    struct CookTimer { uint64_t t; ~CookTimer() { g_laps.cookTotal += nowNs() - t; } } cookTimer{nowNs()};
    const std::string sourceStorage(sourcePath);
    const char* source = sourceStorage.empty() ? nullptr : sourceStorage.c_str();
    if (asset.nodes.empty() || asset.nodes.size() > kMaxMultiShapeNodes || asset.materials.size() > kMaxShapeTextures)
        return false;
    if (asset.precooked) {
        // Shipped pre-cooked pack entry: it passed this function's validation when the pack was built and decoded under its own hash.
        mc2::fmt::print_err("[CONTENT_COOK] source={} key=0000000000000000 cache=precooked nodes={} materials={} sockets={} version={}\n",
            source ? source : "", asset.nodes.size(), asset.materials.size(), asset.sockets.size(), cookerVersion);
        return true;
    }
    if (asset.verifiedCacheKey) {
        // Payload came from a digest-verified cache entry under this same source key: it already passed this
        // function's validation when written and the entry is byte-identical by construction. Nothing to publish.
        const uint64_t again = sourceKey(asset, sourcePath);
        if (again == asset.verifiedCacheKey) {
            mc2::fmt::print_err("[CONTENT_COOK] source={} key={:016x} cache=hit nodes={} materials={} sockets={} version={}\n",
                source ? source : "", again, asset.nodes.size(), asset.materials.size(), asset.sockets.size(), cookerVersion);
            return true;
        }
    }
    std::vector<uint8_t> recipe;
    append(recipe, cookerVersion);
    append(recipe, static_cast<uint32_t>(sizeof(TG_TypeVertex)));
    append(recipe, static_cast<uint32_t>(sizeof(TG_TypeTriangle)));
    append(recipe, static_cast<uint32_t>(asset.nodes.size()));
    append(recipe, static_cast<uint32_t>(asset.materials.size()));
    append(recipe, static_cast<uint32_t>(asset.sockets.size()));
    append(recipe, asset.legacyBounds);
    append(recipe, asset.ground);
    for (const auto& m : asset.materials) { text(recipe, m.textureName); append(recipe, m.alpha); }
    for (const auto& s : asset.sockets) {
        if (!finite(s.position) || !finite(s.direction) || !finite(s.colour) ||
            !std::isfinite(s.range) || !std::isfinite(s.outerConeDegrees)) return false;
        text(recipe, s.name); text(recipe, s.kind); text(recipe, s.parent);
        text(recipe, s.type); text(recipe, s.intensityClass);
        append(recipe, s.position); append(recipe, s.direction); append(recipe, s.colour);
        append(recipe, s.range); append(recipe, s.outerConeDegrees);
        append(recipe, s.active); append(recipe, s.lightsOutOnDestroy);
    }
    for (const auto& n : asset.nodes) {
        if (!finite(n.center) || !finite(n.relativeCenter) || n.vertices.size() > kMaxShapeVertices ||
            n.triangles.size() > kMaxShapeTriangles) return false;
        text(recipe, n.name); text(recipe, n.parent);
        append(recipe, n.center); append(recipe, n.relativeCenter); append(recipe, n.helper);
        append(recipe, static_cast<uint32_t>(n.vertices.size()));
        append(recipe, static_cast<uint32_t>(n.triangles.size()));
        for (const auto& v : n.vertices) {
            if (!finite(v.position) || !finite(v.normal)) return false;
            // Field serialization excludes native padding from content identity.
            append(recipe, v.position); append(recipe, v.normal); append(recipe, v.aRGBLight);
        }
        for (const auto& t : n.triangles) {
            for (const auto i : t.Vertices) if (i >= n.vertices.size()) return false;
            if (!finite(t.faceNormal)) return false;
            const float* uv = &t.uvdata.u0;
            for (int i = 0; i < 6; ++i) if (!std::isfinite(uv[i])) return false;
            for (const auto i : t.Vertices) append(recipe, i);
            append(recipe, t.localTextureHandle); append(recipe, t.renderStateFlags);
            append(recipe, t.uvdata); append(recipe, t.faceNormal);
        }
    }
    uint64_t key = sourceKey(asset, sourcePath);
    if (!key) key = hash(recipe);
    if (source && (std::string_view(source).ends_with(".gltf") || std::string_view(source).ends_with(".fbx")))
        key = hash(recipe, key);
    std::vector<uint8_t> blob;
    append(blob, hash(recipe)); blob.insert(blob.end(), recipe.begin(), recipe.end());
    if (g_emitting.load()) emitBlob(asset, sourcePath, blob);
    const uint64_t tr = nowNs();
    const auto cached = mc2cache::readEntry(directory, kind, key);
    g_laps.cookRead += nowNs() - tr;
    const bool hit = cached && *cached == blob;
    // The asset is already validated: a cache that cannot be written (full disk, protected or shared folder) must not discard it.
    const bool unwritten = !hit && !mc2cache::writeEntry(directory, kind, key, blob);
    if (unwritten) {
        static std::atomic<bool> warned{false};
        if (!warned.exchange(true))
            mc2::fmt::print_err("[CONTENT_COOK_ERROR] source={} key={:016x} cache write failed; the game goes on without the cache\n",
                source ? source : "", key);
    }
    mc2::fmt::print_err("[CONTENT_COOK] source={} key={:016x} cache={} nodes={} materials={} sockets={} version={}\n",
        source ? source : "", key, unwritten ? "unwritten" : (hit ? "hit" : "miss"), asset.nodes.size(), asset.materials.size(), asset.sockets.size(), cookerVersion);
    return true;
}

void reportLoadLaps(std::string_view stage, double stageMs, std::string_view mission) {
    // The caller guards with mc2_diag::tagRequested("LOAD_LAPS") (MC2_DIAG_TAGS=LOAD_LAPS; mc2_diag lives in GameOS, which the asset viewer does not link).
    const auto ms = [](std::atomic<uint64_t>& a) { return static_cast<double>(a.exchange(0)) / 1e6; };
    const auto n = [](std::atomic<uint64_t>& a) { return static_cast<unsigned long long>(a.exchange(0)); };
    const double digest = ms(g_laps.digest), read = ms(g_laps.read), decode = ms(g_laps.decode);
    const double cookTotal = ms(g_laps.cookTotal), cookRead = ms(g_laps.cookRead);
    const double assimp = ms(g_laps.assimp), convert = ms(g_laps.convert), build = ms(g_laps.build);
    mc2::fmt::print_err("[LOAD_LAPS v1] stage={} mission={} stage_ms={:.0f} loads={} load_hits={} cooks={} digest_ms={:.0f} read_ms={:.0f} decode_ms={:.0f} cook_ms={:.0f} cook_read_ms={:.0f} precook_hits={} precook_stale={} assimp_ms={:.0f} convert_ms={:.0f} build_ms={:.0f}\n",
        std::string(stage), std::string(mission), stageMs, n(g_laps.loads), n(g_laps.hits), n(g_laps.cooks), digest, read, decode, cookTotal, cookRead,
        n(g_laps.precookHits), n(g_laps.precookStale), assimp, convert, build);
}
}
