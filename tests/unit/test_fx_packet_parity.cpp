// MECHS-FX-04.1: toy-vs-game packet equality. The game's WeaponBolt::update/extract and the toy's loop (tools/toy_scene/toy_fx.cpp) build their
// FxPacket from the same leaf (code/fx_packet_derive.h); these cases pin that leaf to the formulas the game had inline before it was shared.
#include "doctest.h"
#include "../../code/fx_packet_derive.h"
#include <cmath>
#include <cstring>
#include <set>
#include <utility>
#include <vector>

namespace fp = mc2::fx_packet;

namespace {
bool same(const glm::vec3& a, const glm::vec3& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// The pre-refactor inline math of WeaponBolt::updatePresentation (beam), copied verbatim.
void legacyBeam(glm::vec3* v, glm::vec3* side, const glm::vec3& position, const glm::vec3& hs, const glm::vec3& dir, float w) {
    v[0] = position; v[1] = position; side[0] = position; side[1] = position;
    v[0].x -= dir.y * w; v[0].y += dir.x * w;
    v[1].x += dir.y * w; v[1].y -= dir.x * w;
    side[0].z += w; side[1].z -= w;
    v[2] = hs; v[3] = hs; side[2] = hs; side[3] = hs;
    v[2].x -= dir.y * w; v[2].y += dir.x * w;
    v[3].x += dir.y * w; v[3].y -= dir.x * w;
    side[2].z += w; side[3].z -= w;
}
// The pre-refactor flight step of WeaponBolt::update, copied verbatim (moveThisFrame = !firstFrame).
glm::vec3 legacyFlight(glm::vec3 laserVelocity, float velMag, float frameLength, bool isArcing, bool moveThisFrame) {
    float tmpZ = laserVelocity.z;
    if (isArcing) { laserVelocity.z = 0.0f; tmpZ *= frameLength; }
    if (glm::length(laserVelocity) != 0.0) laserVelocity = glm::normalize(laserVelocity);
    if (moveThisFrame) { laserVelocity *= velMag; if (isArcing) laserVelocity.z = tmpZ; }
    return laserVelocity;
}
}  // namespace

TEST_CASE("fx packet parity: beam and projectile vertices equal the game's pre-share inline math") {
    const glm::vec3 start(2511.65527f, -1935.66357f, 430.390137f), end(2496.00024f, -1565.58362f, 398.15686f);
    const glm::vec3 dir = glm::normalize(end - start);
    glm::vec3 e[4], s[4], le[4], ls[4];
    fp::buildBeamVertices(e, s, start, end, dir, 2.9f);
    legacyBeam(le, ls, start, end, dir, 2.9f);
    for (int i = 0; i < 4; ++i) { CHECK(same(e[i], le[i])); CHECK(same(s[i], ls[i])); }

    glm::vec3 p[4];
    const glm::vec3 head(10, 20, 3), pdir = glm::normalize(glm::vec3(0.3f, -0.9f, 0.1f));
    fp::buildProjectileVertices(p, head, pdir, 1.5f, 4.0f, 12.0f);
    glm::vec3 l[4];
    l[0] = head - pdir * 4.0f; l[1] = l[0]; l[3] = l[0];
    l[1].x += pdir.y * 1.5f; l[1].y -= pdir.x * 1.5f;
    l[0].x -= pdir.y * 1.5f; l[0].y += pdir.x * 1.5f;
    l[2] = head - pdir * 12.0f;
    for (int i : {0, 1, 2, 3}) CHECK(same(p[i], l[i]));
    // The bulge and tail trail the head: a head at zero flying along +X with length 40 has its tail at X=-40.
    fp::buildProjectileVertices(p, glm::vec3(0.0f), glm::vec3(1.0f, 0.0f, 0.0f), 1.0f, 4.0f, 40.0f);
    CHECK(p[2].x == -40.0f);
}

TEST_CASE("fx packet parity: flight timing equals the game's inline step, first frame and arcing included") {
    const glm::vec3 v(31.0f, -8.0f, 5.5f);
    for (bool arcing : {false, true})
        for (bool first : {false, true}) {
            const glm::vec3 a = fp::flightStep(v, 12.25f, 1.0f / 60.0f, arcing, first);
            const glm::vec3 b = legacyFlight(v, 12.25f, 1.0f / 60.0f, arcing, !first);
            CHECK(same(a, b));
        }
    // A fixed-step integration of a straight flight lands on the target after distance / speed seconds (the launch -> impact timing the packet carries).
    glm::vec3 head(0, 0, 0);
    const glm::vec3 target(120, 0, 0);
    const float speed = 60.0f, dt = 1.0f / 60.0f;
    int frames = 0;
    for (; frames < 600 && glm::length(target - head) > speed * dt; ++frames)
        head += fp::flightStep(target - head, speed * dt, dt, false, frames == 0);
    CHECK(static_cast<double>(frames) == doctest::Approx(120.0 / speed / dt).epsilon(0.02));
}

TEST_CASE("fx packet parity: beam seed and UV phase do not depend on where the shot is drawn") {
    // The game seeds from the beam's edge vertex in mission coordinates; the toy draws in its patch and adds the patch origin back.
    const glm::vec3 missionEdge(2508.66992f, -1935.78699f, 430.390137f);
    const glm::vec3 origin(1900.0f, -3300.0f, 12.0f);
    const glm::vec3 toyEdge = missionEdge - origin;
    for (float startUV : {0.0f, 0.2333f, 0.75f, 1.3f}) {
        const unsigned game = fp::beamPayload("data/fx_laser01.tga", startUV, 100.0f, 15.0f, missionEdge);
        const unsigned toy = fp::beamPayload("data/fx_laser01.tga", startUV, 100.0f, 15.0f, toyEdge + origin);
        CHECK(game != 0u);
        CHECK(game == toy);
        CHECK(((game >> 3) & 255u) == static_cast<unsigned>((startUV - std::floor(startUV)) * 256.0f));   // the scroll phase byte is the UV phase
    }
    // A mod sprite keeps the classic textured ribbon on both sides.
    CHECK(fp::beamPayload("data/modbeam.tga", 0.5f, 100.0f, 15.0f, missionEdge) == 0u);
}

TEST_CASE("fx packet parity: missile flight seconds from launch point and aim, clamped to the ripple range") {
    const glm::vec3 launch(-70.65698f, -144.78088f, 31.6285f), aim(-63.99976f, 0.96643f, 1.435f);
    const float velocity = 150.0f;
    const float want = std::clamp(glm::length(aim - launch) / std::max(2.0f * velocity, 1.0f), 0.3f, 20.0f);
    CHECK(fp::missileFlightSeconds(launch, aim, velocity) == want);
    CHECK(fp::missileFlightSeconds(launch, launch, velocity) == 0.3f);
    CHECK(fp::missileFlightSeconds(launch, aim, 0.0f) == 20.0f);
}

namespace {
// An LRM5 launch is five simulation bolts, each packet carrying the rack size.
std::vector<fp::SalvoMember> rack(uint32_t shooter, uint32_t firstWatch, int bolts, const glm::vec3& aim) {
    std::vector<fp::SalvoMember> out;
    for (int i = 0; i < bolts; ++i) out.push_back({3, aim, shooter, firstWatch + unsigned(i), bolts});
    return out;
}
}  // namespace

TEST_CASE("fx packet parity: an LRM5 rack of five bolts draws five rockets, not 5x5") {
    const auto bolts = rack(7, 100, 5, {1, 2, 3});
    for (size_t i = 0; i < bolts.size(); ++i) {
        const auto slot = fp::salvoSlot(bolts[i], bolts.data(), bolts.size(), 24);
        CHECK(slot.count == 5);
        CHECK(slot.firstRocket == int(i));
    }
}

TEST_CASE("fx packet parity: two launchers aiming at one point stay separate salvos") {
    auto all = rack(7, 100, 5, {1, 2, 3});
    const auto other = rack(9, 200, 10, {1, 2, 3});
    all.insert(all.end(), other.begin(), other.end());
    CHECK(fp::salvoSlot(all[0], all.data(), all.size(), 24).count == 5);
    const auto slot = fp::salvoSlot(all[14], all.data(), all.size(), 24);
    CHECK(slot.count == 10);
    CHECK(slot.firstRocket == 9);
}

TEST_CASE("fx packet parity: a hit missile bolt keeps drawing its fading trail") {
    CHECK(fp::drawsSalvoModels(true, false, 0.0f));
    CHECK(fp::drawsSalvoModels(true, true, 0.4f));
    CHECK_FALSE(fp::drawsSalvoModels(false, true, 0.4f));
}

namespace {
// Also compiles against the base header: absence of the stamp exercises the old grouping.
template<class T> void stampRack(T& bolt, uint32_t id, int place, int size) {
    if constexpr (requires { bolt.salvoId; bolt.salvoPlace; bolt.salvoSize; }) {
        bolt.salvoId = id; bolt.salvoPlace = place; bolt.salvoSize = size;
    }
}
}
TEST_CASE("fx packet parity: partial LRM20 with zero watch ids stays one rack") {
    auto bolts = rack(7, 0, 20, {1, 2, 3});
    for (int i = 0; i < 20; ++i) {
        bolts[i].watchId = 0;
        if (i >= 12) bolts[i].aim.x += float(i);
        stampRack(bolts[i], 42, i, 20);
    }
    for (int i = 0; i < 20; ++i) {
        const auto slot = fp::salvoSlot(bolts[i], bolts.data(), bolts.size(), 24);
        CHECK(slot.count == 20);
        CHECK(slot.firstRocket == i);
    }
    // Retiring the head must not renumber survivors or change the pattern size.
    bolts.erase(bolts.begin());
    CHECK(fp::salvoSlot(bolts[0], bolts.data(), bolts.size(), 24).firstRocket == 1);
    CHECK(fp::salvoSlot(bolts[0], bolts.data(), bolts.size(), 24).count == 20);
}
TEST_CASE("fx packet parity: exhausted pool stamps only the thirteen launched rockets") {
    auto bolts = rack(7, 0, 13, {1, 2, 3});
    for (int i = 0; i < 13; ++i) {
        bolts[i].watchId = 0;
        stampRack(bolts[i], 43, i, 13);
        const auto slot = fp::salvoSlot(bolts[i], bolts.data(), bolts.size(), 24);
        CHECK(slot.count == 13);
        CHECK(slot.firstRocket == i);
    }
}

TEST_CASE("fx packet parity: a stamped rack over the pattern size gives every bolt its own rocket") {
    // 40 bolts: no two share (chunk, rocket), and each chunk's pattern is as large as its rockets need.
    std::set<std::pair<int, int>> seen;
    for (int place = 0; place < 40; ++place) {
        const auto slot = fp::stampedRocket(place, 40, 24);
        CHECK(slot.firstRocket < slot.count);
        CHECK(slot.count == (place < 24 ? 24 : 16));
        seen.insert({slot.chunk, slot.firstRocket});
    }
    CHECK(seen.size() == 40);
    CHECK(fp::stampedRocket(7, 20, 24).chunk == 0);   // a rack that fits is unchanged
    CHECK(fp::stampedRocket(7, 20, 24).count == 20);
}
TEST_CASE("fx packet parity: one bolt builds each stamped salvo, also after the head retires") {
    // two racks interleaved (ids 42 and 43), one unstamped bolt (0) between them
    std::vector<uint32_t> ids = {42, 43, 0, 42, 43, 42};
    const auto idOf = [&](size_t i) { return ids[i]; };
    int leaders42 = 0, leaders43 = 0;
    for (size_t i = 0; i < ids.size(); ++i)
        if (fp::stampedLeader(ids.size(), i, idOf)) (ids[i] == 42 ? leaders42 : leaders43)++;
    CHECK(leaders42 == 1); CHECK(leaders43 == 1);
    CHECK_FALSE(fp::stampedLeader(ids.size(), 2, idOf));   // no stamp: never a stamped leader
    ids.erase(ids.begin());   // the head of rack 42 hits first: the next bolt of 42 takes over, rack 43 is unchanged
    int again42 = 0;
    for (size_t i = 0; i < ids.size(); ++i) if (ids[i] == 42 && fp::stampedLeader(ids.size(), i, idOf)) ++again42;
    CHECK(again42 == 1);
    CHECK(fp::stampedLeader(ids.size(), 2, idOf));
}

TEST_CASE("shots at the shooter: no tail reaches back past the drawn gun") {
    const glm::vec3 gun(100.0f, 50.0f, 30.0f), dir(1.0f, 0.0f, 0.0f);
    for (const auto& [flown, drawn] : {std::pair{-5.0f, 0.0f}, {0.0f, 0.0f}, {30.0f, 30.0f}, {300.0f, 44.0f}})   // overtaken, just fired, growing, full
        CHECK(fp::tailFromGun(44.0f, gun + dir * flown, gun + dir * (flown - 20.0f), gun) == doctest::Approx(drawn));
}

#include "../../GameOS/gameos/ppc_arcs.h"
TEST_CASE("final PPC vertices stay ahead of the muzzle, and the bolt never vanishes") {
    const glm::vec3 gun(100.0f, 50.0f, 30.0f), rgb(1.0f);
    static mc2::ppc_arcs::Mesh core, arcs;
    for (const glm::vec3 dir : {glm::vec3(1, 0, 0), glm::normalize(glm::vec3(-2, 1, 0.5f))})
        for (const float len : {20.0f, 60.0f})
            for (const float flown : {-5.0f, 0.0f, 0.25f, 1.0f, 5.0f, 20.0f, 60.0f, 300.0f}) {   // the head's way ahead of the gun
                const glm::vec3 head = gun + dir * flown, tail = head - dir * len;
                mc2::ppc_arcs::buildBolt(core, arcs, &head.x, &tail.x, &gun.x, &rgb.x);
                float back = 1e9f, front = -1e9f;
                for (const auto* mesh : {&core, &arcs}) {
                    REQUIRE(mesh->numVerts > 0);   // never vanishes
                    for (unsigned i = 0; i < mesh->numVerts; ++i) {
                        const float along = glm::dot(glm::vec3(mesh->position[i][0], mesh->position[i][1], mesh->position[i][2]) - gun, dir);
                        back = std::min(back, along); front = std::max(front, along);
                    }
                }
                CHECK(back >= -1e-3f);
                CHECK(front == doctest::Approx(std::max(flown, 0.15f * len) + 0.15f * len));
                constexpr unsigned kTail = mc2::ppc_arcs::kCoreSections - 1;
                for (unsigned s = 0; s < kTail; ++s) CHECK(core.uv[2 * s][0] < core.uv[2 * s + 2][0]);   // the sections never fold over
                if (flown >= 2.2f * len) CHECK(core.uv[2 * kTail][0] == doctest::Approx(2.15f * len));   // in flight: as before
            }
    mc2::ppc_arcs::buildBolt(core, arcs, &gun.x, &gun.x, &gun.x, &rgb.x);
    CHECK(core.numVerts + arcs.numVerts == 0);   // no axis
}
