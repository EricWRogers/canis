#pragma once
#include <cstdint>
struct SDL_Window;
namespace Canis::EditorGraphics
{
bool Initialize(SDL_Window *window, void *glContext);
bool UsesWebGPU();
uint32_t PickViewport(uint32_t x, uint32_t y);
void NewFrame();
void Render();
// Capture the editor (image 0) or a live viewport in bottom-up RGBA8.
bool Capture(uint64_t image, unsigned w, unsigned h, unsigned char *pixels);
// Upload once and keep the image alive across frames. Release on the editor thread.
uint64_t CreateImage(unsigned width, unsigned height, const void *rgba);
void ReleaseImage(uint64_t image);
void Shutdown();
} // namespace Canis::EditorGraphics
