#pragma once

namespace Canis
{
    // Per-scene editor state. Zero disables the grid without changing snap settings.
    struct SceneGrid
    {
        float spacing = 0.0f;
    };
}
