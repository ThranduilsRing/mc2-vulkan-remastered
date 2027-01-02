// Field rows of one chosen step (see sim_identity_detail.h). Strictly read-only: it walks the records the
// digests already walked, through the same field tables, and prints; nothing is folded, sent or stored.

#include "sim_identity_detail.h"

#include <array>
#include <string>

namespace mc2::simid_detail {
namespace {

using namespace mc2_sim_identity;

struct Sink {
    std::FILE* out;
    std::uint64_t tick;
    const char* part;

    void row(const char* unit, const char* field, const char* bits, long index) const {
        std::fprintf(out, "[SIMID part] tick=%llu part=%s unit=%s field=%s bits=%s idx=%ld\n",
            static_cast<unsigned long long>(tick), part, unit, field, bits, index);
    }
    void u32(const char* unit, const char* field, std::uint32_t bits, long index) const {
        char text[16];
        std::snprintf(text, sizeof(text), "%08x", static_cast<unsigned>(bits));
        row(unit, field, text, index);
    }
    void u64(const char* unit, const char* field, std::uint64_t bits, long index) const {
        char text[24];
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(bits));
        row(unit, field, text, index);
    }
    void bytes(const char* unit, const char* field, std::span<const std::uint8_t> data, long index) const {
        static const char digits[] = "0123456789abcdef";
        std::string text;
        text.reserve(data.size() * 2 + 1);
        for (auto byte : data) { text.push_back(digits[byte >> 4]); text.push_back(digits[byte & 15]); }
        if (text.empty()) text = "-";
        row(unit, field, text.c_str(), index);
    }
    void header(std::size_t count) const {
        headerFields(count, [&](const char* name, std::uint32_t bits) { u32("header", name, bits, -1); });
    }
    template <class Rec, std::size_t N>
    void record(const FieldRow<Rec> (&table)[N], const Rec& r, int id, long index) const {
        char unit[16];
        std::snprintf(unit, sizeof(unit), "%d", id);
        for (const auto& f : table) u32(unit, f.name, f.bits(r), index);
    }
};

}

void emit(const Inputs& in, std::FILE* out) {
    Sink s{out, in.turn, "movers"};
    s.header(in.movers.size());
    s.u32("header", "kind", static_cast<std::uint32_t>(DIGEST_STRICT), -1);
    for (std::size_t i = 0; i < in.movers.size(); ++i)
        s.record(kMoverStrictFields, in.movers[i], in.movers[i].id, static_cast<long>(i));

    s.part = "objects";
    s.header(in.objects.size());
    for (std::size_t i = 0; i < in.objects.size(); ++i)
        s.record(kObjectFields, in.objects[i], in.objects[i].id, static_cast<long>(i));
    // Combat and VTOL state reach the part only as their own digests; their inputs are not walked here.
    s.u64("scenery", "digest", in.sceneryHash, -1);
    s.u64("combat", "digest", in.combatHash, -1);
    s.u64("vtol", "digest", in.vtolHash, -1);
    s.u64("folded", "digest", in.objectHash, -1);

    s.part = "abl";
    s.header(in.abl.size());
    for (std::size_t i = 0; i < in.abl.size(); ++i) {
        s.record(kAblFields, in.abl[i], in.abl[i].id, static_cast<long>(i));
        char unit[16];
        std::snprintf(unit, sizeof(unit), "%d", in.abl[i].id);
        s.u64(unit, "statics_digest", in.abl[i].statics, static_cast<long>(i));
    }

    s.part = "anim";
    static constexpr std::array<const char*, 6> names = {"index_id_state", "root_heading", "nodes", "shape_nodes", "hits", "cockpit"};
    for (const auto& m : in.anim) {
        char unit[16];
        std::snprintf(unit, sizeof(unit), "%d", m.id);
        for (std::size_t k = 0; k < names.size(); ++k) {
            if (m.at[k + 1] < m.at[k] || m.at[k + 1] > in.animBytes.size()) continue;
            s.bytes(unit, names[k], in.animBytes.subspan(m.at[k], m.at[k + 1] - m.at[k]), m.index);
        }
    }
    s.u64("folded", "digest", in.animHash, -1);

    s.part = "rng";
    s.u32("anim", "state", in.animRngState, -1);
    s.u64("anim", "draws", in.animRngDraws, -1);
    s.u64("sim", "draws", in.simRandomDraws, -1);
    s.u32("sim", "state", in.simRngState, -1);
    s.u64("folded", "digest", in.rngHash, -1);
    std::fflush(out);
}

}
