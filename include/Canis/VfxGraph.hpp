#pragma once
#include <Canis/DistanceHaze.hpp>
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
struct VfxSpatialParticle {
    Color centerRadius, tint, shape, optical;
    Color effects{0};
};
struct VfxSpatialBatch {
    const std::vector<VfxSpatialParticle> &projectors, &rocks, &gels, &drops;
};
struct VfxLighting {
    unsigned int depth = 0; // Copy of opaque depth for the current viewport.
    Vector3 sunDirection{-.4f, -1, -.25f}, sunColor{1, 1, 1};
    Vector3 ambient{.16f, .18f, .22f};
    struct Point { Vector3 position, color; float range; };
    Point points[4]{};
    int count = 0;
    // For effects with a program. Colours are those of the screen, as above.
    float smokeShade = .55f;           // how much smoke darkens what lies behind it from the sun
    Vector3 sky{-1}, ground{.3f, .28f, .25f}; // light from above, made from `ambient` when negative, and the soil's colour
    struct Haze { float range = 0, height = 0; Vector3 color{0}; }; // metres that hide 63 percent, and where it thins
    Haze haze[2]{};
    DistanceHaze fog; // of the scene's distance fog pass, when that has already run. It replaces `haze`
};
class VfxProgram;
class VfxSystem {
    struct State;
    std::unique_ptr<State> data;

  public:
    // Batch storage is borrowed until the visitor returns. Projectors and
    // surfaces stay in effect space, billboards are already in camera space.
    using SpatialVisitor = std::function<void(const VfxSpatialBatch &)>;
    using ParticleVisitor = std::function<void(const std::vector<VfxVertex> &, unsigned,
                                              const std::vector<unsigned char> &)>;
    bool VisitPreview(const Matrix4 &, const SpatialVisitor &, const ParticleVisitor &,
                      const Matrix4 &model = Matrix4(1), const VfxLighting &lighting = {}) const;
    bool VisitParticleBatch(const Matrix4 &view, const ParticleVisitor &visitor) const;
  private:
    bool DrawInternal(const Matrix4 &, const Matrix4 &, const Matrix4 &, const VfxLighting &,
                      const ParticleVisitor *, const SpatialVisitor * = nullptr) const;
  public:
    VfxSystem();
    ~VfxSystem();
    // Parse once into typed modules. Invalid documents leave the running system intact.
    void Load(const std::string &json);
    void Advance(float seconds);
    void Restart();
    // Where the effect stands from now on. Particles of layers that leave them behind stay in the
    // world. Without it they move along.
    void SetTransform(const Matrix4 &model);
    // The light an effect with a program gives to the scene, brightest first. Its strength is that of
    // light in linear units one metre away.
    std::vector<VfxLighting::Point> Lights(const Matrix4 &model) const;
    const VfxProgram *Program() const; // null when the emitters play
    void Trigger(const std::string &emitter, Vector3 at = {});
    std::string Stats() const;
    bool NeedsDepth() const;
    float ElapsedSeconds() const;
    float PreviewScale() const;
    Vector3 PreviewRoom() const;
    void Draw(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model = Matrix4(1),
              const VfxLighting &lighting = {}) const;
};
// Owned offscreen target shared by editor, catalog inspector and preview RPC.
class VfxPreview {
    struct Native;
    std::shared_ptr<Native> native;
    unsigned int fbo = 0, color = 0, depth = 0, copy = 0;
    int width = 0, height = 0;
  public:
    VfxPreview() = default;
    VfxPreview(const VfxPreview &) = delete;
    VfxPreview &operator=(const VfxPreview &) = delete;
    ~VfxPreview();
    unsigned int Render(const VfxSystem &system, int w, int h, const Matrix4 &projection,
                        const Matrix4 &view, float lightAngle = -.8f, float intensity = 1.f);
    uintptr_t RenderNative(const VfxSystem &, int width, int height, const Matrix4 &projection,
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
    // May fall back per graph. Query the actual result after drawing.
    bool SetWebGPUPreview(bool enabled);
    bool LastPreviewUsedWebGPU() const;
};
void DrawVfxGraphWindow(EditorPanelMaximizer &panels);
void OpenVfxGraph(const std::string &path);
void VfxGraphMenu();
} // namespace Canis
