// Player settings shared by the game, library readers and tools.
#pragma once
namespace mc2::options {
struct Preferences {
    long DigitalMasterVolume = 255;
    long MusicVolume = 64;
    long RadioVolume = 64;
    long sfxVolume = 64;
    long BettyVolume = 64;
    bool useShadows = true;
    bool useWaterInterestTexture = true;
    bool useHighObjectDetail = true;
    long GameDifficulty = 1;
    bool useUnlimitedAmmo = true;
    long renderer = 0;
    long resolutionX = 800;
    long resolutionY = 600;
    bool fullScreen = false;
    long gammaLevel = 0;
    bool useLeftRightMouseProfile = true;
    bool waypointToggle = false;   // ACCESS-04: a tap of the waypoint key latches waypoint mode until the next tap (options.cfg WaypointToggle)
    long baseColor = static_cast<long>(0xffff7e00u);
    long highlightColor = static_cast<long>(0xffff7e00u);
    long faction = 0;
    bool pilotVideos = true;
    bool UseUpscaledVideos = true;
    bool useLocalShadows = true;
    bool useNonWeaponEffects = false;
    bool asyncMouse = false;
    long fogPos = 50;
    char bitDepth = 32;
    bool saveTranscripts = false;
    bool tutorials = true;
    bool careerPreview = false;   // shows the main-menu 'Career (Preview)' window; off until the owner decides (options.cfg CareerPreview)
    bool slowSpeeds = false;            // ACCESS-15: game-speed button/keys also step down to 0.25x (options.cfg SlowSpeeds)
    bool autoPauseUnderAttack = false;  // ACCESS-15: pause (orders still allowed) when a pilot reports under attack; single-player
    bool autoPauseObjective = false;    // ACCESS-05: pause (orders still allowed) when an objective is completed or failed; single-player
    float scrollSpeedMult = 2.0f;
    float zoomSpeedMult = 2.0f;
    char insigniaFile[256]{};
    char unitName[10][256]{};
    char playerName[10][256]{};
    char ipAddresses[10][24]{};
};
// The applied settings. CPrefs also owns a draft for the options screen's Apply/Cancel behavior.
inline Preferences& runtimePreferences() {
    static Preferences values = [] {
        Preferences p;
        p.DigitalMasterVolume = p.MusicVolume = p.sfxVolume = p.RadioVolume = p.BettyVolume = 0;
        p.GameDifficulty = 0; p.resolutionX = p.resolutionY = 0;
        p.useLocalShadows = false; p.useNonWeaponEffects = true; p.asyncMouse = true;
        return p;
    }();
    return values;
}
} // namespace mc2::options
