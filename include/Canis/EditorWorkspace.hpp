#pragma once
#include <Canis/EditorPanelMaximizer.hpp>
#include <functional>
#include <string>

namespace Canis::EditorWorkspace {
// UI-only entry points. Tool applications can omit App, Scene and game code.
void ApplyTheme(int theme, float scale);
bool LoadFonts(const std::string& fontPath, float scale, const std::string& monoPath);
void ConfigureIO(const char* iniPath);
void BeginToolbar(); // paired with ImGui::End
float ToolbarHeight();
using Layout = std::function<void(unsigned int, float, float)>;
unsigned int Dockspace(const char* profile="MainDockspaceID", const Layout& initialize={}, bool reset=false);
}
