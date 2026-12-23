#include "EditorViewport.hpp"
#include "EditorPostShader.hpp"
#include <algorithm>
#include <atomic>
#include <stdexcept>
namespace Canis::WebGPU
{
namespace
{
constexpr char shader[] = R"WGSL(
struct LocalLight {
    positionRange:vec4f, colorIntensity:vec4f, directionOuter:vec4f, cone:vec4f,
}
struct Camera {
    vp:mat4x4f, eyeSpacing:vec4f, light:vec4f, sun:vec4f, ambient:vec4f,
    shadowVP:array<mat4x4f,2>,
    lightCount:u32, cascades:u32, shadowSize:u32, softness:f32,
    viewDepth:vec4f, ranges:vec4f, scale:vec4f,
    lights:array<LocalLight,32>,
}
@group(0) @binding(0) var<uniform> camera:Camera;
@group(0) @binding(1) var shadows:texture_depth_2d_array;
@vertex fn shadow(@location(0) position:vec3f, @builtin(instance_index) layer:u32)->@builtin(position) vec4f {
    let p = camera.shadowVP[layer] * vec4f(position,1);
    return vec4f(p.xy,(p.z+p.w)*.5,p.w);
}
// Orthographic shadow maps use the same receiver-plane depth correction,
// cascade transition and distance fade as ShadowSamplingGLSL.hpp.
fn shadowUV(world:vec3f, layer:u32)->vec3f {
    let p = camera.shadowVP[layer] * vec4f(world,1);
    return p.xyz / p.w * vec3f(.5,-.5,.5) + .5;
}
fn slopeAt(p:vec3f)->vec2f {
    let dx = dpdx(p);
    let dy = dpdy(p);
    let det = dx.x*dy.y - dx.y*dy.x;
    if (abs(det) <= .0001*length(dx.xy)*length(dy.xy)) { return vec2f(0); }
    return clamp(vec2f(dx.z*dy.y-dy.z*dx.y, dx.x*dy.z-dy.x*dx.z)/det,vec2f(-4),vec2f(4));
}
fn weights(t:f32)->vec3f {
    return vec3f(.5*(.5-t)*(.5-t),.75-t*t,.5*(.5+t)*(.5+t));
}
fn gap(p:vec3f, slope:vec2f, layer:i32, tap:vec2f)->f32 {
    let size = f32(camera.shadowSize);
    let xy = floor(p.xy*size + tap);
    if (any(xy < vec2f(0)) || any(xy >= vec2f(size))) { return -1.; }
    let receiver = p.z + dot(slope,(xy+.5)/size-p.xy);
    return receiver - textureLoad(shadows,vec2i(xy),layer,0);
}
fn filterMap(p:vec3f, slope:vec2f, layer:i32, scale:vec2f, biasTexels:f32)->f32 {
    if (any(p < vec3f(0)) || any(p >= vec3f(1))) { return 0.; }
    let bias = biasTexels * scale.x / max(scale.y,.0001);
    var radius = 1.;
    if (camera.softness > 0. && scale.x > 0.) {
        let ratio = scale.y * camera.softness / scale.x;
        let search = .7071 * clamp(p.z * ratio,1.,4.);
        var total = 0.;
        var hits = 0.;
        for (var i=0; i<5; i++) {
            let corner = vec2f(f32(i%2), f32(i/2))*2.-1.;
            let depth = gap(p,slope,layer,select(corner*search,vec2f(0),i==4));
            if (depth > bias) { total += depth; hits += 1.; }
        }
        radius = clamp(total * ratio / max(hits,1.),1.,4.);
    }
    let phase = fract(p.xy*f32(camera.shadowSize))-.5;
    let wx = weights(phase.x);
    let wy = weights(phase.y);
    var blocked = 0.;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            let depth = gap(p,slope,layer,vec2f(f32(x),f32(y))*radius);
            if (depth > bias) { blocked += select(wx[x+1]*wy[y+1],1./9.,radius>1.); }
        }
    }
    return blocked;
}
fn sunlight(world:vec3f, cosine:f32)->f32 {
    if (camera.cascades == 0u) { return 1.; }
    let farUV = shadowUV(world,0u);
    let nearUV = shadowUV(world,1u);
    let farSlope = slopeAt(farUV);
    let nearSlope = slopeAt(nearUV);
    let depth = dot(camera.viewDepth,vec4f(world,1));
    let range = camera.ranges;
    let bias = .55 * clamp(.0008*(1.-cosine)/.0006,1.,3.);
    var fade = 1.;
    if (range.w > 0.) { fade -= smoothstep(range.z,range.w,depth); }
    var nearWeight = 0.;
    var blocked = 0.;
    if (camera.cascades == 2u && depth < range.y && all(nearUV >= vec3f(0)) && all(nearUV < vec3f(1))) {
        nearWeight = 1.-smoothstep(range.x,range.y,depth);
        blocked = nearWeight * filterMap(nearUV,nearSlope,1,camera.scale.zw,bias);
    }
    if (nearWeight < 1.) {
        blocked += (1.-nearWeight)*filterMap(farUV,farSlope,0,camera.scale.xy,bias);
    }
    return 1.-blocked*fade;
}
struct Vertex {
    @builtin(position) clip:vec4f,
    @location(0) world:vec3f,
    @location(1) color:vec3f,
    @location(2) @interpolate(flat) id:u32,
    @location(3) alpha:f32,
}
fn project(world:vec3f) -> vec4f {
    let p = camera.vp * vec4f(world,1);
    return vec4f(p.xy, (p.z+p.w)*0.5, p.w);
}
@vertex fn model(@location(0) p:vec3f,@location(1) color:vec3f,@location(2) id:u32,@location(3) alpha:f32)->Vertex{
    var clip = project(p);
    // Line lists have no hardware depth bias. IDs start at one for meshes.
    if (id == 0u) { clip.z -= 0.00001 * clip.w; }
    return Vertex(clip,p,color,id,alpha);
}
struct Result { @location(0) color:vec4f, @location(1) id:u32 }
@fragment fn shade(v:Vertex)->Result{
    let normal = normalize(cross(dpdy(v.world),dpdx(v.world)));
    let view = normalize(camera.eyeSpacing.xyz-v.world);
    let sun = -camera.light.xyz;
    let diffuse = max(dot(normal,sun),0.);
    let spec = pow(max(dot(normal,normalize(view+sun)),0.),32.) * 0.08;
    var lit = v.color * camera.ambient.xyz + (v.color * diffuse + spec) * camera.sun.xyz * sunlight(v.world,dot(normal,sun));
    for (var i=0u; i<camera.lightCount; i++) {
        let light = camera.lights[i];
        let delta = light.positionRange.xyz - v.world;
        let dist = length(delta);
        let dir = delta / max(dist,.0001);
        var weight = 1.;
        if (light.positionRange.w > .0001) {
            let falloff = saturate(1. - dist/light.positionRange.w);
            weight = falloff*falloff;
        }
        let outer = light.directionOuter.w;
        if (outer >= 0.) {
            weight *= smoothstep(outer,max(outer+.0001,light.cone.x),dot(light.directionOuter.xyz,-dir));
        }
        lit += v.color * max(dot(normal,dir),0.) * light.colorIntensity.rgb * light.colorIntensity.w * weight;
    }
    if (v.alpha <= 0.) { discard; }
    return Result(vec4f(select(lit, normal*0.5+0.5, camera.light.w>0.5),v.alpha),v.id);
}
@fragment fn lineColor(v:Vertex)->Result{
    return Result(vec4f(v.color,v.alpha),0u);
}
fn radius()->f32 {return max(64.,abs(camera.eyeSpacing.y)*12.);}
@vertex fn plane(@builtin(vertex_index) i:u32)->Vertex{
    let corner = vec2f(f32(i & 1u),f32((i>>1u)&1u));
    let xz = camera.eyeSpacing.xz + (corner*2.-1.)*radius();
    let p=vec3f(xz.x,0,xz.y);
    return Vertex(project(p),p,vec3f(0),0u,1.);
}
fn lines(world:vec2f,w:vec2f,step:f32)->f32{
    let cell=abs(fract(world/step+0.5)-0.5);
    let coverage=(1.-smoothstep(vec2f(0),vec2f(1.05),cell*step/w))*
                 (1.-smoothstep(vec2f(0.06),vec2f(0.23),w/step));
    return max(coverage.x,coverage.y);
}
@fragment fn ground(v:Vertex)->Result{
    let world=v.world.xz;
    let w=max(fwidth(world),vec2f(0.000001));
    let s=camera.eyeSpacing.w;
    let a=max(0.16*lines(world,w,s),max(0.32*lines(world,w,s*10.),0.38*lines(world,w,s*100.)));
    let axis=1.-smoothstep(vec2f(0.15),vec2f(1.4),abs(world)/w);
    let base=mix(vec3f(0.48,0.55,0.65),vec3f(0.85,0.19,0.15),axis.y);
    let tint=mix(base,vec3f(0.16,0.42,0.95),axis.x);
    let fade=1.-smoothstep(0.25,1.,length(world-camera.eyeSpacing.xz)/radius());
    return Result(vec4f(tint,max(a,0.76*max(axis.x,axis.y))*fade),0u);
}
)WGSL";
}
void EditorViewport::init(WGPUDevice d)
{
    device = d;
    queue = wgpuDeviceGetQueue(device);
    WGPUBufferDescriptor b = WGPU_BUFFER_DESCRIPTOR_INIT;
    b.size = sizeof(ViewportCamera);
    b.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    uniform = wgpuDeviceCreateBuffer(device, &b);
    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = {shader, WGPU_STRLEN};
    WGPUShaderModuleDescriptor sm = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sm.nextInChain = &src.chain;
    auto module = wgpuDeviceCreateShaderModule(device, &sm);
    WGPUVertexAttribute attrs[4] = {WGPU_VERTEX_ATTRIBUTE_INIT, WGPU_VERTEX_ATTRIBUTE_INIT,
                                    WGPU_VERTEX_ATTRIBUTE_INIT, WGPU_VERTEX_ATTRIBUTE_INIT};
    const size_t offsets[] = {offsetof(ViewportVertex, position), offsetof(ViewportVertex, color),
                              offsetof(ViewportVertex, id), offsetof(ViewportVertex, alpha)};
    const WGPUVertexFormat formats[] = {WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32x3,
                                        WGPUVertexFormat_Uint32, WGPUVertexFormat_Float32};
    for (unsigned i = 0; i < 4; ++i)
    {
        attrs[i].shaderLocation = i;
        attrs[i].offset = offsets[i];
        attrs[i].format = formats[i];
    }
    WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    layout.arrayStride = sizeof(ViewportVertex);
    layout.attributeCount = 4;
    layout.attributes = attrs;
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    // Keep the framebuffer opaque when compositing antialiased grid lines.
    blend.alpha.srcFactor = WGPUBlendFactor_Zero;
    blend.alpha.dstFactor = WGPUBlendFactor_One;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    for (int pass = 0; pass < PassCount; ++pass)
    {
        const bool plane = pass == Grid;
        const bool lines = pass == DepthLines || pass == Overlay;
        WGPUColorTargetState targets[2] = {WGPU_COLOR_TARGET_STATE_INIT, WGPU_COLOR_TARGET_STATE_INIT};
        targets[0].format = WGPUTextureFormat_RGBA16Float;
        targets[1].format = WGPUTextureFormat_R32Uint;
        if (pass != Opaque)
            targets[0].blend = &blend;
        if (plane || lines)
            targets[1].writeMask = WGPUColorWriteMask_None;
        WGPUFragmentState frag = WGPU_FRAGMENT_STATE_INIT;
        frag.module = module;
        frag.entryPoint = {plane ? "ground" : lines ? "lineColor" : "shade", WGPU_STRLEN};
        frag.targetCount = 2;
        frag.targets = targets;
        WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
        z.format = WGPUTextureFormat_Depth32Float;
        z.depthWriteEnabled = pass == Opaque || pass == AlphaDepth ? WGPUOptionalBool_True : WGPUOptionalBool_False;
        z.depthCompare = pass == Overlay ? WGPUCompareFunction_Always :
                         lines ? WGPUCompareFunction_LessEqual : WGPUCompareFunction_Less;
        WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.vertex.module = module;
        desc.vertex.entryPoint = {plane ? "plane" : "model", WGPU_STRLEN};
        desc.vertex.bufferCount = plane ? 0 : 1;
        desc.vertex.buffers = plane ? nullptr : &layout;
        desc.primitive.topology =
            plane ? WGPUPrimitiveTopology_TriangleStrip :
            lines ? WGPUPrimitiveTopology_LineList : WGPUPrimitiveTopology_TriangleList;
        desc.depthStencil = &z;
        desc.fragment = &frag;
        if (pass == Shadow)
        {
            desc.vertex.entryPoint = {"shadow", WGPU_STRLEN};
            desc.fragment = nullptr;
            z.depthWriteEnabled = WGPUOptionalBool_True;
            z.depthBias = 1;
            z.depthBiasSlopeScale = 1.1f;
        }
        pipelines[pass] = wgpuDeviceCreateRenderPipeline(device, &desc);
    }
    wgpuShaderModuleRelease(module);
}

void EditorViewport::releaseShadows()
{
    for (auto &group : groups)
    {
        if (group) wgpuBindGroupRelease(group);
        group = nullptr;
    }
    for (auto &slice : slices)
    {
        if (slice) wgpuTextureViewRelease(slice);
        slice = nullptr;
    }
    if (shadowArray) wgpuTextureViewRelease(shadowArray);
    if (shadowMap) wgpuTextureRelease(shadowMap);
    shadowArray = nullptr;
    shadowMap = nullptr;
}

void EditorViewport::prepareShadows(uint32_t size, uint32_t count)
{
    // Even unlit frames need a valid texture for the shared fragment layout.
    size = count ? size : 1;
    count = std::max(count, 1u);
    if (mapSize == size && layers == count) return;
    releaseShadows();
    mapSize = size;
    layers = count;
    WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.format = WGPUTextureFormat_Depth32Float;
    desc.size = {size, size, count};
    desc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    shadowMap = wgpuDeviceCreateTexture(device, &desc);
    WGPUTextureViewDescriptor view = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    view.dimension = WGPUTextureViewDimension_2DArray;
    view.arrayLayerCount = count;
    shadowArray = wgpuTextureCreateView(shadowMap, &view);
    view.dimension = WGPUTextureViewDimension_2D;
    view.arrayLayerCount = 1;
    for (uint32_t layer = 0; layer < count; ++layer)
    {
        view.baseArrayLayer = layer;
        slices[layer] = wgpuTextureCreateView(shadowMap, &view);
    }
    for (int pass = 0; pass < PassCount; ++pass)
    {
        WGPUBindGroupEntry entries[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].buffer = uniform;
        entries[0].size = sizeof(ViewportCamera);
        entries[1].binding = 1;
        entries[1].textureView = shadowArray;
        WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout = wgpuRenderPipelineGetBindGroupLayout(pipelines[pass], 0);
        group.entryCount = pass <= AlphaDepth ? 2 : 1;
        group.entries = entries;
        groups[pass] = wgpuDeviceCreateBindGroup(device, &group);
        wgpuBindGroupLayoutRelease(group.layout);
    }
}
void EditorViewport::releaseTargets()
{
    post.reset();
    if (!color)
        return;
    for (auto v : {colorView, depthView, idView})
        wgpuTextureViewRelease(v);
    for (auto t : {color, depth, ids})
        wgpuTextureRelease(t);
}
EditorViewport::~EditorViewport()
{
    releaseTargets();
    releaseShadows();
    for (auto p : pipelines)
        if (p)
            wgpuRenderPipelineRelease(p);
    for (auto b : {uniform, vertices, indices, casters})
        if (b)
            wgpuBufferRelease(b);
    if (queue)
        wgpuQueueRelease(queue);
}
void EditorViewport::resize(uint32_t w, uint32_t h)
{
    releaseTargets();
    width = w;
    height = h;
    auto make =
        [&](WGPUTextureFormat format, WGPUTextureUsage usage, WGPUTexture &texture, WGPUTextureView &view)
    {
        WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size = {w, h, 1};
        desc.format = format;
        desc.usage = WGPUTextureUsage_RenderAttachment | usage;
        texture = wgpuDeviceCreateTexture(device, &desc);
        view = wgpuTextureCreateView(texture, nullptr);
    };
    make(WGPUTextureFormat_RGBA16Float, WGPUTextureUsage_TextureBinding, color, colorView);
    make(WGPUTextureFormat_Depth32Float, WGPUTextureUsage_TextureBinding, depth, depthView);
    make(WGPUTextureFormat_R32Uint, WGPUTextureUsage_CopySrc, ids, idView);
}
void EditorViewport::upload(WGPUBuffer &buffer, WGPUBufferUsage usage, const void *data, size_t bytes)
{
    if (!buffer || wgpuBufferGetSize(buffer) < bytes)
    {
        if (buffer)
            wgpuBufferRelease(buffer);
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = bytes;
        desc.usage = usage | WGPUBufferUsage_CopyDst;
        buffer = wgpuDeviceCreateBuffer(device, &desc);
    }
    wgpuQueueWriteBuffer(queue, buffer, 0, data, bytes);
}
void EditorViewport::submit(WGPUCommandEncoder encoder)
{
    auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(queue, 1, &commands);
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
}
uint64_t EditorViewport::draw(WGPUDevice d, uint32_t w, uint32_t h, const ViewportFrame &frame)
{
    if (!w || !h || w > 8192 || h > 8192 ||
        frame.depthLineVertices + uint64_t(frame.overlayVertices) > frame.vertices.size())
        return 0;
    const auto &camera = frame.camera;
    if (camera.lightCount > 32 || camera.cascades > 2 ||
        (camera.cascades && (!camera.shadowSize || camera.shadowSize > 2048))) return 0;
    if (!device)
        init(d);
    prepareShadows(camera.shadowSize, camera.cascades);
    if (camera.cascades && !frame.shadowIndices.empty())
        upload(casters, WGPUBufferUsage_Index, frame.shadowIndices.data(), frame.shadowIndices.size() * sizeof(uint32_t));
    if (width != w || height != h)
        resize(w, h);
    if (!frame.vertices.empty())
        upload(vertices, WGPUBufferUsage_Vertex, frame.vertices.data(),
           frame.vertices.size() * sizeof(ViewportVertex));
    if (!frame.indices.empty())
        upload(indices, WGPUBufferUsage_Index, frame.indices.data(), frame.indices.size() * sizeof(uint32_t));
    wgpuQueueWriteBuffer(queue, uniform, 0, &frame.camera, sizeof(frame.camera));
    WGPURenderPassColorAttachment outputs[2] = {WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                                WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    // Reuse the benchmark's effect implementations at the actual panel resolution.
    const bool process = !frame.effects.empty();
    if (process)
    {
        if (!post)
        {
            post = std::make_unique<Renderer>();
            post->device = device;
            post->queue = queue;
            post->colorFormat = WGPUTextureFormat_RGBA16Float;
            post->postWidth = w;
            post->postHeight = h;
            post->color = colorView;
            post->postDepth = depthView;
            post->postModule = post->compileShader(editorPostShader);
        }
        post->setPostProcess(nullptr, frame.effects);
    }
    outputs[0].view = process ? post->postColors[0] : colorView;
    outputs[0].clearValue = frame.clear;
    outputs[1].view = idView;
    outputs[1].clearValue = {0, 0, 0, 0};
    for (auto &out : outputs)
    {
        out.loadOp = WGPULoadOp_Clear;
        out.storeOp = WGPUStoreOp_Store;
    }
    WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view = depthView;
    z.depthClearValue = 1;
    z.depthLoadOp = WGPULoadOp_Clear;
    z.depthStoreOp = process ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
    WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount = 2;
    pass.colorAttachments = outputs;
    pass.depthStencilAttachment = &z;
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    for (uint32_t layer = 0; layer < camera.cascades; ++layer)
    {
        WGPURenderPassDepthStencilAttachment target = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        target.view = slices[layer];
        target.depthClearValue = 1;
        target.depthLoadOp = WGPULoadOp_Clear;
        target.depthStoreOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor depthPass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        depthPass.depthStencilAttachment = &target;
        auto shadow = wgpuCommandEncoderBeginRenderPass(encoder, &depthPass);
        if (!frame.shadowIndices.empty())
        {
            wgpuRenderPassEncoderSetPipeline(shadow, pipelines[Shadow]);
            wgpuRenderPassEncoderSetBindGroup(shadow, 0, groups[Shadow], 0, nullptr);
            wgpuRenderPassEncoderSetVertexBuffer(shadow, 0, vertices, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderSetIndexBuffer(shadow, casters, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDrawIndexed(shadow, uint32_t(frame.shadowIndices.size()), 1, 0, 0, layer);
        }
        wgpuRenderPassEncoderEnd(shadow);
        wgpuRenderPassEncoderRelease(shadow);
    }
    auto p = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
    auto bind = [&](Pass pass) {
        wgpuRenderPassEncoderSetPipeline(p, pipelines[pass]);
        wgpuRenderPassEncoderSetBindGroup(p, 0, groups[pass], 0, nullptr);
    };
    if (!frame.vertices.empty())
        wgpuRenderPassEncoderSetVertexBuffer(p, 0, vertices, 0, WGPU_WHOLE_SIZE);
    if (!frame.indices.empty())
    {
        wgpuRenderPassEncoderSetIndexBuffer(p, indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        const uint32_t opaque = frame.alpha.empty() ? uint32_t(frame.indices.size()) : frame.alpha.front().first;
        if (opaque)
        {
            bind(Opaque);
            wgpuRenderPassEncoderDrawIndexed(p, opaque, 1, 0, 0, 0);
        }
        for (const auto &batch : frame.alpha)
        {
            bind(batch.depthWrite ? AlphaDepth : Alpha);
            wgpuRenderPassEncoderDrawIndexed(p, batch.count, 1, batch.first, 0, 0);
        }
    }
    if (frame.camera.eyeSpacing[3] > 0)
    {
        bind(Grid);
        wgpuRenderPassEncoderDraw(p, 4, 1, 0, 0);
    }
    const auto overlayStart = uint32_t(frame.vertices.size()) - frame.overlayVertices;
    if (frame.depthLineVertices)
    {
        bind(DepthLines);
        wgpuRenderPassEncoderDraw(p, frame.depthLineVertices, 1, overlayStart - frame.depthLineVertices, 0);
    }
    if (frame.overlayVertices)
    {
        bind(Overlay);
        wgpuRenderPassEncoderDraw(p, frame.overlayVertices, 1, overlayStart, 0);
    }
    wgpuRenderPassEncoderEnd(p);
    wgpuRenderPassEncoderRelease(p);
    if (process)
        post->composite(encoder, Camera{}, nullptr, frame.inverseProjection, frame.inverseView);
    submit(encoder);
    return reinterpret_cast<uintptr_t>(colorView);
}
uint32_t EditorViewport::pick(uint32_t x, uint32_t y)
{
    if (x >= width || y >= height)
        return 0;
    WGPUBufferDescriptor b = WGPU_BUFFER_DESCRIPTOR_INIT;
    b.size = 4;
    b.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    auto buffer = wgpuDeviceCreateBuffer(device, &b);
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture = ids;
    from.origin = {x, y, 0};
    WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer = buffer;
    WGPUExtent3D size{1, 1, 1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder, &from, &to, &size);
    submit(encoder);
    std::atomic<bool> ok{false};
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowSpontaneous;
    cb.userdata1 = &ok;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *out, void *)
    { *static_cast<std::atomic<bool> *>(out) = status == WGPUMapAsyncStatus_Success; };
    wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, 4, cb);
    wgpuDevicePoll(device, true, nullptr);
    uint32_t result = 0;
    if (ok)
    {
        result = *static_cast<const uint32_t *>(wgpuBufferGetConstMappedRange(buffer, 0, 4));
        wgpuBufferUnmap(buffer);
    }
    wgpuBufferRelease(buffer);
    return result;
}
} // namespace Canis::WebGPU
