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

TEST_CASE("persistent tier slots: ids at and above the dense cap are stored, visited once, reset, and match the map") {
    Vec e{1}, b{2}, e2{3, 4}, b2{5};
    const uint32_t cap = Slots::kMaxTypeId;
    Slots s;
    Ref ref;
    std::vector<uint32_t> order;
    auto put = [&](uint32_t tid, const Vec* ex, const Vec* bl) {
        CHECK(s.set(tid, ex, bl));
        ref[tid] = {ex, bl};
    };
    put(7, &e, &b);
    put(cap + 1, &e, &b);
    put(cap - 1, &e2, &b);
    put(cap, &b, &e);
    put(3, &e, &b2);
    put(cap, &e2, &b2);          // repeated assignment across the boundary: last wins
    put(0xFFFFFFFFu, &e, &b);
    for (uint32_t tid : {7u, cap + 1, cap - 1, cap, 3u, 0xFFFFFFFFu}) {
        const Slots::Tier* t = s.find(tid);
        REQUIRE(t != nullptr);
        CHECK(t->exact == ref[tid].exact);
        CHECK(t->blend == ref[tid].blend);
    }
    s.forEach([&](uint32_t tid, const Slots::Tier&) { order.push_back(tid); });
    const std::vector<uint32_t> want{7u, cap + 1, cap - 1, cap, 3u, 0xFFFFFFFFu};   // first-touch order, each once
    CHECK(order == want);
    CHECK(viaRef(ref) == viaSlots(s));
    s.reset();
    CHECK(s.find(cap) == nullptr);
    CHECK(s.find(cap + 1) == nullptr);
    CHECK(s.find(cap - 1) == nullptr);
    CHECK(s.find(0xFFFFFFFFu) == nullptr);
    int n = 0; s.forEach([&](uint32_t, const Slots::Tier&) { ++n; });
    CHECK(n == 0);
    // reuse after reset
    CHECK(s.set(cap + 5, &e, &b));
    CHECK(s.set(2, &e, &b));
    order.clear(); s.forEach([&](uint32_t tid, const Slots::Tier&) { order.push_back(tid); });
    CHECK(order == (std::vector<uint32_t>{cap + 5, 2u}));
}

TEST_CASE("persistent tier slots: reset leaves nothing, duplicates dedupe, ids beyond extent grow") {
    Vec e{1}, b{2};
    Slots s;
    CHECK(s.find(5) == nullptr);
    CHECK(s.set(5, &e, &b));
    CHECK(s.set(5, &b, &e));                    // duplicate: last wins
    int n = 0; s.forEach([&](uint32_t, const Slots::Tier& t) { ++n; CHECK(t.exact == &b); });
    CHECK(n == 1);
    CHECK(s.set(300, &e, &b));                  // beyond current extent
    CHECK(s.find(300) != nullptr);
    s.reset();
    CHECK(s.find(5) == nullptr);
    CHECK(s.find(300) == nullptr);
    n = 0; s.forEach([&](uint32_t, const Slots::Tier&) { ++n; });
    CHECK(n == 0);
}
