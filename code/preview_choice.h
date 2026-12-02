#pragma once

#include <algorithm>

inline float briefingPreviewFitScale(float width, float height, float panelWidth, float panelHeight)
{
    constexpr float fill = 0.94f;
    return std::min({1.0f, fill * panelWidth / std::max(width, 1.0f),
                          fill * panelHeight / std::max(height, 1.0f)});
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
