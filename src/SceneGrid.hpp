#pragma once
#include <cstdint>

namespace Canis
{
    namespace WebGPU { struct ViewportFrame; }
    // Per-scene editor state. Zero disables the grid without changing snap settings.
    struct SceneGrid
    {
        float spacing = 0.0f;
        enum class Mode { Authored, Solid, Normals, Materials };
        Mode mode = Mode::Authored;
        bool initialized = false;
        bool requested = false, scenePass = false, normals = false;
        WebGPU::ViewportFrame *probeFrame = nullptr;
        uint64_t sceneImage = 0, gameImage = 0;
    };
}
