#include "EditorGPU.hpp"
#include "EditorViewport.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cstdio>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <vector>
using namespace Canis::WebGPU;
int main(int, char **)
{
    if (!SDL_Init(SDL_INIT_VIDEO))
        return 1;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
#ifdef __APPLE__
    flags |= SDL_WINDOW_METAL;
#endif
    auto *window = SDL_CreateWindow("Canis WebGPU editor test", 960, 600, flags);
    if (!window)
        return 2;
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    if (!ImGui_ImplSDL3_InitForOther(window) || !startEditor(window))
        return 3;
    ViewportFrame frame;
    frame.clear = {.07, .09, .12, 1};
    for (int k = 0; k < 4; ++k)
        frame.camera.vp[5 * k] = 1;
    for (int k = 0; k < 4; ++k)
        frame.inverseProjection[k * 5] = frame.inverseView[k * 5] = 1;
    frame.camera.eyeSpacing[2] = 3;
    frame.camera.eyeSpacing[3] = 1;
    frame.camera.light[2] = -1;
    frame.camera.sun[0] = frame.camera.sun[1] = frame.camera.sun[2] = 1;
    // Draw the far triangle last. The depth buffer must preserve the nearer ID.
    for (uint32_t id : {17u, 23u})
    {
        float z = id == 17 ? -.25f : .25f;
        frame.vertices.push_back({{-.8f, -.8f, z}, {1, 0, 0}, id});
        frame.vertices.push_back({{.8f, -.8f, z}, {0, 1, 0}, id});
        frame.vertices.push_back({{0, .8f, z}, {0, 0, 1}, id});
    }
    frame.indices = {0, 1, 2, 3, 4, 5};
    int presented = 0;
    uint64_t thumbnail = 0;
    for (int i = 0; i < 120; ++i)
    {
        if (i == 40)
            SDL_SetWindowSize(window, 1160, 700);
        if (i == 80)
            SDL_SetWindowSize(window, 880, 540);
        SDL_Event event;
        while (SDL_PollEvent(&event))
            ImGui_ImplSDL3_ProcessEvent(&event);
        editorFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGui::DockSpaceOverViewport();
        ImGui::SetNextWindowPos({16, 16});
        ImGui::SetNextWindowSize({510, 440});
        ImGui::Begin("Scene");
        ImGui::Text("WebGPU  /  Frame %d", i);
        unsigned n = i < 60 ? 128 : 256;
        std::vector<uint32_t> image(n * n);
        for (unsigned y = 0; y < n; y++)
            for (unsigned x = 0; x < n; x++)
                image[y * n + x] = 0xffa00000u | (((x + i) % 256) << 8) | y;
        if (i == 10 || i == 60)
            frame.effects = Renderer::studyPasses();
        if (i == 40)
            frame.effects.clear();
        if (i == 90)
            frame.effects = {{Renderer::Effect::Correction}};
        frame.camera.light[3] = i >= 60;
        auto scene = drawViewport(true, n, n, frame);
        auto game = drawViewport(false, 96, 64, frame);
        if (!scene || !game || scene == game ||
            (i % 30 == 0 && (pickViewport(n / 2, n / 2) != 17 || pickViewport(1, 1) || pickViewport(n, n))))
            return 5;
        ImGui::Image(ImTextureRef(scene), {450, 330});
        ImGui::End();
        ImGui::SetNextWindowPos({540, 16});
        ImGui::SetNextWindowSize({300, 440});
        ImGui::Begin("Inspector");
        ImGui::TextUnformatted(io.BackendRendererName);
        ImGui::ProgressBar(float(i) / 120);
        ImGui::Image(ImTextureRef(game), {180, 120});
        // A catalog eviction can happen after Image() but before presentation.
        if (!thumbnail)
            thumbnail = createEditorImage(n, n, image.data());
        ImGui::Image(ImTextureRef(thumbnail), {96, 96});
        if (i % 10 == 9)
        {
            releaseEditorImage(thumbnail);
            thumbnail = 0;
        }
        ImGui::End();
        ImGui::Render();
        if (i == 30 || i == 90)
        {
            // A nonaligned width catches padded GPU rows. Use a known opaque
            // image to verify channel order and bottom-up conversion.
            const uint32_t sample[] = {0xff0000ffu, 0xff0000ffu, 0xffff0000u, 0xffff0000u};
            auto tile = createEditorImage(2, 2, sample);
            std::vector<unsigned char> pixels(127 * 93 * 4);
            if (!captureEditor(nullptr, tile, 127, 93, pixels.data()) || pixels[2] < 250 ||
                pixels[0] > 5 || pixels[92 * 127 * 4] < 250) return 6;
            releaseEditorImage(tile);
            if (!captureEditor(ImGui::GetDrawData(), 0, 127, 93, pixels.data())) return 7;
        }
        if (presentEditor(ImGui::GetDrawData()))
            ++presented;
    }
    std::printf("WebGPU editor presented=%d resizes=2 GLcontext=%d\n", presented,
                SDL_GL_GetCurrentContext() != nullptr);
    bool ok = presented >= 110 && !SDL_GL_GetCurrentContext();
    stopEditor();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return ok ? 0 : 4;
}
