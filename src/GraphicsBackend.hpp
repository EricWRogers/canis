#pragma once

namespace Canis::GraphicsBackend
{
    // Set before creating the SDL window. Asset teardown continues after
    // ImGui shuts down, so device availability cannot identify GL ownership.
    inline bool webGPUOnly = false;
}
