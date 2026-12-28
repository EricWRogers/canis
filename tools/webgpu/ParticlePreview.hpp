#pragma once
#include "Renderer.hpp"
#include "EditorGPU.hpp"
#include <Canis/OpenGL.hpp>
#include <Canis/VfxGraph.hpp>
#include <SDL3/SDL.h>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>

namespace Canis::WebGPU {
void drawProgram(Renderer &, const VfxProgram &, const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model, const VfxLighting &);
// A WebGPU editor samples the render target directly. Only the legacy GL
// editor needs the readback and upload below.
class ParticlePreview {
    std::unique_ptr<Renderer> renderer;
    GLuint texture = 0;
    WGPUDevice shared = nullptr;
    int targetWidth = 0, targetHeight = 0;
  public:
    ParticlePreview() = default;
    ParticlePreview(const ParticlePreview &) = delete;
    ParticlePreview &operator=(const ParticlePreview &) = delete;
    ~ParticlePreview() {
        if (texture && SDL_GL_GetCurrentContext())
            glDeleteTextures(1, &texture);
    }

    static bool draw(Renderer &gpu, const VfxSystem &sim, const Matrix4 &projection, const Matrix4 &view,
                     const Matrix4 &model, const VfxLighting &light, bool live) {
        if (std::abs(glm::determinant(model)) < 1.e-12f)
            return false;
        if (const auto *program = sim.Program()) {
            if (!live) { // the stage of the preview
                Renderer::ParticleStage stage{};
                const Matrix4 vp = projection * view, inverse = glm::inverse(vp);
                const Vector4 eye = glm::inverse(view)[3], sun(-glm::normalize(light.sunDirection), 1), room(sim.PreviewRoom(), 1);
                std::memcpy(stage.vp, &vp[0][0], 64), std::memcpy(stage.inverse, &inverse[0][0], 64);
                std::memcpy(stage.eye, &eye[0], 16), std::memcpy(stage.sun, &sun[0], 16), std::memcpy(stage.room, &room[0], 16);
                std::memcpy(stage.sunlight, &light.sunColor[0], 12), std::memcpy(stage.ambient, &light.ambient[0], 12);
                gpu.drawParticles(&projection[0][0], nullptr, 0, 0, nullptr, 0, true, &stage);
            }
            drawProgram(gpu, *program, projection, view, model, light);
            return true;
        }
        static thread_local std::vector<Renderer::ParticleVertex> vertices;
        Renderer::ParticleStage stage{};
        auto collect = [&](const VfxSpatialBatch &batch) {
            const Matrix4 vp = projection * view * model, inverse = glm::inverse(vp);
            const Vector4 eye = glm::inverse(view * model)[3], room(sim.PreviewRoom(), 1);
            auto direction = glm::mat3(glm::inverse(model)) * -light.sunDirection;
            const Vector4 sun(glm::normalize(direction), 1);
            std::memcpy(stage.sunlight, &light.sunColor[0], 12);
            std::memcpy(stage.ambient, &light.ambient[0], 12);
            for (int i = 0; i < 4; ++i) {
                auto &point = light.points[i];
                Vector4 local = glm::inverse(model) * Vector4(point.position, 1);
                local.w = i < light.count ? point.range / glm::length(Vector3(model[0])) : 0;
                std::memcpy(stage.lamps[i], &local[0], 16);
                std::memcpy(stage.radiance[i], &point.color[0], 12);
            }
            std::memcpy(stage.vp, &vp[0][0], 64);
            std::memcpy(stage.inverse, &inverse[0][0], 64);
            std::memcpy(stage.eye, &eye[0], 16);
            std::memcpy(stage.room, &room[0], 16);
            std::memcpy(stage.sun, &sun[0], 16);
            auto append = [&](const auto &items, float kind) {
                for (const auto &item : items) {
                    Renderer::SpatialInstance instance{};
                    static_assert(sizeof(item) == sizeof(instance.data));
                    std::memcpy(instance.data, &item, sizeof(item));
                    instance.kind = kind;
                    stage.instances.push_back(instance);
                }
            };
            append(batch.projectors, 0);
            append(batch.rocks, 1);
            append(batch.gels, 2);
            append(batch.drops, 3);
            stage.sunlight[3] = sim.ElapsedSeconds();
            // Fit the shadow frustum to active casters in effect space.
            if (glm::length(light.sunColor) < .001f || glm::length(direction) < .001f) return;
            Vector3 lo(1.e30f), hi(-1.e30f);
            for (auto group : {&batch.rocks, &batch.gels, &batch.drops})
                for (const auto &item : *group) {
                    if (item.effects.z <= 0) continue;
                    const float extent = item.centerRadius.w * (group == &batch.rocks || item.shape.z == 1
                        ? 2*item.shape.x + std::abs(item.shape.y) + 1 : 1.8f*std::max(item.shape.x,1.f));
                    lo = glm::min(lo, Vector3(item.centerRadius)-extent);
                    hi = glm::max(hi, Vector3(item.centerRadius)+extent);
                }
            if (hi.x<=lo.x) return;
            const auto focus = (lo+hi)*.5f;
            const float r=std::max(.25f,.51f*glm::length(hi-lo));
            const auto up=std::abs(sun.y)>.98f ? Vector3(1,0,0) : Vector3(0,1,0);
            const auto shadow = glm::ortho(-r,r,-r,r,.01f,8*r) *
                                glm::lookAt(focus+Vector3(sun)*(2*r),focus,up);
            std::memcpy(stage.lightMatrix,&shadow[0][0],64);
        };
        return sim.VisitPreview(
            view, collect,
            [&](const auto &batch, unsigned alpha, const auto &atlas) {
                using Vertex = Renderer::ParticleVertex;
                static_assert(sizeof(Vertex) == sizeof(VfxVertex));
                static_assert(offsetof(Vertex, coord) == offsetof(VfxVertex, corner));
                static_assert(offsetof(Vertex, tint) == offsetof(VfxVertex, tint));
                static_assert(offsetof(Vertex, softness) == offsetof(VfxVertex, softness));
                vertices.resize(batch.size());
                if (!batch.empty())
                    std::memcpy(vertices.data(), batch.data(), batch.size() * sizeof(Vertex));
                gpu.drawParticles(&projection[0][0], vertices.data(), vertices.size(), alpha, atlas.data(),
                                  atlas.size(), true, live || sim.NeedsDepth() ? &stage : nullptr);
            },
            model, light);
    }

    uintptr_t render(const VfxSystem &sim, const Matrix4 &projection, const Matrix4 &view, float angle,
                     float intensity, int w, int h) {
        if (!renderer || shared != editorDevice() || (shared && (targetWidth != w || targetHeight != h))) {
            auto gpu = std::make_unique<Renderer>();
#if defined(_WIN32)
            constexpr auto backend = WGPUBackendType_D3D12;
#elif defined(__APPLE__)
            constexpr auto backend = WGPUBackendType_Metal;
#else
            constexpr auto backend = WGPUBackendType_Vulkan;
#endif
            const auto device = editorDevice();
            gpu->initializeParticles(CANIS_PARTICLE_SHADER, backend, device, w, h);
            targetWidth = w;
            targetHeight = h;
            shared = device;
            renderer = std::move(gpu);
        }
        VfxLighting light;
        light.sunDirection = -glm::normalize(Vector3(sinf(angle), .68f, cosf(angle)));
        light.sunColor = {1.85f, 1.72f, 1.53f};
        light.points[0] = {{-1.4f, .74f, 1.1f}, {.4f, 1.6f, 4}, 4};
        light.sunColor *= intensity;
        light.points[0].color *= intensity;
        light.count = 1;
        bool supported = draw(*renderer, sim, projection, view, Matrix4(1), light, false);
        if (!supported)
            return 0;
        if (shared)
            return reinterpret_cast<uintptr_t>(renderer->particleOutput());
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
