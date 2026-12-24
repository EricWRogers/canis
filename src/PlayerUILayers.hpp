#pragma once
namespace Canis
{
    // A standalone WebGPU camera has already applied post processing before
    // drawing sprites. If its only UI renderer is last, both layers can share
    // one hierarchy traversal while retaining their separate depth policies.
    struct PlayerUILayers
    {
        bool combined = false;
    };
}
