// Production radio state machine; only the device and queue endpoints are seams.
#include "doctest.h"
#include <algorithm>
#include <array>
#include <memory>
#include <vector>
#include <string>

namespace {
bool videoPcmActive = false;
namespace mc2::platform {
bool IsVideoPcmActive() { return videoPcmActive; }
}

constexpr bool TRUE = true, FALSE = false;
constexpr int RADIO_CHANNEL = 0, BUZZER1 = 1, BETTY_CHANNEL = 2, SUPPORT_CHANNEL = 3;
constexpr float ALARM_TIME = 5;
bool useSound = true, GeneralAlarm = false;
float frameLength = 1.0f / 30;
enum { gosAudio_Stop, gosAudio_PlayOnce };
int channelMode = gosAudio_Stop;
int gosAudio_GetChannelPlayMode(int) { return channelMode; }
void gosAudio_DestroyResource(void** handle) { *handle = nullptr; }
struct Pilot {
    void setMessagePlaying() {}
    void clearMessagePlaying() {}
};
struct RadioClip {
    int cue = 0;
    bool requested = false;
    bool playable() const { return cue != 0; }
};
struct RadioData {
    std::array<RadioClip, 16> data{}, noise{};
    Pilot* pilot = nullptr;
    unsigned long msgType = 0;
    unsigned char priority = 0;
};
struct SoundSystem {
    void* stream3Handle = nullptr;
    bool otherSpeech = false;
    bool isChannelPlaying(int channel) { return channel != RADIO_CHANNEL && otherSpeech; }
    void update() {}
    bool isPlayingVoiceOver();
    std::vector<std::string> pendingStreams, wavPlays;
    void startDigitalStream(const char* name) { wavPlays.emplace_back(name); stream3Handle = this; }
    void updateDigitalStreams();
};
#include "voiceover_playback.inc"
struct GameSoundSystem : SoundSystem {
    std::array<std::unique_ptr<RadioData>, 8> queue;
    std::unique_ptr<RadioData> currentMessage, queued;
    unsigned messagesInQueue = 0, currentFragment = 0;
    bool playingNoise = false, wholeMsgDone = true;
    void* radioHandle = nullptr;
    float generalAlarmTimer = 0;
    std::vector<int> plays;
    bool playClip(const RadioClip& clip) {
        plays.push_back(clip.cue);
        channelMode = gosAudio_PlayOnce;
        return true;
    }
    void playDigitalSample(int) {}
    void moveFromQueueToPlaying() {
        currentMessage = std::move(queued);
        if (messagesInQueue) --messagesInQueue;
    }
    void removeCurrentMessage() { currentMessage.reset(); wholeMsgDone = true; }
    void playNoiseClip();
    void playNextDataClip();
    void update();
    bool checkMessage(Pilot*, unsigned char, unsigned long);
};
using MechWarriorPtr = Pilot*;
using byte = unsigned char;
#include "radio_admission.inc"
#define VIEWER
#include "radio_playback.inc"
#undef VIEWER
}

// SoundSystem::setMusicVolume, sliced from mclib/soundsys.cpp; the channel slider is the seam.
namespace music_volume_fake {
bool useSound = true, useMusic = true;
float digitalMasterVolume = 1.0f;
enum { gosAudio_Volume };
float sliders[4] = {};
void gosAudio_SetChannelSlider(int channel, int, float value) { sliders[channel] = value; }
struct Fade { bool active = false; };
struct MusicSlot { Fade fade; void* handle = nullptr; long id = -1; };
struct MusicTrack { float volume = 1.0f; };
struct SoundSystem {
    unsigned char MusicVolume = 0;
    float musicVolume = 0.0f;
    MusicSlot musicSlots[2];
    MusicTrack* digitalMusic = nullptr;
    static int musicSlotChannel(int slot) { return 1 + slot; }
    void setMusicVolume(unsigned char volume);
};
#include "music_volume.inc"
}

// Mission::loadDestroyAndRestore, its first lines sliced from code/saveload.cpp; the sound system and destroy() are the seams.
namespace load_teardown_fake {
std::vector<std::string> calls;
struct SoundSystem { void stopSupportSample() { calls.emplace_back("stopSupportSample"); } } sound;
SoundSystem* soundSystem = &sound;
struct Mission {
    void destroy() { calls.emplace_back("destroy"); }
    void loadDestroyAndRestore();
};
#include "load_teardown.inc"
}
}

// SoundSystem::update, the end-of-sample check sliced from mclib/soundsys.cpp; the channel play modes and sliders are the seams.
namespace sample_fade_fake {
constexpr bool TRUE = true, FALSE = false;
constexpr int MAX_DIGITAL_SAMPLES = 16;
enum gosAudio_PlayMode { gosAudio_Stop, gosAudio_PlayOnce, gosAudio_Loop };
enum { gosAudio_Volume };
gosAudio_PlayMode modes[MAX_DIGITAL_SAMPLES] = {};
float volumes[MAX_DIGITAL_SAMPLES] = {};
gosAudio_PlayMode gosAudio_GetChannelPlayMode(long i) { return modes[i]; }
void gosAudio_SetChannelPlayMode(long i, gosAudio_PlayMode mode) { modes[i] = mode; }
void gosAudio_GetChannelSlider(long i, int, float* value) { *value = volumes[i]; }
void gosAudio_SetChannelSlider(long i, int, float value) { volumes[i] = value < 0.0f ? 0.0f : value; }
struct SoundSystem {
    bool channelInUse[MAX_DIGITAL_SAMPLES] = {};
    long channelSampleId[MAX_DIGITAL_SAMPLES] = {};
    bool fadeDown[MAX_DIGITAL_SAMPLES] = {};
    void checkSamples() {
        {
#include "sample_fade.inc"
    }
};
}

TEST_CASE("MissionAudio/repeated pilot request is refused while queued or spoken") {
    GameSoundSystem sound;
    Pilot pilot, other;
    CHECK(sound.checkMessage(&pilot, 1, 7));
    sound.queue[0] = std::make_unique<RadioData>();
    sound.queue[0]->pilot = &pilot;
    sound.queue[0]->msgType = 7;
    sound.queue[0]->priority = 1;
    CHECK_FALSE(sound.checkMessage(&pilot, 1, 7));
    CHECK(sound.checkMessage(&other, 1, 7));
    sound.currentMessage = std::move(sound.queue[0]);
    sound.wholeMsgDone = false;
    CHECK_FALSE(sound.checkMessage(&pilot, 1, 7));
    CHECK(sound.checkMessage(&other, 1, 7));
    CHECK(sound.checkMessage(&pilot, 0, 8));
    sound.wholeMsgDone = true;
    CHECK(sound.checkMessage(&pilot, 1, 7));
}

TEST_CASE("MissionAudio/briefing and tutorial speech hold pilot radio in its queue") {
    for (bool video : {false, true}) {
        channelMode = gosAudio_Stop;
        GameSoundSystem sound;
        sound.queued = std::make_unique<RadioData>();
        sound.queued->data[0].cue = 7;
        sound.messagesInQueue = 1;
        videoPcmActive = video;
        sound.stream3Handle = video ? nullptr : &sound;
        sound.update();
        CHECK(sound.plays.empty());
        CHECK(sound.messagesInQueue == 1);
        videoPcmActive = false;
        sound.stream3Handle = nullptr;
        sound.otherSpeech = true;
        sound.update();
        CHECK(sound.plays.empty());
        sound.otherSpeech = false;
        sound.update();
        CHECK(sound.plays == std::vector<int>{7});
    }
}

TEST_CASE("MissionAudio/objective WAVs wait for Renard and busy speech in FIFO order") {
    SoundSystem sound;
    sound.pendingStreams = {"tutorial.wav", "objective.wav"};
    videoPcmActive = true;
    sound.updateDigitalStreams();
    CHECK(sound.wavPlays.empty());
    videoPcmActive = false;
    sound.otherSpeech = true;
    sound.updateDigitalStreams();
    CHECK(sound.wavPlays.empty());
    sound.otherSpeech = false;
    sound.updateDigitalStreams();
    sound.updateDigitalStreams();
    CHECK(sound.wavPlays == std::vector<std::string>{"tutorial.wav"});
    sound.stream3Handle = nullptr;
    sound.updateDigitalStreams();
    CHECK(sound.wavPlays == std::vector<std::string>{"tutorial.wav", "objective.wav"});
    CHECK(sound.pendingStreams.empty());
}

TEST_CASE("MissionAudio/radio cues play once with and without opening static and a slow load") {
    for (bool openingStatic : {false, true}) {
        for (int busyFrames : {0, 90}) {
            CAPTURE(openingStatic);
            CAPTURE(busyFrames);
            channelMode = gosAudio_Stop;
            GameSoundSystem sound;
            sound.queued = std::make_unique<RadioData>();
            // A callsign followed by the message, as assembled by Radio::playMessage.
            sound.queued->data[0].cue = 1;
            sound.queued->data[1].cue = 2;
            sound.queued->noise[0] = {3, openingStatic};
            sound.messagesInQueue = 1;
            sound.update();
            // A stalled game update cannot restart the current device clip.
            for (int i = 0; i < busyFrames; ++i) sound.update();
            for (int i = 0; i < 8; ++i) {
                channelMode = gosAudio_Stop;
                sound.update();
            }
            CHECK(sound.plays == (openingStatic ? std::vector<int>{3, 1, 2} : std::vector<int>{1, 2}));
            CHECK(sound.wholeMsgDone);
            CHECK(sound.currentMessage == nullptr);
        }
    }
}

TEST_CASE("MissionAudio/an empty opening speech fragment completes without restarting") {
    channelMode = gosAudio_Stop;
    GameSoundSystem sound;
    sound.queued = std::make_unique<RadioData>();
    sound.messagesInQueue = 1;
    sound.update();
    CHECK(sound.wholeMsgDone);
    CHECK(sound.plays.empty());
    sound.update();
    CHECK(sound.currentMessage == nullptr);
    CHECK(sound.plays.empty());
}

TEST_CASE("MissionAudio/an empty queue head waits for the remaining message") {
    channelMode = gosAudio_Stop;
    GameSoundSystem sound;
    sound.messagesInQueue = 2;
    sound.update();
    CHECK(sound.currentMessage == nullptr);
    CHECK(sound.wholeMsgDone);
    CHECK(sound.messagesInQueue == 1);
    CHECK(sound.plays.empty());
    sound.queued = std::make_unique<RadioData>();
    sound.queued->data[0].cue = 7;
    sound.update();
    CHECK(sound.plays == std::vector<int>{7});
}

TEST_CASE("MissionAudio/campaign briefing and mc2_01 voices start once without overlap") {
    SoundSystem sound;
    std::array<int, 4> starts{}; // campaign intro, V1A, V1C, tut_1cii
    int next = 0, remaining = 0;
    for (int tick = 0; tick < 450; ++tick) {
        if (remaining && --remaining == 0) {
            videoPcmActive = false;
            sound.stream3Handle = nullptr;
        }
        // mc2_01 stages 12 and 14 wait for NOT isPlayingVoiceOver.
        // Keep each decoder busy beyond the script's 2 s / 1.5 s delays.
        if (!sound.isPlayingVoiceOver() && next < 4) {
            CHECK(remaining == 0);
            ++starts[next];
            if (next < 3) videoPcmActive = true;
            else sound.stream3Handle = &sound;
            remaining = 90;
            ++next;
        }
    }
    CHECK(starts == std::array<int, 4>{1, 1, 1, 1});
    CHECK_FALSE(sound.isPlayingVoiceOver());
}

TEST_CASE("MissionAudio/the music volume slider keeps the track's own volume") {
    using namespace music_volume_fake;
    MusicTrack tracks[2];
    tracks[1].volume = 0.5f;            // a quiet track (its sound.snd volume)
    SoundSystem sound;
    sound.digitalMusic = tracks;
    sound.musicSlots[0].fade.active = true;
    sound.musicSlots[0].handle = &sound;
    sound.musicSlots[0].id = 1;
    sound.setMusicVolume(128);          // 0.5
    CHECK(sliders[SoundSystem::musicSlotChannel(0)] == doctest::Approx(0.25f));
}

TEST_CASE("MissionAudio/loading a save stops the support voice before the mission is torn down") {
    load_teardown_fake::calls.clear();
    load_teardown_fake::Mission mission;
    mission.loadDestroyAndRestore();
    CHECK(load_teardown_fake::calls == std::vector<std::string>{"stopSupportSample", "destroy"});
}

TEST_CASE("MissionAudio/a looping sample told to fade (rain) fades out and stops") {
    namespace f = sample_fade_fake;   // qualified: the radio fakes above have their own gosAudio_Stop and TRUE
    f::SoundSystem sound;
    const int rain = 4, shot = 5;
    f::modes[rain] = f::gosAudio_Loop;
    f::volumes[rain] = 1.0f;
    sound.fadeDown[rain] = true;
    sound.channelInUse[rain] = true;
    f::modes[shot] = f::gosAudio_Loop;   // a loop nobody told to fade keeps playing as before
    f::volumes[shot] = 1.0f;
    sound.channelInUse[shot] = true;
    sound.checkSamples();
    CHECK(f::volumes[rain] == doctest::Approx(0.9f));
    CHECK(f::modes[rain] == f::gosAudio_Loop);
    for (int tick = 0; tick < 20 && f::modes[rain] != f::gosAudio_Stop; tick++)
        sound.checkSamples();
    CHECK(f::modes[rain] == f::gosAudio_Stop);
    CHECK(f::volumes[rain] == 0.0f);
    CHECK_FALSE(sound.fadeDown[rain]);
    CHECK(f::modes[shot] == f::gosAudio_Loop);
    CHECK(f::volumes[shot] == 1.0f);
}
