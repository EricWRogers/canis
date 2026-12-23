#pragma once
#include "Renderer.hpp"
#include <cstdint>
#include <memory>
#include <vector>
#include <webgpu/wgpu.h>

namespace Canis::WebGPU
{
struct ViewportVertex
{
    float position[3], color[3];
    uint32_t id;
    float alpha = 1;
};
struct ViewportLight
{
    float positionRange[4], colorIntensity[4], directionOuter[4], cone[4];
};
struct ViewportCamera
{
    float vp[16], eyeSpacing[4], light[4], sun[4], ambient[4];
    float shadowVP[2][16];
    uint32_t lightCount, cascades, shadowSize;
    float softness, viewDepth[4], ranges[4], scale[4];
    ViewportLight lights[32];
};
struct ViewportFrame
{
    ViewportCamera camera{};
    WGPUColor clear{};
    float inverseProjection[16]{}, inverseView[16]{};
    std::vector<Renderer::PostPass> effects;
    std::vector<ViewportVertex> vertices;
    // Opaque indices first, followed by sorted alpha batches. Debug lines
    // occupy the tail of the vertex buffer and never write selection IDs.
    std::vector<uint32_t> indices;
    std::vector<uint32_t> shadowIndices;
    struct AlphaBatch { uint32_t first, count; bool depthWrite; };
    std::vector<AlphaBatch> alpha;
    uint32_t depthLineVertices = 0, overlayVertices = 0;
};
// The two cameras can be visible simultaneously. Their images and ID buffers
// must stay independent until ImGui submits all panels.
class EditorViewport
{
    std::unique_ptr<Renderer> post;
    WGPUDevice device{};
    WGPUQueue queue{};
    enum Pass { Opaque, Alpha, AlphaDepth, Grid, DepthLines, Overlay, Shadow, PassCount };
    WGPURenderPipeline pipelines[PassCount]{};
    WGPUBindGroup groups[PassCount]{};
    WGPUBuffer uniform{}, vertices{}, indices{}, casters{};
    WGPUTexture shadowMap{};
    WGPUTextureView shadowArray{}, slices[2]{};
    uint32_t mapSize{}, layers{};
    void prepareShadows(uint32_t size, uint32_t count);
    void releaseShadows();
    WGPUTexture color{}, depth{}, ids{};
    WGPUTextureView colorView{}, depthView{}, idView{};
    uint32_t width{}, height{};
    void init(WGPUDevice);
    void resize(uint32_t, uint32_t);
    void releaseTargets();
    void submit(WGPUCommandEncoder);
    void upload(WGPUBuffer &, WGPUBufferUsage, const void *, size_t);

  public:
    EditorViewport() = default;
    EditorViewport(const EditorViewport &) = delete;
    EditorViewport &operator=(const EditorViewport &) = delete;
    ~EditorViewport();
    uint64_t draw(WGPUDevice, uint32_t, uint32_t, const ViewportFrame &);
    uint32_t pick(uint32_t x, uint32_t y);
};
uint64_t drawViewport(bool scene, uint32_t width, uint32_t height, const ViewportFrame &frame);
uint32_t pickViewport(uint32_t x, uint32_t y);
} // namespace Canis::WebGPU
