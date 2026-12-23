#pragma once

#include <algorithm>
#include <string>
#include <string_view>

inline float briefingPreviewFitScale(float width, float height, float panelWidth, float panelHeight)
{
    constexpr float fill = 0.94f;
    return 1.0f / std::max({1.0f, width / (fill * panelWidth), height / (fill * panelHeight)});
}

// Failed encyclopedia stubs must release their registry user before plain lookup.
template<class Load, class Release>
auto choosePreviewType(bool encExists, bool& selectedEnc, Load load, Release release)
{
    selectedEnc = encExists;
    auto* type = load(selectedEnc);
    if (selectedEnc && (!type || type->baseShapeLoadFailed)) {
        if (type) release(type);
        selectedEnc = false;
        type = load(false);
    }
    if (type && type->baseShapeLoadFailed) {
        release(type);
        type = nullptr;
    }
    return type;
}

// A fit that draws nothing (no shape loaded) ends after this many consecutive idle frames instead of holding an empty box for ever.
constexpr int kFitIdleFrames = 90;
// Only a frame in which the camera was rendered and still drew nothing is idle: a screen that updates without rendering (sliding in) is not.
inline int fitItersAfterIdle(int fitIters, bool haveDrawn, bool renderTried, int& idleFrames)
{
    if (!renderTried && fitIters > 0 && !haveDrawn)
        return fitIters;
    if (fitIters <= 0 || haveDrawn) {
        idleFrames = 0;
        return fitIters;
    }
    return ++idleFrames >= kFitIdleFrames ? 0 : fitIters;
}

// One log line for a mech that cannot be shown: the mech and the file that is missing.
inline std::string missingModelMessage(std::string_view mech, std::string_view iniPath, bool iniExists)
{
    std::string text = "mech '";
    text += mech;
    text += iniExists ? "' has no model: base shape of " : "' has no model: missing ";
    text += iniPath;
    return text;
}
