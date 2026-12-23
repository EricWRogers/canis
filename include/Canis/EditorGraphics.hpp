#pragma once
#include <cstdint>
struct SDL_Window;
namespace Canis::EditorGraphics
{
bool Initialize(SDL_Window *window, void *glContext);
bool UsesWebGPU();
void NewFrame();
void Render();
// Upload once and keep the image alive across frames. Release on the editor thread.
uint64_t CreateImage(unsigned width, unsigned height, const void *rgba);
void ReleaseImage(uint64_t image);
void Shutdown();
} // namespace Canis::EditorGraphics
