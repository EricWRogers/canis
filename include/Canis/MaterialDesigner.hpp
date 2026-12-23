#pragma once
#include <memory>
#include <string>
namespace Canis {
class EditorPanelMaximizer;
class MaterialDesigner {
    struct State;
    std::unique_ptr<State> state;

  public:
    MaterialDesigner();
    ~MaterialDesigner();
    void Open(const std::string &graph, const std::string &name, int size = 512);
    void Replace(const std::string &graph);
    std::string Document() const;
    std::string Name() const;
    int Size() const;
    bool Ready() const;
    bool Draw(bool project = false);
};
void MaterialDesignerMenu();
void OpenMaterialDesigner(const std::string &path);
void DrawMaterialDesigner(EditorPanelMaximizer &panels);
} // namespace Canis
