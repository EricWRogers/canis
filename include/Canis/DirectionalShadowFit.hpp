#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>

namespace Canis
{
    struct DirectionalShadowFit
    {
        glm::mat4 matrix;
        glm::vec2 scale;
    };

    // A square map of the given half extent around one point, with texels that stay in place when it moves.
    inline DirectionalShadowFit PlaceDirectionalShadow(
        const glm::vec3 &_focus, const glm::vec3 &_lightDirection,
        float _extent, float _snapDistance, float _minimumDepth, int resolution)
    {
        const glm::vec3 worldUp = glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 lightUp = (std::abs(glm::dot(_lightDirection, worldUp)) > 0.95f)
            ? glm::vec3(0.0f, 0.0f, 1.0f)
            : worldUp;
        const float shadowDistance = std::max(_minimumDepth, _extent * 2.0f);
        // Keep world-space shadow texels stationary during sub-texel motion.
        const glm::mat4 lightOrientation = glm::lookAt(glm::vec3(0.0f), _lightDirection, lightUp);
        glm::vec3 centerInLight = glm::vec3(lightOrientation * glm::vec4(_focus, 1.0f));
        const float worldUnitsPerTexel = (_extent * 2.0f) / resolution;
        // Integral texel blocks keep world-space texels aligned while allowing a
        // static shadow bake to survive camera movement within a snapped region.
        const float stableStep=std::max(1.f,std::floor(_snapDistance/worldUnitsPerTexel))*worldUnitsPerTexel;
        for(int axis=0;axis<3;++axis)
            centerInLight[axis]=std::round(centerInLight[axis]/stableStep)*stableStep;
        const glm::vec3 shadowCenter = glm::vec3(glm::inverse(lightOrientation) * glm::vec4(centerInLight, 1.0f));
        const glm::vec3 lightPosition = shadowCenter - (_lightDirection * shadowDistance);

        const glm::mat4 lightView = glm::lookAt(lightPosition, shadowCenter, lightUp);
        const glm::mat4 lightProjection = glm::ortho(
            -_extent,
            _extent,
            -_extent,
            _extent,
            0.1f,
            shadowDistance * 2.0f);
        return {lightProjection * lightView, {worldUnitsPerTexel, shadowDistance * 2.f - .1f}};
    }

    // What the camera shows of the people close to it. They get a shadow map of their own, fine enough for a chin.
    struct ShadowCloseUp
    {
        glm::vec3 center{0};
        float radius = 0, weight = 0; // weight 0: nobody is close

        // Adds one person, given as a box in the world, or starts with them.
        void Add(const glm::vec3 &_low, const glm::vec3 &_high, const glm::vec3 &_eye, const glm::vec3 &_forward,
                 const glm::vec2 &_slope)
        {
            const glm::vec3 half = (_high - _low) * .5f, middle = (_high + _low) * .5f;
            const float depth = glm::dot(middle - _eye, _forward);
            if (depth < .1f || depth > Far) return;
            // The point of the person nearest to the middle of the picture, and the part around it that fits the picture.
            const glm::vec3 at = glm::clamp(_eye + _forward * depth, _low, _high);
            const float side = std::min(depth * _slope.x, std::max(half.x, half.z)), up = std::min(depth * _slope.y, half.y);
            const glm::vec3 from = glm::max(_low, at - glm::vec3(side, up, side)), to = glm::min(_high, at + glm::vec3(side, up, side));
            const glm::vec3 point = (from + to) * .5f;
            const float wide = std::max(Smallest, glm::length(glm::vec2(side, up)) + .06f);
            const float here = 1.f - glm::smoothstep(Near, Far, depth);
            if (weight == 0) { center = point; radius = wide; weight = here; return; }
            const float apart = glm::length(point - center);
            if (apart + wide <= radius) return;
            const float both = apart + radius <= wide ? wide : (apart + radius + wide) * .5f;
            if (both > Largest) return;
            if (apart > 1e-4f && both > wide) center += (point - center) * ((both - radius) / apart);
            else center = point;
            radius = both;
            weight = std::max(weight, here);
        }
        static constexpr float Near = 4, Far = 5.5f, Smallest = .6f, Largest = 1.9f;
        // Sizes come in steps, so the texels do not swim while a camera moves in.
        float Extent() const { return std::pow(1.25f, std::ceil(std::log(radius) / std::log(1.25f))); }
    };

    // Shared by the GL renderer and the WebGPU scene exporter. Input and output
    // matrices use GL clip space. Only the backend translates depth to [0, 1].
    inline DirectionalShadowFit FitDirectionalShadow(
        const glm::mat4 &_inverseProjection, const glm::mat4 &_inverseView,
        const glm::vec3 &_cameraPosition, const glm::vec3 &_lightDirection,
        float _reach, float _minimumExtent, float _snapDistance, float _minimumDepth, int resolution,
        const glm::mat4 *stereoViews = nullptr, const glm::mat4 *stereoProjections = nullptr)
    {
        float shadowExtent = _minimumExtent;
        glm::vec3 focus = _cameraPosition;
        // Fit a bounded slice of the visible frustum, rather than centering the
        // map on the camera itself. Orbit cameras can be well outside the scene
        // they are looking at. A sphere keeps coverage stable as the view turns.
        const bool stereo = stereoViews && stereoProjections;
        const int eyeCount = stereo ? 2 : 1;
        std::array<glm::vec3, 16> corners{};
        glm::vec3 center(0);
        bool valid = true;
        // Include both asymmetric frusta in a common coordinate system.
        for (int eye = 0; eye < eyeCount; ++eye)
        {
            const auto invP = stereo ? glm::inverse(stereoProjections[eye]) : _inverseProjection;
            const auto invV = stereo ? glm::inverse(stereoViews[eye]) : _inverseView;
            for (int i = 0; i < 4; ++i)
            {
                const float x = (i & 1) ? 1.f : -1.f, y = (i & 2) ? 1.f : -1.f;
                const glm::vec4 nearPoint = invP * glm::vec4(x, y, -1, 1);
                // An interior clip plane also supports infinite-far projections.
                const glm::vec4 middlePoint = invP * glm::vec4(x, y, 0, 1);
                if (std::abs(nearPoint.w) < 1e-6f || std::abs(middlePoint.w) < 1e-6f) { valid = false; break; }
                const glm::vec3 near = glm::vec3(nearPoint) / nearPoint.w;
                const glm::vec3 middle = glm::vec3(middlePoint) / middlePoint.w;
                const float depth = near.z - middle.z;
                if (std::abs(depth) < 1e-6f) { valid = false; break; }
                const int k = eye * 8 + i;
                const auto farPoint = near + (middle - near) * std::max(0.f, (_reach + near.z) / depth);
                corners[k] = stereo ? glm::vec3(invV * glm::vec4(near, 1)) : near;
                corners[k + 4] = stereo ? glm::vec3(invV * glm::vec4(farPoint, 1)) : farPoint;
                center += corners[k] + corners[k + 4];
            }
        }
        if (valid)
        {
            center /= float(8 * eyeCount);
            float radius = 0;
            for (int i = 0; i < 8 * eyeCount; ++i) radius = std::max(radius, glm::length(corners[i] - center));
            if (std::isfinite(radius) && radius > 0)
            {
                focus = stereo ? center : focus + glm::vec3(_inverseView * glm::vec4(center, 0));
                // Leave room for snapping and the filter footprint.
                shadowExtent = std::max(_minimumExtent, std::ceil(radius + _snapDistance));
            }
        }
        return PlaceDirectionalShadow(focus, _lightDirection, shadowExtent, _snapDistance, _minimumDepth, resolution);
    }
}
