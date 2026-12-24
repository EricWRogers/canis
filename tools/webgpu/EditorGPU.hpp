#pragma once
#include <cstdint>
#include <webgpu/webgpu.h>
struct SDL_Window;
struct ImDrawData;

namespace Canis::WebGPU
{
inline constexpr char immediateProperty[] = "canis.player.immediate";
// The client owns the SDL window and ImGui context. Release the renderer first.
bool startEditor(SDL_Window *window);
bool editorActive();
const char *editorAdapterName();
WGPUDevice editorDevice();
void editorFrame();
void presentPlayer(uint64_t image);
bool hasPlayerDisplay();
bool presentEditor(ImDrawData *draw);
bool captureEditor(ImDrawData *draw, uint64_t image, unsigned w, unsigned h, unsigned char *pixels, float cropAspect = 1.f);
uint64_t createEditorImage(unsigned w, unsigned h, const void *rgba);
void releaseEditorImage(uint64_t view);
unsigned detachedEditorFrames();
void stopEditor();
// Shared by temporary compatibility textures and native RGBA thumbnails.
uint64_t editorImage(uint64_t key, unsigned width, unsigned height, const void *rgba);
} // namespace Canis::WebGPU
