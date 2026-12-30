// mclib/access_audio.h -- ACCESS-09 audio accessibility: mono downmix and the UI sounds volume.
//
// WHAT: downmixToMono() for the SDL_mixer post-mix callback (GameOS/gameos/gameos_sound.cpp gosAudio_SetMonoDownmix), and isUiSound() /
// uiSoundGain() for SoundSystem::playDigitalSample (mclib/soundsys.cpp). WHY: players deaf in one ear lose every sound panned to that side
// (mono); players who find interface clicks loud or distracting want them quieter than the battle (UI sounds volume). Defaults: mono off =
// no callback installed; UI volume 1.0 = the multiply is skipped, so the default mix is bit-identical. Presentation only: the simulation
// never reads either. Header-only, no engine dependencies beyond the sound id list.
#pragma once
#include "sounds.h"

namespace mc2::access {

// Interleaved float PCM: every frame's channels replaced by their mean. `samples` counts floats (SDL_mixer's convention), not frames; a
// trailing partial frame is left alone. Mono or empty input is a no-op.
inline void downmixToMono(float* pcm, int samples, int channels) {
    if (!pcm || channels < 2 || samples < channels) return;
    const float inv = 1.0f / static_cast<float>(channels);
    for (int i = 0; i + channels <= samples; i += channels) {
        float sum = 0.0f;
        for (int c = 0; c < channels; ++c) sum += pcm[i + c];
        const float mean = sum * inv;
        for (int c = 0; c < channels; ++c) pcm[i + c] = mean;
    }
}

// The interface sounds (mclib/sounds.h "GUI SFX", *_GUI, window, group select, logistics LOG_*), not the battle: weapons, impacts,
// footsteps, ambience, alarms (the perimeter buzzer, BUZZER1) and the unit power-up/down cues stay on the effects volume.
inline bool isUiSound(unsigned long id) {
    switch (id) {
    case BUTTON5: case BUTTON7: case BUTTON6:
    case INVALID_GUI: case ZOOM_GUI: case FORCE_GUI: case SENSOR_GUI: case MAPPLACE_GUI: case MAPBUTTONS_GUI: case CLICKOFF_GUI:
    case CLICKON_GUI: case FOLDER_GUI: case OUTSIDESELECT_GUI: case PAGEGUI: case SELECT_GUI: case STARTMISSION_GUI: case TAB_GUI:
    case WINDOW_OPEN: case WINDOW_CLOSE: case START_GROUPSELECT: case END_GROUPSELECT:
    case ZOOMIN_GUI: case ZOOMOUT_GUI: case WRONG_GUI: case FRP_BUTTON_GUI:
    case LOG_WRONGBUTTON: case LOG_VIDEOBUTTONS: case LOG_STARTMISSION: case LOG_NEXTBACKBUTTONS: case LOG_MISSIONSELECT:
    case LOG_MAINMENUBUTTON: case LOG_HIGHLIGHTBUTTONS: case LOG_EXITGAME: case LOG_CLICKONBUTTON: case LOG_UNREADY: case LOG_DIGITALHIGHLIGHT:
    case LOG_PILOTMEDAL: case LOG_KILLMARKER: case LOG_PROMOTED: case LOG_TEAM_CHAT: case LOG_CHAT:
        return true;
    default:
        return false;
    }
}

// The extra gain for one sample: the UI sounds volume for interface sounds, 1 for everything else. Clamped to 0..1.
inline float uiSoundGain(unsigned long id, float uiVolume) {
    if (!isUiSound(id)) return 1.0f;
    return uiVolume < 0.0f ? 0.0f : uiVolume > 1.0f ? 1.0f : uiVolume;
}

}  // namespace mc2::access
