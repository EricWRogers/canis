#pragma once
#include <Canis/Math.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct ImGuiContext;
namespace Canis {
struct ShaderGraphDocument;
namespace EditorGraphics {
// Call before constructing a Window when hosting Canis outside App.
bool RequestNativeWindow();

// Bind the host's ImGui context before calling any editor APIs. On Windows
// the engine DLL and the application may have separate ImGui globals.
class HostContext {
    ImGuiContext *previous;
    bool changed;
public:
    explicit HostContext(ImGuiContext *context);
    ~HostContext();
    HostContext(const HostContext &) = delete;
    HostContext &operator=(const HostContext &) = delete;
};

struct StudioImage;
using StudioTexture = std::shared_ptr<StudioImage>;
StudioTexture UploadStudioTexture(int width, int height, const unsigned char *rgba);
StudioTexture UploadStudioEnvironment(int width, int height, const float *rgb);
struct StudioVertex { Vector3 p, n; Vector2 uv; };
struct StudioPart { int start, count; StudioTexture base; Color tint; };
struct StudioView {
    Matrix4 projection, view;
    Vector3 eye, light;
    float time, roughness, metallic, intensity;
    StudioTexture environment;
};

// An independent render target for a model inspector or material turntable.
// The returned image is borrowed until the next draw or target destruction.
class StudioPreview {
    struct State;
    std::unique_ptr<State> state;
  public:
    StudioPreview();
    ~StudioPreview();
    void Compile(const ShaderGraphDocument *graph,
                 const std::vector<std::pair<std::string,StudioTexture>> &textures);
    uint64_t Draw(int w, int h, const StudioView &view, const std::vector<StudioVertex> &vertices,
                  const std::vector<StudioPart> &parts);
};
}
}
