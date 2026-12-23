#pragma once
#include "Renderer.hpp"
#include <Canis/OpenGL.hpp>
#include <Canis/VfxGraph.hpp>
#include <SDL3/SDL.h>
#include <cstring>

namespace Canis::WebGPU {
// ImGui still consumes GL texture names. Keep the readback isolated to the
// optional graph preview and never submit the same effect to both renderers.
class ParticlePreview {
    std::unique_ptr<Renderer> renderer;
    GLuint texture = 0;
    std::vector<Renderer::ParticleVertex> vertices;
  public:
    ParticlePreview() = default;
    ParticlePreview(const ParticlePreview &) = delete;
    ParticlePreview &operator=(const ParticlePreview &) = delete;
    ~ParticlePreview() {
        if (texture && SDL_GL_GetCurrentContext())
            glDeleteTextures(1, &texture);
    }

    GLuint render(const VfxSystem &sim, const Matrix4 &projection, const Matrix4 &view) {
        if (sim.NeedsDepth())
            return 0;
        bool supported = sim.VisitParticleBatch(view, [&](const auto &batch, unsigned alpha, const auto &atlas) {
            if (!renderer) {
                auto gpu = std::make_unique<Renderer>();
#if defined(_WIN32)
                constexpr auto backend = WGPUBackendType_D3D12;
#elif defined(__APPLE__)
                constexpr auto backend = WGPUBackendType_Metal;
#else
                constexpr auto backend = WGPUBackendType_Vulkan;
#endif
                gpu->initializeParticles(CANIS_PARTICLE_SHADER, backend);
                renderer = std::move(gpu);
            }
            using Vertex = Renderer::ParticleVertex;
            static_assert(sizeof(Vertex) == sizeof(VfxVertex));
            static_assert(offsetof(Vertex, coord) == offsetof(VfxVertex, corner));
            static_assert(offsetof(Vertex, tint) == offsetof(VfxVertex, tint));
            static_assert(offsetof(Vertex, softness) == offsetof(VfxVertex, softness));
            vertices.resize(batch.size());
            if (!batch.empty())
                std::memcpy(vertices.data(), batch.data(), batch.size() * sizeof(Vertex));
            renderer->drawParticles(&projection[0][0], vertices.data(), vertices.size(), alpha,
                                    atlas.data(), atlas.size(), true);
        });
        if (!supported)
            return 0;
        auto pixels = renderer->capture();
        GLint previous, buffer, row, rows, offset, alignment;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &buffer);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row);
        glGetIntegerv(GL_UNPACK_SKIP_ROWS, &rows);
        glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &offset);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        if (!texture) {
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, Renderer::width, Renderer::height, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        }
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, Renderer::width, Renderer::height,
                        GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        glBindTexture(GL_TEXTURE_2D, previous);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, row);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, rows);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, offset);
        glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer);
        return texture;
    }
};
}
