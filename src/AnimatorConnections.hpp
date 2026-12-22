#pragma once
#include <Canis/Math.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace Canis::AnimatorConnections
{
struct Path
{
    std::array<Vector2, 6> points{};
    int count = 0;
    int arrow = 0;
    float distance(Vector2 p) const
    {
        float result = 1e9f;
        for (int i = 1; i < count; ++i)
        {
            auto a = points[i - 1], d = points[i] - a;
            auto t = std::clamp(glm::dot(p - a, d) / std::max(.0001f, glm::dot(d, d)), 0.f, 1.f);
            result = std::min(result, glm::length(p - a - d * t));
        }
        return result;
    }
};

// Trace the line between the two centers, then clip it to each state.
// Lane offsets are perpendicular to travel so reverse transitions separate naturally.
inline Path route(Vector2 from, Vector2 to, Vector2 half, float lane, bool self)
{
    if (self)
    {
        float h = half.y + 28.f + std::abs(lane);
        return {{{from + Vector2(-24, -half.y), from + Vector2(-24, -h), from + Vector2(24, -h),
                  from + Vector2(24, -half.y)}},
                4,
                1};
    }
    const auto delta = to - from;
    if (glm::length(delta) < .001f)
        return {};
    const auto dir = glm::normalize(delta);
    const auto offset = Vector2(-dir.y, dir.x) * std::clamp(lane, -half.y * .75f, half.y * .75f);
    auto edge = [&](Vector2 d) {
        float length = 1e9f;
        for (int i = 0; i < 2; ++i)
            if (std::abs(d[i]) > .0001f)
                length = std::min(length, (std::copysign(half[i], d[i]) - offset[i]) / d[i]);
        return offset + d * length;
    };
    const auto start = from + edge(dir), end = to + edge(-dir);
    if (glm::dot(end - start, dir) < 1.f)
        return {};
    return {{{start, end}}, 2, 0};
}
}
