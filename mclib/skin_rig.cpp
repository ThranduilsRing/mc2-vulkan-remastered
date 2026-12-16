// skin_rig.cpp -- MC2PSKN1 writer, reader and structural validation (Assimp-free). See skin_rig.h.
#include "skin_rig.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace mc2::skin {
namespace detail {
// Decoded-memory ceiling shared by writer and reader (bytes of objects the reader allocates, strings included).
// Sized above any plausible rig: legitimate blobs are mostly 1:1 float/index arrays, so a blob at the 1 GiB
// kMaxBlobBytes decodes to about 1 GiB; no extracted rig is checked into the repo to measure (synthetic fixtures only).
extern const uint64_t kMaxDecodedBytes;
const uint64_t kMaxDecodedBytes = uint64_t{1} << 31;

// Test observation hook (declared only in tests; not in skin_rig.h). Per thread, reset by the test.
struct ReadStats {
    uint64_t attempts = 0;          // charge() calls, counted before enforcement
    uint64_t largestAttempt = 0;    // largest single requested allocation (bytes)
    uint64_t largestPerformed = 0;  // largest single allocation actually carried out (bytes)
    uint64_t charged = 0;           // total bytes charged against the budget
};
std::optional<Rig> readRigWithLimits(std::span<const uint8_t> blob, uint64_t maxBlobBytes, uint64_t maxDecodedBytes);
std::optional<std::vector<uint8_t>> writeRigWithLimits(const Rig& rig, uint64_t maxBlobBytes, uint64_t maxDecodedBytes);
void measureRig(const Rig& rig, uint64_t& encoded, uint64_t& decoded);
ReadStats& readStats() { static thread_local ReadStats s; return s; }
}  // namespace detail

namespace {


constexpr size_t kU32Max = std::numeric_limits<uint32_t>::max();

// Smallest encoded size of one element of each table: a count is rejected before any allocation when
// count * minBytes exceeds the bytes left in the blob.
constexpr size_t kMinSource = 8, kMinNode = 76, kMinMeta = 9, kMinClip = 28, kMinChannel = 16, kMinKeyV3 = 21,
                 kMinKeyQ = 25, kMinBone = 72, kMinPart = 96, kMinMaterial = 20, kMinProp = 5, kMinU32 = 4;

// ---------------------------------------------------------------------------------------------- writer
struct Writer {
    std::vector<uint8_t>& out;
    bool ok = true;
    explicit Writer(std::vector<uint8_t>& o) : out(o) {}
    void raw(const void* p, size_t n) { const auto* b = static_cast<const uint8_t*>(p); out.insert(out.end(), b, b + n); }
    void u8(uint8_t v) { out.push_back(v); }
    void u32(uint32_t v) { for (int s = 0; s < 32; s += 8) out.push_back(static_cast<uint8_t>(v >> s)); }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void u64(uint64_t v) { for (int s = 0; s < 64; s += 8) out.push_back(static_cast<uint8_t>(v >> s)); }
    void i64(int64_t v) { u64(static_cast<uint64_t>(v)); }
    void f32(float v) { uint32_t b; std::memcpy(&b, &v, 4); u32(b); }
    void f64(double v) { uint64_t b; std::memcpy(&b, &v, 8); u64(b); }
    void count(size_t n) { if (n > kU32Max) ok = false; u32(static_cast<uint32_t>(n)); }
    void str(std::string_view s) { if (s.size() > kMaxString) ok = false; count(s.size()); raw(s.data(), s.size()); }
    void m16(const float* m) { for (int i = 0; i < 16; ++i) f32(m[i]); }
};

void writeMeta(Writer& w, const MetaValue& v) {
    const uint8_t tag = v.kind;
    w.u8(tag);
    switch (tag) {
        case kMetaBool: w.u8(static_cast<uint8_t>(v.i)); break;
        case kMetaInt32: w.i32(static_cast<int32_t>(v.i)); break;
        case kMetaUInt32: w.u32(static_cast<uint32_t>(v.i)); break;
        case kMetaInt64: w.i64(v.i); break;
        case kMetaUInt64: w.u64(v.u); break;
        case kMetaFloat: w.f32(v.f); break;
        case kMetaDouble: w.f64(v.d); break;
        case kMetaString: w.str(v.s); break;
        case kMetaVec3: for (float c : v.v) w.f32(c); break;
        case kMetaMeta:
            w.count(v.children.size());
            for (const MetaProp& p : v.children) { w.str(p.key); writeMeta(w, p.value); }
            break;
        default: w.ok = false; break;
    }
}

// ---------------------------------------------------------------------------------------------- reader
struct Reader {
    std::span<const uint8_t> d;
    size_t pos = 0;
    bool ok = true;
    uint64_t budget = detail::kMaxDecodedBytes;  // decoded bytes still allowed
    size_t left() const { return d.size() - pos; }
    bool take(size_t n) { if (!ok || n > left()) { ok = false; return false; } return true; }
    uint8_t u8() { if (!take(1)) return 0; return d[pos++]; }
    uint32_t u32() {
        if (!take(4)) return 0;
        uint32_t v = 0; for (int s = 0; s < 32; s += 8) v |= static_cast<uint32_t>(d[pos++]) << s;
        return v;
    }
    int32_t i32() { return static_cast<int32_t>(u32()); }
    uint64_t u64() {
        if (!take(8)) return 0;
        uint64_t v = 0; for (int s = 0; s < 64; s += 8) v |= static_cast<uint64_t>(d[pos++]) << s;
        return v;
    }
    int64_t i64() { return static_cast<int64_t>(u64()); }
    float f32() { const uint32_t b = u32(); float v; std::memcpy(&v, &b, 4); return v; }
    double f64() { const uint64_t b = u64(); double v; std::memcpy(&v, &b, 8); return v; }
    // A table count: rejected unless count * minBytes fits in what is left (so no allocation can exceed the input).
    uint32_t count(size_t minBytes) {
        const uint32_t n = u32();
        if (ok && static_cast<size_t>(n) > left() / minBytes) ok = false;
        return ok ? n : 0;
    }
    // Charge `n` objects of `elem` bytes against the decoded budget BEFORE they are allocated.
    bool charge(uint64_t n, size_t elem) {
        if (!ok) return false;
        const uint64_t bytes = n * elem;  // n < 2^32, elem < 2^8
        detail::ReadStats& st = detail::readStats();
        ++st.attempts;
        st.largestAttempt = std::max(st.largestAttempt, bytes);
        if (bytes > budget) { ok = false; return false; }
        budget = bytes > budget ? 0 : budget - bytes;
        st.charged += bytes;
        st.largestPerformed = std::max(st.largestPerformed, bytes);
        return true;
    }
    template <class V>
    void grow(V& v, uint32_t n) { if (charge(n, sizeof(typename V::value_type))) v.resize(n); }
    std::string str() {
        const uint32_t n = u32();
        if (!ok || n > kMaxString || !take(n) || !charge(n, 1)) { ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(d.data() + pos), n);
        pos += n;
        return s;
    }
    void m16(float* m) { for (int i = 0; i < 16; ++i) m[i] = f32(); }
};

void readMeta(Reader& r, MetaValue& v, uint32_t depth) {
    const uint8_t tag = r.u8();
    v.kind = tag;
    if (!r.ok || tag >= kMetaKindCount) { r.ok = false; return; }
    switch (tag) {
        case kMetaBool: { const uint8_t b = r.u8(); if (b > 1) r.ok = false; v.i = b; break; }
        case kMetaInt32: v.i = r.i32(); break;
        case kMetaUInt32: v.i = r.u32(); break;
        case kMetaInt64: v.i = r.i64(); break;
        case kMetaUInt64: v.u = r.u64(); break;
        case kMetaFloat: v.f = r.f32(); break;
        case kMetaDouble: v.d = r.f64(); break;
        case kMetaString: v.s = r.str(); break;
        case kMetaVec3: for (float& c : v.v) c = r.f32(); break;
        case kMetaMeta: {
            if (depth >= kMaxMetaDepth) { r.ok = false; return; }
            const uint32_t n = r.count(kMinProp);
            r.grow(v.children, n);
            for (uint32_t i = 0; i < n && r.ok && i < v.children.size(); ++i) { v.children[i].key = r.str(); readMeta(r, v.children[i].value, depth + 1); }
            break;
        }
    }
}

// ---------------------------------------------------------------------------------------------- validation
bool strOk(std::string_view s) { return s.size() <= kMaxString; }

bool metaOk(const MetaValue& v, uint32_t depth) {
    if (v.kind >= kMetaKindCount) return false;
    if (v.kind == kMetaBool && v.i != 0 && v.i != 1) return false;
    if (v.kind == kMetaInt32 && !std::in_range<int32_t>(v.i)) return false;
    if (v.kind == kMetaUInt32 && !std::in_range<uint32_t>(v.i)) return false;
    if (!strOk(v.s)) return false;
    if (v.kind != kMetaMeta) return v.children.empty();
    if (depth >= kMaxMetaDepth || v.children.size() > kU32Max) return false;
    for (const MetaProp& p : v.children)
        if (!strOk(p.key) || !metaOk(p.value, depth + 1)) return false;
    return true;
}

template <class Key>
bool keysOk(const std::vector<Key>& keys) {
    if (keys.size() > kU32Max) return false;
    for (const Key& k : keys)
        if (k.interp > kInterpCubic) return false;
    return true;
}

}  // namespace

bool validateRig(const Rig& rig) {
    const size_t nodes = rig.nodes.size();
    if (nodes > kU32Max || rig.meta.size() > kU32Max || rig.clips.size() > kU32Max || rig.bones.size() > kU32Max ||
        rig.parts.size() > kU32Max || rig.materials.size() > kU32Max || rig.header.sources.size() > kU32Max)
        return false;
    for (const SourceDigest& s : rig.header.sources)
        if (!strOk(s.path) || !strOk(s.digest)) return false;
    for (size_t i = 0; i < nodes; ++i) {
        const NodeRec& n = rig.nodes[i];
        if (!strOk(n.name) || n.meshes.size() > kU32Max) return false;
        if (n.parent < -1 || (n.parent >= 0 && static_cast<size_t>(n.parent) >= i)) return false;  // parent before child
        if (i == 0 && n.parent != -1) return false;
        for (uint32_t m : n.meshes)
            if (m >= rig.parts.size()) return false;
    }
    for (const MetaRec& m : rig.meta)
        if (m.node < 0 || static_cast<size_t>(m.node) >= nodes || !strOk(m.key) || !metaOk(m.value, 0)) return false;
    for (const ClipRec& c : rig.clips) {
        if (!strOk(c.name) || c.channels.size() > kU32Max || c.nodeChannel.size() != nodes) return false;
        for (const ChannelRec& ch : c.channels)
            if (!strOk(ch.nodeName) || !keysOk(ch.pos) || !keysOk(ch.rot) || !keysOk(ch.scl)) return false;
        for (int32_t ci : c.nodeChannel)
            if (ci < -1 || (ci >= 0 && static_cast<size_t>(ci) >= c.channels.size())) return false;
    }
    for (const BoneRec& b : rig.bones)
        if (!strOk(b.name) || b.node < -1 || (b.node >= 0 && static_cast<size_t>(b.node) >= nodes)) return false;
    for (const PartRec& p : rig.parts) {
        if (!strOk(p.meshName) || p.boneIdx < -1 || (p.boneIdx >= 0 && static_cast<size_t>(p.boneIdx) >= rig.bones.size()))
            return false;
        if (p.materialIdx >= rig.materials.size()) return false;
        if (p.pos.size() % 3 != 0 || p.pos.size() > kU32Max || p.idx.size() % 3 != 0 || p.idx.size() > kU32Max) return false;
        const size_t verts = p.pos.size() / 3;
        if (!p.nrm.empty() && p.nrm.size() != p.pos.size()) return false;
        if (!p.uv0.empty() && p.uv0.size() != verts * 2) return false;
        for (uint32_t i : p.idx)
            if (i >= verts) return false;
    }
    for (const MaterialRec& m : rig.materials)
        if (!strOk(m.name) || !strOk(m.alphaMode) || !strOk(m.baseTex) || !strOk(m.diffTex) || !strOk(m.baseTexEmbedded) ||
            !strOk(m.diffTexEmbedded))
            return false;
    return true;
}

namespace detail {
std::optional<std::vector<uint8_t>> encodeRigUnchecked(const Rig& rig) {
    std::vector<uint8_t> out;
    Writer w(out);
    w.raw(kMagic, sizeof kMagic);
    w.u32(kSchemaVersion);
    w.u32(rig.header.assimpMajor); w.u32(rig.header.assimpMinor); w.u32(rig.header.assimpRevision);
    w.u32(rig.header.postProcessFlags);
    w.count(rig.header.sources.size());
    for (const SourceDigest& s : rig.header.sources) { w.str(s.path); w.str(s.digest); }

    w.count(rig.nodes.size());
    for (const NodeRec& n : rig.nodes) {
        w.str(n.name); w.m16(n.rest16); w.i32(n.parent);
        w.count(n.meshes.size());
        for (uint32_t m : n.meshes) w.u32(m);
    }
    w.count(rig.meta.size());
    for (const MetaRec& m : rig.meta) { w.i32(m.node); w.str(m.key); writeMeta(w, m.value); }

    w.count(rig.clips.size());
    for (const ClipRec& c : rig.clips) {
        w.str(c.name); w.f64(c.duration); w.f64(c.ticksPerSecond);
        w.count(c.channels.size());
        for (const ChannelRec& ch : c.channels) {
            w.str(ch.nodeName);
            w.count(ch.pos.size());
            for (const KeyV3& k : ch.pos) { w.f64(k.time); w.u8(k.interp); for (float x : k.v) w.f32(x); }
            w.count(ch.rot.size());
            for (const KeyQ& k : ch.rot) { w.f64(k.time); w.u8(k.interp); for (float x : k.q) w.f32(x); }
            w.count(ch.scl.size());
            for (const KeyV3& k : ch.scl) { w.f64(k.time); w.u8(k.interp); for (float x : k.v) w.f32(x); }
        }
        w.count(c.nodeChannel.size());
        for (int32_t ci : c.nodeChannel) w.i32(ci);
    }

    w.count(rig.bones.size());
    for (const BoneRec& b : rig.bones) { w.str(b.name); w.m16(b.offset16); w.i32(b.node); }

    w.count(rig.parts.size());
    for (const PartRec& p : rig.parts) {
        w.str(p.meshName); w.i32(p.boneIdx); w.u32(p.numBones); w.u32(p.materialIdx); w.m16(p.offset16);
        w.count(p.pos.size()); for (float f : p.pos) w.f32(f);
        w.count(p.nrm.size()); for (float f : p.nrm) w.f32(f);
        w.count(p.uv0.size()); for (float f : p.uv0) w.f32(f);
        w.count(p.idx.size()); for (uint32_t i : p.idx) w.u32(i);
    }

    w.count(rig.materials.size());
    for (const MaterialRec& m : rig.materials) {
        w.str(m.name); w.u8(m.hasName);
        w.str(m.alphaMode); w.u8(m.hasAlphaMode);
        w.str(m.baseTex); w.u8(m.hasBaseTex);
        w.str(m.diffTex); w.u8(m.hasDiffTex);
        w.str(m.baseTexEmbedded); w.str(m.diffTexEmbedded);
        for (float f : m.baseColor) w.f32(f);
        w.u8(m.hasBaseColor);
        for (float f : m.diffuseColor) w.f32(f);
        w.u8(m.hasDiffuseColor);
    }
    if (!w.ok) return std::nullopt;
    return out;
}
}  // namespace detail

namespace {
// Saturating accumulation: a sum that would overflow sticks at UINT64_MAX (always over any limit).
void add(uint64_t& a, uint64_t b) { const uint64_t sum = a + b; a = sum | (0 - uint64_t{sum < a}); }

struct Measure {
    uint64_t enc = 0, dec = 0;
    void table(size_t n, size_t decElem) { add(dec, static_cast<uint64_t>(n) * decElem); }
    void str(std::string_view s) { add(enc, 4 + uint64_t{s.size()}); add(dec, s.size()); }
    void meta(const MetaValue& v) {
        add(enc, 1);
        const uint64_t fixed = v.kind == kMetaBool ? 1 : v.kind == kMetaInt32 || v.kind == kMetaUInt32 || v.kind == kMetaFloat ? 4
                             : v.kind == kMetaInt64 || v.kind == kMetaUInt64 || v.kind == kMetaDouble ? 8 : v.kind == kMetaVec3 ? 12 : 0;
        add(enc, fixed);
        if (v.kind == kMetaString) str(v.s);
        if (v.kind == kMetaMeta) {
            add(enc, 4); table(v.children.size(), sizeof(MetaProp));
            for (const MetaProp& p : v.children) { str(p.key); meta(p.value); }
        }
    }
};
}  // namespace

namespace detail {
// Exact encoded size and the reader's decoded-byte charge for a structurally valid rig (mirrors encodeRigUnchecked
// and readRig; the tests pin the agreement).
void measureRig(const Rig& rig, uint64_t& encoded, uint64_t& decoded) {
    Measure m;
    add(m.enc, 8 + 4 + 12 + 4 + 4);
    m.table(rig.header.sources.size(), sizeof(SourceDigest));
    for (const SourceDigest& s : rig.header.sources) { m.str(s.path); m.str(s.digest); }
    add(m.enc, 4); m.table(rig.nodes.size(), sizeof(NodeRec));
    for (const NodeRec& n : rig.nodes) {
        m.str(n.name); add(m.enc, 64 + 4 + 4 + 4 * uint64_t{n.meshes.size()}); m.table(n.meshes.size(), 4);
    }
    add(m.enc, 4); m.table(rig.meta.size(), sizeof(MetaRec));
    for (const MetaRec& r : rig.meta) { add(m.enc, 4); m.str(r.key); m.meta(r.value); }
    add(m.enc, 4); m.table(rig.clips.size(), sizeof(ClipRec));
    for (const ClipRec& c : rig.clips) {
        m.str(c.name); add(m.enc, 16 + 4); m.table(c.channels.size(), sizeof(ChannelRec));
        for (const ChannelRec& ch : c.channels) {
            m.str(ch.nodeName);
            add(m.enc, 12 + 21 * uint64_t{ch.pos.size()} + 25 * uint64_t{ch.rot.size()} + 21 * uint64_t{ch.scl.size()});
            m.table(ch.pos.size(), sizeof(KeyV3)); m.table(ch.rot.size(), sizeof(KeyQ)); m.table(ch.scl.size(), sizeof(KeyV3));
        }
        add(m.enc, 4 + 4 * uint64_t{c.nodeChannel.size()}); m.table(c.nodeChannel.size(), 4);
    }
    add(m.enc, 4); m.table(rig.bones.size(), sizeof(BoneRec));
    for (const BoneRec& b : rig.bones) { m.str(b.name); add(m.enc, 64 + 4); }
    add(m.enc, 4); m.table(rig.parts.size(), sizeof(PartRec));
    for (const PartRec& p : rig.parts) {
        m.str(p.meshName); add(m.enc, 12 + 64 + 16);
        add(m.enc, 4 * (uint64_t{p.pos.size()} + p.nrm.size() + p.uv0.size() + p.idx.size()));
        m.table(p.pos.size(), 4); m.table(p.nrm.size(), 4); m.table(p.uv0.size(), 4); m.table(p.idx.size(), 4);
    }
    add(m.enc, 4); m.table(rig.materials.size(), sizeof(MaterialRec));
    for (const MaterialRec& r : rig.materials) {
        m.str(r.name); m.str(r.alphaMode); m.str(r.baseTex); m.str(r.diffTex); m.str(r.baseTexEmbedded); m.str(r.diffTexEmbedded);
        add(m.enc, 4 + 34);
    }
    encoded = m.enc;
    decoded = m.dec;
}

std::optional<std::vector<uint8_t>> writeRigWithLimits(const Rig& rig, uint64_t maxBlobBytes, uint64_t maxDecodedBytes) {
    if (!validateRig(rig)) return std::nullopt;
    uint64_t enc = 0, dec = 0;
    measureRig(rig, enc, dec);
    if (enc > maxBlobBytes || dec > maxDecodedBytes) return std::nullopt;  // the reader would refuse this blob
    return encodeRigUnchecked(rig);
}
}  // namespace detail

std::optional<std::vector<uint8_t>> writeRig(const Rig& rig) {
    return detail::writeRigWithLimits(rig, kMaxBlobBytes, detail::kMaxDecodedBytes);
}

std::optional<Rig> readRig(std::span<const uint8_t> blob) {
    return detail::readRigWithLimits(blob, kMaxBlobBytes, detail::kMaxDecodedBytes);
}

namespace detail {
std::optional<Rig> readRigWithLimits(std::span<const uint8_t> blob, uint64_t maxBlobBytes, uint64_t maxDecodedBytes) {
    if (blob.size() > maxBlobBytes || blob.size() < sizeof kMagic + 4) return std::nullopt;
    if (std::memcmp(blob.data(), kMagic, sizeof kMagic) != 0) return std::nullopt;
    try {
        Reader r{blob, sizeof kMagic};
        r.budget = maxDecodedBytes;
        if (r.u32() != kSchemaVersion) return std::nullopt;
        Rig rig;
        rig.header.assimpMajor = r.u32(); rig.header.assimpMinor = r.u32(); rig.header.assimpRevision = r.u32();
        rig.header.postProcessFlags = r.u32();
        r.grow(rig.header.sources, r.count(kMinSource));
        for (SourceDigest& s : rig.header.sources) { s.path = r.str(); s.digest = r.str(); if (!r.ok) return std::nullopt; }

        r.grow(rig.nodes, r.count(kMinNode));
        for (NodeRec& n : rig.nodes) {
            n.name = r.str(); r.m16(n.rest16); n.parent = r.i32();
            r.grow(n.meshes, r.count(kMinU32));
            for (uint32_t& m : n.meshes) m = r.u32();
            if (!r.ok) return std::nullopt;
        }
        r.grow(rig.meta, r.count(kMinMeta));
        for (MetaRec& m : rig.meta) {
            m.node = r.i32(); m.key = r.str(); readMeta(r, m.value, 0);
            if (!r.ok) return std::nullopt;
        }

        r.grow(rig.clips, r.count(kMinClip));
        for (ClipRec& c : rig.clips) {
            c.name = r.str(); c.duration = r.f64(); c.ticksPerSecond = r.f64();
            r.grow(c.channels, r.count(kMinChannel));
            for (ChannelRec& ch : c.channels) {
                ch.nodeName = r.str();
                r.grow(ch.pos, r.count(kMinKeyV3));
                for (KeyV3& k : ch.pos) { k.time = r.f64(); k.interp = r.u8(); for (float& x : k.v) x = r.f32(); }
                r.grow(ch.rot, r.count(kMinKeyQ));
                for (KeyQ& k : ch.rot) { k.time = r.f64(); k.interp = r.u8(); for (float& x : k.q) x = r.f32(); }
                r.grow(ch.scl, r.count(kMinKeyV3));
                for (KeyV3& k : ch.scl) { k.time = r.f64(); k.interp = r.u8(); for (float& x : k.v) x = r.f32(); }
                if (!r.ok) return std::nullopt;
            }
            r.grow(c.nodeChannel, r.count(kMinU32));
            for (int32_t& ci : c.nodeChannel) ci = r.i32();
            if (!r.ok) return std::nullopt;
        }

        r.grow(rig.bones, r.count(kMinBone));
        for (BoneRec& b : rig.bones) { b.name = r.str(); r.m16(b.offset16); b.node = r.i32(); if (!r.ok) return std::nullopt; }

        r.grow(rig.parts, r.count(kMinPart));
        for (PartRec& p : rig.parts) {
            p.meshName = r.str(); p.boneIdx = r.i32(); p.numBones = r.u32(); p.materialIdx = r.u32(); r.m16(p.offset16);
            r.grow(p.pos, r.count(kMinU32)); for (float& f : p.pos) f = r.f32();
            r.grow(p.nrm, r.count(kMinU32)); for (float& f : p.nrm) f = r.f32();
            r.grow(p.uv0, r.count(kMinU32)); for (float& f : p.uv0) f = r.f32();
            r.grow(p.idx, r.count(kMinU32)); for (uint32_t& i : p.idx) i = r.u32();
            if (!r.ok) return std::nullopt;
        }

        r.grow(rig.materials, r.count(kMinMaterial));
        for (MaterialRec& m : rig.materials) {
            auto flag = [&r] { const uint8_t b = r.u8(); if (b > 1) r.ok = false; return b == 1; };
            m.name = r.str(); m.hasName = flag();
            m.alphaMode = r.str(); m.hasAlphaMode = flag();
            m.baseTex = r.str(); m.hasBaseTex = flag();
            m.diffTex = r.str(); m.hasDiffTex = flag();
            m.baseTexEmbedded = r.str(); m.diffTexEmbedded = r.str();
            for (float& f : m.baseColor) f = r.f32();
            m.hasBaseColor = flag();
            for (float& f : m.diffuseColor) f = r.f32();
            m.hasDiffuseColor = flag();
            if (!r.ok) return std::nullopt;
        }
        if (!r.ok || r.left() != 0) return std::nullopt;  // truncation or trailing bytes
        if (!validateRig(rig)) return std::nullopt;
        return rig;
    } catch (const std::bad_alloc&) {
        return std::nullopt;
    } catch (const std::length_error&) {
        return std::nullopt;
    }
}
}  // namespace detail

std::optional<size_t> findClipIndex(const Rig& rig, std::string_view name) {
    for (size_t i = 0; i < rig.clips.size(); ++i)
        if (rig.clips[i].name == name) return i;  // first scene index wins
    return std::nullopt;
}

std::optional<float> clipDurationSec(const Rig& rig, std::string_view name) {
    const auto i = findClipIndex(rig, name);
    if (!i) return std::nullopt;
    const ClipRec& c = rig.clips[*i];
    const double tps = c.ticksPerSecond != 0.0 ? c.ticksPerSecond : 1000.0;
    return static_cast<float>(c.duration / tps);
}

std::string chosenTexturePath(const MaterialRec& m) {
    if (m.hasBaseTex) return m.baseTexEmbedded.empty() ? m.baseTex : m.baseTexEmbedded;
    if (m.hasDiffTex) return m.diffTexEmbedded.empty() ? m.diffTex : m.diffTexEmbedded;
    return {};
}

}  // namespace mc2::skin
