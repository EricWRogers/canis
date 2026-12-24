#pragma once

#include <SDL3/SDL_timer.h>
#include <cstdlib>
#include <fstream>
#include <string>

namespace Canis
{
    // Called only after a successful main-window swap. The player serializes
    // presentation, including transitions between worker and main thread.
    // This measures the API returning, not the panel scanning out a frame.
    inline void RecordBenchmarkPresentation()
    {
        static std::ofstream output = [] {
            const char *path = std::getenv("CANIS_BENCH_TIMING");
            return path && *path ? std::ofstream(std::string(path) + ".present") : std::ofstream{};
        }();
        if (output.is_open())
            output << SDL_GetTicksNS() << '\n';
    }
}
