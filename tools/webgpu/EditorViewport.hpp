#pragma once
#include "Renderer.hpp"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <unordered_map>
#include <webgpu/wgpu.h>

namespace Canis::WebGPU
{
// Imported once per asset and shared by Scene and Game. A reload replaces
// the shared image, leaving any already encoded frame alive until submission.
struct MaterialImage
{
    WGPUTextureView view{};
    WGPUSampler sampler{};
    WGPUDevice device{};
    bool translucent = false;
    MaterialImage() = default;
    MaterialImage(const MaterialImage &) = delete;
    MaterialImage &operator=(const MaterialImage &) = delete;
    ~MaterialImage();
};
enum class Address { Repeat, Clamp, Mirror };
enum class Filter { Legacy, Point, Bilinear, Trilinear };
struct ImageSettings
{
    Address u = Address::Repeat, v = Address::Repeat;
    Filter filter = Filter::Legacy;
    bool mips = true;
};
std::shared_ptr<MaterialImage> uploadMaterialImage(WGPUDevice, unsigned, unsigned,
                                                    const uint8_t *, ImageSettings = {});
using Maps = std::array<std::shared_ptr<MaterialImage>, 6>; // color, normal, specular, roughness, metal, emission
std::shared_ptr<MaterialImage> uploadSky(WGPUDevice, unsigned side, const uint8_t *rgba);
std::shared_ptr<MaterialImage> inspectionSky(const std::string &path);
std::shared_ptr<MaterialImage> &cachedSky(const std::string &path);
struct ViewportVertex
{
    float position[3], color[3];
    uint32_t id;
    float alpha = 1;
    float uv[2]{}, normal[3]{}, surface[4]{.5f, .5f, 0, 0};
    float emission[3]{}, normalScale = 0;
    float object[4]{}; // Local position and one-based surface program index.
    float weatherSurface = 0;
    float basis[3][3]{}; // Model axes for local-to-world graph nodes.
    float baked[4]{}; // Linear irradiance. Alpha marks an active bake, including black.
};
struct ViewportLight
{
    float positionRange[4], colorIntensity[4], directionOuter[4], cone[4];
};
struct ViewportProbe
{
    float position[4], extent[4], params[4], sh[9][4];
};
std::shared_ptr<MaterialImage> uploadProbes(WGPUDevice, unsigned count, const uint16_t *mips);
struct ViewportCamera
{
    float vp[16], eyeSpacing[4], light[4], sun[4], ambient[4];
    float shadowVP[3][16]; // far, near, and the people close to the camera
    uint32_t lightCount, cascades, shadowSize;
    float softness, viewDepth[4], ranges[4], scale[4];
    ViewportLight lights[32];
    float viewport[4], probeInfo[4];
    ViewportProbe probes[6];
    float weather[4];
    float shadowChanges[8][4]{};
    uint32_t history[4]{};
    float inverseProjection[16];
    float skyRay[16], skyMix[4], cloudMin[4], cloudMax[4], cloudWind[4], cloudSun[4];
    float fog[4]{}, fogColor[4]{}; // on blended things, as in Renderer::PostSettings
    float ground[4]{}; // light from below
    float closeUp[4]{}; // weight, world units per texel and depth of the third shadow map
};
// One immutable vertex/index pair per asset primitive. Pose matrices are
// streamed separately, so animated copies share the same bind geometry.
struct ResidentMesh
{
    WGPUDevice device{};
    WGPUBuffer vertices{}, indices{};
    uint32_t count{};
    float minimumAlpha = 1;
    struct Bounds { float low[3], high[3]; int joint; };
    std::vector<Bounds> bounds;
    ResidentMesh() = default;
    ResidentMesh(const ResidentMesh &) = delete;
    ResidentMesh &operator=(const ResidentMesh &) = delete;
    ~ResidentMesh();
};
struct MeshVertex
{
    float position[3], normal[3], uv[2], color[4], joints[4], weights[4];
};
std::shared_ptr<ResidentMesh> uploadMesh(WGPUDevice, const std::vector<MeshVertex> &,
                                        const std::vector<uint32_t> &);
struct MeshInstance
{
    float world[16], normal[12], node[16], nodeNormal[12];
    float tint[4], surface[4], glow[4];
    uint32_t id, palette, jointCount, flags;
    float program, weather;
    uint32_t shape = 0; // where its shape key offsets start, 0 for none
    float reach = 0;    // how far they move any point
};
// Shape key offsets of one mesh of one pose: first vertex, vertex count, then six floats a vertex. Blocks with the
// same id at the same place are uploaded once, so only shapes that change are sent.
inline constexpr uint32_t ShapeWords = 6;
struct ShapeUpload
{
    std::shared_ptr<const void> offsets;
    uint64_t id;
    uint32_t at, first, count;
};
struct ViewportFrame
{
    std::vector<std::shared_ptr<ResidentMesh>> meshes;
    std::vector<MeshInstance> instances;
    std::vector<std::array<float,16>> joints;
    std::vector<ShapeUpload> shapes;
    size_t shapeWords = 1; // the first word is never used, as 0 means none
    bool useRates = false, reuseStereoShadows = false, reuseGeometry = false;
    bool paired = false, rateCapable = false;
    float rateX = .5f, rateY = .5f, otherX = .5f, otherY = .5f;
    ViewportCamera rightCamera{};
    ViewportCamera camera{};
    WGPUColor clear{};
    std::shared_ptr<MaterialImage> sky, targetSky;
    const uint8_t *cloudNoise = nullptr; // Shared 64³ RG8 volume.
    float inverseProjection[16]{}, inverseView[16]{};
    std::vector<Renderer::PostPass> effects;
    size_t effectsBeforeBlending = 0; // how many of them run before blended things are drawn, which `camera.fog` then hazes
    int antiAliasing = 1; // samples per pixel for solid things in a player's view
    const char *particleShader = nullptr;
    std::function<void(Renderer &)> renderParticles;
    std::vector<ViewportVertex> vertices;
    // Opaque indices first, followed by sorted alpha batches. Debug lines
    // occupy the tail of the vertex buffer and never write selection IDs.
    std::vector<uint32_t> indices;
    std::vector<uint32_t> shadowIndices;
    std::vector<Maps> materials;
    std::vector<std::string> surfaces;
    // Which of them this frame draws with. Empty when the list was not kept from earlier frames, so all count as used.
    std::vector<uint8_t> surfaceUsed;
    bool readsScene = false; // one of the used ones samples the scene's colour or depth
    std::shared_ptr<MaterialImage> probes;
    enum class Cull : uint8_t { None, Back, Front }; // read for blended materials
    struct AlphaBatch { uint32_t first, count; bool depthWrite; uint32_t material = 0; Cull cull = Cull::None;
                        uint32_t from = 0; }; // from: the first index, for meshes that stay on the device
    std::vector<AlphaBatch> opaqueParts, shadowParts;
    std::vector<AlphaBatch> alpha;
    uint32_t trailVertices = 0, depthLineVertices = 0, overlayVertices = 0;
};
// The two cameras can be visible simultaneously. Their images and ID buffers
// must stay independent until ImGui submits all panels.
class EditorViewport
{
    std::unique_ptr<Renderer> post, overlay, particles;
    // Use a separate viewport for XR so desktop pipelines never inherit a
    // multiview mask or shading-rate attachment. Slice views feed per-eye UI.
    std::unique_ptr<EditorViewport> xr;
    bool xrActive = false, xrChild = false, multiview = false, ratePass = false;
    std::unique_ptr<Renderer> rightPost;
    WGPUTextureView eyeColors[2]{}, eyeDepths[2]{}, activeColor{}, activeDepth{};
    WGPUTexture resolved{};
    WGPUTextureView resolvedView{};
    std::string postFunctions;
    bool postValid = true;
    // Queue writes happen before submission. Give each sprite pass its own
    // vertex buffer so the HUD cannot overwrite world labels in flight.
    std::vector<WGPUBuffer> spriteBuffers;
    size_t spritePass = 0;
    // Auto layouts differ between the depth-tested and overlay pipelines.
    struct SpriteBinding
    {
        std::weak_ptr<MaterialImage> image;
        WGPUBindGroup group{};
    };
    std::unordered_map<const MaterialImage *, SpriteBinding> spriteBindings[4];
    WGPURenderPipeline inlineSprites[2]{};
    WGPURenderPassEncoder playerPass{};
    void endPlayerPass();
    WGPUBuffer quadIndices{};
    WGPUCommandEncoder pending{};
    bool playerFrame = false;
    WGPUDevice device{};
    WGPUQueue queue{};
    enum Pass { Opaque, Alpha, AlphaDepth, Grid, DepthLines, Overlay, Trails, Shadow, Sky, Material, MaterialAlpha, MaterialDepth,
                MaterialAlphaBack, MaterialDepthBack, MaterialAlphaFront, MaterialDepthFront, Albedo, AlbedoRecord, SunOnly, SunHistory, PrimeDepth, PassCount };
    struct DrawKey
    {
        std::shared_ptr<ResidentMesh> mesh;
        uint32_t first, count = 0, from = 0;
        Pass pipeline;
        Maps maps;
        bool operator==(const DrawKey &) const = default;
    };
    struct DrawList
    {
        WGPURenderBundle bundle{};
        std::vector<DrawKey> keys;
        void reset();
    };
    DrawList opaqueList, shadowLists[3];
    void drawList(WGPURenderPassEncoder, DrawList &, const ViewportFrame &, int layer, bool recordIds = false);
    WGPURenderPipeline pipelines[PassCount]{};
    WGPUBindGroup groups[PassCount]{};
    WGPUBuffer uniform{}, vertices{}, indices{}, casters{};
    WGPUBuffer instanceData{}, jointData{}, shapeData{};
    std::vector<std::pair<uint64_t, uint32_t>> shapesHeld; // id and place of what is in shapeData
    bool resident = false;
    struct LightingHistory;
    std::shared_ptr<LightingHistory> history;
    WGPURenderPipeline packLighting{};
    void recordLighting(WGPUCommandEncoder);
    void updateInstances(const ViewportFrame &, const std::vector<MeshInstance> &);
    std::shared_ptr<MaterialImage> white, blackSky, noise, emptyNoise;
    void drawSky(WGPURenderPassEncoder, const ViewportFrame &);
    WGPUTexture shadowMap{};
    WGPUTextureView shadowArray{}, slices[3]{};
    uint32_t mapSize{}, layers{};
    void prepareShadows(uint32_t size, uint32_t count);
    void releaseShadows();
    bool needsColor = false, needsDepth = false, vertexTextures = false;
    WGPUTexture sceneColor{}, sceneDepth{};
    WGPUTextureView sceneColorView{}, sceneDepthView{};
    // Solid things are drawn with several samples a pixel, then joined into color and depth.
    uint32_t samples = 1;
    WGPUTexture edgeColor{}, edgeDepth{};
    WGPUTextureView edgeColorView{}, edgeDepthView{};
    WGPURenderPipeline joinDepth{};
    bool makeEdges();
    void joinEdges(WGPUCommandEncoder);
    WGPUTexture color{}, depth{}, ids{};
    WGPUTextureView colorView{}, depthView{}, idView{};
    uint32_t width{}, height{};
    void init(WGPUDevice);
    std::shared_ptr<MaterialImage> probes, emptyProbes;
    std::vector<std::string> programs;
    bool valid = false;
    bool buildPipelines(const std::vector<std::string> &sources);
    void resize(uint32_t, uint32_t);
    void releaseTargets();
    void submit(WGPUCommandEncoder);
    void upload(WGPUBuffer &, WGPUBufferUsage, const void *, size_t);

  public:
    EditorViewport() = default;
    EditorViewport(const EditorViewport &) = delete;
    EditorViewport &operator=(const EditorViewport &) = delete;
    ~EditorViewport();
    bool allowLightingHistory = true;
    void beginPlayerFrame();
    WGPUCommandEncoder takePlayerFrame();
    uint64_t draw(WGPUDevice, uint32_t, uint32_t, const ViewportFrame &);
    void sprites(const std::vector<Sprite> &, const std::vector<uint32_t> &,
                 const std::vector<std::shared_ptr<MaterialImage>> &, bool);
    std::vector<uint16_t> readRadiance();
    uint32_t pick(uint32_t x, uint32_t y);
};
void beginPlayerFrame(bool direct);
// A deferred player image is an internal completion token. Only presentPlayer
// consumes it. ImGui, mirrors, picking and probe captures need real views.
inline constexpr uint64_t deferredPlayerImage = UINT64_MAX;
bool queuePlayerGeometry(uint32_t width, uint32_t height, ViewportFrame &&frame);
uint64_t drawViewport(bool scene, uint32_t width, uint32_t height, const ViewportFrame &frame);
void drawEditorSprites(bool scene, std::vector<Sprite> vertices, std::vector<uint32_t> counts,
                       std::vector<std::shared_ptr<MaterialImage>> images, bool depth);
// Engine-owned images are resolved without a framebuffer readback.
std::shared_ptr<MaterialImage> spriteImage(unsigned id);
unsigned uploadSpriteImage(unsigned w, unsigned h, const uint8_t *pixels);
void releaseSpriteImage(unsigned id);
void clearSpriteImages();
uint32_t pickViewport(uint32_t x, uint32_t y);
} // namespace Canis::WebGPU
