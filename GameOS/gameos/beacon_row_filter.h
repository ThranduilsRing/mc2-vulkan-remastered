// Beacon row membership for standalone *beaconlight props: a fixture lights the ground only when another
// fixture of the mission shares its row. Rows are worked out from the mission's fixtures at load, so a
// visible light keeps its glow when its neighbour is not in view.
#pragma once
#include <cstddef>
#include <string_view>
#include <vector>

namespace mc2 {

inline bool beaconRowPropName(std::string_view name)
{
    constexpr std::string_view token = "beaconlight";
    for (size_t i = 0; i + token.size() <= name.size(); ++i) {
        size_t j = 0;
        for (; j < token.size(); ++j) {
            char c = name[i + j];
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
            if (c != token[j]) break;
        }
        if (j == token.size()) return true;
    }
    return false;
}

template <class Light>
class BeaconRowFilter {
public:
    explicit BeaconRowFilter(float spacing) : spacing_(spacing) {}

    void addFixture(float x, float y) {
        for (const XY& f : fixtures_)
            if (f.x == x && f.y == y) return;
        fixtures_.push_back({x, y});
        rowsBuilt_ = false;
    }
    void resetFixtures() { fixtures_.clear(); members_.clear(); rowsBuilt_ = false; }
    void shutdown() { candidates_.clear(); resetFixtures(); }

    void queue(const Light& light, float x, float y) {
        candidates_.push_back({light, x, y});
    }
    size_t candidateCount() const { return candidates_.size(); }

    // Consumes the queued candidates. Appends to `out` every candidate whose fixture is a row member.
    void pack(std::vector<Light>& out) {
        if (!rowsBuilt_) buildRows();
        const bool haveFixtures = !fixtures_.empty();
        const size_t n = candidates_.size();
        for (size_t i = 0; i < n; ++i) {
            const Candidate& c = candidates_[i];
            bool row = contains(members_, c.x, c.y);
            for (size_t j = 0; j < n && !row && !haveFixtures; ++j) {
                if (j != i && sameRow(c.x, c.y, candidates_[j].x, candidates_[j].y)) {
                    members_.push_back({c.x, c.y});
                    row = true;
                }
            }
            if (row) out.push_back(c.light);
        }
        candidates_.clear();
    }

private:
    struct XY { float x, y; };
    struct Candidate { Light light; float x, y; };

    static bool closeTo(const XY& m, float x, float y) {
        const float dx = m.x - x, dy = m.y - y;
        return dx * dx < 1.0f && dy * dy < 1.0f;
    }
    static bool contains(const std::vector<XY>& list, float x, float y) {
        for (const XY& m : list)
            if (closeTo(m, x, y)) return true;
        return false;
    }
    bool sameRow(float ax, float ay, float bx, float by) const {
        const float dx = bx - ax, dy = by - ay;
        const float s2 = spacing_ * spacing_;
        return (dy * dy < 1.0f && dx * dx > 1.0f && dx * dx <= s2) ||
               (dx * dx < 1.0f && dy * dy > 1.0f && dy * dy <= s2);
    }
    void buildRows() {
        members_.clear();
        rowsBuilt_ = true;
        const size_t n = fixtures_.size();
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                if (i != j && sameRow(fixtures_[i].x, fixtures_[i].y, fixtures_[j].x, fixtures_[j].y)) {
                    members_.push_back(fixtures_[i]);
                    break;
                }
            }
        }
    }

    float spacing_;
    std::vector<Candidate> candidates_;
    std::vector<XY> fixtures_;
    std::vector<XY> members_;
    bool rowsBuilt_ = false;
};

}  // namespace mc2
