#pragma once

namespace Canis::GraphicsBackend
{
    // Set before creating the SDL window. Asset teardown continues after
    // ImGui shuts down, so device availability cannot identify GL ownership.
    inline bool webGPUOnly = false;
    // Only this GL texture is allowed across the OpenXR presentation boundary.
    inline unsigned xrMirror = 0;
    // GL names and decoded sprite IDs can overlap, so tag the mirror explicitly.
    inline constexpr unsigned mirrorToken = 0xffffffffu;
}
