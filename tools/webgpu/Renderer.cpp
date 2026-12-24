#include "Renderer.hpp"
#ifdef CANIS_EMBED_PARTICLES
#include "PlayerParticles.hpp"
#endif
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
namespace Canis::WebGPU
{
namespace
{
// Opaque depth needs positions and skin influences only. Keep seams for
// lighting and UVs in the color pass, but share their exact depth vertices.
struct DepthVertex
{
    float position[3], joints[4], weights[4];
};
static_assert(sizeof(DepthVertex) == 44);

WGPUStringView str(const char *s)
{
    return {s, WGPU_STRLEN};
}
std::string text(WGPUStringView s)
{
    return s.data ? std::string(s.data, s.length == WGPU_STRLEN ? strlen(s.data) : s.length) : "";
}
WGPUBindGroupEntry binding(uint32_t slot, WGPUBuffer b)
{
    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
    e.binding = slot;
    e.buffer = b;
    e.size = wgpuBufferGetSize(b);
    return e;
}
WGPUBindGroupEntry binding(uint32_t slot, WGPUTextureView v)
{
    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
    e.binding = slot;
    e.textureView = v;
    return e;
}
WGPUBindGroupEntry binding(uint32_t slot, WGPUSampler s)
{
    WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
    e.binding = slot;
    e.sampler = s;
    return e;
}
} // namespace
Renderer::~Renderer()
{
    programs.reset(); // before the device it uses
    for (auto i = cleanup.rbegin(); i != cleanup.rend(); ++i)
        (*i)();
}
WGPUBuffer Renderer::buffer(size_t bytes, WGPUBufferUsage usage, const void *data)
{
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = bytes;
    d.usage = usage;
    if (data)
        d.usage |= WGPUBufferUsage_CopyDst;
    auto result = own(wgpuDeviceCreateBuffer(device, &d), wgpuBufferRelease);
    if (data)
        wgpuQueueWriteBuffer(queue, result, 0, data, bytes);
    return result;
}
WGPUTexture Renderer::texture(uint32_t w, uint32_t h, WGPUTextureFormat format, WGPUTextureUsage usage,
                              uint32_t levels)
{
    WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
    d.size = {w, h, 1};
    d.format = format;
    d.usage = usage;
    d.mipLevelCount = levels;
    return own(wgpuDeviceCreateTexture(device, &d), wgpuTextureRelease);
}
WGPUTextureView Renderer::view(WGPUTexture t)
{
    return own(wgpuTextureCreateView(t, nullptr), wgpuTextureViewRelease);
}
WGPURenderPipeline Renderer::pipeline(WGPUShaderModule module, bool sun, bool skinned, bool sky)
{
    WGPUVertexAttribute attributes[6];
    WGPUVertexFormat formats[] = {WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32x3,
                                  WGPUVertexFormat_Float32x2, WGPUVertexFormat_Float32x4,
                                  WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32x4};
    size_t offsets[] = {offsetof(Vertex, position),   offsetof(Vertex, normal),
                        offsetof(Vertex, uv),         offsetof(Vertex, color),
                        offsetof(SkinVertex, joints), offsetof(SkinVertex, weights)};
    for (unsigned i = 0; i < 6; ++i)
    {
        attributes[i] = WGPU_VERTEX_ATTRIBUTE_INIT;
        attributes[i].format = formats[i];
        attributes[i].offset = offsets[i];
        attributes[i].shaderLocation = i;
    }
    WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    layout.arrayStride = skinned ? sizeof(SkinVertex) : sizeof(Vertex);
    layout.attributeCount = skinned ? 6 : sun ? 1 : 4;
    if (sun && skinned)
    {
        layout.arrayStride = sizeof(DepthVertex);
        layout.attributeCount = 3;
        attributes[1] = attributes[4];
        attributes[2] = attributes[5];
        attributes[1].offset = offsetof(DepthVertex, joints);
        attributes[2].offset = offsetof(DepthVertex, weights);
    }
    layout.attributes = attributes;
    WGPUColorTargetState output = WGPU_COLOR_TARGET_STATE_INIT;
    output.format = colorFormat;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = str(skinned ? "skinShade" : "shade");
    fragment.targetCount = 1;
    fragment.targets = &output;
    WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
    z.format = WGPUTextureFormat_Depth32Float;
    z.depthWriteEnabled = WGPUOptionalBool_True;
    z.depthCompare = WGPUCompareFunction_Less;
    if (sun)
    {
        z.depthBias = 1;
        z.depthBiasSlopeScale = 1.1f;
    }
    WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    d.vertex.module = module;
    d.vertex.entryPoint = str(skinned ? (sun ? "skinDepth" : "skinVertex") : (sun ? "sunDepth" : "vertex"));
    d.vertex.bufferCount = 1;
    d.vertex.buffers = &layout;
    if (sky)
    {
        d.vertex.entryPoint = str("skyVertex");
        d.vertex.bufferCount = 0;
        d.vertex.buffers = nullptr;
        fragment.entryPoint = str("skyFragment");
        z.depthCompare = WGPUCompareFunction_LessEqual;
        z.depthWriteEnabled = WGPUOptionalBool_False;
    }
    d.fragment = sun ? nullptr : &fragment;
    d.depthStencil = &z;
    d.primitive.cullMode = WGPUCullMode_Back;
    return own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
}

WGPURenderPipeline Renderer::spritePipeline(WGPUShaderModule module, bool useDepth, bool particles,
                                            bool additive, bool withIds)
{
    WGPUVertexAttribute attrs[4];
    const WGPUVertexFormat formats[] = {WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32x4,
                                        WGPUVertexFormat_Float32x2, WGPUVertexFormat_Float32};
    const size_t offsets[] = {offsetof(Sprite, clip), offsetof(Sprite, color), offsetof(Sprite, uv),
                              offsetof(Sprite, sdf)};
    for (uint32_t i = 0; i < 4; ++i)
    {
        attrs[i] = WGPU_VERTEX_ATTRIBUTE_INIT;
        attrs[i].format = formats[i];
        attrs[i].offset = offsets[i];
        attrs[i].shaderLocation = i;
    }
    if (particles)
    {
        attrs[0].format = WGPUVertexFormat_Float32x3;
        attrs[1].format = WGPUVertexFormat_Float32x2;
        attrs[2].format = WGPUVertexFormat_Float32x4;
        attrs[1].offset = offsetof(ParticleVertex, coord);
        attrs[2].offset = offsetof(ParticleVertex, tint);
        attrs[3].offset = offsetof(ParticleVertex, softness);
    }
    WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    layout.arrayStride = particles ? sizeof(ParticleVertex) : sizeof(Sprite);
    layout.attributeCount = 4;
    layout.attributes = attrs;
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.color.dstFactor = additive ? WGPUBlendFactor_One : WGPUBlendFactor_OneMinusSrcAlpha;
    WGPUColorTargetState output = WGPU_COLOR_TARGET_STATE_INIT;
    output.format = colorFormat;
    output.blend = &blend;
    WGPUColorTargetState targets[] = {output, WGPU_COLOR_TARGET_STATE_INIT};
    targets[1].format = WGPUTextureFormat_R32Uint;
    targets[1].writeMask = WGPUColorWriteMask_None;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = str(particles ? "particleFragment" : "spriteFragment");
    fragment.targetCount = withIds ? 2 : 1;
    fragment.targets = targets;
    WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
    z.format = WGPUTextureFormat_Depth32Float;
    z.depthWriteEnabled = useDepth ? WGPUOptionalBool_True : WGPUOptionalBool_False;
    z.depthCompare = useDepth ? WGPUCompareFunction_Less : WGPUCompareFunction_Always;
    WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    d.vertex.module = module;
    d.vertex.entryPoint = str(particles ? "particleVertex" : "spriteVertex");
    d.vertex.bufferCount = 1;
    d.vertex.buffers = &layout;
    d.fragment = &fragment;
    d.depthStencil = particles ? nullptr : &z;
    return own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
}

void Renderer::addSpriteImage(const Sprites::Image &image)
{
    auto tex = texture(image.width, image.height, WGPUTextureFormat_RGBA8Unorm,
                       WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
    WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture = tex;
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = image.width * 4;
    layout.rowsPerImage = image.height;
    WGPUExtent3D extent{image.width, image.height, 1};
    wgpuQueueWriteTexture(queue, &dst, image.pixels.data(), image.pixels.size(), &layout, &extent);
    const WGPUBindGroupEntry entries[] = {binding(1, view(tex)), binding(2, spriteSampler[image.nearest])};
    for (int layer = 0; layer < 2; ++layer)
    {
        WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout =
            own(wgpuRenderPipelineGetBindGroupLayout(spritePipelines[layer], 0), wgpuBindGroupLayoutRelease);
        group.entryCount = 2;
        group.entries = entries;
        spriteGroups[layer].push_back(own(wgpuDeviceCreateBindGroup(device, &group), wgpuBindGroupRelease));
    }
}

void Renderer::uploadSprites(const Sprites::Frame &frame)
{
    if (frame.vertices.size() > 65536)
        throw std::runtime_error("Exceeded preview sprite budget");
    if (!frame.vertices.empty())
        wgpuQueueWriteBuffer(queue, spriteVertices, 0, frame.vertices.data(),
                             frame.vertices.size() * sizeof(Sprite));
}

void Renderer::renderSprites(WGPURenderPassEncoder pass, const Sprites::Frame &frame, int depthFilter)
{
    if (frame.batches.empty())
        return;
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, spriteVertices, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderSetIndexBuffer(pass, spriteIndices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
    for (auto &batch : frame.batches)
    {
        if (depthFilter >= 0 && batch.depth != uint32_t(depthFilter))
            continue;
        wgpuRenderPassEncoderSetPipeline(pass, spritePipelines[batch.depth]);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, spriteGroups[batch.depth].at(batch.image), 0, nullptr);
        wgpuRenderPassEncoderDrawIndexed(pass, (batch.count / 4) * 6, 1, 0, int32_t(batch.first), 0);
    }
}

void Renderer::initializeDevice(WGPUBackendType backend, WGPUChainedStruct *nativeWindow,
                                uint32_t outputWidth, uint32_t outputHeight)
{
    if (device)
        throw std::runtime_error("Renderer already initialized");
    WGPUInstanceDescriptor instanceDesc = WGPU_INSTANCE_DESCRIPTOR_INIT;
    // Do not let the optional GLES backend bind EGL while Canis already
    // has its own GL context current on this thread.
    WGPUInstanceExtras extras{};
    if (backend != WGPUBackendType_Undefined)
    {
        extras.chain.sType = WGPUSType(WGPUSType_InstanceExtras);
        extras.flags = WGPUInstanceFlag_Default;
        extras.backends = backend == WGPUBackendType_Vulkan  ? WGPUInstanceBackend_Vulkan
                          : backend == WGPUBackendType_Metal ? WGPUInstanceBackend_Metal
                          : backend == WGPUBackendType_D3D12 ? WGPUInstanceBackend_DX12
                                                             : WGPUInstanceBackend_GL;
        instanceDesc.nextInChain = &extras.chain;
    }
    instance = own(wgpuCreateInstance(&instanceDesc), wgpuInstanceRelease);
    WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    if (nativeWindow)
    {
        // wgpu-native can abort inside createSurface when the Vulkan loader
        // has no ICD. Count adapters first so the player can retry on DXGI.
        if (backend == WGPUBackendType_Vulkan && !wgpuInstanceEnumerateAdapters(instance, nullptr, nullptr))
            throw std::runtime_error("No Vulkan adapters available");
        WGPUSurfaceDescriptor d = WGPU_SURFACE_DESCRIPTOR_INIT;
        d.nextInChain = nativeWindow;
        surface = own(wgpuInstanceCreateSurface(instance, &d), wgpuSurfaceRelease);
        options.compatibleSurface = surface;
    }
    options.powerPreference = WGPUPowerPreference_HighPerformance;
    options.backendType = backend;
    WGPUAdapter selected = nullptr;
    WGPURequestAdapterCallbackInfo ac = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    ac.mode = WGPUCallbackMode_AllowSpontaneous;
    ac.userdata1 = &selected;
    ac.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView msg, void *out,
                     void *) {
        if (status != WGPURequestAdapterStatus_Success)
            std::cerr << text(msg) << '\n';
        *static_cast<WGPUAdapter *>(out) = adapter;
    };
    // wgpu-native resolves adapter and device requests synchronously.
    wgpuInstanceRequestAdapter(instance, &options, ac);
    auto adapter = own(selected, wgpuAdapterRelease);
    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success)
        throw std::runtime_error("Missing adapter info");
    std::cout << "Adapter " << text(info.device) << " " << text(info.description)
              << " backend=" << int(info.backendType) << " type=" << int(info.adapterType) << std::endl;
    selectedAdapter = text(info.device);
    if (selectedAdapter.empty()) selectedAdapter = text(info.description);
    [[maybe_unused]] const bool software = info.adapterType == WGPUAdapterType_CPU;
    wgpuAdapterInfoFreeMembers(info);
#if defined(_WIN32) && !defined(CANIS_XR_VULKAN)
    const char *requested = std::getenv("CANIS_WEBGPU_BACKEND");
    if (nativeWindow && backend == WGPUBackendType_Vulkan && software && (!requested || !*requested))
        throw std::runtime_error("Only software Vulkan available");
#endif
    WGPUDeviceDescriptor desc = WGPU_DEVICE_DESCRIPTOR_INIT;
    const WGPUFeatureName timestamp = WGPUFeatureName_TimestampQuery;
    if (const auto *enabled = std::getenv("CANIS_WEBGPU_PROFILE");
        !surface && enabled && std::string(enabled) == "1" && wgpuAdapterHasFeature(adapter, timestamp))
    {
        desc.requiredFeatureCount = 1;
        desc.requiredFeatures = &timestamp;
    }
    desc.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType, WGPUStringView msg,
                                                   void *, void *) {
        std::cerr << "WebGPU error: " << text(msg) << std::endl;
        std::abort();
    };
    WGPURequestDeviceCallbackInfo dc = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    dc.mode = WGPUCallbackMode_AllowSpontaneous;
    dc.userdata1 = &device;
    dc.callback = [](WGPURequestDeviceStatus status, WGPUDevice value, WGPUStringView msg, void *out,
                     void *) {
        if (status != WGPURequestDeviceStatus_Success)
            std::cerr << text(msg) << '\n';
        *static_cast<WGPUDevice *>(out) = value;
    };
    wgpuAdapterRequestDevice(adapter, &desc, dc);
    own(device, wgpuDeviceRelease);
    queue = own(wgpuDeviceGetQueue(device), wgpuQueueRelease);
    if (desc.requiredFeatureCount)
    {
        WGPUQuerySetDescriptor q = WGPU_QUERY_SET_DESCRIPTOR_INIT;
        q.type = WGPUQueryType_Timestamp;
        q.count = timingFrames * timestampsPerFrame;
        timestamps = own(wgpuDeviceCreateQuerySet(device, &q), wgpuQuerySetRelease);
    }
    if (surface)
    {
        WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
        if (wgpuSurfaceGetCapabilities(surface, adapter, &caps) != WGPUStatus_Success)
            throw std::runtime_error("Cannot query presentation capabilities");
        colorFormat = WGPUTextureFormat_Undefined;
        for (size_t i = 0; i < caps.formatCount; ++i)
            if (caps.formats[i] == WGPUTextureFormat_BGRA8Unorm ||
                caps.formats[i] == WGPUTextureFormat_RGBA8Unorm)
            {
                colorFormat = caps.formats[i];
                break;
            }
        config.presentMode = WGPUPresentMode_Fifo;
        // Respect explicit diagnostics first, then the standalone player's
        // sync setting. FIFO stays the fallback on synchronized-only surfaces.
        const auto *mode = std::getenv("CANIS_WEBGPU_PRESENT");
        if (mode && *mode ? std::strcmp(mode, "uncapped") == 0 : immediateRequested)
        {
            // DXGI Mailbox can still wait for the desktop refresh. Immediate
            // permits tearing when the player requests immediate presentation.
#ifdef _WIN32
            constexpr auto preferred = WGPUPresentMode_Immediate;
#else
            constexpr auto preferred = WGPUPresentMode_Mailbox;
#endif
            for (size_t i = 0; i < caps.presentModeCount; ++i)
            {
                const auto candidate = caps.presentModes[i];
                if (candidate == WGPUPresentMode_Immediate || candidate == WGPUPresentMode_Mailbox)
                    config.presentMode = candidate;
                if (candidate == preferred) break;
            }
        }
        wgpuSurfaceCapabilitiesFreeMembers(caps);
        if (colorFormat == WGPUTextureFormat_Undefined)
            throw std::runtime_error("Surface lacks an 8-bit unorm target");
        if (immediateRequested && config.presentMode != WGPUPresentMode_Fifo)
        {
            // Only request additional swapchain buffering for uncapped Vulkan
            // players on Windows. The driver may clamp the requested depth.
            unsigned latency = 2;
#ifdef _WIN32
            if (backend == WGPUBackendType_Vulkan) latency = 4;
#endif
            if (const char *value = std::getenv("CANIS_WEBGPU_FRAME_LATENCY"))
            {
                if (value[0] >= '1' && value[0] <= '6' && !value[1])
                    latency = unsigned(value[0] - '0');
                else std::cerr << "Ignoring invalid CANIS_WEBGPU_FRAME_LATENCY (expected 1 to 6)\n";
            }
            pacing.chain.sType = WGPUSType(WGPUSType_SurfaceConfigurationExtras);
            pacing.desiredMaximumFrameLatency = latency;
            config.nextInChain = &pacing.chain;
            std::cout << "Requested surface frame latency: " << latency << std::endl;
        }
        config.device = device;
        config.width = outputWidth;
        config.height = outputHeight;
        config.format = colorFormat;
        std::cout << "Presentation mode: " << presentationMode() << std::endl;
        wgpuSurfaceConfigure(surface, &config);
        cleanup.emplace_back([this] { wgpuSurfaceUnconfigure(surface); });
    }
}

WGPUShaderModule Renderer::loadShader(const char *shaderFile)
{
    std::ifstream f(shaderFile);
    if (!f)
        throw std::runtime_error("Cannot read shader file");
    std::string source((std::istreambuf_iterator<char>(f)), {});
    return compileShader(source.c_str());
}
WGPUShaderModule Renderer::compileShader(const char *source)
{
    WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
    wgsl.code = str(source);
    WGPUShaderModuleDescriptor sm = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sm.nextInChain = &wgsl.chain;
    return own(wgpuDeviceCreateShaderModule(device, &sm), wgpuShaderModuleRelease);
}

void Renderer::initialize(const Scene &scene, const char *shaderFile, WGPUBackendType backend,
                          WGPUChainedStruct *nativeWindow, uint32_t outputWidth, uint32_t outputHeight)
{
    if (outputWidth < width || outputHeight < height ||
        (!nativeWindow && (outputWidth != width || outputHeight != height)))
        throw std::runtime_error("Cannot crop benchmark target");
    initializeDevice(backend, nativeWindow, outputWidth, outputHeight);
    auto module = loadShader(shaderFile);
    mainPipeline = pipeline(module, false);
    sunPipeline = pipeline(module, true);
    WGPUComputePipelineDescriptor compute = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
    compute.compute.module = module;
    compute.compute.entryPoint = str("cull");
    culling = own(wgpuDeviceCreateComputePipeline(device, &compute), wgpuComputePipelineRelease);
    objects = scene.objects;
    indexCount = scene.header.indices;
    vertices = buffer(scene.vertices.size() * sizeof(Vertex), WGPUBufferUsage_Vertex, scene.vertices.data());
    indices = buffer(indexCount * 4, WGPUBufferUsage_Index | WGPUBufferUsage_Storage, scene.indices.data());
    auto bounds = buffer(objects.size() * sizeof(Object), WGPUBufferUsage_Storage, objects.data());
    camera = buffer(sizeof(Camera), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    compact = buffer(indexCount * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_Index);
    args = buffer(20, WGPUBufferUsage_Storage | WGPUBufferUsage_Indirect | WGPUBufferUsage_CopySrc);
    if (!surface)
    {
        target = texture(width, height, WGPUTextureFormat_RGBA8Unorm,
                         WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc);
        color = view(target);
    }
    depth = view(texture(outputWidth, outputHeight, WGPUTextureFormat_Depth32Float,
                         WGPUTextureUsage_RenderAttachment));
    nearCamera = buffer(sizeof(Camera), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    nearShadow = view(texture(2048, 2048, WGPUTextureFormat_Depth32Float,
                              WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding));
    shadow = view(texture(2048, 2048, WGPUTextureFormat_Depth32Float,
                          WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding));
    auto upload = [&](uint32_t w, uint32_t h, std::vector<uint8_t> pixels) {
        const uint32_t levels = 1 + uint32_t(std::log2(std::max(w, h)));
        auto grid = texture(w, h, WGPUTextureFormat_RGBA8Unorm,
                            WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst, levels);
        // Build mip levels once at upload, including odd-sized source textures.
        for (uint32_t level = 0; level < levels; ++level)
        {
            WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            dst.texture = grid;
            dst.mipLevel = level;
            WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow = w * 4;
            layout.rowsPerImage = h;
            WGPUExtent3D extent{w, h, 1};
            wgpuQueueWriteTexture(queue, &dst, pixels.data(), pixels.size(), &layout, &extent);
            if (level + 1 == levels)
                break;
            uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
            std::vector<uint8_t> next(nw * nh * 4);
            for (uint32_t y = 0; y < nh; ++y)
                for (uint32_t x = 0; x < nw; ++x)
                    for (int k = 0; k < 4; ++k)
                    {
                        unsigned sum = 0, n = 0;
                        for (uint32_t v = y * h / nh; v < (y + 1) * h / nh; ++v)
                            for (uint32_t u = x * w / nw; u < (x + 1) * w / nw; ++u)
                            {
                                sum += pixels[(v * w + u) * 4 + k];
                                ++n;
                            }
                        next[(y * nw + x) * 4 + k] = uint8_t((sum + n / 2) / n);
                    }
            pixels.swap(next);
            w = nw;
            h = nh;
        }
        return view(grid);
    };
    auto grid = upload(scene.header.width, scene.header.height, scene.rgba);
    WGPUSamplerDescriptor sd = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sd.magFilter = sd.minFilter = WGPUFilterMode_Linear;
    sd.mipmapFilter = WGPUMipmapFilterMode_Linear;
    sd.addressModeU = sd.addressModeV = WGPUAddressMode_Repeat;
    auto filtering = own(wgpuDeviceCreateSampler(device, &sd), wgpuSamplerRelease);
    sd.addressModeU = sd.addressModeV = WGPUAddressMode_ClampToEdge;

    auto group = [&](WGPUBindGroupLayout l, std::initializer_list<WGPUBindGroupEntry> entries) {
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = own(l, wgpuBindGroupLayoutRelease);
        d.entryCount = entries.size();
        d.entries = entries.begin();
        return own(wgpuDeviceCreateBindGroup(device, &d), wgpuBindGroupRelease);
    };
    static_assert(sizeof(Lighting) == 32 * 64 + 16);
    lighting = buffer(sizeof(Lighting), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    setLighting(Lighting{});
    mainGroup = group(wgpuRenderPipelineGetBindGroupLayout(mainPipeline, 0),
                      {binding(0, camera), binding(1, grid), binding(2, filtering), binding(3, shadow),
                       binding(4, nearShadow), binding(15, lighting)});
    const auto &clip = scene.combat;
    if (clip.frames)
    {
        skinPipeline = pipeline(module, false, true);
        skinSunPipeline = pipeline(module, true, true);
        poseFloats = clip.matrices * 16;
        poses = clip.poses;
        // One texel per matrix column. Avoid dynamic matrix-array indexing on
        // older mobile Vulkan drivers while retaining full FP32 precision.
        palette = texture(4, clip.matrices, WGPUTextureFormat_RGBA32Float,
                          WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
        auto bones = view(palette);
        skinVertices =
            buffer(clip.vertices.size() * sizeof(SkinVertex), WGPUBufferUsage_Vertex, clip.vertices.data());
        skinNearGroup = group(wgpuRenderPipelineGetBindGroupLayout(skinSunPipeline, 0),
                              {binding(0, nearCamera), binding(9, bones)});
        skinSunGroup = group(wgpuRenderPipelineGetBindGroupLayout(skinSunPipeline, 0),
                             {binding(0, camera), binding(9, bones)});
        std::vector<WGPUTextureView> images;
        for (const auto &image : clip.images)
            images.push_back(upload(image.width, image.height, image.rgba));
        std::vector<uint32_t> combined;
        for (const auto &batch : clip.batches)
        {
            const auto &ids = batch.textures;
            float values[16]{};
            std::copy_n(batch.parameters, 8, values);
            std::copy_n(batch.weather, 4, values + 8);
            values[12] = batch.alphaCutoff;
            auto params = buffer(sizeof values, WGPUBufferUsage_Uniform, values);
            auto material = group(wgpuRenderPipelineGetBindGroupLayout(skinPipeline, 0),
                                  {binding(0, camera), binding(1, images[ids[0]]), binding(2, filtering),
                                   binding(3, shadow), binding(4, nearShadow), binding(9, bones),
                                   binding(11, images[ids[1]]), binding(12, images[ids[2]]),
                                   binding(13, images[ids[3]]), binding(14, params), binding(15, lighting)});
            batches.push_back({uint32_t(combined.size()), material, uint32_t(batch.indices.size())});
            combined.insert(combined.end(), batch.indices.begin(), batch.indices.end());
        }
        skinIndexCount = uint32_t(combined.size());
        // Narrow only indices that fit. WebGPU queue writes require 4-byte alignment.
        auto uploadIndices = [&](const std::vector<uint32_t> &source, WGPUIndexFormat &format) {
            if (*std::max_element(source.begin(), source.end()) > 65535)
            {
                format = WGPUIndexFormat_Uint32;
                return buffer(source.size() * 4, WGPUBufferUsage_Index, source.data());
            }
            format = WGPUIndexFormat_Uint16;
            std::vector<uint16_t> packed(source.begin(), source.end());
            if (packed.size() % 2)
                packed.push_back(0);
            return buffer(packed.size() * 2, WGPUBufferUsage_Index, packed.data());
        };
        skinIndices = uploadIndices(combined, skinFormat);
        std::vector<DepthVertex> positions;
        std::map<std::array<uint8_t, sizeof(DepthVertex)>, uint32_t> unique;
        std::vector<uint32_t> remap;
        for (const auto &v : clip.vertices)
        {
            DepthVertex d;
            std::copy_n(v.position, 3, d.position);
            std::copy_n(v.joints, 4, d.joints);
            std::copy_n(v.weights, 4, d.weights);
            std::array<uint8_t, sizeof(DepthVertex)> key;
            std::memcpy(key.data(), &d, sizeof d);
            auto [it, inserted] = unique.try_emplace(key, uint32_t(positions.size()));
            if (inserted)
                positions.push_back(d);
            remap.push_back(it->second);
        }
        for (auto &index : combined)
            index = remap[index];
        depthVertices =
            buffer(positions.size() * sizeof(DepthVertex), WGPUBufferUsage_Vertex, positions.data());
        depthIndices = uploadIndices(combined, depthFormat);
        std::cout << "Shadow vertices: " << positions.size() << std::endl;
        std::cout << "Combat replay: " << clip.frames << " poses, " << clip.vertices.size() << " vertices, "
                  << batches.size() << " material batches" << std::endl;
    }
    nearGroup = group(wgpuRenderPipelineGetBindGroupLayout(sunPipeline, 0), {binding(0, nearCamera)});
    sunGroup = group(wgpuRenderPipelineGetBindGroupLayout(sunPipeline, 0), {binding(0, camera)});
    computeGroup = group(
        wgpuComputePipelineGetBindGroupLayout(culling, 0),
        {binding(0, camera), binding(5, bounds), binding(6, indices), binding(7, compact), binding(8, args)});
    WGPUTextureDescriptor skyDesc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    skyDesc.format = WGPUTextureFormat_RGBA8Unorm;
    skyDesc.size = {scene.header.skySize, scene.header.skySize, 6};
    skyDesc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    auto cube = own(wgpuDeviceCreateTexture(device, &skyDesc), wgpuTextureRelease);
    WGPUTexelCopyTextureInfo skyCopy = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    skyCopy.texture = cube;
    WGPUTexelCopyBufferLayout skyLayout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    skyLayout.bytesPerRow = scene.header.skySize * 4;
    skyLayout.rowsPerImage = scene.header.skySize;
    wgpuQueueWriteTexture(queue, &skyCopy, scene.sky.data(), scene.sky.size(), &skyLayout, &skyDesc.size);
    WGPUTextureViewDescriptor cubeView = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    cubeView.dimension = WGPUTextureViewDimension_Cube;
    auto sky = own(wgpuTextureCreateView(cube, &cubeView), wgpuTextureViewRelease);
    skyPipeline = pipeline(module, false, false, true);
    skyGroup = group(wgpuRenderPipelineGetBindGroupLayout(skyPipeline, 0),
                     {binding(0, camera), binding(2, filtering), binding(10, sky)});
    spriteVertices = buffer(65536 * sizeof(Sprite), WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst);
    std::vector<uint32_t> quads;
    for (uint32_t i = 0; i < 65536; i += 4)
        quads.insert(quads.end(), {i, i + 1, i + 3, i + 1, i + 2, i + 3});
    spriteIndices = buffer(quads.size() * 4, WGPUBufferUsage_Index, quads.data());
    for (int i = 0; i < 2; ++i)
    {
        spritePipelines[i] = spritePipeline(module, i != 0);
        WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
        sampler.magFilter = sampler.minFilter = i ? WGPUFilterMode_Nearest : WGPUFilterMode_Linear;
        spriteSampler[i] = own(wgpuDeviceCreateSampler(device, &sampler), wgpuSamplerRelease);
    }
    for (const auto &image : scene.sprites.images)
        addSpriteImage(image);
    spriteFrames = scene.sprites.frames;
    if (!spriteFrames.empty())
        std::cout << "Sprites: " << spriteFrames.size() << " frames, " << scene.sprites.images.size()
                  << " textures" << std::endl;
    mainBundle = recordBundle(false);
    sunBundle = recordBundle(true);
    nearBundle = recordBundle(true, true);
}

// A bundle records only draw state. The queue updates camera and bone data
// before execution, so the same commands can draw every pose in the match.
WGPURenderBundle Renderer::recordBundle(bool sun, bool closeRange)
{
    WGPURenderBundleEncoderDescriptor desc = WGPU_RENDER_BUNDLE_ENCODER_DESCRIPTOR_INIT;
    desc.depthStencilFormat = WGPUTextureFormat_Depth32Float;
    if (!sun)
    {
        desc.colorFormatCount = 1;
        desc.colorFormats = &colorFormat;
    }
    auto encoder = wgpuDeviceCreateRenderBundleEncoder(device, &desc);
    wgpuRenderBundleEncoderSetPipeline(encoder, sun ? sunPipeline : mainPipeline);
    wgpuRenderBundleEncoderSetBindGroup(encoder, 0,
                                        closeRange ? nearGroup
                                        : sun      ? sunGroup
                                                   : mainGroup,
                                        0, nullptr);
    wgpuRenderBundleEncoderSetVertexBuffer(encoder, 0, vertices, 0, WGPU_WHOLE_SIZE);
    wgpuRenderBundleEncoderSetIndexBuffer(encoder, indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
    wgpuRenderBundleEncoderDrawIndexed(encoder, indexCount, 1, 0, 0, 0);
    if (palette)
    {
        wgpuRenderBundleEncoderSetPipeline(encoder, sun ? skinSunPipeline : skinPipeline);
        wgpuRenderBundleEncoderSetVertexBuffer(encoder, 0, sun ? depthVertices : skinVertices, 0,
                                               WGPU_WHOLE_SIZE);
        wgpuRenderBundleEncoderSetIndexBuffer(encoder, sun ? depthIndices : skinIndices,
                                              sun ? depthFormat : skinFormat, 0, WGPU_WHOLE_SIZE);
        if (sun)
        {
            // All combat albedos are opaque. The depth pass needs no material changes.
            wgpuRenderBundleEncoderSetBindGroup(encoder, 0, closeRange ? skinNearGroup : skinSunGroup, 0,
                                                nullptr);
            wgpuRenderBundleEncoderDrawIndexed(encoder, skinIndexCount, 1, 0, 0, 0);
        }
        else
            for (const auto &batch : batches)
            {
                wgpuRenderBundleEncoderSetBindGroup(encoder, 0, batch.group, 0, nullptr);
                wgpuRenderBundleEncoderDrawIndexed(encoder, batch.count, 1, batch.first, 0, 0);
            }
    }
    auto bundle = wgpuRenderBundleEncoderFinish(encoder, nullptr);
    wgpuRenderBundleEncoderRelease(encoder);
    return own(bundle, wgpuRenderBundleRelease);
}

void Renderer::submit(WGPUCommandEncoder encoder)
{
    auto command = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(queue, 1, &command);
    wgpuCommandBufferRelease(command);
    wgpuCommandEncoderRelease(encoder);
}
void Renderer::setLighting(const Lighting &settings)
{
    if (!lighting || settings.count > 32)
        throw std::runtime_error("Invalid local light list");
    wgpuQueueWriteBuffer(queue, lighting, 0, &settings, sizeof settings);
}

void Renderer::wait()
{
    wgpuDevicePoll(device, true, nullptr);
}
bool Renderer::drawLive(const Camera &frame, const std::vector<float> &matrices,
                        const Sprites::Frame &sprites)
{
    if (!palette || matrices.size() != poseFloats || poses.size() != poseFloats)
        throw std::runtime_error("Live preview requires one full palette");
    std::copy(matrices.begin(), matrices.end(), poses.begin());
    spriteFrames.resize(1);
    spriteFrames.front() = sprites;
    return draw(frame, Path::Bundle, true);
}

bool Renderer::draw(const Camera &frame, Path path, bool rebuildShadows, uint32_t poseIndex)
{
    const auto *sprites = spriteFrames.empty() ? nullptr : &spriteFrames[poseIndex % spriteFrames.size()];
    if (sprites)
        uploadSprites(*sprites);
    WGPUSurfaceTexture acquired = WGPU_SURFACE_TEXTURE_INIT;
    if (surface)
    {
        wgpuSurfaceGetCurrentTexture(surface, &acquired);
        if (acquired.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
            acquired.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
        {
            if (acquired.texture)
                wgpuTextureRelease(acquired.texture);
            if (acquired.status == WGPUSurfaceGetCurrentTextureStatus_Timeout ||
                uint32_t(acquired.status) == uint32_t(WGPUSurfaceGetCurrentTextureStatus_Occluded))
                return false;
            if (acquired.status == WGPUSurfaceGetCurrentTextureStatus_Outdated)
            {
                wgpuSurfaceConfigure(surface, &config);
                return false;
            }
            throw std::runtime_error("WebGPU surface unavailable");
        }
        color = wgpuTextureCreateView(acquired.texture, nullptr);
    }
    if (palette)
    {
        const auto offset = (poseIndex % (poses.size() / poseFloats)) * poseFloats;
        WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture = palette;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = 16 * sizeof(float);
        layout.rowsPerImage = poseFloats / 16;
        WGPUExtent3D extent{4, poseFloats / 16, 1};
        wgpuQueueWriteTexture(queue, &dst, poses.data() + offset, poseFloats * sizeof(float), &layout,
                              &extent);
        rebuildShadows = true;
    }
    wgpuQueueWriteBuffer(queue, camera, 0, &frame, sizeof frame);
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    if (path == Path::Indirect)
    {
        auto pass = wgpuCommandEncoderBeginComputePass(encoder, nullptr);
        wgpuComputePassEncoderSetPipeline(pass, culling);
        wgpuComputePassEncoderSetBindGroup(pass, 0, computeGroup, 0, nullptr);
        wgpuComputePassEncoderDispatchWorkgroups(pass, 1, 1, 1);
        wgpuComputePassEncoderEnd(pass);
        wgpuComputePassEncoderRelease(pass);
    }
    auto render = [&](bool sun, bool closeRange = false) {
        WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        attachment.view = activeStages ? postColors[0] : color;
        attachment.loadOp = WGPULoadOp_Clear;
        attachment.storeOp = WGPUStoreOp_Store;
        attachment.clearValue = {0, 0, 0, 1};
        WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        z.view = closeRange ? nearShadow : sun ? shadow : activeStages ? postDepth : depth;
        z.depthClearValue = 1;
        z.depthLoadOp = WGPULoadOp_Clear;
        z.depthStoreOp = (sun || activeStages) ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
        WGPURenderPassDescriptor d = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        d.depthStencilAttachment = &z;
        WGPUPassTimestampWrites writes = WGPU_PASS_TIMESTAMP_WRITES_INIT;
        if (profiling)
        {
            writes.querySet = timestamps;
            writes.beginningOfPassWriteIndex = timingIndex++;
            writes.endOfPassWriteIndex = timingIndex++;
            d.timestampWrites = &writes;
        }
        if (!sun)
        {
            d.colorAttachmentCount = 1;
            d.colorAttachments = &attachment;
        }
        auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &d);
        if (!sun && !activeStages && surface && (config.width != width || config.height != height))
        {
            const uint32_t x = (config.width - width) / 2, y = (config.height - height) / 2;
            wgpuRenderPassEncoderSetViewport(pass, float(x), float(y), width, height, 0, 1);
            wgpuRenderPassEncoderSetScissorRect(pass, x, y, width, height);
        }
        if (path == Path::Bundle)
            wgpuRenderPassEncoderExecuteBundles(pass, 1,
                                                closeRange ? &nearBundle
                                                : sun      ? &sunBundle
                                                           : &mainBundle);
        else
        {
            wgpuRenderPassEncoderSetPipeline(pass, sun ? sunPipeline : mainPipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 0,
                                              closeRange ? nearGroup
                                              : sun      ? sunGroup
                                                         : mainGroup,
                                              0, nullptr);
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertices, 0, WGPU_WHOLE_SIZE);
            const bool indirect = !sun && path == Path::Indirect;
            wgpuRenderPassEncoderSetIndexBuffer(pass, indirect ? compact : indices, WGPUIndexFormat_Uint32, 0,
                                                WGPU_WHOLE_SIZE);
            if (indirect)
                wgpuRenderPassEncoderDrawIndexedIndirect(pass, args, 0);
            else if (path == Path::PerMesh)
            {
                for (auto &obj : objects)
                    wgpuRenderPassEncoderDrawIndexed(pass, obj.count, 1, obj.first, 0, 0);
            }
            else
                wgpuRenderPassEncoderDrawIndexed(pass, indexCount, 1, 0, 0, 0);
            if (palette)
            {
                wgpuRenderPassEncoderSetPipeline(pass, sun ? skinSunPipeline : skinPipeline);
                wgpuRenderPassEncoderSetVertexBuffer(pass, 0, sun ? depthVertices : skinVertices, 0,
                                                     WGPU_WHOLE_SIZE);
                wgpuRenderPassEncoderSetIndexBuffer(pass, sun ? depthIndices : skinIndices,
                                                    sun ? depthFormat : skinFormat, 0, WGPU_WHOLE_SIZE);
                for (const auto &batch : batches)
                {
                    wgpuRenderPassEncoderSetBindGroup(pass, 0,
                                                      closeRange ? skinNearGroup
                                                      : sun      ? skinSunGroup
                                                                 : batch.group,
                                                      0, nullptr);
                    wgpuRenderPassEncoderDrawIndexed(pass, batch.count, 1, batch.first, 0, 0);
                }
            }
        }
        if (!sun)
        {
            wgpuRenderPassEncoderSetPipeline(pass, skyPipeline);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, skyGroup, 0, nullptr);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
            if (sprites)
                renderSprites(pass, *sprites, activeStages ? 1 : -1);
        }
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    };
    if (rebuildShadows || !shadowReady || std::memcmp(previous.sun, frame.sun, sizeof frame.sun) ||
        std::memcmp(previous.nearSun, frame.nearSun, sizeof frame.nearSun))
    {
        Camera close = frame;
        std::copy_n(frame.nearSun, 16, close.sun);
        wgpuQueueWriteBuffer(queue, nearCamera, 0, &close, sizeof close);
        render(true);
        render(true, true);
        shadowReady = true;
    }
    previous = frame;
    render(false);
    if (activeStages)
        composite(encoder, frame, sprites);
    submit(encoder);
    if (surface)
    {
        const auto result = wgpuSurfacePresent(surface);
        wgpuTextureViewRelease(color);
        color = nullptr;
        wgpuTextureRelease(acquired.texture);
        if (result != WGPUStatus_Success)
            throw std::runtime_error("WebGPU presentation failed");
        if (acquired.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
            wgpuSurfaceConfigure(surface, &config);
    }
    return true;
}
// Collect all six timestamps per frame in a separate diagnostic run.
// One readback at the end avoids serializing every frame of the benchmark.
void Renderer::profileCombat(const Camera &frame)
{
    if (!timestamps || !palette)
    {
        std::cout << "GPU timings unavailable (requires timestamp queries and combat)" << std::endl;
        return;
    }
    for (unsigned i = 0; i < 12; ++i)
        draw(frame, Path::Bundle, true, i);
    wait();
    timingIndex = 0;
    profiling = true;
    for (unsigned i = 0; i < timingFrames; ++i)
    {
        draw(frame, Path::Bundle, true, i * 2);
        if (i % 8 == 7)
            wait();
    }
    profiling = false;
    if (timingIndex != timestampsPerFrame * timingFrames)
        throw std::runtime_error("Unexpected GPU pass count");
    const auto size = sizeof(uint64_t) * timingIndex;
    auto resolved = buffer(size, WGPUBufferUsage_QueryResolve | WGPUBufferUsage_CopySrc);
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    wgpuCommandEncoderResolveQuerySet(encoder, timestamps, 0, timingIndex, resolved, 0);
    submit(encoder);
    auto raw = readback(false, resolved, size);
    std::vector<uint64_t> ticks(timingIndex);
    std::memcpy(ticks.data(), raw.data(), size);
    const double period = wgpuQueueGetTimestampPeriod(queue);
    for (unsigned pass = 0; pass < 3; ++pass)
    {
        std::vector<double> times;
        for (unsigned i = pass * 2; i < timingIndex; i += timestampsPerFrame)
            if (ticks[i + 1] > ticks[i])
                times.push_back((ticks[i + 1] - ticks[i]) * period / 1000.);
        std::sort(times.begin(), times.end());
        std::cout << "GPU "
                  << (pass == 0   ? "far"
                      : pass == 1 ? "near"
                                  : "color+HUD")
                  << " samples=" << times.size();
        if (!times.empty())
            std::cout << " median_us=" << times[times.size() / 2]
                      << " p99_us=" << times[(times.size() * 99 - 1) / 100];
        std::cout << std::endl;
    }
}

std::vector<uint8_t> Renderer::readback(bool image, WGPUBuffer source, size_t sourceBytes)
{
    if (image && surface)
        throw std::runtime_error("Capture requires an offscreen target");
    const size_t bytes = image ? width * height * 4 : source ? sourceBytes : 20;
    WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
    d.size = bytes;
    d.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    auto staging = wgpuDeviceCreateBuffer(device, &d);
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    if (image)
    {
        WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture = target;
        WGPUTexelCopyBufferInfo dst = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
        dst.buffer = staging;
        dst.layout.bytesPerRow = width * 4;
        dst.layout.rowsPerImage = height;
        WGPUExtent3D size{width, height, 1};
        wgpuCommandEncoderCopyTextureToBuffer(encoder, &src, &dst, &size);
    }
    else
        wgpuCommandEncoderCopyBufferToBuffer(encoder, source ? source : args, 0, staging, 0, bytes);
    submit(encoder);
    std::atomic<bool> ok{false};
    WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowSpontaneous;
    callback.userdata1 = &ok;
    callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView msg, void *data, void *) {
        if (status != WGPUMapAsyncStatus_Success)
            std::cerr << text(msg) << '\n';
        *static_cast<std::atomic<bool> *>(data) = status == WGPUMapAsyncStatus_Success;
    };
    wgpuBufferMapAsync(staging, WGPUMapMode_Read, 0, bytes, callback);
    wait();
    if (!ok)
    {
        wgpuBufferRelease(staging);
        throw std::runtime_error("Readback failed");
    }
    auto p = static_cast<const uint8_t *>(wgpuBufferGetConstMappedRange(staging, 0, bytes));
    std::vector<uint8_t> result(p, p + bytes);
    wgpuBufferUnmap(staging);
    wgpuBufferRelease(staging);
    return result;
}
std::vector<uint8_t> Renderer::capture()
{
    return readback(true);
}
uint32_t Renderer::visibleIndices()
{
    auto data = readback(false);
    uint32_t count;
    memcpy(&count, data.data(), 4);
    return count;
}

#include "ParticleStage.inl"
void Renderer::initializeParticles(const char *shaderFile, WGPUBackendType backend, WGPUDevice shared,
                                   uint32_t w, uint32_t h)
{
    if (!liveStage && shared)
    {
        stageWidth = w;
        stageHeight = h;
    }
    if (shared)
    {
        if (device)
            throw std::runtime_error("Renderer already initialized");
        wgpuDeviceAddRef(shared);
        device = own(shared, wgpuDeviceRelease);
        queue = own(wgpuDeviceGetQueue(device), wgpuQueueRelease);
    }
    else
        initializeDevice(backend, nullptr, width, height);
#ifdef CANIS_EMBED_PARTICLES
    auto module = shaderFile ? loadShader(shaderFile) : compileShader(playerParticles);
#else
    auto module = loadShader(shaderFile);
#endif
    if (!liveStage)
    {
        target = texture(stageWidth, stageHeight, colorFormat, WGPUTextureUsage_RenderAttachment |
                         WGPUTextureUsage_CopySrc | WGPUTextureUsage_TextureBinding);
        color = view(target);
    }
    particleVertices = buffer(maxParticleVertices * sizeof(ParticleVertex),
                              WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst);
    projectionBuffer = buffer(64, WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    particleAtlas = texture(64, atlasBytes / 256, WGPUTextureFormat_RGBA8Unorm,
                            WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst);
    WGPUSamplerDescriptor desc = WGPU_SAMPLER_DESCRIPTOR_INIT;
    desc.minFilter = desc.magFilter = WGPUFilterMode_Linear;
    auto sampler = own(wgpuDeviceCreateSampler(device, &desc), wgpuSamplerRelease);
    auto atlasView = view(particleAtlas);
    initializeStage(module, atlasView, sampler);
    const WGPUBindGroupEntry entries[] = {binding(0, projectionBuffer), binding(1, atlasView),
                                         binding(2, sampler), binding(3, stageCamera), binding(4, stageDepth)};
    for (int i = 0; i < 2; ++i)
    {
        particlePipelines[i] = spritePipeline(module, false, true, i == 1);
        WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout =
            own(wgpuRenderPipelineGetBindGroupLayout(particlePipelines[i], 0), wgpuBindGroupLayoutRelease);
        group.entries = entries;
        group.entryCount = 5;
        particleGroups[i] = own(wgpuDeviceCreateBindGroup(device, &group), wgpuBindGroupRelease);
    }
}

void Renderer::drawParticles(const float *projection, const ParticleVertex *data, uint32_t count,
                             uint32_t alphaCount, const uint8_t *atlas, uint32_t bytes, bool editorBackground,
                             const ParticleStage *stage)
{
    if (!particleVertices || !projection || count > maxParticleVertices || alphaCount > count || count % 3 ||
        alphaCount % 3 || (count && !data) || bytes > atlasBytes || bytes % (64 * 64 * 4) ||
        (bytes && !atlas))
        throw std::runtime_error("Invalid particle batch");
    for (uint32_t i = 0; i < count; ++i)
        if (data[i].softness < -1.5f && -data[i].softness - 1.5f >= float(bytes / 16384))
            throw std::runtime_error("Particle references a missing atlas row");
    if (stage && stage->instances.size() > maxParticleVertices / 6)
        throw std::runtime_error("Spatial particle limit exceeded");
    const StageCamera empty{};
    wgpuQueueWriteBuffer(queue, stageCamera, 0, stage ? static_cast<const StageCamera *>(stage) : &empty,
                         sizeof(StageCamera));
    wgpuQueueWriteBuffer(queue, projectionBuffer, 0, projection, 64);
    if (count)
        wgpuQueueWriteBuffer(queue, particleVertices, 0, data, count * sizeof(ParticleVertex));
    if (bytes)
    {
        WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dst.texture = particleAtlas;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = 256;
        layout.rowsPerImage = bytes / 256;
        WGPUExtent3D size{64, bytes / 256, 1};
        wgpuQueueWriteTexture(queue, &dst, atlas, bytes, &layout, &size);
    }
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    attachment.view = color;
    if (stage) drawStage(encoder, *stage);
    attachment.loadOp = stage ? WGPULoadOp_Load : WGPULoadOp_Clear;
    attachment.storeOp = WGPUStoreOp_Store;
    attachment.clearValue = editorBackground ? WGPUColor{.025, .04, .08, 1} : WGPUColor{0, 0, 0, 0};
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &attachment;
    auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, particleVertices, 0, WGPU_WHOLE_SIZE);
    for (int i = 0; i < 2; ++i)
    {
        const auto n = i ? count - alphaCount : alphaCount;
        if (!n)
            continue;
        wgpuRenderPassEncoderSetPipeline(pass, particlePipelines[i]);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, particleGroups[i], 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, n, 1, i ? alphaCount : 0, 0);
    }
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    if (stage) drawHeat(encoder,*stage);
    submit(encoder);
}
#include "PostProcess.inl"
} // namespace Canis::WebGPU
