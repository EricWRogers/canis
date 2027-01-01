#pragma once
#include <algorithm>
#include <cmath>
#include <utility>

namespace Canis
{
// Runtime policy, independent of authored scenes and project settings.
struct GraphicsSettings
{
    float renderScale = 1;
    int maxRenderHeight = 0;
    int shadowMapSize = 2048; // Zero disables realtime directional shadows.
    bool postEffects = true;
#if defined(__EMSCRIPTEN__)
    int shadowCascades = 1;
#else
    int shadowCascades = 3; // 1: one map, 2: and one for what is near, 3: and one for people right before the camera
#endif
#if defined(__EMSCRIPTEN__)
    int antiAliasing = 1;
#else
    int antiAliasing = 4; // Samples per pixel at the edges of solid things: 1 (off), 2 or 4. Views in the editor and in VR use 1.
#endif
    float shadowDistance = 0; // Zero fits the existing automatic distance.
    float shadowSoftness = 0; // Angular radius in radians. Zero uses ordinary PCF.
};
GraphicsSettings& GetGraphicsSettings();
inline std::pair<int, int> GraphicsRenderSize(int width, int height, const GraphicsSettings& settings)
{
    width = std::max(width, 1); height = std::max(height, 1);
    float scale = std::isfinite(settings.renderScale) ? std::clamp(settings.renderScale, .5f, 1.f) : 1.f;
    if (settings.maxRenderHeight > 0)
        scale = std::min(scale, float(settings.maxRenderHeight) / height);
    return {std::max(1, int(std::lround(width * scale))), std::max(1, int(std::lround(height * scale)))};
}
}
