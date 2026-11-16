#include "doctest.h"
#include <memory>
#include <string>
namespace {
constexpr int MAX_RADIOS = 4, NO_ERR = 0;
constexpr bool TRUE = true;
bool useSound = true;
int openError = 0, infoError = 0, liveRadios = 0;
const char* CDsoundPath = "";
struct FullPathFileName {
    void init(const char*, const char*, const char*) {}
    operator const char*() const { return ""; }
};
struct PacketFile { int open(const char*) { return openError; } };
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
    for (int failure = 0; failure < 5; ++failure) {
        useSound = failure != 0; soundSystem = failure == 1 ? nullptr : &sound;
        openError = failure == 2 ? -2 : 0; infoError = failure == 3 ? -3 : 0;
        Radio::currentRadio = failure == 4 ? MAX_RADIOS : 0;
        { MechWarrior pilot; pilot.init(); CHECK(pilot.radio == nullptr); }
        CHECK(liveRadios == 0); sound.purge();
    }
    useSound = true; soundSystem = &sound; openError = infoError = 0;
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
