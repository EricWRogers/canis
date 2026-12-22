#pragma once
#include <Canis/Math.hpp>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Canis {
struct VfxVertex {
    Vector3 center;
    Vector2 corner;
    Color tint;
    float softness;
};
class VfxSystem {
    struct State;
    std::unique_ptr<State> data;

  public:
    VfxSystem();
    ~VfxSystem();
    // Parse once into typed modules. Invalid documents leave the running system intact.
    void Load(const std::string &json);
    void Advance(float seconds);
    void Restart();
    void Trigger(const std::string &emitter, Vector3 at = {});
    std::string Stats() const;
    void Draw(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model = Matrix4(1)) const;
};
std::string VfxPreset(const std::string &name);
std::string VfxControls();
class EditorPanelMaximizer;
class VfxEditor {
    struct State;
    std::unique_ptr<State> data;

  public:
    VfxEditor();
    ~VfxEditor();
    void Open(const std::string &json);
    void Replace(const std::string &json);
    std::string Document() const;
    void Window(EditorPanelMaximizer &panels, bool &open, const std::function<void()> &commands);
    void Draw();
};
void DrawVfxGraphWindow(EditorPanelMaximizer &panels);
void OpenVfxGraph(const std::string &path);
void VfxGraphMenu();
} // namespace Canis
