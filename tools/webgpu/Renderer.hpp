#pragma once
#include "Scene.hpp"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <webgpu/wgpu.h>
namespace Canis::WebGPU
{
enum class Path
{
    PerMesh,
    Merged,
    Indirect,
    Bundle
};
class Renderer
{
    friend struct EditorSurface;
    friend class EditorViewport;
  public:
    const std::string &adapterName() const { return selectedAdapter; }
    Renderer() = default;
    Renderer(const Renderer &) = delete;
    Renderer &operator=(const Renderer &) = delete;
    ~Renderer();
    void initialize(const Scene &, const char *shaderFile, WGPUBackendType backend,
                    WGPUChainedStruct *nativeWindow = nullptr, uint32_t outputWidth = width,
                    uint32_t outputHeight = height);
    bool draw(const Camera &, Path path, bool rebuildShadows = false, uint32_t poseIndex = 0);
    bool drawLive(const Camera &, const std::vector<float> &matrices, const Sprites::Frame &sprites);
    void addSpriteImage(const Sprites::Image &);
    // Standalone transparent pass. The first alphaCount vertices are sorted by VfxSystem.
    struct ParticleVertex
    {
        float position[3], coord[2], tint[4], softness;
    };
    static constexpr uint32_t maxParticleVertices = 393216, atlasBytes = 64 * 8192 * 4;
    void initializeParticles(const char *shaderFile, WGPUBackendType backend = WGPUBackendType_Undefined,
                             WGPUDevice shared = nullptr, uint32_t w = width, uint32_t h = height);
    WGPUTextureView particleOutput() const { return color; }
    // Where a separate pass draws particles after initializeParticles.
    struct ParticleTarget
    {
        WGPUDevice device;
        WGPUQueue queue;
        WGPUTextureView color, depth;
        WGPUTextureFormat format;
        uint32_t width, height;
    };
    ParticleTarget particleTarget() const { return {device, queue, color, stageDepth, colorFormat, stageWidth, stageHeight}; }
    std::shared_ptr<void> programs; // what EffectProgram.cpp keeps for this device
    struct SpatialInstance
    {
        float data[20], kind;
    };
    struct StageCamera
    {
        float vp[16], inverse[16], eye[4], room[4], sun[4];
        float sunlight[4]{1.85f, 1.72f, 1.53f, 0}, ambient[4]{.16f,.18f,.22f,0};
        float lamps[4][4]{{-1.4f,.74f,1.1f,4}}, radiance[4][4]{{.4f,1.6f,4,0}};
        float lightMatrix[16]{};
    };
    struct ParticleStage : StageCamera
    {
        std::vector<SpatialInstance> instances;
    };
    void drawParticles(const float *projection, const ParticleVertex *data, uint32_t count,
                       uint32_t alphaCount, const uint8_t *atlas, uint32_t bytes, bool editorBackground = false,
                       const ParticleStage *stage = nullptr);
    // Same light budget and cone convention as DirectLightingGLSL.hpp.
    struct LocalLight
    {
        float positionRange[4]{}, colorIntensity[4]{}, directionOuter[4]{0, -1, 0, -1};
        float innerCosine{1}, padding[3]{};
    };
    struct Lighting
    {
        LocalLight lights[32];
        uint32_t count{}, disableShadows{}, captureLinear{}, padding{};
    };
    void setLighting(const Lighting &);
    enum class Effect
    {
        Occlusion,
        Bloom,
        Correction,
        Fog,
        Custom
    };
    struct PostSettings
    {
        float correction[4]{1.02f, .99f, 1.39f};
        float bloom[4]{.81f, .85f};
        float occlusion[4]{.85f, .026f, 1.23f};
        float fog[4]{72, .009f, 12, .16f};
        float colorOpacity[4]{.26f, .34f, .38f, .8f};
        float blur[4]{72, 240, 1, 1};
    };
    struct PostPass
    {
        Effect effect;
        PostSettings settings{};
        std::string body{};
    };
    void setPostProcess(const char *shader, const std::vector<PostPass> &passes);
    static std::vector<PostPass> studyPasses();
    void wait();
    void profileCombat(const Camera &);
    const char *presentationMode() const
    {
        switch (config.presentMode)
        {
        case WGPUPresentMode_Mailbox:
            return "Mailbox";
        case WGPUPresentMode_Immediate:
            return "Immediate";
        default:
            return "FIFO";
        }
    }
    std::vector<uint8_t> capture();
    uint32_t visibleIndices();
#if defined(__ANDROID__) && defined(CANIS_ANDROID_RENDER_HEIGHT)
    static constexpr uint32_t height = CANIS_ANDROID_RENDER_HEIGHT, width = height * 16 / 9;
#else
    static constexpr uint32_t width = 1280, height = 720;
#endif

  private:
    std::vector<std::function<void()>> cleanup;
    template <class T> T own(T value, void (*release)(T))
    {
        if (!value)
            throw std::runtime_error("WebGPU resource creation failed");
        cleanup.emplace_back([=] { release(value); });
        return value;
    }
    void initializeDevice(WGPUBackendType, WGPUChainedStruct *, uint32_t, uint32_t);
    WGPUShaderModule loadShader(const char *);
    WGPUShaderModule compileShader(const char *);
    WGPURenderPipeline particlePipelines[2]{};
    WGPUBindGroup particleGroups[2]{};
    WGPUBuffer particleVertices{}, projectionBuffer{};
    // Borrow the viewport attachments for the duration of its render pass.
    bool liveStage = false;
    uint32_t stageWidth = width, stageHeight = height;
    WGPUTexture particleAtlas{}, stageCopy{}, stageZ{}, opaqueZ{};
    WGPUTextureView stageDepth{}, casterDepth{}, casterOpacity{};
    WGPUBuffer castCamera{};
    WGPURenderPipeline casterPipeline{}, receiverPipeline{}, hazePipeline{};
    WGPUBindGroup casterGroup{}, receiverGroup{}, hazeGroup{};
    void drawHeat(WGPUCommandEncoder, const ParticleStage &);
    WGPUBuffer stageCamera{}, stageInstances{};
    WGPURenderPipeline stagePipeline{}, spatialPipeline{}, meshPipeline{};
    WGPUBindGroup stageGroup{}, spatialGroup{}, meshGroup{};
    void initializeStage(WGPUShaderModule, WGPUTextureView, WGPUSampler);
    void drawStage(WGPUCommandEncoder, const ParticleStage &);
    WGPUInstance instance{};
    WGPUSurface surface{};
    WGPUSurfaceConfiguration config = WGPU_SURFACE_CONFIGURATION_INIT;
    WGPUTextureFormat colorFormat = WGPUTextureFormat_RGBA8Unorm;
    bool immediateRequested = false;
    // The descriptor is reused when the drawable is resized.
    WGPUSurfaceConfigurationExtras pacing{};
    std::string selectedAdapter;
    WGPUDevice device{};
    WGPUQueue queue{};
    std::vector<Sprites::Frame> spriteFrames;
    WGPURenderPipeline spritePipelines[2]{};
    WGPUSampler spriteSampler[2]{};
    std::vector<WGPUBindGroup> spriteGroups[2];
    WGPUBuffer spriteVertices{}, spriteIndices{};
    WGPURenderPipeline spritePipeline(WGPUShaderModule, bool useDepth, bool particles = false,
                                      bool additive = false, bool withIds = false);
    void uploadSprites(const Sprites::Frame &);
    void renderSprites(WGPURenderPassEncoder, const Sprites::Frame &, int depthFilter = -1);
    struct PostStage
    {
        WGPURenderPipeline pipeline{};
        WGPUBindGroup group{}, groups[20]{};
        WGPUBuffer uniform{};
        PostPass pass{};
    };
    std::vector<PostStage> postStages;
    std::array<WGPURenderPipeline, 20> postPipelines{};
    size_t activeStages{};
    WGPUTexture postSource{}, postTarget{}; // Owned by the renderer alongside the post-process views.
    WGPUTextureView postColors[2]{}, postDepth{};
    WGPUSampler postLinear{}, postNearest{};
    WGPUShaderModule postModule{};
    uint32_t postWidth = width, postHeight = height;
    void composite(WGPUCommandEncoder, const Camera &, const Sprites::Frame *,
                   const float *inverseProjection = nullptr, const float *inverseView = nullptr,
                   size_t first = 0, size_t end = size_t(-1)); // some of the passes
    WGPUBuffer lighting{};
    WGPUBuffer vertices{}, indices{}, camera{}, nearCamera{}, compact{}, args{};
    WGPUTexture target{};
    WGPUTextureView color{}, depth{}, shadow{}, nearShadow{};
    WGPURenderPipeline mainPipeline{}, sunPipeline{}, skyPipeline{};
    WGPUComputePipeline culling{};
    WGPUBindGroup mainGroup{}, skyGroup{}, sunGroup{}, nearGroup{}, computeGroup{};
    std::vector<Object> objects;
    uint32_t indexCount{};
    struct SkinBatch
    {
        uint32_t first{};
        WGPUBindGroup group{};
        uint32_t count{};
    };
    std::vector<SkinBatch> batches;
    WGPURenderBundle recordBundle(bool sun, bool closeRange = false);
    WGPURenderBundle sunBundle{}, nearBundle{}, mainBundle{};
    uint32_t skinIndexCount{};
    WGPUBuffer skinVertices{}, skinIndices{}, depthVertices{}, depthIndices{};
    WGPUTexture palette{};
    WGPUIndexFormat skinFormat{}, depthFormat{};
    WGPURenderPipeline skinPipeline{}, skinSunPipeline{};
    WGPUBindGroup skinSunGroup{}, skinNearGroup{};
    std::vector<float> poses;
    uint32_t poseFloats{};
    Camera previous{};
    bool shadowReady = false;
    WGPUBuffer buffer(size_t bytes, WGPUBufferUsage usage, const void *data = nullptr);
    WGPUTexture texture(uint32_t w, uint32_t h, WGPUTextureFormat format, WGPUTextureUsage usage,
                        uint32_t levels = 1);
    WGPUTextureView view(WGPUTexture);
    WGPURenderPipeline pipeline(WGPUShaderModule, bool sun, bool skinned = false, bool sky = false);
    void submit(WGPUCommandEncoder);
    WGPUQuerySet timestamps{};
    static constexpr uint32_t timingFrames = 240, timestampsPerFrame = 6;
    uint32_t timingIndex{};
    bool profiling = false;
    std::vector<uint8_t> readback(bool image, WGPUBuffer source = nullptr, size_t sourceBytes = 0);
};
} // namespace Canis::WebGPU
