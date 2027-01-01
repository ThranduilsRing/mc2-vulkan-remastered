#ifndef MECH_BODY_TABLE_H
#define MECH_BODY_TABLE_H
// Which body (model pack) dresses which mech: the table of installed bodies, the rule that chooses
// one for a mech, and the limit on how many distinct body types a mission loads. Standard library
// only, so the rules are testable without the engine; the table itself is read in mech_bodies.cpp.

#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::bodies {

enum class Source { Original, Community, MW1, MW2, MW3, MW4, BT2018, MW5, Clans, Other };

struct Body {
    Source source = Source::Other;
    std::string stem;
    std::string canon;   // the name every spelling of one mech shares (names.fit)
    float tons = 0;
};

enum class WishKind { AsTheyAre, Original, Newest, Surprise, OneGame };

struct Wish {
    WishKind kind = WishKind::AsTheyAre;
    Source game = Source::Other;   // OneGame only
};

struct Mech {
    std::string stem;
    std::string canon;
    float tons = 0;
};

inline char lowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

inline std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = lowerAscii(c);
    return out;
}

inline bool sameText(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lowerAscii(x) == lowerAscii(y); });
}

// "alias = canon" lines; blank lines, "FITini", [blocks] and // comments are skipped.
inline std::map<std::string, std::string> parseNames(std::string_view text) {
    std::map<std::string, std::string> names;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos || line.starts_with("//")) continue;
        auto trim = [](std::string_view s) {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
            return s;
        };
        const std::string_view alias = trim(line.substr(0, eq)), canon = trim(line.substr(eq + 1));
        if (!alias.empty() && !canon.empty()) names[lower(alias)] = lower(canon);
    }
    return names;
}

// The canonical mech name of a chassis id ("mw5:timberwolf"), a body stem ("mw5_madcat") or a stock stem.
// Exact: "madcat_mkii" is its own mech, never madcat.
inline std::string canonOf(const std::map<std::string, std::string>& names, std::string_view key) {
    std::string local = lower(key);
    if (const size_t colon = local.find(':'); colon != std::string::npos) local.erase(0, colon + 1);
    else
        for (std::string_view prefix : {"mw5_", "bt2018_"})
            if (local.starts_with(prefix)) { local.erase(0, prefix.size()); break; }
    const auto it = names.find(local);
    return it == names.end() ? local : it->second;
}

// Smaller = newer. Sources that no wish ranks sort after the ranked ones.
inline int newestRank(Source s) {
    switch (s) {
        case Source::Clans: return 0;
        case Source::MW5: return 1;
        case Source::BT2018: return 2;
        case Source::MW4: return 3;
        case Source::MW3: return 4;
        case Source::MW2: return 5;
        case Source::MW1: return 6;
        case Source::Community: return 7;
        case Source::Original: return 8;
        default: return 9;
    }
}

inline bool ranked(Source s) { return newestRank(s) <= 6; }

inline std::vector<const Body*> sortedBodies(const std::vector<Body>& table) {
    std::vector<const Body*> out;
    out.reserve(table.size());
    for (const Body& b : table) out.push_back(&b);
    std::sort(out.begin(), out.end(), [](const Body* a, const Body* b) {
        if (newestRank(a->source) != newestRank(b->source)) return newestRank(a->source) < newestRank(b->source);
        return a->stem < b->stem;
    });
    return out;
}

// FNV-1a 64: fixed by construction, unlike std::hash, so a mission dresses the same on every build.
inline uint64_t fnv1a64(std::string_view s) {
    uint64_t h = 14695981039346656037ull;
    for (char c : s) { h ^= static_cast<unsigned char>(c); h *= 1099511628211ull; }
    return h;
}

// The guest body for one mech part, or nullptr when it stays as it is.
inline const Body* choose(const std::vector<Body>& table, const Mech& mech, Wish wish, std::string_view pick,
                          std::string_view mission, int part) {
    const std::vector<const Body*> sorted = sortedBodies(table);
    const Body* result = nullptr;
    bool decided = false;
    if (!pick.empty())
        for (const Body* b : sorted)
            if (sameText(b->stem, pick)) { result = b; decided = true; break; }
    if (!decided) {
        std::vector<const Body*> same;
        for (const Body* b : sorted)
            if (b->canon == mech.canon) same.push_back(b);
        switch (wish.kind) {
            case WishKind::AsTheyAre: break;
            case WishKind::Original:
                for (const Body* b : same)
                    if (b->source == Source::Original) { result = b; break; }
                break;
            case WishKind::Newest:
                for (const Body* b : same)
                    if (ranked(b->source)) { result = b; break; }
                break;
            case WishKind::Surprise: {
                const std::string key = std::string(mission) + "|" + std::to_string(part) + "|" + mech.canon;
                const size_t i = static_cast<size_t>(fnv1a64(key) % (same.size() + 1));
                if (i < same.size()) result = same[i];
                break;
            }
            case WishKind::OneGame:
                if (wish.game == Source::MW1) {
                    // MW1 shares no mech with the original game: the nearest weight within 10 t stands in.
                    float best = 0;
                    for (const Body* b : sorted) {
                        if (b->source != Source::MW1) continue;
                        const float d = std::fabs(b->tons - mech.tons);
                        if (d <= 10.0f && (!result || d < best)) { best = d; result = b; }
                    }
                } else {
                    for (const Body* b : same)
                        if (b->source == wish.game) { result = b; break; }
                }
                break;
        }
    }
    if (result && sameText(result->stem, mech.stem)) return nullptr;
    return result;
}

// The loader's rule for the object class: a missing block or a missing ObjectTypeNum means the mech class 2 (the reader
// leaves 0 behind when the key is absent).
inline long packageObjectType(bool blockFound, bool readOk, long value) { return blockFound && readOk ? value : 2; }

// "HouseID,<id>" (vehicles carry -1) and "MechName,<name>,,Tonnage,<n>" of a chassis csv; false for a csv without a
// chassis header (a variant-only overlay, or a stock table that is no chassis).
inline bool chassisCsv(const std::string& text, int& house, float& tons) {
    bool houseSeen = false;
    house = -1;
    tons = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find(char(10), pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (line.starts_with("HouseID,")) { house = std::atoi(line.c_str() + 8); houseSeen = true; }
        if (line.starts_with("MechName,")) {
            const size_t t = line.find("Tonnage,");
            if (t != std::string::npos) tons = static_cast<float>(std::atof(line.c_str() + t + 8));
        }
        if (line.starts_with("DescIndex")) break;
    }
    return houseSeen;
}

// A package chassis is a vehicle when it says so, else when its object class is the vehicle class (the same rule
// package_chassis_registry.cpp parses by); classes other than mech and vehicle are no body at all.
inline std::optional<bool> packageVehicle(long objectType, std::optional<bool> flag) {
    if (objectType != 2 && objectType != 3) return std::nullopt;
    return flag ? *flag : objectType == 3;
}

// What a data/objects csv copy that carries a chassis header is: HouseID -1 marks a vehicle. A copy from a mod that is
// not a compat pack is no stock mech. nullopt = not a body.
inline std::optional<Source> csvSource(int house, bool fromBase, bool compatMount) {
    if (house < 0) return std::nullopt;
    if (compatMount) return Source::Community;
    return fromBase ? std::optional<Source>(Source::Original) : std::nullopt;
}

struct CsvCopy {
    bool fromBase = false;
    bool compat = false;
    std::string text;
};

// The copies of one csv, winner first. The first stock or compat copy with a chassis header says what the mech is; a
// copy on top that only overlays variants, or brings another house, does not hide it.
inline std::optional<Source> csvBodySource(const std::vector<CsvCopy>& copies, float& tons) {
    for (const CsvCopy& c : copies) {
        int house = -1;
        if (!chassisCsv(c.text, house, tons)) continue;
        if (const auto s = csvSource(house, c.fromBase, c.compat)) return s;
    }
    return std::nullopt;
}

struct Want {
    int part = 0;
    const Body* body = nullptr;   // nullptr: stays
};

// Limit on distinct guest body types per mission. Parts go in part order, so the answer does not
// depend on the order the mission lists them; a type that failed to load does not use a place.
template <class Load>
inline std::vector<Want> admit(std::vector<Want> list, Load&& load, size_t limit = 8) {
    std::stable_sort(list.begin(), list.end(), [](const Want& a, const Want& b) { return a.part < b.part; });
    std::vector<std::string> loaded, failed;
    const auto has = [](const std::vector<std::string>& v, const std::string& stem) {
        return std::any_of(v.begin(), v.end(), [&](const std::string& s) { return sameText(s, stem); });
    };
    for (Want& w : list) {
        if (!w.body) continue;
        if (has(failed, w.body->stem)) { w.body = nullptr; continue; }
        if (has(loaded, w.body->stem)) continue;
        if (loaded.size() >= limit) { w.body = nullptr; continue; }
        if (load(*w.body)) loaded.push_back(w.body->stem);
        else { failed.push_back(w.body->stem); w.body = nullptr; }
    }
    return list;
}

} // namespace mc2::bodies

#endif
