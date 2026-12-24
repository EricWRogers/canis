#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace Canis::WebGPU
{
    // Vulkan scissor in top-left coordinates, followed by the fragment footprint.
    using RateRegion = std::array<uint32_t, 6>;
    using RateRegions = std::array<RateRegion, 9>;

    inline RateRegions EyeRegions(uint32_t width, uint32_t height, float x, float y)
    {
        // Align interior boundaries to whole 2x2 fragments. Edge regions may
        // disappear when the eye looks toward the border of its field of view.
        auto cuts = [](uint32_t size, float center) {
            auto edge = [size](float t) {
                return std::min(size, uint32_t(std::clamp(t, 0.f, 1.f) * size + 1.f) & ~1u);
            };
            return std::array<uint32_t,4>{0, edge(center - .25f), edge(center + .25f), size};
        };
        const auto xs = cuts(width, x), ys = cuts(height, y);
        RateRegions regions{};
        unsigned index = 0;
        for (int j = 0; j < 3; ++j)
            for (int i = 0; i < 3; ++i)
            {
                const bool center = i == 1 && j == 1;
                regions[center ? 8 : index++] = {xs[i], ys[j], xs[i+1]-xs[i], ys[j+1]-ys[j],
                                                 i == 1 ? 1u : 2u, j == 1 ? 1u : 2u};
            }
        return regions;
    }
}
