#include "doctest.h"
#include <cerrno>
#include <memory>
#include <string>
#include <climits>
#include <array>
namespace {
constexpr int MAX_RADIOS = 4, NO_ERR = 0;
constexpr bool TRUE = true;
bool useSound = true;
int openError = 0, infoError = 0, liveRadios = 0, opens = 0, failOpen = 1;
const char* CDsoundPath = "";
struct FullPathFileName {
    void init(const char*, const char*, const char*) {}
    operator const char*() const { return ""; }
};
struct PacketFile { int open(const char*) { return ++opens == failOpen ? openError : 0; } };
PacketFile* supportRadioArchive(const char*) { return nullptr; }
struct Radio {
    inline static Radio* radioList[MAX_RADIOS]{};
    inline static PacketFile* messagesFile[MAX_RADIOS]{}, *noiseFile = nullptr;
    inline static long currentRadio = 0;
    inline static bool messageInfoLoaded = false;
    long radioID = -1;
    Radio() { ++liveRadios; }
    void destroy() { --liveRadios; }
#include "radio_destructor.inc"
    long init(char*, unsigned long, char*);
    long loadMessageInfo() { return infoError; }
};
struct Sound {
    std::unique_ptr<PacketFile> radioMessageFiles[MAX_RADIOS], radioNoiseFile;
    void purge() {
#include "radio_purge.inc"
        radioNoiseFile.reset(); Radio::noiseFile = nullptr;
        Radio::currentRadio = 0; Radio::messageInfoLoaded = false;
    }
} sound, *soundSystem = &sound;
#include "radio_init.inc"
struct MechWarrior {
    Radio* radio = nullptr;
    ~MechWarrior();
    void destroy();
    void clearTacOrderQueue() {}
    void init() { char audioStr[]{"pilot"}, videoStr[]{""}; long result;
        {
#include "radio_warrior_init.inc"
    }
};
#include "radio_warrior.inc"
}
TEST_CASE("RadioOwnership/init failures never transfer ownership") {
    for (int failure = 0; failure < 6; ++failure) {
        opens = 0; failOpen = failure == 5 ? 2 : 1;
        useSound = failure != 0; soundSystem = failure == 1 ? nullptr : &sound;
        openError = failure == 2 || failure == 5 ? -2 : 0; infoError = failure == 3 ? -3 : 0;
        Radio::currentRadio = failure == 4 ? MAX_RADIOS : 0;
        { MechWarrior pilot; pilot.init(); CHECK(pilot.radio == nullptr); }
        CHECK(liveRadios == 0); sound.purge();
    }
    useSound = true; soundSystem = &sound; openError = infoError = 0;
}
TEST_CASE("RadioOwnership/full registry rejects overflow without losing owners") {
    MechWarrior pilots[MAX_RADIOS + 1];
    for (int i = 0; i < MAX_RADIOS; ++i) {
        pilots[i].init(); REQUIRE(pilots[i].radio);
    }
    pilots[MAX_RADIOS].init(); CHECK(pilots[MAX_RADIOS].radio == nullptr);
    CHECK(liveRadios == MAX_RADIOS);
    for (auto& pilot : pilots) pilot.destroy();
    sound.purge(); CHECK(liveRadios == 0);
}
TEST_CASE("RadioOwnership/sound purge owns registered radios after either warrior teardown") {
    for (bool explicitDestroy : {false, true}) {
        auto* pilot = new MechWarrior; pilot->init(); REQUIRE(pilot->radio);
        CHECK(liveRadios == 1);
        if (explicitDestroy) pilot->destroy();
        delete pilot;
        CHECK(liveRadios == 1); sound.purge(); CHECK(liveRadios == 0);
        sound.purge(); CHECK(liveRadios == 0);
    }
}
TEST_CASE("RadioOwnership/destructor unregisters before sound purge") {
    MechWarrior pilot; pilot.init(); REQUIRE(pilot.radio);
    delete pilot.radio; pilot.radio = nullptr;
    CHECK(Radio::radioList[0] == nullptr); sound.purge(); CHECK(liveRadios == 0);
}
TEST_CASE("RadioOwnership/full registry rejects another pilot") {
    for (int i = 0; i < MAX_RADIOS; ++i) { MechWarrior pilot; pilot.init(); REQUIRE(pilot.radio); }
    CHECK(liveRadios == MAX_RADIOS);
    { MechWarrior extra; extra.init(); CHECK(extra.radio == nullptr); }
    sound.purge(); CHECK(liveRadios == 0);
}
namespace targeting {
constexpr int MAX_MOVERS = 8;
struct Mover;
using GameObjectPtr = Mover*;
using MoverPtr = Mover*;
struct Pilot {
    Mover* target = nullptr;
    Mover* getCurrentTarget() { return target; }
};
struct Mover {
    long threat;
    Pilot pilot;
    long getThreatRating() { return threat; }
    Pilot* getPilot() { return &pilot; }
};
#include "best_target.inc"
}
TEST_CASE("BestTarget/zero threat ranks after armed defenders") {
    using namespace targeting;
    Mover attacker{20}, ally{10}, heavy{20}, light{10}, harmless{0};
    MoverPtr attackers[]{&ally};
    // Every position of the zero-threat defender, including the default last one.
    for (auto defenders : {std::array<MoverPtr, 3>{&harmless, &heavy, &light},
                           std::array<MoverPtr, 3>{&heavy, &harmless, &light},
                           std::array<MoverPtr, 3>{&heavy, &light, &harmless}}) {
        ally.pilot.target = &light;
        CHECK(calcBestTarget(&attacker, 1, attackers, 3, defenders.data()) == &heavy);
        ally.pilot.target = &heavy;
        ally.threat = 20;
        CHECK(calcBestTarget(&attacker, 1, attackers, 3, defenders.data()) == &light);
        ally.threat = 10;
    }
    MoverPtr defenders[]{&harmless};
    CHECK(calcBestTarget(&attacker, 0, attackers, 1, defenders) == &harmless);
    CHECK(calcBestTarget(&attacker, 0, attackers, 0, defenders) == nullptr);
}
