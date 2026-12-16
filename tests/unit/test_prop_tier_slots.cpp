#include "GameOS/gameos/gos_static_prop_tier_slots.h"
#include "doctest.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <unordered_map>
#include <vector>

// The production helper is compared against a verbatim copy of the old per-feed
// std::unordered_map logic (clear, last assignment wins, find, typeIds sort+unique) over a
// mini flatten that appends exact then blend per type, like the feed does.
namespace {
using Vec = std::vector<uint32_t>;
struct RefTier { const Vec* exact; const Vec* blend; };
using Ref = std::unordered_map<uint32_t, RefTier>;
using Slots = PropTierSlots<Vec, Vec>;

struct Out {
    Vec flat;
    std::vector<uint32_t> runs;   // tid, first, count triples
    uint64_t blendSum = 0, tierSum = 0;
    bool operator==(const Out& o) const {
        return flat == o.flat && runs == o.runs && blendSum == o.blendSum && tierSum == o.tierSum;
    }
};

template <typename Find, typename Each>
Out flatten(Find find, Each each) {
    Out o;
    Vec ids;
    each([&](uint32_t tid, const Vec& e, const Vec& b) {
        o.blendSum += b.size(); o.tierSum += e.size() + b.size();
        if (!e.empty() || !b.empty()) ids.push_back(tid);
    });
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    for (uint32_t tid : ids) {
        const uint32_t first = static_cast<uint32_t>(o.flat.size());
        auto t = find(tid);
        if (t.first) { o.flat.insert(o.flat.end(), t.first->begin(), t.first->end());
                       o.flat.insert(o.flat.end(), t.second->begin(), t.second->end()); }
        if (o.flat.size() != first) { o.runs.push_back(tid); o.runs.push_back(first); o.runs.push_back(uint32_t(o.flat.size()) - first); }
    }
    return o;
}

Out viaRef(const Ref& r) {
    return flatten([&](uint32_t tid) { auto it = r.find(tid); return it == r.end() ? std::pair<const Vec*, const Vec*>{nullptr, nullptr}
                                                                  : std::pair<const Vec*, const Vec*>{it->second.exact, it->second.blend}; },
                   [&](auto f) { for (const auto& [tid, t] : r) f(tid, *t.exact, *t.blend); });
}
Out viaSlots(const Slots& s) {
    return flatten([&](uint32_t tid) { const auto* t = s.find(tid); return t ? std::pair<const Vec*, const Vec*>{t->exact, t->blend}
                                                                           : std::pair<const Vec*, const Vec*>{nullptr, nullptr}; },
                   [&](auto f) { s.forEach([&](uint32_t tid, const Slots::Tier& t) { f(tid, *t.exact, *t.blend); }); });
}
}  // namespace

TEST_CASE("persistent tier slots equal the per-feed map across lifecycle sequences") {
    std::mt19937 rng(1216);
    std::vector<Vec> pool(64);
    for (size_t i = 0; i < pool.size(); ++i) {
        const size_t n = (i % 5 == 0) ? 0 : (i % 7) + 1;   // some empty outputs
        for (size_t k = 0; k < n; ++k) pool[i].push_back(static_cast<uint32_t>(i * 100 + k));
    }
    Slots slots;
    for (int frame = 0; frame < 4000; ++frame) {
        Ref ref;
        slots.reset();
        const int mode = frame % 11;
        if (mode == 3) { CHECK(viaRef(ref) == viaSlots(slots)); continue; }     // inactive frame: reset, no writes
        const int writes = static_cast<int>(rng() % 12);
        const uint32_t range = (mode == 7) ? 5000u : (mode < 3 ? 6u : 40u);    // shrink / ID reuse / growth beyond extent
        for (int w = 0; w < writes; ++w) {
            const uint32_t tid = rng() % range;
            const Vec* e = &pool[rng() % pool.size()];
            const Vec* b = &pool[rng() % pool.size()];
            ref[tid] = {e, b};                    // last assignment wins
            CHECK(slots.set(tid, e, b));
        }
        const Out a = viaRef(ref), b = viaSlots(slots);
        CHECK(a == b);
        // repeated unchanged feed: identical bytes
        CHECK(viaSlots(slots) == b);
    }
}

TEST_CASE("persistent tier slots preserve overflow order and map equivalence") {
    Vec e{1, 3}, b{2}, replacement{7, 8, 9};
    Slots s;
    Ref ref;
    const Vec order{Slots::kMaxTypeId, 5, Slots::kMaxTypeId - 1,
                    Slots::kMaxTypeId + 1, 300};
    auto assign = [&](uint32_t tid, const Vec* exact, const Vec* blend) {
        ref[tid] = {exact, blend};
        CHECK(s.set(tid, exact, blend));
    };
    auto verify = [&](const Vec& expectedOrder) {
        Vec visited;
        s.forEach([&](uint32_t tid, const Slots::Tier&) { visited.push_back(tid); });
        CHECK(visited == expectedOrder);
        for (uint32_t tid : expectedOrder) {
            const auto* t = s.find(tid);
            CHECK(t != nullptr);
            if (t) {
                CHECK(t->exact == ref.at(tid).exact);
                CHECK(t->blend == ref.at(tid).blend);
            }
        }
        CHECK(viaSlots(s) == viaRef(ref));
    };
    for (uint32_t tid : order) {
        CHECK(s.find(tid) == nullptr);
        assign(tid, &e, &b);
    }
    verify(order);
    for (uint32_t tid : order) assign(tid, &replacement, &e);
    verify(order); // last assignment wins without changing first-touch order
    s.reset();
    ref.clear();
    for (uint32_t tid : order) CHECK(s.find(tid) == nullptr);
    verify(Vec{});
    const Vec reused(order.rbegin(), order.rend());
    for (uint32_t tid : reused) assign(tid, &b, &replacement);
    verify(reused);
}
