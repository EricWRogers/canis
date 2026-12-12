#pragma once

#include <Canis/Math.hpp>
#include <algorithm>
#include <cmath>

namespace Canis
{
    inline constexpr float EditorCamera2DMinScale = 0.01f;
    inline constexpr float EditorCamera2DMaxScale = 100.0f;

    // Anchor is relative to the image center, in render pixels with +Y up.
    inline bool ZoomEditorCamera2D(Vector2& pan, float& scale, float steps, Vector2 anchor)
    {
        if (!std::isfinite(steps) || steps == 0.0f) return false;
        const float next = Clamp(scale * Pow(1.2f, steps), EditorCamera2DMinScale, EditorCamera2DMaxScale);
        if (next == scale) return false;
        const Vector2 worldAtAnchor = (pan + anchor) / scale;
        pan = worldAtAnchor * next - anchor;
        scale = next;
        return true;
    }

    // Use distance to the surface rather than the pivot of a large model.
    inline float EditorCameraBoundsDistance(const Vector3 &_position, const Vector3 &_min, const Vector3 &_max)
    {
        return glm::length(_position - glm::clamp(_position, _min, _max));
    }

    inline float EditorCameraSelectionSpeedScale(float _distance)
    {
        if (!std::isfinite(_distance))
            return 1.0f;

        // Normal flight speed beyond eight metres, with fine control nearby.
        // Keep a nonzero minimum so the camera can leave or cross the selection.
        return std::clamp(_distance / 8.0f, 0.025f, 1.0f);
    }
}
