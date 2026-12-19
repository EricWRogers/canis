#pragma once
#include <cstdint>
namespace Canis {
class Editor;
namespace Mcp {
void Menu();
// Main-thread only. Invalidate old panel images before each editor draw.
void BeginFrame();
void GamePresented(unsigned int framebuffer);
void ScenePresented(unsigned int framebuffer);
void Tick(Editor &, uint64_t frame);
void Shutdown();
} // namespace Mcp
} // namespace Canis
