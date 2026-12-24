#include "doctest.h"
#include "../../code/order_feedback.h"
#include "../../Gates/render_options.h"
#include "../../Gates/health_bars.h"

// The single bar folds pilot wounds into the mech length (BattleMech::getTotalEffectiveness); the pips are the pilot alone:
// six, one per health point, green at 5-6, yellow at 3-4, red at 1-2.
TEST_CASE("order feedback/pilot pips: lit count and colour for 6, 5, 4, 3, 2, 1, 0 health") {
    using namespace mc2::feedback;
    struct Case { int health; int lit; std::uint32_t colour; };
    const Case cases[] = {
        {6, 6, kPipGreen}, {5, 5, kPipGreen}, {4, 4, kPipYellow}, {3, 3, kPipYellow},
        {2, 2, kPipRed}, {1, 1, kPipRed}, {0, 0, 0},
    };
    for (const auto& c : cases) {
        const float wounds = kPilotLethalWounds - static_cast<float>(c.health);
        CHECK(pilotPipsLit(wounds) == c.lit);
        CHECK(pilotPipColour(pilotPipsLit(wounds)) == c.colour);
    }
    CHECK(pilotPipsLit(kPilotLethalWounds) == 0);           // never negative
    CHECK(pilotPipsLit(kPilotLethalWounds + 3.0f) == 0);
    CHECK(pilotPipsLit(-2.0f) == kPilotPips);               // clamped: never more than six
    CHECK(pilotPipsLit(2.4f) == 4);                         // a half-lost point counts as lost
    CHECK(pilotPipsLit(2.5f) == 3);
    CHECK(pilotPipColour(-1) == 0);
    CHECK(pilotPipColour(9) == kPipGreen);
    CHECK((kPipGreen >> 8 & 0xff) > (kPipGreen >> 16 & 0xff) + 100);   // green, not lilac
}

// The walk arrow is the stock size at every Cursor size. The bar markers (run, jump) are stock size x the player's CursorSize
// scale, the scale the mouse cursor gets.
TEST_CASE("order feedback/bar markers are stock size times the cursor scale and stock at scale 1; the walk arrow never scales") {
    using mc2::feedback::waypointMarkerScale;
    for (const int cursorSize : {-1, 0, 1, 2, 3, 9})
        CHECK(waypointMarkerScale(false, cursorSize) == 1.0f);
    CHECK(waypointMarkerScale(true, 0) == 1.0f);
    CHECK(waypointMarkerScale(true, 3) == 3.0f);
    for (const int cursorSize : {0, 1, 2, 3})
        for (const float stock : {12.0f, 30.0f, 47.5f})
            CHECK(stock * waypointMarkerScale(true, cursorSize) == doctest::Approx(stock * mc2::cursorScaleFactor(cursorSize)));
    for (const float stock : {12.0f, 30.0f, 47.5f}) {
        CHECK(stock * waypointMarkerScale(true, 1) == doctest::Approx(stock * 1.5f));
        CHECK(stock * waypointMarkerScale(true, 2) == doctest::Approx(stock * 2.0f));
        CHECK(stock * waypointMarkerScale(true, 3) == doctest::Approx(stock * 3.0f));
    }
    CHECK(30.0f * waypointMarkerScale(true, 0) == 30.0f);   // scale 1 is the stock size exactly
    // The shipped default is stock, and a saved value out of range reads as 1x like the cursor does.
    const int shippedDefault = mc2::options::RenderOptions{}.cursorSize;
    CHECK(shippedDefault == 0);
    CHECK(waypointMarkerScale(true, shippedDefault) == 1.0f);
    CHECK(waypointMarkerScale(true, 9) == 1.0f);
    CHECK(waypointMarkerScale(true, -1) == 1.0f);
}

// MissionInterfaceManager::handleOrders, sliced from code/missiongui_orders.cpp; the roster, the goal search and the sound are the seams.
#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
namespace move_goals_fake {
namespace glm { struct vec3 { float x = 0, y = 0, z = 0; }; }
constexpr long MAX_MOVERS = 8;
enum { TACTICAL_ORDER_MOVETO_POINT = 1, TACTICAL_ORDER_JUMPTO_POINT = 2 };
enum FireRangeType { FIRERANGE_DEFAULT };
enum { INVALID_GUI = 7 };
struct Commander {};
bool commanderIsHome(Commander*) { return true; }
struct TacticalOrder {
    long code = TACTICAL_ORDER_MOVETO_POINT;
    glm::vec3 wayPoint[1];
    struct { FireRangeType range = FIRERANGE_DEFAULT; } attackParams;
    glm::vec3 getWayPoint(int i) const { return wayPoint[i]; }
    void setWayPoint(int i, glm::vec3 p) { wayPoint[i] = p; }
    void pack(void*, void*) {}
};
struct Mover {
    long attackRange = 0;
    std::vector<glm::vec3> sent;
    bool isSelected() { return true; }
    Commander* getCommander() { return nullptr; }
    void handleTacticalOrder(TacticalOrder& o, long = 0, bool = false) { sent.push_back(o.getWayPoint(0)); }
};
struct Team {
    std::vector<Mover*> roster;
    static inline Team* home = nullptr;
    long getRosterSize() { return static_cast<long>(roster.size()); }
    Mover* getMover(long i) { return roster[i]; }
};
struct MoverGroup {
    static inline long goalsFound = 0;   // what the cell search returns: -1 without a map, 0 without a free cell
    static long calcMoveGoals(glm::vec3 goal, long numMovers, glm::vec3* goals) {
        for (long i = 0; i < std::min(goalsFound, numMovers); i++) goals[i] = glm::vec3{goal.x + 10.0f * (i + 1), goal.y, goal.z};
        return goalsFound;
    }
    static long calcJumpGoals(glm::vec3, long, glm::vec3*, void*) { return 0; }
};
struct Multiplayer {
    bool isServer() { return true; }
    void sendPlayerOrder(TacticalOrder*, bool, long, Mover**, long, void*, bool) {}
};
Multiplayer* MPlayer = nullptr;
struct ControlGui { bool getMines() { return false; } } controlGui;
struct SoundSystem { std::vector<long> samples; void playDigitalSample(long id) { samples.push_back(id); } } sounds;
SoundSystem* soundSystem = &sounds;
struct MissionInterfaceManager {
    bool helicopters = false;
    bool waypointDown() { return false; }
    bool selectionIsHelicopters() { return helicopters; }
    int handleOrders(TacticalOrder& order);
};
#include "move_order_goals.inc"
}

TEST_CASE("order feedback/a move order never sends a unit to (0,0,0) when the cell search finds too few cells") {
    using namespace move_goals_fake;
    using Point = move_goals_fake::glm::vec3;
    Mover a, b;
    Team team;
    team.roster = {&a, &b};
    Team::home = &team;
    MissionInterfaceManager gui;
    TacticalOrder order;
    order.wayPoint[0] = Point{500.0f, 0.0f, 700.0f};

    // No free cell near the click: refused with the GUI's refusal, no unit gets an order.
    sounds.samples.clear();
    MoverGroup::goalsFound = 0;
    CHECK(gui.handleOrders(order) == 0);
    CHECK(sounds.samples == std::vector<long>{INVALID_GUI});
    CHECK(a.sent.empty());
    CHECK(b.sent.empty());

    // One cell for two units: the first gets its cell, the second the clicked point.
    MoverGroup::goalsFound = 1;
    order.wayPoint[0] = Point{500.0f, 0.0f, 700.0f};
    CHECK(gui.handleOrders(order) == 1);
    REQUIRE(a.sent.size() == 1);
    REQUIRE(b.sent.size() == 1);
    CHECK(a.sent[0].x == 510.0f);
    CHECK(b.sent[0].x == 500.0f);
    CHECK(b.sent[0].z == 700.0f);

    // Helicopters fly to any point: the order stands and every unit goes to the clicked point.
    gui.helicopters = true;
    MoverGroup::goalsFound = 0;
    order.wayPoint[0] = Point{500.0f, 0.0f, 700.0f};
    CHECK(gui.handleOrders(order) == 1);
    REQUIRE(b.sent.size() == 2);
    CHECK(a.sent[1].x == 500.0f);
    CHECK(b.sent[1].z == 700.0f);
}

// doMove plays the order sound and draws the marker only for an order that was given (the GUI path itself needs the mission).
TEST_CASE("order feedback/a refused move order plays no order sound and draws no marker") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/code/missiongui_orders.cpp", std::ios::binary);
    REQUIRE(in.good());
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const auto body = text.find("void MissionInterfaceManager::doMove(const glm::vec3& pos)");
    REQUIRE(body != std::string::npos);
    const auto refused = text.find("if ( !handleOrders(tacOrder) )", body);
    REQUIRE(refused != std::string::npos);
    CHECK(refused < text.find("soundSystem->playDigitalSample(BUTTON5);", body));
    CHECK(refused < text.find("showMoveOrderFeedback(pos);", body));
}

// MissionInterfaceManager::update, the Damaged health-bar pass, sliced from code/missiongui_update.cpp.
namespace damaged_bar_fake {
constexpr int MAX_MOVER_ARMOR_LOCATIONS = 11;
struct ArmorLocation { float curArmor = 0.0f; unsigned char maxArmor = 0; };
struct Mover {
    ArmorLocation armor[MAX_MOVER_ARMOR_LOCATIONS];
    char numArmorLocations = 0;
    bool getExists() { return true; }
    bool isDestroyed() { return false; }
    float getDamage() { return 0.0f; }   // the GameObject stub every mover inherits
};
using MoverPtr = Mover*;
bool barWanted(MoverPtr m, int healthBarMode) {
    std::vector<char> s_autoBar(1, 0);
    for (long i = 0; i < 1; i++) {
#include "damaged_bar.inc"
        return want;
    }
    return false;
}
}

TEST_CASE("order feedback/the Damaged health bar shows a mover with any armor below its maximum") {
    using namespace damaged_bar_fake;
    Mover m;
    m.numArmorLocations = 3;
    for (int i = 0; i < 3; i++) { m.armor[i].maxArmor = 40; m.armor[i].curArmor = 40.0f; }
    CHECK_FALSE(barWanted(&m, mc2::healthbars::Damaged));
    m.armor[2].curArmor = 12.0f;
    CHECK(barWanted(&m, mc2::healthbars::Damaged));
    CHECK_FALSE(barWanted(&m, mc2::healthbars::Targets));
    m.armor[2].curArmor = 40.0f;
    m.armor[5].maxArmor = 40;             // past numArmorLocations: no location of this mover
    m.armor[5].curArmor = 0.0f;
    CHECK_FALSE(barWanted(&m, mc2::healthbars::Damaged));
}

// MissionInterfaceManager::init, the held-rotate speed, sliced from code/missiongui.cpp.
namespace rotate_speed_fake {
constexpr long NO_ERR = 0;
namespace mc2::options {
struct Options { float rotateSpeedMult = 1.0f; };
inline Options opts;
inline const Options& current() { return opts; }
}
struct FitIniFile { long readIdFloat(const char*, float& value) { value = 90.0f; return NO_ERR; } };
float heldRotateDegPerSec(FitIniFile* loader) {
    float degPerSecRot = 0.0f;
    long result = NO_ERR;
#pragma push_macro("gosASSERT")
#undef gosASSERT
#define gosASSERT(x) ((void)(x))
#include "rotate_deg_per_sec.inc"
#pragma pop_macro("gosASSERT")
    (void)result;
    return degPerSecRot;
}
}

TEST_CASE("order feedback/the Rotate speed option also scales the held rotate keys") {
    auto& opts = rotate_speed_fake::mc2::options::opts;
    rotate_speed_fake::FitIniFile loader;
    opts.rotateSpeedMult = 1.0f;
    CHECK(rotate_speed_fake::heldRotateDegPerSec(&loader) == 90.0f);   // 1 = shipped
    opts.rotateSpeedMult = 2.0f;
    CHECK(rotate_speed_fake::heldRotateDegPerSec(&loader) == 180.0f);
}
