#include "EditorGPU.hpp"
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
        ImGui::Image(ImTextureRef(editorImage(1, n, n, image.data())), {450, 330});
        ImGui::End();
        ImGui::SetNextWindowPos({540, 16});
        ImGui::SetNextWindowSize({300, 440});
        ImGui::Begin("Inspector");
        ImGui::TextUnformatted(io.BackendRendererName);
        ImGui::ProgressBar(float(i) / 120);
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
