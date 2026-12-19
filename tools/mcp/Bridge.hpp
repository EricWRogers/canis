#pragma once
#include <cstdint>
namespace Canis {
class Editor;
namespace Mcp {
void Menu();
void Tick(Editor &, uint64_t frame);
void Shutdown();
} // namespace Mcp
} // namespace Canis
