#pragma once

#include <Canis/Math.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace Canis
{
    // Shader expansion and CPU sampling share the same bands and phase convention.
    inline constexpr const char* WaterSurfaceGLSL = R"GLSL(
uniform vec4 waterBands[4];
uniform float simulationTime;
vec4 CanisWaterSample(vec2 xz, float level) {
    vec3 normal=vec3(0.,1.,0.);
    for(int i=0;i<4;++i) {
        vec4 band=waterBands[i];
        float phase=dot(xz,band.xy)-simulationTime*band.z;
        level+=sin(phase)*band.w;
        normal.xz-=cos(phase)*band.w*band.xy;
    }
    return vec4(normalize(normal),level);
}
)GLSL";

    // Horizontal surface in world space. The owning transform supplies sea level.
    // Each band carries angular wavenumber XZ, angular frequency, and amplitude.
    struct WaterSurface
    {
        static constexpr const char* ScriptName = "Canis::WaterSurface";
        float amplitude = 1;
        float speed = 1;
        bool hasWakeEmitter = false;
        Vector4 wake = Vector4(0);
        Vector2 wakeDirection = Vector2(0, 1);

        // World XZ, time and speed, spaced by travel rather than frame count.
        std::array<Vector4, 10> trail{};
        int trailCount = 0;

        // Local impacts are independent of the moving hull trail. Newest first.
        static constexpr float rippleLifetime = 1.6f;
        std::array<Vector4, 8> ripples{};
        int rippleCount = 0;

        int ActiveRipples(float _time) const {
            if (rippleCount && _time < ripples[0].z)
                return 0;
            int count = rippleCount;
            while (count && _time - ripples[count - 1].z >= rippleLifetime)
                --count;
            return count;
        }

        void AddRipple(Vector3 _point, float _strength, float _time) {
            rippleCount = ActiveRipples(_time);
            if (!std::isfinite(_strength) || _strength <= 0)
                return;
            if (rippleCount < int(ripples.size()))
                ++rippleCount;
            for (int i = rippleCount - 1; i > 0; --i)
                ripples[i] = ripples[i - 1];
            ripples[0] = Vector4(_point.x, _point.z, _time, std::min(1.f, _strength));
        }

        void SetWake(Vector3 _point, Vector3 _velocity, float _time) {
            const Vector2 velocity(_velocity.x, _velocity.z);
            const float speed = glm::length(velocity);
            hasWakeEmitter = true;
            wake = Vector4(_point, speed);
            if (speed > .001f)
                wakeDirection = velocity / speed;

            const Vector2 position(_point.x, _point.z);
            const float distance = trailCount ? glm::distance(position, Vector2(trail[0])) : 0;
            if (distance > 6 || (trailCount && _time < trail[0].z))
                trailCount = 0;
            while (trailCount && _time - trail[trailCount - 1].z > 3)
                --trailCount;
            if (speed < .1f || (trailCount && distance < 1.45f))
                return;
            if (trailCount < int(trail.size()))
                ++trailCount;
            for (int i = trailCount - 1; i > 0; --i)
                trail[i] = trail[i - 1];
            trail[0] = Vector4(position, _time, speed);
        }

        std::array<Vector4, 4> Bands() const {
            return {
                Vector4(.42f, .31f, 1.15f * speed, .105f * amplitude),
                Vector4(-.58f, .77f, 1.82f * speed, .062f * amplitude),
                Vector4(1.32f, .83f, 2.12f * speed, .033f * amplitude),
                Vector4(-1.56f, 2.17f, 2.64f * speed, .017f * amplitude)
            };
        }

        Vector4 Sample(Vector3 _point, float _level, float _time) const {
            float height = _level;
            Vector3 normal(0, 1, 0);
            for (const auto& band : Bands())
            {
                const float phase = _point.x * band.x + _point.z * band.y - _time * band.z;
                height += std::sin(phase) * band.w;
                const float slope = std::cos(phase) * band.w;
                normal.x -= slope * band.x;
                normal.z -= slope * band.y;
            }
            return Vector4(glm::normalize(normal), height);
        }

        // Four waterline samples give heave, pitch and roll at the same instant.
        Vector3 SampleHull(Vector3 _center, float _level, float _time, float _heading,
                           float _length, float _beam) const {
            const Vector3 forward(-std::sin(_heading), 0, -std::cos(_heading));
            const auto bow = forward * (.5f * _length);
            const auto side = glm::cross(forward, Vector3(0, 1, 0)) * (.5f * _beam);
            const float front = Sample(_center + bow, _level, _time).w;
            const float back = Sample(_center - bow, _level, _time).w;
            const float right = Sample(_center + side, _level, _time).w;
            const float left = Sample(_center - side, _level, _time).w;
            return Vector3((front + back + right + left) * .25f,
                std::atan2(front - back, _length), std::atan2(right - left, _beam));
        }
    };
}
