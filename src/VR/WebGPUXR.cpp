#include "WebGPUXR.hpp"
#include "EditorGPU.hpp"
#include <stdexcept>
#include <webgpu/wgpu.h>

namespace Canis::VR::GPU
{
#ifdef CANIS_XR_VULKAN
extern "C" bool canis_vrs_supported(WGPUDevice);
#endif
bool SupportsRates()
{
#ifdef CANIS_XR_VULKAN
    return canis_vrs_supported(WebGPU::editorDevice());
#else
    return false;
#endif
}
namespace
{
WGPUTexture texture{};
WGPURenderPipeline preview{}, headset{};
WGPUQueue queue{};
WGPUBuffer fadeBuffer{};
WGPUSampler linearSampler{};
unsigned width{}, height{};

WGPURenderPipeline Pipeline(WGPUTextureFormat format, bool srgb)
{
    // Game colors are already display encoded. Decode once when writing
    // an sRGB attachment, since hardware performs the inverse conversion.
    WGPUShaderSourceWGSL code = WGPU_SHADER_SOURCE_WGSL_INIT;
    code.code = {R"(
struct Vertex { @builtin(position) p: vec4f, @location(0) uv: vec2f }
@vertex fn vs(@builtin(vertex_index) i: u32) -> Vertex {
    let uv = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
    return Vertex(vec4f(uv * vec2f(2,-2) + vec2f(-1,1),0,1), uv);
}
@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var<uniform> brightness: f32;
@group(0) @binding(2) var linearSampler: sampler;
fn sampleEye(uv: vec2f) -> vec3f {
    return textureSampleLevel(source, linearSampler, uv, 0.).rgb * brightness;
}
@fragment fn preview(v: Vertex) -> @location(0) vec4f { return vec4f(sampleEye(v.uv), 1); }
@fragment fn headset(v: Vertex) -> @location(0) vec4f {
    let c = sampleEye(v.uv);
    return vec4f(select(pow((c + 0.055) / 1.055, vec3f(2.4)), c / 12.92, c <= vec3f(0.04045)), 1);
}
)",
                 WGPU_STRLEN};
    WGPUShaderModuleDescriptor shader = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    shader.nextInChain = &code.chain;
    auto device = WebGPU::editorDevice();
    auto module = wgpuDeviceCreateShaderModule(device, &shader);
    WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
    color.format = format;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = {srgb ? "headset" : "preview", WGPU_STRLEN};
    fragment.targetCount = 1;
    fragment.targets = &color;
    WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.vertex.module = module;
    desc.vertex.entryPoint = {"vs", WGPU_STRLEN};
    desc.fragment = &fragment;
    auto pipeline = wgpuDeviceCreateRenderPipeline(device, &desc);
    wgpuShaderModuleRelease(module);
    return pipeline;
}

void Draw(WGPUCommandEncoder encoder, WGPURenderPipeline pipeline, WGPUTextureView output,
          WGPUTextureView source, unsigned index, bool spectator)
{
    WGPUBindGroupEntry entries[3] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    entries[0].textureView = source;
    entries[1].binding = 1;
    entries[1].buffer = fadeBuffer;
    entries[1].size = sizeof(float);
    WGPUBindGroupDescriptor bindings = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bindings.layout = wgpuRenderPipelineGetBindGroupLayout(pipeline, 0);
    entries[2].binding = 2;
    entries[2].sampler = linearSampler;
    bindings.entryCount = 3;
    bindings.entries = entries;
    auto group = wgpuDeviceCreateBindGroup(WebGPU::editorDevice(), &bindings);
    WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    color.view = output;
    color.loadOp = spectator && index ? WGPULoadOp_Load : WGPULoadOp_Clear;
    color.storeOp = WGPUStoreOp_Store;
    WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments = &color;
    auto render = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
    if (spectator)
        wgpuRenderPassEncoderSetViewport(render, index * width / 2, 0, width / 2, height, 0, 1);
    wgpuRenderPassEncoderSetPipeline(render, pipeline);
    wgpuRenderPassEncoderSetBindGroup(render, 0, group, 0, nullptr);
    wgpuRenderPassEncoderDraw(render, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(render);
    wgpuRenderPassEncoderRelease(render);
    wgpuBindGroupRelease(group);
    wgpuBindGroupLayoutRelease(bindings.layout);
}
} // namespace

void Start(unsigned w, unsigned h)
{
    auto device = WebGPU::editorDevice();
    if (!device || mirror)
        throw std::runtime_error("Invalid WebGPU XR session");
    width = w;
    height = h;
    queue = wgpuDeviceGetQueue(device);
    WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.size = {w, h, 1};
    desc.format = WGPUTextureFormat_RGBA8Unorm;
    desc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    texture = wgpuDeviceCreateTexture(device, &desc);
    mirror = reinterpret_cast<uintptr_t>(wgpuTextureCreateView(texture, nullptr));
    WGPUBufferDescriptor buffer = WGPU_BUFFER_DESCRIPTOR_INIT;
    buffer.size = sizeof(float);
    buffer.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    fadeBuffer = wgpuDeviceCreateBuffer(device, &buffer);
    WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sampler.minFilter = sampler.magFilter = WGPUFilterMode_Linear;
    linearSampler = wgpuDeviceCreateSampler(device, &sampler);
    preview = Pipeline(desc.format, false);
}

void Submit(uint64_t source, unsigned index, float fade)
{
    if (!source || index > 1)
        throw std::runtime_error("Invalid WebGPU XR eye");
    const float brightness = 1.f - fade;
    wgpuQueueWriteBuffer(queue, fadeBuffer, 0, &brightness, sizeof(float));
    auto encoder = wgpuDeviceCreateCommandEncoder(WebGPU::editorDevice(), nullptr);
    auto input = reinterpret_cast<WGPUTextureView>(source);
    if (attachment)
    {
        if (!headset)
            headset =
                Pipeline(bgra ? WGPUTextureFormat_BGRA8UnormSrgb : WGPUTextureFormat_RGBA8UnormSrgb, true);
        Draw(encoder, headset, static_cast<WGPUTextureView>(attachment), input, index, false);
    }
    Draw(encoder, preview, reinterpret_cast<WGPUTextureView>(mirror), input, index, true);
    auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(queue, 1, &commands);
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
}

void Stop()
{
    if (headset)
        wgpuRenderPipelineRelease(headset);
    if (preview)
        wgpuRenderPipelineRelease(preview);
    if (mirror)
        wgpuTextureViewRelease(reinterpret_cast<WGPUTextureView>(mirror));
    if (texture)
        wgpuTextureRelease(texture);
    if (linearSampler) wgpuSamplerRelease(linearSampler);
    linearSampler = nullptr;
    if (fadeBuffer)
        wgpuBufferRelease(fadeBuffer);
    if (queue)
        wgpuQueueRelease(queue);
    headset = preview = nullptr;
    mirror = 0;
    texture = nullptr;
    fadeBuffer = nullptr;
    queue = nullptr;
    attachment = nullptr;
}
} // namespace Canis::VR::GPU
