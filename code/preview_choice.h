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

// One log line for a mech that cannot be shown: the mech and the file that is missing.
inline std::string missingModelMessage(std::string_view mech, std::string_view iniPath, bool iniExists)
{
    std::string text = "preview of '";
    text += mech;
    text += iniExists ? "' has no model: base shape of " : "' has no model: missing ";
    text += iniPath;
    return text;
}

// A preview has nothing to draw when its type did not load or its type has no usable shape; mech and vehicle say so alike.
inline bool previewModelMissing(const void* type, const void* shape)
{
    return !type || !shape;
}
