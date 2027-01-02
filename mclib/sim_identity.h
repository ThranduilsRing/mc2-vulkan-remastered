#pragma once
#include <bit>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <span>

// SIM-IDENTITY-HASH-1 -- GL-free, engine-free, header-only world-state hash.
//
// WHY THIS EXISTS
// ---------------
// Mover nondeterminism was being chased as a *metrics* problem. It is a DESYNC
// -- the class lockstep games (OpenTTD, OpenRCT2, Dolphin FIFO, libTAS)
// industrialized decades ago. Their fix is not a better pixel diff: it is a
// per-sim-frame world-state hash plus a refusal to grade arms whose worlds
// differ. This header is the hash half.
//
// It is deliberately PURE (no engine types, no I/O, no globals) so it can be
// unit-tested offline -- same discipline as mclib/det_rng.h. The engine-side
// collector that walks ObjectManager lives in code/sim_identity.cpp.
//
// ORDER STABILITY -- BY CONSTRUCTION, NOT BY OBSERVATION
// -----------------------------------------------------
// DETERMINISM-RATCHET-2 *measured* ObjectManager's moverList order to be
// identical across three mc2_10 runs. That is an observation on one map, and an
// observation is not an invariant. digestWorld() therefore SORTS records into a
// total order (id, then every field lexicographically) before folding, so the
// digest is invariant to iteration order full stop -- including any future
// change to buildMoverLists(), and including duplicate ids, which would
// otherwise leave an unstable sort free to permute equal keys.
// The sort key is partId, which GameObjectManager::calcPartId derives from
// (commander, group, mate) indices or a monotonic reinforcement counter -- never
// from an allocation address. No pointer value reaches this hash.
//
// QUANTIZATION -- AND ITS HONEST LIMIT
// ------------------------------------
// Two digests are produced from the same records:
//   * GRADED  -- positions/angles/fractions quantized to the declared quanta
//                below. This is the digest the refuse-to-grade gate consults.
//   * STRICT  -- raw IEEE-754 bits. Maximally sensitive; diagnostic only.
// Grading on STRICT would refuse on 1-ULP float noise that cannot move a pixel,
// which is exactly how a gate becomes wallpaper.
//
// LIMIT, STATED PLAINLY: quantization does not eliminate false divergence, it
// only makes it rare. Two values an epsilon apart can straddle a quantum
// boundary and land in different buckets. That is why the collector also emits
// the RAW per-mover field values into the manifest: the Python comparator prints
// the true delta beside the quantum, so a boundary straddle (delta << quantum)
// is instantly distinguishable from real divergence (delta >> quantum) instead
// of both arriving as an opaque "hashes differ".
//
// FIELD VISIBILITY -- THE PRIMARY ANTI-WALLPAPER MECHANISM
// --------------------------------------------------------
// Fields are split VISUAL vs NON-VISUAL. A VISUAL field, changed alone, can
// change the rendered frame (position, rotation, gesture, anim frame, damage,
// team, status). A NON-VISUAL field (target, brain state, move state, path
// cursor) steers FUTURE motion but moves no pixel on the frame it first differs.
//
// This split is grounded in a real measurement, not a guess. DETERMINISM-RATCHET-2
// pinned the mc2_10 residual to: at t=34.1s exactly one of 48 movers differed,
// in `target` ONLY, with every position identical across all three runs; the
// first POSITION divergence came 0.3s later at t=34.4s. Under a
// visual-field-blind gate both instants refuse identically. Under this split,
// t=34.1s grades (and reports LATENT divergence -- the early warning the prior
// lane had to hand-derive from ~58k log lines), and t=34.4s refuses. The gate
// fires when the picture can actually differ, which is the only time a pixel
// comparison was ever meaningful.

namespace mc2_sim_identity {

// --- DECLARED QUANTA -------------------------------------------------------
// Emitted into every manifest. The digest folds them, so a digest built with
// one quantum set can never silently compare equal to one built with another.
constexpr float kPosQuantum  = 1.0f / 64.0f;    // world units (~0.0156)
constexpr float kAngQuantum  = 1.0f / 64.0f;    // degrees
constexpr float kFracQuantum = 1.0f / 1024.0f;  // 0..1 fractions (hp)

constexpr uint32_t kSchemaVersion = 1;

// --- record ----------------------------------------------------------------
// One live mover. Raw floats are kept alongside so the comparator can report a
// true delta; the graded digest quantizes them at fold time.
struct MoverRecord {
    int32_t id        = 0;   // partId -- sort key, allocation-independent
    int32_t team      = 0;   // VISUAL (team colour)
    float   px        = 0.0f;  // VISUAL
    float   py        = 0.0f;  // VISUAL
    float   pz        = 0.0f;  // VISUAL
    float   rot       = 0.0f;  // VISUAL
    float   hp        = 0.0f;  // VISUAL (damage state drives visible damage)
    int32_t gesture   = 0;   // VISUAL (appearance->getCurrentGestureId())
    int32_t animFrame = 0;   // VISUAL (appearance->getFrameNumber())
    int32_t status    = 0;   // VISUAL (dead/ejected render differently)
    int32_t target    = -1;  // NON-VISUAL
    int32_t brainState = -1; // NON-VISUAL
    int32_t moveState  = -1; // NON-VISUAL
    int32_t pathStep   = -1; // NON-VISUAL
    int32_t pathSteps  = 0;  // NON-VISUAL
};

constexpr uint64_t kFnvOffset = 1469598103934665603ULL;
constexpr uint64_t kFnvPrime  = 1099511628211ULL;

inline uint64_t fnvByte(uint64_t h, uint8_t b) {
    h ^= static_cast<uint64_t>(b);
    h *= kFnvPrime;
    return h;
}

inline uint64_t fnvI32(uint64_t h, int32_t v) {
    const uint32_t u = static_cast<uint32_t>(v);
    h = fnvByte(h, static_cast<uint8_t>((u & 0xFFu)));
    h = fnvByte(h, static_cast<uint8_t>(((u >> 8) & 0xFFu)));
    h = fnvByte(h, static_cast<uint8_t>(((u >> 16) & 0xFFu)));
    h = fnvByte(h, static_cast<uint8_t>(((u >> 24) & 0xFFu)));
    return h;
}

// Raw IEEE bits, for the STRICT digest. Normalizes the two zeroes (-0.0f and
// +0.0f compare equal but have different bit patterns) so a sign-of-zero flip
// -- which no renderer can display -- never reports as strict divergence.
inline uint32_t strictF32Bits(float f) {
    if (f == 0.0f) f = 0.0f;  // collapse -0.0 -> +0.0
    if (f != f) f = std::bit_cast<float>(uint32_t{0x7FC00000u});  // 0/0 has the sign set on x64, clear on arm64
    uint32_t bits = 0;
    std::memcpy(&bits, &f, sizeof(bits));
    return bits;
}

inline uint64_t fnvF32Bits(uint64_t h, float f) {
    return fnvI32(h, static_cast<int32_t>(strictF32Bits(f)));
}

// --- quantization ----------------------------------------------------------
// Deterministic, symmetric, and total: every float (including NaN/Inf) maps to
// a defined bucket. NaN gets its own sentinel rather than being folded in as
// whatever garbage the cast produced -- so "one arm went NaN" is a visible,
// reproducible divergence instead of an unstable one.
constexpr int32_t kQuantNaN     = INT32_MIN;
constexpr int32_t kQuantPosInf  = INT32_MAX;
constexpr int32_t kQuantNegInf  = INT32_MIN + 1;

inline int32_t quantize(float v, float q) {
    if (!(v == v))            return kQuantNaN;      // NaN
    if (v >  3.0e38f)         return kQuantPosInf;
    if (v < -3.0e38f)         return kQuantNegInf;
    const double s = static_cast<double>(v) / static_cast<double>(q);
    // Round half away from zero -- symmetric about 0, no banker's-rounding
    // asymmetry between a value and its negation.
    const double r = (s >= 0.0) ? (s + 0.5) : (s - 0.5);
    if (r >=  2147483000.0)   return kQuantPosInf;
    if (r <= -2147483000.0)   return kQuantNegInf;
    return static_cast<int32_t>(r);
}

// Orders two float lists by quantized bucket then raw bits: total, NaN-safe,
// and never relies on `<` over NaN (which is false in both directions and
// would make a comparator non-transitive). <0 / 0 / >0.
inline int compareQuantized(std::span<const float> qa, std::span<const float> qb, std::span<const float> qq) {
    for (size_t i = 0; i < qa.size(); ++i) {
        const int32_t ia = quantize(qa[i], qq[i]);
        const int32_t ib = quantize(qb[i], qq[i]);
        if (ia != ib) return ia < ib ? -1 : 1;
        uint32_t ba = 0, bb = 0;
        float fa = qa[i], fb = qb[i];
        if (fa == 0.0f) fa = 0.0f;
        if (fb == 0.0f) fb = 0.0f;
        if (fa != fa) fa = std::bit_cast<float>(uint32_t{0x7FC00000u});
        if (fb != fb) fb = std::bit_cast<float>(uint32_t{0x7FC00000u});
        std::memcpy(&ba, &fa, sizeof(ba));
        std::memcpy(&bb, &fb, sizeof(bb));
        if (ba != bb) return ba < bb ? -1 : 1;
    }
    return 0;
}

// Insertion sort into a total order. n is small (tens to low hundreds of
// records); the point is determinism, not asymptotics -- std::sort is unstable
// and would be free to permute records that compare equal.
template <class Record, class Compare>
inline void sortTotal(std::span<Record> recs, Compare compare) {
    for (size_t i = 1; i < recs.size(); ++i) {
        Record key = recs[i];
        size_t j = i;
        while (j > 0 && compare(recs[j - 1], key) > 0) {
            recs[j] = recs[j - 1];
            --j;
        }
        recs[j] = key;
    }
}

// --- total order -----------------------------------------------------------
// Returns <0 / 0 / >0. Orders by id first, then by every remaining field, so
// two records are ordered identically on every machine even if ids collide.
// (An id collision should not happen; relying on it not happening is how an
// unstable sort silently permutes and the digest goes nondeterministic.)
inline int compareRecords(const MoverRecord& a, const MoverRecord& b) {
    if (a.id != b.id) return a.id < b.id ? -1 : 1;
    if (a.team != b.team) return a.team < b.team ? -1 : 1;
    const float qa[5] = {a.px, a.py, a.pz, a.rot, a.hp};
    const float qb[5] = {b.px, b.py, b.pz, b.rot, b.hp};
    const float qq[5] = {kPosQuantum, kPosQuantum, kPosQuantum,
                         kAngQuantum, kFracQuantum};
    if (const int c = compareQuantized(qa, qb, qq)) return c;
    const int32_t ra[8] = {a.gesture, a.animFrame, a.status, a.target,
                           a.brainState, a.moveState, a.pathStep, a.pathSteps};
    const int32_t rb[8] = {b.gesture, b.animFrame, b.status, b.target,
                           b.brainState, b.moveState, b.pathStep, b.pathSteps};
    for (int i = 0; i < 8; ++i)
        if (ra[i] != rb[i]) return ra[i] < rb[i] ? -1 : 1;
    return 0;
}

inline void sortRecords(std::span<MoverRecord> recs) {
    sortTotal(recs, compareRecords);
}

// --- digests ---------------------------------------------------------------

// The VISUAL fields, quantized (identity, pose, damage, gesture, status).
inline uint64_t foldMoverVisual(uint64_t h, const MoverRecord& r) {
    h = fnvI32(h, r.id);
    h = fnvI32(h, r.team);
    h = fnvI32(h, quantize(r.px,  kPosQuantum));
    h = fnvI32(h, quantize(r.py,  kPosQuantum));
    h = fnvI32(h, quantize(r.pz,  kPosQuantum));
    h = fnvI32(h, quantize(r.rot, kAngQuantum));
    h = fnvI32(h, quantize(r.hp,  kFracQuantum));
    h = fnvI32(h, r.gesture);
    h = fnvI32(h, r.animFrame);
    h = fnvI32(h, r.status);
    return h;
}

// The NON-VISUAL fields: what steers future motion.
inline uint64_t foldMoverIntent(uint64_t h, const MoverRecord& r) {
    h = fnvI32(h, r.target);
    h = fnvI32(h, r.brainState);
    h = fnvI32(h, r.moveState);
    h = fnvI32(h, r.pathStep);
    h = fnvI32(h, r.pathSteps);
    return h;
}

// Per-mover GRADED digest: quantized VISUAL + exact NON-VISUAL fields.
inline uint64_t digestMoverGraded(const MoverRecord& r) {
    return foldMoverIntent(foldMoverVisual(kFnvOffset, r), r);
}

// Per-mover GRADED digest over VISUAL fields ONLY. The refuse-to-grade gate's
// load-bearing digest: if these agree, the two arms' movers are drawn the same
// way this frame, whatever their intentions differ about.
inline uint64_t digestMoverVisual(const MoverRecord& r) {
    return foldMoverVisual(kFnvOffset, r);
}

// --- field tables ----------------------------------------------------------
// One row per value a digest folds, in fold order: the name a detail row prints and how to read the
// bits that were folded. The digests below walk these same tables, so a folded value without a row
// cannot exist and the detail output cannot drift from the hash.
template <class Rec> struct FieldRow {
    const char* name;
    uint32_t (*bits)(const Rec&);
};
#define MC2_SIMID_I32(T, m) FieldRow<T>{#m, [](const T& r) { return static_cast<uint32_t>(r.m); }}
#define MC2_SIMID_F32(T, m) FieldRow<T>{#m, [](const T& r) { return strictF32Bits(r.m); }}
#define MC2_SIMID_QUANT(T, m, q) FieldRow<T>{#m, [](const T& r) { return static_cast<uint32_t>(quantize(r.m, q)); }}

inline constexpr FieldRow<MoverRecord> kMoverStrictFields[] = {
    MC2_SIMID_I32(MoverRecord, id), MC2_SIMID_I32(MoverRecord, team),
    MC2_SIMID_F32(MoverRecord, px), MC2_SIMID_F32(MoverRecord, py), MC2_SIMID_F32(MoverRecord, pz),
    MC2_SIMID_F32(MoverRecord, rot), MC2_SIMID_F32(MoverRecord, hp),
    MC2_SIMID_I32(MoverRecord, gesture), MC2_SIMID_I32(MoverRecord, animFrame), MC2_SIMID_I32(MoverRecord, status),
    MC2_SIMID_I32(MoverRecord, target), MC2_SIMID_I32(MoverRecord, brainState), MC2_SIMID_I32(MoverRecord, moveState),
    MC2_SIMID_I32(MoverRecord, pathStep), MC2_SIMID_I32(MoverRecord, pathSteps),
};
// Every MoverRecord member is a 4-byte value the strict digest folds: a member added without a row breaks this.
static_assert(sizeof(MoverRecord) == sizeof(kMoverStrictFields) / sizeof(kMoverStrictFields[0]) * 4,
              "MoverRecord has a member with no strict field row");

// Per-mover STRICT digest: raw float bits, nothing quantized.
inline uint64_t digestMoverStrict(const MoverRecord& r) {
    uint64_t h = kFnvOffset;
    for (const auto& f : kMoverStrictFields) h = fnvI32(h, static_cast<int32_t>(f.bits(r)));
    return h;
}

// Header folded into every world digest: schema + quanta + population count.
// Folding the quanta means a digest can never compare equal across a quantum
// change; folding the count means a vanished mover changes the digest even if
// every survivor is identical.
// The header values in fold order, as f(name, bits).
template <class F> inline void headerFields(size_t n, F&& f) {
    f("schema", kSchemaVersion);
    f("count", static_cast<uint32_t>(n));
    f("pos_quantum", static_cast<uint32_t>(quantize(kPosQuantum,  1.0f / 1048576.0f)));
    f("ang_quantum", static_cast<uint32_t>(quantize(kAngQuantum,  1.0f / 1048576.0f)));
    f("frac_quantum", static_cast<uint32_t>(quantize(kFracQuantum, 1.0f / 1048576.0f)));
}

inline uint64_t foldHeader(uint64_t h, size_t n) {
    headerFields(n, [&](const char*, uint32_t bits) { h = fnvI32(h, static_cast<int32_t>(bits)); });
    return h;
}

enum class DigestKind { DIGEST_GRADED = 0, DIGEST_VISUAL = 1, DIGEST_STRICT = 2 };
using enum DigestKind;

// World digest. SORTS `recs` in place (caller's buffer is scratch) so the
// result is invariant to the order movers were walked in.
inline uint64_t digestWorld(std::span<MoverRecord> recs, DigestKind kind) {
    sortRecords(recs);
    uint64_t h = foldHeader(kFnvOffset, recs.size());
    h = fnvI32(h, static_cast<int32_t>(kind));
    for (const auto & rec : recs) {
        uint64_t m = (kind == DIGEST_STRICT) ? digestMoverStrict(rec)
                   : (kind == DIGEST_VISUAL) ? digestMoverVisual(rec)
                                             : digestMoverGraded(rec);
        for (int b = 0; b < 8; ++b)
            h = fnvByte(h, static_cast<uint8_t>(((m >> (b * 8)) & 0xFFu)));
    }
    return h;
}

// --- buildings, turrets, ABL state, RNG draw counts (schema 2) --------------
// The mover digests above are the movers-only oracle the comparator grades on.
// These extend the per-frame line with the rest of the state the simulation
// steps, each as its own digest so a divergence names the population that
// moved first (a captured building, a turret's target, a brain's static
// variables, or a stream that drew a different number of times).

// One building (kind 1) or turret (kind 2). `damage` is the object's damage
// points, `rot` the turret's rotation, `target` the turret's target watch id.
struct ObjectRecord {
    int32_t id        = 0;   // partId -- sort key, allocation-independent
    int32_t kind      = 0;
    int32_t team      = 0;
    int32_t commander = -1;  // who last captured a building
    int32_t status    = 0;
    float   damage    = 0.0f;
    float   rot       = 0.0f;
    int32_t target    = 0;
};

inline int compareObjects(const ObjectRecord& a, const ObjectRecord& b) {
    if (a.id != b.id) return a.id < b.id ? -1 : 1;
    if (a.kind != b.kind) return a.kind < b.kind ? -1 : 1;
    if (a.team != b.team) return a.team < b.team ? -1 : 1;
    if (a.commander != b.commander) return a.commander < b.commander ? -1 : 1;
    if (a.status != b.status) return a.status < b.status ? -1 : 1;
    const float qa[2] = {a.damage, a.rot};
    const float qb[2] = {b.damage, b.rot};
    const float qq[2] = {kPosQuantum, kAngQuantum};
    if (const int c = compareQuantized(qa, qb, qq)) return c;
    if (a.target != b.target) return a.target < b.target ? -1 : 1;
    return 0;
}

inline void sortObjects(std::span<ObjectRecord> recs) {
    sortTotal(recs, compareObjects);
}

inline constexpr FieldRow<ObjectRecord> kObjectFields[] = {
    MC2_SIMID_I32(ObjectRecord, id), MC2_SIMID_I32(ObjectRecord, kind), MC2_SIMID_I32(ObjectRecord, team),
    MC2_SIMID_I32(ObjectRecord, commander), MC2_SIMID_I32(ObjectRecord, status),
    MC2_SIMID_QUANT(ObjectRecord, damage, kPosQuantum), MC2_SIMID_QUANT(ObjectRecord, rot, kAngQuantum),
    MC2_SIMID_I32(ObjectRecord, target),
};
static_assert(sizeof(ObjectRecord) == sizeof(kObjectFields) / sizeof(kObjectFields[0]) * 4,
              "ObjectRecord has a member with no field row");

// Graded (quantized) digest over buildings and turrets. SORTS `recs` in place.
inline uint64_t digestObjects(std::span<ObjectRecord> recs) {
    sortObjects(recs);
    uint64_t h = foldHeader(kFnvOffset, recs.size());
    for (const auto & r : recs)
        for (const auto& f : kObjectFields) h = fnvI32(h, static_cast<int32_t>(f.bits(r)));
    return h;
}

// One ABL module instance, in registry order: that order is part of the save
// format (a brain's saved id is its registry position), so it is NOT sorted
// away -- two runs whose brains sit in different slots have diverged.
struct AblRecord {
    int32_t  id         = 0;
    int32_t  handle     = 0;   // which compiled module
    int32_t  state      = 0;   // FSM state handle, -1 when not an FSM
    int32_t  prevState  = 0;
    int32_t  initCalled = 0;
    uint64_t statics    = 0;   // FNV over the instance's static variable bytes
};

inline constexpr FieldRow<AblRecord> kAblFields[] = {
    MC2_SIMID_I32(AblRecord, id), MC2_SIMID_I32(AblRecord, handle), MC2_SIMID_I32(AblRecord, state),
    MC2_SIMID_I32(AblRecord, prevState), MC2_SIMID_I32(AblRecord, initCalled),
};
// `statics` is itself a digest (eight bytes folded after the rows); the rows above cover the rest. Its 4 bytes of
// alignment padding are in the size.
static_assert(sizeof(AblRecord) == sizeof(kAblFields) / sizeof(kAblFields[0]) * 4 + 4 + sizeof(uint64_t),
              "AblRecord has a member with no field row");

inline uint64_t digestAbl(std::span<const AblRecord> recs) {
    uint64_t h = foldHeader(kFnvOffset, recs.size());
    for (const auto & r : recs) {
        for (const auto& f : kAblFields) h = fnvI32(h, static_cast<int32_t>(f.bits(r)));
        for (int b = 0; b < 8; ++b)
            h = fnvByte(h, static_cast<uint8_t>((r.statics >> (b * 8)) & 0xFFu));
    }
    return h;
}

#undef MC2_SIMID_I32
#undef MC2_SIMID_F32
#undef MC2_SIMID_QUANT

// FNV-1a over raw bytes, for the static-variable digest.
inline uint64_t fnvBytes(uint64_t h, const void* bytes, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(bytes);
    for (size_t i = 0; i < n; ++i)
        h = fnvByte(h, p[i]);
    return h;
}

// 16-char lowercase hex, zero-padded. Fixed width so log lines column-align and
// a truncated write is obvious.
inline void toHex16(uint64_t v, char out[17]) {
    static const char* d = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) { out[i] = d[v & 0xFu]; v >>= 4; }
    out[16] = '\0';
}

} // namespace mc2_sim_identity
