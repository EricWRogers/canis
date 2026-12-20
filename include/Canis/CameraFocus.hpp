#pragma once
#include <Canis/Math.hpp>

namespace Canis
{
    // Runtime-only data on the camera entity. Mesh shaders opt in by declaring
    // uniform vec4 canisCameraFocus (world centre.xyz, radius in metres).
    struct CameraFocus
    {
        Vector4 sphere{0.f};
    };
}
