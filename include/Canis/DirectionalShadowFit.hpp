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

    // Shared by the GL renderer and the WebGPU scene exporter. Input and output
    // matrices use GL clip space. Only the backend translates depth to [0, 1].
    inline DirectionalShadowFit FitDirectionalShadow(
        const glm::mat4 &_inverseProjection, const glm::mat4 &_inverseView,
        const glm::vec3 &_cameraPosition, const glm::vec3 &_lightDirection,
        float _reach, float _minimumExtent, float _snapDistance, float _minimumDepth, int resolution,
        const glm::mat4 *stereoViews = nullptr, const glm::mat4 *stereoProjections = nullptr)
    {
        const glm::vec3 worldUp = glm::vec3(0.0f, 1.0f, 0.0f);
        const glm::vec3 lightUp = (std::abs(glm::dot(_lightDirection, worldUp)) > 0.95f)
            ? glm::vec3(0.0f, 0.0f, 1.0f)
            : worldUp;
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
        const float shadowDistance = std::max(_minimumDepth, shadowExtent * 2.0f);
        // Keep world-space shadow texels stationary during sub-texel motion.
        const glm::mat4 lightOrientation = glm::lookAt(glm::vec3(0.0f), _lightDirection, lightUp);
        glm::vec3 centerInLight = glm::vec3(lightOrientation * glm::vec4(focus, 1.0f));
        const float worldUnitsPerTexel = (shadowExtent * 2.0f) / resolution;
        // Integral texel blocks keep world-space texels aligned while allowing a
        // static shadow bake to survive camera movement within a snapped region.
        const float stableStep=std::max(1.f,std::floor(_snapDistance/worldUnitsPerTexel))*worldUnitsPerTexel;
        for(int axis=0;axis<3;++axis)
            centerInLight[axis]=std::round(centerInLight[axis]/stableStep)*stableStep;
        const glm::vec3 shadowCenter = glm::vec3(glm::inverse(lightOrientation) * glm::vec4(centerInLight, 1.0f));
        const glm::vec3 lightPosition = shadowCenter - (_lightDirection * shadowDistance);

        const glm::mat4 lightView = glm::lookAt(lightPosition, shadowCenter, lightUp);
        const glm::mat4 lightProjection = glm::ortho(
            -shadowExtent,
            shadowExtent,
            -shadowExtent,
            shadowExtent,
            0.1f,
            shadowDistance * 2.0f);
        return {lightProjection * lightView, {worldUnitsPerTexel, shadowDistance * 2.f - .1f}};
    }
}
