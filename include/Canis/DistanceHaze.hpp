#pragma once
#include <Canis/Math.hpp>
#include <algorithm>
#include <cmath>

namespace Canis {
// The haze of the distance fog pass (postprocess_distance_fog), for things that write no depth. That
// pass would haze them by what lies behind them, so they are drawn after it and hazed by their own distance.
struct DistanceHaze {
    float clear = 0, density = 0, height = 0, falloff = 0, most = 0; // metres, per metre, metres, per metre, share
    Vector3 color{0};
    explicit operator bool() const { return density > 0 && most > 0; }
    // How much of a point the haze hides.
    float at(const Vector3 &eye, const Vector3 &point) const {
        const float distance = glm::length(point - eye);
        if (!*this || distance <= clear) return 0;
        const float start = glm::mix(eye.y, point.y, std::min(1.f, clear / std::max(distance, .001f)));
        float thick = 0;
        for (int i = 0; i < 4; ++i)
            thick += std::exp(-std::max(0.f, glm::mix(start, point.y, (float(i) + .5f) / 4) - height) * falloff);
        return std::min(most, 1 - std::exp(-density * (distance - clear) * thick / 4));
    }
    Vector3 over(const Vector3 &tint, const Vector3 &eye, const Vector3 &point) const { return glm::mix(tint, color, at(eye, point)); }
};
}
