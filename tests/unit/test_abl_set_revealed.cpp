// tests/unit/test_abl_set_revealed.cpp
//
// The real execSetRevealed I/O branch, sliced from code/ablmc2_state.cpp and compiled against stubs: an MC1
// (script-held) mission's opening setRevealed must not launch the sensor probe; later calls and MC2/multiplayer do.

#include "doctest.h"

#include <glm/glm.hpp>

namespace set_revealed_slice {
struct GameObject;
using GameObjectPtr = GameObject*;

struct MultiPlayer {};
struct Commander {
    static Commander* home;
};
Commander* Commander::home = nullptr;

struct Team {
    static Team* home;
    static long numTeams;
};
Team* Team::home = nullptr;
long Team::numTeams = 2;

namespace objective_script_bridge {
bool scriptHeld = false;
bool missionIsScriptHeld() { return scriptHeld; }
}  // namespace objective_script_bridge

struct TeamSensor {
    int scans = 0;
    void scanBattlefield() { ++scans; }
};
struct SensorManagerStub {
    TeamSensor sensors[4];
    TeamSensor* getTeamSensor(long i) { return &sensors[i]; }
};
struct Terrain {
    float elevation = 42.0f;
    float getTerrainElevation(const glm::vec3&) { return elevation; }
};

float scenarioTime = 0.0f;
MultiPlayer* MPlayer = nullptr;
SensorManagerStub* SensorManager = nullptr;
Terrain* land = nullptr;
inline constexpr long ARTILLERY_SENSOR = 2;

long argEnabled = 0;
float argRadius = 0.0f;
float pointCoords[3] = {0.0f, 0.0f, 0.0f};
float* argPoint = pointCoords;
int popped = 0;
long ABLi_popInteger() { ++popped; return argEnabled; }
float ABLi_popReal() { ++popped; return argRadius; }
float* ABLi_popRealPtr() { ++popped; return argPoint; }

int probeCount = 0;
long probeStrikeId = -1;
glm::vec3 probeLocation{0.0f};
bool probePlayer = false;
bool probeClan = true;
float probeTimeToImpact = -1.0f;
void IfaceCallStrike(long strikeID, glm::vec3* strikeLoc, GameObjectPtr, bool playerStrike, bool clanStrike,
                     float timeToImpact)
{
    ++probeCount;
    probeStrikeId = strikeID;
    probePlayer = playerStrike;
    probeClan = clanStrike;
    probeTimeToImpact = timeToImpact;
    if (strikeLoc) {
        probeLocation = *strikeLoc;
    }
}

#include "set_revealed.inc"

struct World {
    Commander commander;
    Team team;
    SensorManagerStub manager;
    Terrain terrain;

    World()
    {
        scenarioTime = 0.0f;
        objective_script_bridge::scriptHeld = true;
        MPlayer = nullptr;
        Commander::home = &commander;
        Team::home = &team;
        Team::numTeams = 2;
        land = &terrain;
        SensorManager = &manager;
        argEnabled = 1;
        argRadius = 300.0f;
        pointCoords[0] = 100.0f;
        pointCoords[1] = 200.0f;
        argPoint = pointCoords;
        resetProbe();
    }
    ~World()
    {
        Commander::home = nullptr;
        Team::home = nullptr;
        Team::numTeams = 0;
        MPlayer = nullptr;
        land = nullptr;
        SensorManager = nullptr;
        objective_script_bridge::scriptHeld = false;
    }
    void resetProbe()
    {
        probeCount = 0;
        probeStrikeId = -1;
        probeLocation = glm::vec3(0.0f);
        probePlayer = false;
        probeClan = true;
        probeTimeToImpact = -1.0f;
    }
    long scans() const
    {
        long total = 0;
        for (long i = 0; i < Team::numTeams; ++i) {
            total += manager.sensors[i].scans;
        }
        return total;
    }
    void call()
    {
        resetProbe();
        popped = 0;
        execSetRevealed();
    }
};
}  // namespace set_revealed_slice

TEST_CASE("setRevealed/script-held mission start does not probe or scan")
{
    using namespace set_revealed_slice;
    World w;
    scenarioTime = 0.0f;
    w.call();
    CHECK(popped == 3);
    CHECK(probeCount == 0);
    CHECK(w.scans() == 0);

    scenarioTime = 9.99f;
    w.call();
    CHECK(popped == 3);
    CHECK(probeCount == 0);
    CHECK(w.scans() == 0);
}

TEST_CASE("setRevealed/script-held mission at ten seconds and later keeps the sensor probe")
{
    using namespace set_revealed_slice;
    World w;
    scenarioTime = 10.0f;
    w.call();
    CHECK(probeCount == 1);
    CHECK(w.scans() == 0);
    CHECK(probeStrikeId == ARTILLERY_SENSOR);
    CHECK(probePlayer);
    CHECK_FALSE(probeClan);
    CHECK(probeTimeToImpact == 0.0f);
    CHECK(probeLocation.x == 100.0f);
    CHECK(probeLocation.y == 200.0f);
    CHECK(probeLocation.z == 42.0f);

    scenarioTime = 123.5f;
    w.call();
    CHECK(probeCount == 1);
    CHECK(w.scans() == 0);
}

TEST_CASE("setRevealed/MC2 mission and multiplayer still scan at mission start")
{
    using namespace set_revealed_slice;
    World w;
    objective_script_bridge::scriptHeld = false;
    scenarioTime = 0.0f;
    w.call();
    CHECK(probeCount == 0);
    CHECK(w.scans() == 2);
    w.call();
    CHECK(probeCount == 0);
    CHECK(w.scans() == 4);

    objective_script_bridge::scriptHeld = true;
    MultiPlayer mp;
    MPlayer = &mp;
    w.call();
    CHECK(probeCount == 0);
    CHECK(w.scans() == 6);
}

TEST_CASE("setRevealed/script-held invalid parameters keep the team scan")
{
    using namespace set_revealed_slice;
    for (int variant = 0; variant < 6; ++variant) {
        World w;
        if (variant == 0) argEnabled = 0;
        if (variant == 1) argRadius = 0.0f;
        if (variant == 2) argPoint = nullptr;
        if (variant == 3) Commander::home = nullptr;
        if (variant == 4) Team::home = nullptr;
        if (variant == 5) land = nullptr;
        w.call();
        CHECK(probeCount == 0);
        CHECK(w.scans() == 2);
    }
}
