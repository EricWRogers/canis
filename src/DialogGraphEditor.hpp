#pragma once
#include <string>
namespace Canis {
class EditorPanelMaximizer;
void OpenDialogGraph(const std::string& path);
void DialogGraphMenu();
void DrawDialogGraph(EditorPanelMaximizer& panels);
} // namespace Canis
