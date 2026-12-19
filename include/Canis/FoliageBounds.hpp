#pragma once

#include <Canis/Math.hpp>

namespace Canis
{
    // Test the full distance interval of a transformed patch. A sphere around
    // a wide, flat patch can reach far beyond its nearest blade.
    struct FoliageBounds
    {
        Vector3 center, extent;

        FoliageBounds(const Matrix4& _matrix, Vector3 _low, Vector3 _high) {
            center = _matrix * Vector4((_low + _high) * .5f, 1);
            const auto axes = glm::mat3(_matrix);
            const auto half = (_high - _low) * .5f;
            extent = glm::abs(axes[0]) * half.x + glm::abs(axes[1]) * half.y + glm::abs(axes[2]) * half.z;
        }

        bool InRange(Vector3 _eye, Vector2 _range) const {
            const auto delta = glm::abs(center - _eye);
            const auto nearest = glm::max(delta - extent, Vector3(0));
            const auto farthest = delta + extent;
            return glm::dot(nearest, nearest) < _range.y * _range.y &&
                   glm::dot(farthest, farthest) > _range.x * _range.x;
        }
    };
}
