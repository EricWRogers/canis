#pragma once
#include <cstdint>

namespace Canis::VR::GPU
{
    // A session owns the mirror. OpenXR owns the optional eye attachment.
    void Start(unsigned width, unsigned height);
    void Stop();
    void Submit(uint64_t source, unsigned index, float fade);
    inline uint64_t mirror = 0;
    inline void *attachment = nullptr;
    bool SupportsRates();
    inline thread_local bool useRates = false, allowStereo = false, rateCapable = false;
    inline thread_local float otherX = .5f, otherY = .5f;
    inline thread_local float centerX = .5f, centerY = .5f;
    inline float fade = 0;
    inline bool bgra = false;
}
