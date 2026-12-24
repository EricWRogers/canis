#pragma once
#include "GraphicsBackend.hpp"
#include <Canis/OpenGL.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

namespace Canis::GraphTiming
{
struct Samples
{
    std::array<double, 15> values{};
    int count = 0, next = 0;
    void add(double microseconds)
    {
        values[next] = microseconds;
        next = (next + 1) % int(values.size());
        count = std::min(count + 1, int(values.size()));
    }
    double median() const
    {
        auto sorted = values;
        std::sort(sorted.begin(), sorted.begin() + count);
        return count ? (sorted[(count - 1) / 2] + sorted[count / 2]) * .5 : 0;
    }
};

inline bool supported()
{
#ifdef __EMSCRIPTEN__
    return false;
#else
    return !GraphicsBackend::webGPUOnly && (GLEW_VERSION_3_3 || GLEW_ARB_timer_query);
#endif
}

// Timestamp pairs can nest inside the engine profiler. Never wait for a free slot.
struct Timer
{
    struct Slot
    {
        unsigned ids[2]{};
        std::string path;
        int revision = -1;
    };
    std::array<Slot, 24> slots{};
    Slot *begin(const std::string &path, int revision)
    {
#ifndef __EMSCRIPTEN__
        if (supported())
            for (auto &slot : slots)
                if (slot.revision < 0)
                {
                    if (!slot.ids[0])
                        glGenQueries(2, slot.ids);
                    slot.path = path;
                    slot.revision = revision;
                    glQueryCounter(slot.ids[0], GL_TIMESTAMP);
                    return &slot;
                }
#endif
        return nullptr;
    }
    void end(Slot *slot)
    {
#ifndef __EMSCRIPTEN__
        if (slot)
            glQueryCounter(slot->ids[1], GL_TIMESTAMP);
#endif
    }
    template <class Sink> void poll(Sink sink)
    {
#ifndef __EMSCRIPTEN__
        for (auto &slot : slots)
        {
            if (slot.revision < 0)
                continue;
            GLint ready = 0;
            glGetQueryObjectiv(slot.ids[1], GL_QUERY_RESULT_AVAILABLE, &ready);
            if (!ready)
                continue;
            GLuint64 start = 0, finish = 0;
            glGetQueryObjectui64v(slot.ids[0], GL_QUERY_RESULT, &start);
            glGetQueryObjectui64v(slot.ids[1], GL_QUERY_RESULT, &finish);
            if (finish >= start)
                sink(slot.path, slot.revision, double(finish - start) / 1000.);
            slot.revision = -1;
        }
#endif
    }
    void clear()
    {
#ifndef __EMSCRIPTEN__
        for (auto &slot : slots)
        {
            if (slot.ids[0])
                glDeleteQueries(2, slot.ids);
            slot = {};
        }
#endif
    }
};
} // namespace Canis::GraphTiming
