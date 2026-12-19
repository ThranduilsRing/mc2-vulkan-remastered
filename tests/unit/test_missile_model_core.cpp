// Missile salvo presentation core: launcher-name mapping, ASE component cut, deterministic render-only rocket poses.
#include "doctest.h"
#include "missile_model_core.h"

namespace mm = mc2::missile_model;

TEST_CASE("missile model: launcher names map to a stock model family and the real rack size") {
    CHECK(mm::kindForComponentName("LRM5 Rack") == mm::Kind::Lrm);
    CHECK(mm::kindForComponentName("LRM20 Rack") == mm::Kind::Lrm);
    CHECK(mm::kindForComponentName("Clan LRM5 Rack") == mm::Kind::ClanLrm);
    CHECK(mm::kindForComponentName("MRM Rack") == mm::Kind::Lrm);
    CHECK(mm::kindForComponentName("Swarm LRM Rack") == mm::Kind::SwarmLrm);
    CHECK(mm::kindForComponentName("SRM Pack") == mm::Kind::Srm);
    CHECK(mm::kindForComponentName("Clan SRM6") == mm::Kind::Srm);
    CHECK(mm::kindForComponentName("clan streak srm2 pack") == mm::Kind::ClanStreak);
    CHECK(mm::kindForComponentName("Clan Streak SRM6 Pack") == mm::Kind::ClanStreak);
    CHECK(mm::kindForComponentName("Heavy Thunderbolt") == mm::Kind::Thunderbolt);
    CHECK(mm::kindForComponentName("Large Laser") == mm::Kind::None);
    // Every stock MissileWeapon (compbas.csv) and the mod racks map to a model of their class; none falls back to the classic bolt.
    CHECK(mm::kindForComponentName("Swarm LRM5 Rack") == mm::Kind::SwarmLrm);
    CHECK(mm::kindForComponentName("SRM2 Pack") == mm::Kind::Srm);
    CHECK(mm::kindForComponentName("Streak SRM2 Pack") == mm::Kind::Streak);
    CHECK(mm::kindForComponentName("Clan Streak SRM2 Pack") == mm::Kind::ClanStreak);
    CHECK(mm::kindForComponentName("Thunderbolt Missile") == mm::Kind::Thunderbolt);
    CHECK(mm::kindForComponentName("Arrow IV") == mm::Kind::Arrow);
    CHECK(mm::kindForComponentName("LR Missile/15") == mm::Kind::Lrm);
    CHECK(mm::kindForComponentName("C LR Missile/20") == mm::Kind::ClanLrm);
    CHECK(mm::kindForComponentName("C SR Missile/6") == mm::Kind::Srm);
    CHECK(mm::kindForComponentName("C ST-SR Missile/6") == mm::Kind::ClanStreak);
    CHECK(mm::kindForMissileWeapon("Some Mod Missile") == mm::Kind::Srm);
    CHECK(mm::kindForMissileWeapon("Anti-Missile System") == mm::Kind::None);
    CHECK(mm::rocketCountForName("Thunderbolt Missile") == 1);
    CHECK(mm::rocketCountForName("Arrow IV") == 1);
    CHECK(mm::rocketCountForName("C SR Missile/6") == 6);
    CHECK(mm::rocketCountForName("Streak SRM2 Pack") == 2);
    CHECK(mm::rocketCountForName("Clan LRM5 Rack") == 5);
    CHECK(mm::rocketCountForName("LRM5 Rack") == 5);
    CHECK(mm::rocketCountForName("LRM10 Rack") == 10);
    CHECK(mm::rocketCountForName("LRM20 Rack") == 20);
    CHECK(mm::rocketCountForName("SRM2 Pack") == 2);
    CHECK(mm::rocketCountForName("Clan Streak SRM6 Pack") == 6);
    CHECK(mm::rocketCountForName("LRM Rack") == 5);
    CHECK(mm::rocketCountForName("SRM Pack") == 2);
    CHECK(mm::rocketCountForName("MRM Rack") == 10);
    CHECK(mm::rocketCountForName("Thunderbolt Missile") == 1);
    CHECK(mm::rocketCountForName("Swarm LRM Rack") == 5);
}

TEST_CASE("missile model: a salvo draws the rack size with MC2_MISSILE_SALVO_PER_BOLT on, rack^2 (capped) with it off") {
    // splitSalvo launches rocketCountForName bolts per pull (components/bolts per salvo equal the rack size); every bolt
    // draws rocketsPerBolt rockets, clamped to kMaxRockets by the packet (weaponbolt_render, toy_fx).
    struct Row { const char* name; int rack; int legacySalvo; };
    const Row rows[] = {{"LRM5 Rack", 5, 25}, {"SRM4 Pack", 4, 16}, {"SRM2 Pack", 2, 4}, {"LRM20 Rack", 20, 400},
                        {"Clan Streak SRM6 Pack", 6, 36}, {"Thunderbolt Missile", 1, 1}};
    for (const auto& r : rows) {
        CHECK(mm::rocketsPerBolt(r.name, true) == 1);
        CHECK(mm::rocketsPerBolt(r.name, true) * mm::rocketCountForName(r.name) == r.rack);           // gate on: the rack
        CHECK(mm::rocketsPerBolt(r.name, false) == mm::rocketCountForName(r.name));                   // gate off: unchanged
        CHECK(mm::rocketsPerBolt(r.name, false) * mm::rocketCountForName(r.name) == r.legacySalvo);   // the old rack^2
        CHECK(std::min(mm::rocketsPerBolt(r.name, false), mm::kMaxRockets) >= 1);
    }
}

TEST_CASE("missile model: renderer salvo total (siblings x per-bolt count, capped at kMaxRockets) off vs on") {
    // weaponbolt_render: in.count = min(min(siblings, cap) * perBolt, cap); siblings == rack size (splitSalvo).
    const auto total = [](const char* name, bool perBolt) {
        const int rack = mm::rocketCountForName(name);
        return std::min(std::min(rack, mm::kMaxRockets) * mm::rocketsPerBolt(name, perBolt), mm::kMaxRockets);
    };
    CHECK(total("LRM5 Rack", false) == 24);  CHECK(total("LRM5 Rack", true) == 5);
    CHECK(total("SRM4 Pack", false) == 16);  CHECK(total("SRM4 Pack", true) == 4);
    CHECK(total("LRM20 Rack", false) == 24); CHECK(total("LRM20 Rack", true) == 20);
    CHECK(total("SRM2 Pack", true) == 2);    CHECK(total("Thunderbolt Missile", true) == 1);
}

TEST_CASE("missile model: ASE cut keeps the wanted welded components, centred, scaled") {
    // Two detached pieces (4 faces vs 1 face): component 0 is the larger one.
    std::string ase =
        "*MESH_VERTEX 0 0 0 0\n*MESH_VERTEX 1 10 0 0\n*MESH_VERTEX 2 0 4 0\n*MESH_VERTEX 3 0 0 4\n"
        "*MESH_VERTEX 4 50 0 0\n*MESH_VERTEX 5 51 0 0\n*MESH_VERTEX 6 50 1 0\n";
    const int faces[5][3] = {{0, 1, 2}, {0, 1, 3}, {0, 2, 3}, {1, 2, 3}, {4, 5, 6}};
    for (int i = 0; i < 5; ++i)
        ase += "*MESH_FACE " + std::to_string(i) + ": A: " + std::to_string(faces[i][0]) + " B: " + std::to_string(faces[i][1]) +
               " C: " + std::to_string(faces[i][2]) + "\n";
    for (int i = 0; i < 7; ++i) ase += "*MESH_TVERT " + std::to_string(i) + " 0.25 0.75 0\n";
    for (int i = 0; i < 5; ++i) ase += "*MESH_TFACE " + std::to_string(i) + " 0 1 2\n";
    for (int i = 0; i < 15; ++i) ase += "*MESH_VERTEXNORMAL 0 0 0 1\n";
    const auto big = mm::buildMesh(ase, {0, -1, -1, -1}, 2.0f);
    CHECK(big.tris.size() == 12);
    CHECK(big.length == doctest::Approx(20.0f));
    CHECK(big.tris[0].uv.y == doctest::Approx(0.25f));      // ASE v is bottom-up
    const auto all = mm::buildMesh(ase, {-1, -1, -1, -1}, 1.0f);
    CHECK(all.tris.size() == 15);
    CHECK(mm::buildMesh("garbage", {-1, -1, -1, -1}, 1.0f).tris.empty());
}

TEST_CASE("missile model: salvo poses are a pure function of the bolt, ripple out of the launcher, land with the bolt") {
    mm::SalvoInput in; in.seed = 1234; in.launch = {0, 0, 10}; in.target = in.aim = {600, 0, 10}; in.count = 5;
    in.flight = 4.0f; in.current = {300, 0, 10};
    mm::Rocket a[mm::kMaxRockets], b[mm::kMaxRockets];
    const int na = mm::salvoRockets(in, a, mm::kMaxRockets), nb = mm::salvoRockets(in, b, mm::kMaxRockets);
    CHECK(na == 5); CHECK(na == nb);
    for (int i = 0; i < na; ++i) { CHECK(a[i].pos == b[i].pos); CHECK(a[i].dir == b[i].dir); }
    in.current = {3, 0, 10};                                   // just launched: only the first rocket has left the tube
    CHECK(mm::salvoRockets(in, a, mm::kMaxRockets) == 1);
    in.current = in.target;                                    // arrival: every rocket sits on the target
    const int nz = mm::salvoRockets(in, a, mm::kMaxRockets);
    CHECK(nz == 5);
    for (int i = 0; i < nz; ++i) CHECK(glm::length(a[i].pos - in.target) < 0.5f);
    CHECK(std::abs(glm::length(a[0].dir) - 1.0f) < 1e-4f);
}

TEST_CASE("missile model: ripple fire spaces the launches and the last rocket lands with the bolt") {
    mm::SalvoInput in; in.seed = 7; in.launch = {0, 0, 10}; in.target = in.aim = {600, 0, 10}; in.count = 20; in.flight = 4.0f;
    const float step = mm::rippleStep(in, 20);
    CHECK(std::abs(step * in.flight - mm::kRippleSeconds) < 1e-5f);                 // one rocket every 30 ms ...
    CHECK(std::abs(step * 19.0f * in.flight - 0.57f) < 1e-4f);                      // ... an LRM20 empties in about 0.6 s, before the first impact
    int launched[40] = {};
    mm::Rocket r[mm::kMaxRockets];
    for (int k = 0; k <= 400; ++k) {
        in.current = {600.0f * k / 400.0f, 0, 10};
        const int n = mm::salvoRockets(in, r, mm::kMaxRockets);
        CHECK(n <= 20);
        ++launched[n];
        for (int i = 0; i < n; ++i) {
            const float q = (mm::salvoProgress(in) - step * r[i].index) / (1.0f - step * r[i].index);
            CHECK(std::abs(r[i].launched - q) < 1e-6f);                              // each rocket lands at bolt fraction 1
            CHECK(std::abs(r[i].flight - in.flight * (1.0f - step * r[i].index)) < 1e-5f);
        }
    }
    CHECK(launched[0] == 1);   // the launch instant: the bolt is still in the launcher CHECK(launched[1] > 0); CHECK(launched[20] > 0);
    in.flight = 0.5f;                                                                // a close shot: the ripple compresses
    CHECK(mm::rippleStep(in, 20) * 19.0f <= 0.4f + 1e-6f);
    in.flight = 0.0f;
    CHECK(mm::rippleStep(in, 20) == 0.0f);
    in.current = {3, 0, 10};
    CHECK(mm::salvoRockets(in, r, mm::kMaxRockets) == 20);                           // no flight time: the salvo leaves together
}

TEST_CASE("missile model: the bolts of one salvo ripple as one") {
    mm::SalvoInput in; in.seed = 7; in.launch = {0, 0, 10}; in.target = in.aim = {600, 0, 10}; in.flight = 4.0f; in.count = 5;
    mm::Rocket r[mm::kMaxRockets];
    in.current = {6, 0, 10};                                        // 1 % into the flight: rockets 0 and 1 have left (30 ms apart)
    in.firstRocket = 0; CHECK(mm::salvoRockets(in, r, mm::kMaxRockets) == 2);
    in.firstRocket = 1; CHECK(mm::salvoRockets(in, r, mm::kMaxRockets) == 1); CHECK(r[0].index == 1);
    in.firstRocket = 2; CHECK(mm::salvoRockets(in, r, mm::kMaxRockets) == 0);   // the last bolt's rocket is still in its tube
    in.current = in.target; in.firstRocket = 4;
    CHECK(mm::salvoRockets(in, r, mm::kMaxRockets) == 1); CHECK(glm::length(r[0].pos - in.target) < 0.5f);
    in.firstRocket = 9; CHECK(mm::salvoRockets(in, r, mm::kMaxRockets) == 1);   // a stale index cannot run past the salvo
}

TEST_CASE("missile model: one bolt draws exactly its own rocket, and after its impact the rocket finishes its path (OWNER-FB-1218)") {
    mm::SalvoInput in; in.seed = 11; in.launch = {0, 0, 10}; in.target = in.aim = {600, 0, 10}; in.flight = 4.0f; in.count = 20;
    mm::Rocket r[mm::kMaxRockets];
    in.current = {540, 0, 10};                                      // the bolt is 90 % along: every rocket of the 20 has left
    in.ownCount = 1;
    for (int own = 0; own < 20; ++own) {
        in.firstRocket = own;
        CHECK(mm::salvoRockets(in, r, mm::kMaxRockets) == 1);
        CHECK(r[0].index == own);
        CHECK(r[0].launched < 1.0f);                                // still in the air: it keeps flying after a sibling's hit
    }
    in.firstRocket = 19;
    mm::SalvoInput atHit = in; atHit.current = {570, 0, 10};        // the bolt hit at 95 %: the last rocket is short of its end
    CHECK(mm::salvoRockets(atHit, r, mm::kMaxRockets) == 1);
    CHECK(r[0].launched < 1.0f);
    atHit.extraProgress = 0.1f;                                     // after the remainder of the flight it lands exactly
    CHECK(mm::salvoRockets(atHit, r, mm::kMaxRockets) == 1);
    CHECK(r[0].launched == doctest::Approx(1.0f));
    CHECK(glm::length(r[0].pos - in.target) < 0.5f);
}

TEST_CASE("missile model: the smoke trail is stateless: each puff is born where the rocket passed, stays there, widens and fades") {
    mm::SalvoInput in; in.seed = 3; in.launch = {0, 0, 10}; in.target = in.aim = {600, 0, 10}; in.count = 5; in.flight = 4.0f; in.current = {300, 0, 10};
    mm::Rocket r[mm::kMaxRockets]; mm::Puff p[mm::kMaxPuffs], q[mm::kMaxPuffs];
    mm::salvoRockets(in, r, mm::kMaxRockets);
    const auto bornBy = [](float t) { int c = 0; while (mm::kPuffAge[c] <= t) ++c; return c; };
    const int a = mm::trailPuffs(in, r[0], 1.0f, 1.4f, 1, p, mm::kMaxPuffs), b = mm::trailPuffs(in, r[0], 1.2f, 1.4f, 1, q, mm::kMaxPuffs);
    CHECK(a == bornBy(1.0f)); CHECK(b == bornBy(1.2f)); CHECK(a > 20);   // newest first, one per entry of the table
    for (int k = 0; k < a; ++k) {
        CHECK(q[k + (b - a)].pos == p[k].pos);                    // left where the rocket passed it
        CHECK(q[k + (b - a)].radius >= p[k].radius); CHECK(q[k + (b - a)].alpha < p[k].alpha);
    }
    CHECK(p[0].warm > 0.5f); CHECK(p[a - 1].warm == 0.0f);  // warm at the exhaust, grey-white further back
    CHECK(mm::trailPuffs(in, r[0], r[0].flight + mm::kSmokeSeconds + 0.05f, 1.4f, 1, p, mm::kMaxPuffs) == 0);   // gone: the salvo landed kSmokeSeconds ago
    CHECK(mm::trailPuffs(in, r[0], 2.6f, 1.4f, 1, p, 8) == 8);                                       // never more than asked
    for (const float age : {0.0f, 1.2f, 2.6f, r[0].flight + 0.5f})   // the draw's budget pass counts without building (PERF-03)
        for (const int stride : {1, 3}) CHECK(mm::trailPuffs(in, r[0], age, 1.4f, stride, nullptr, mm::kMaxPuffs) == mm::trailPuffs(in, r[0], age, 1.4f, stride, p, mm::kMaxPuffs));
    CHECK(mm::trailPuffs(in, r[0], 1.2f, 1.4f, 3, p, mm::kMaxPuffs) == (bornBy(1.2f) + 2) / 3);   // a tight budget keeps every third puff
    CHECK(mm::muzzlePuffs(in, r[0], mm::kMuzzleSeconds, 1.4f, p, 3) == 0);
    CHECK(mm::muzzlePuffs(in, r[0], 0.0f, 1.4f, p, 3) == 3);
    CHECK(mm::muzzlePuffs(in, r[0], 0.15f, 1.4f, p, 3) == 3); CHECK(p[0].radius > 0.9f * 1.4f);                // the launch bloom grows as it fades
}

TEST_CASE("missile model: class styles scale the trail, and a long flight still leaves one") {
    const auto& lrm = mm::styleFor(mm::Kind::Lrm);
    CHECK(lrm.smokeSeconds == mm::kSmokeSeconds);   // the accepted look is untouched
    CHECK(lrm.trailWidth == 1.0f);
    CHECK(mm::styleFor(mm::Kind::Srm).smokeSeconds < lrm.smokeSeconds);
    CHECK(mm::styleFor(mm::Kind::Streak).smokeSeconds == mm::styleFor(mm::Kind::Srm).smokeSeconds);
    CHECK(mm::styleFor(mm::Kind::Thunderbolt).trailWidth > mm::styleFor(mm::Kind::Srm).trailWidth);
    CHECK(mm::styleFor(mm::Kind::Arrow).smokeSeconds > mm::styleFor(mm::Kind::Thunderbolt).smokeSeconds);
    CHECK(mm::styleFor(mm::Kind::Arrow).trailWidth > mm::styleFor(mm::Kind::Thunderbolt).trailWidth);
    // Past the 2.1 s of the birth table the puffs keep being born.
    CHECK(mm::puffAgeAt(mm::kMaxPuffs + 10) > mm::puffAgeAt(mm::kMaxPuffs - 1));
    mm::SalvoInput in; in.seed = 7; in.launch = glm::vec3(0.0f); in.target = in.aim = glm::vec3(3000.0f, 0.0f, 0.0f); in.current = glm::vec3(3000.0f, 0.0f, 0.0f);
    in.count = 1; in.flight = 6.0f;
    mm::Rocket r; r.pos = in.target; r.flight = 6.0f; r.age = 5.5f; r.index = 0;
    mm::Puff puffs[mm::kMaxPuffs];
    CHECK(mm::trailPuffs(in, r, 5.5f, 1.4f, 1, puffs, mm::kMaxPuffs) > 20);
}

TEST_CASE("missile model: rockets leave the launcher, the path ignores where the bolt strays, and it arrives on the live hit point") {
    mm::SalvoInput in; in.seed = 9; in.launch = {10, 20, 30}; in.aim = {610, 20, 30}; in.target = {610, 20, 30}; in.count = 5; in.flight = 4.0f;
    in.apex = 40.0f; in.boost = 0.12f; in.fan = 1.0f;
    in.current = {10, 20, 30};
    CHECK(mm::rocketAt(in, 2, 0.0f) == in.launch);                         // spawns on the launcher, not above or ahead of it
    in.current = {310, 20, 30};
    const glm::vec3 a = mm::rocketAt(in, 2, 0.5f);
    in.current = {310, 80, 90};                                            // the sim bolt's own arc / lead must not move the path
    CHECK(mm::rocketAt(in, 2, 0.5f) == a);
    in.target = {640, 50, 30};                                             // the target walked off: the last of the flight follows it
    CHECK(glm::length(mm::rocketAt(in, 2, 1.0f) - in.target) < 0.01f);
    CHECK(glm::length(mm::rocketAt(in, 2, 0.2f) - mm::rocketAt(in, 2, 0.0f)) < 0.35f * 600.0f);
}

TEST_CASE("missile model: boost leaves the rail slowly and still arrives on time; the lofted arc peaks above the flat one") {
    CHECK(mm::boostWarp(0.0f, 0.12f) == 0.0f);
    CHECK(std::abs(mm::boostWarp(1.0f, 0.12f) - 1.0f) < 1e-5f);
    CHECK(mm::boostWarp(0.05f, 0.12f) < 0.05f);                            // behind a constant-speed rocket early on
    float prev = 0.0f;
    for (int k = 1; k <= 100; ++k) { const float w = mm::boostWarp(k / 100.0f, 0.12f); CHECK(w > prev); prev = w; }
    mm::SalvoInput in; in.seed = 1; in.launch = {0, 0, 0}; in.aim = {400, 0, 0}; in.target = in.aim; in.count = 1; in.flight = 3.0f;
    in.fan = 0.0f; in.boost = 0.0f;
    const mm::FlightStyle flat = mm::flightFor(static_cast<int>(mm::Kind::Lrm), 0), lofted = mm::flightFor(static_cast<int>(mm::Kind::Lrm), 1);
    CHECK(lofted.apexFrac > flat.apexFrac);
    CHECK(mm::flightFor(static_cast<int>(mm::Kind::Srm), 1).apexFrac < flat.apexFrac);   // SRMs stay direct whatever the arc option
    in.apex = 68.0f; CHECK(std::abs(mm::rocketAt(in, 0, 0.5f).z - 68.0f) < 0.01f);
}
