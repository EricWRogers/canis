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
struct VfxLighting {
    unsigned int depth = 0; // Copy of opaque depth for the current viewport.
    Vector3 sunDirection{-.4f, -1, -.25f}, sunColor{1, 1, 1};
    Vector3 ambient{.16f, .18f, .22f};
    struct Point { Vector3 position, color; float range; };
    Point points[4]{};
    int count = 0;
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
    bool NeedsDepth() const;
    float PreviewScale() const;
    Vector3 PreviewRoom() const;
    void Draw(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model = Matrix4(1),
              const VfxLighting &lighting = {}) const;
};
// Owned offscreen target shared by editor, catalog inspector and preview RPC.
class VfxPreview {
    unsigned int fbo = 0, color = 0, depth = 0, copy = 0;
    int width = 0, height = 0;
  public:
    VfxPreview() = default;
    VfxPreview(const VfxPreview &) = delete;
    VfxPreview &operator=(const VfxPreview &) = delete;
    ~VfxPreview();
    unsigned int Render(const VfxSystem &system, int w, int h, const Matrix4 &projection,
                        const Matrix4 &view, float lightAngle = -.8f, float intensity = 1.f);
    unsigned int Framebuffer() const { return fbo; }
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
    void InspectorPreview(float size);
};
void DrawVfxGraphWindow(EditorPanelMaximizer &panels);
void OpenVfxGraph(const std::string &path);
void VfxGraphMenu();
} // namespace Canis
