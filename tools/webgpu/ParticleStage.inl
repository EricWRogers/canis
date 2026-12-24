// VFX previews sample a frozen copy of the stage. Neither the depth attachment
// nor the color attachment is bound for sampling while it is being drawn.
void Renderer::initializeStage(WGPUShaderModule module, WGPUTextureView atlas, WGPUSampler sampler)
{
    stageCamera = buffer(sizeof(StageCamera), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    stageInstances = buffer((maxParticleVertices / 6) * sizeof(SpatialInstance),
                            WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst);
    if (!liveStage)
    {
        stageZ = texture(stageWidth, stageHeight, WGPUTextureFormat_Depth32Float,
                         WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding |
                             WGPUTextureUsage_CopySrc);
        stageDepth = view(stageZ);
    }
    opaqueZ = texture(stageWidth, stageHeight, WGPUTextureFormat_Depth32Float,
                      WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding);
    stageCopy = texture(stageWidth, stageHeight, colorFormat,
                        WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding);
    WGPUColorTargetState output = WGPU_COLOR_TARGET_STATE_INIT;
    output.format = colorFormat;
    WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
    fragment.module = module;
    fragment.entryPoint = str("stageFragment");
    fragment.targetCount = 1;
    fragment.targets = &output;
    WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
    z.format = WGPUTextureFormat_Depth32Float;
    z.depthWriteEnabled = WGPUOptionalBool_True;
    z.depthCompare = WGPUCompareFunction_Less;
    WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    d.vertex.module = module;
    d.vertex.entryPoint = str("stageVertex");
    d.fragment = &fragment;
    d.depthStencil = &z;
    auto group = [&](WGPURenderPipeline pipeline, std::initializer_list<WGPUBindGroupEntry> entries) {
        WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout = own(wgpuRenderPipelineGetBindGroupLayout(pipeline, 0), wgpuBindGroupLayoutRelease);
        desc.entries = entries.begin();
        desc.entryCount = entries.size();
        return own(wgpuDeviceCreateBindGroup(device, &desc), wgpuBindGroupRelease);
    };
    stagePipeline = own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
    stageGroup = group(stagePipeline, {binding(3, stageCamera)});

    WGPUVertexAttribute attrs[6]{};
    for (unsigned i = 0; i < 6; ++i)
    {
        attrs[i].format = i == 5 ? WGPUVertexFormat_Float32 : WGPUVertexFormat_Float32x4;
        attrs[i].shaderLocation = i;
        attrs[i].offset = i * 16;
    }
    WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    layout.stepMode = WGPUVertexStepMode_Instance;
    layout.arrayStride = sizeof(SpatialInstance);
    layout.attributeCount = 6;
    layout.attributes = attrs;
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    output.blend = &blend;
    d.vertex.entryPoint = str("spatialVertex");
    d.vertex.bufferCount = 1;
    d.vertex.buffers = &layout;
    fragment.entryPoint = str("spatialFragment");
    d.depthStencil = nullptr;
    spatialPipeline = own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
    // Match the GL density field, including its seed and repeat sampling.
    std::array<uint8_t, 32 * 32 * 32> values;
    uint32_t seed = 4187;
    for (auto &value : values)
    {
        seed = seed * 1664525u + 1013904223u;
        value = seed >> 24;
    }
    WGPUTextureDescriptor noise = WGPU_TEXTURE_DESCRIPTOR_INIT;
    noise.dimension = WGPUTextureDimension_3D;
    noise.size = {32, 32, 32};
    noise.format = WGPUTextureFormat_R8Unorm;
    noise.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding;
    WGPUTexelCopyTextureInfo dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dst.texture = own(wgpuDeviceCreateTexture(device, &noise), wgpuTextureRelease);
    WGPUTexelCopyBufferLayout rows = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    rows.bytesPerRow = rows.rowsPerImage = 32;
    wgpuQueueWriteTexture(queue, &dst, values.data(), values.size(), &rows, &noise.size);
    WGPUSamplerDescriptor repeat = WGPU_SAMPLER_DESCRIPTOR_INIT;
    repeat.minFilter = repeat.magFilter = WGPUFilterMode_Linear;
    repeat.addressModeU = repeat.addressModeV = repeat.addressModeW = WGPUAddressMode_Repeat;
    auto noiseSampler = own(wgpuDeviceCreateSampler(device, &repeat), wgpuSamplerRelease);
    spatialGroup = group(spatialPipeline,
                         {binding(1, atlas), binding(2, sampler), binding(3, stageCamera),
                          binding(4, stageDepth), binding(6, view(dst.texture)), binding(7, noiseSampler)});
    d.vertex.entryPoint = str("meshVertex");
    fragment.entryPoint = str("meshFragment");
    d.depthStencil = &z;
    meshPipeline = own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
    meshGroup = group(meshPipeline, {binding(2, sampler), binding(3, stageCamera),
                                     binding(5, view(stageCopy)), binding(8, view(opaqueZ))});
    castCamera = buffer(sizeof(StageCamera), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
    auto usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    casterDepth = view(texture(512, 512, WGPUTextureFormat_Depth32Float, usage));
    casterOpacity = view(texture(512, 512, WGPUTextureFormat_R8Unorm, usage));
    output.format = WGPUTextureFormat_R8Unorm;
    output.blend = nullptr;
    fragment.entryPoint = str("shadowOpacity");
    casterPipeline = own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
    casterGroup = group(casterPipeline, {binding(3, castCamera)});
    output.format = colorFormat;
    output.blend = &blend;
    d.depthStencil = nullptr;
    d.vertex.entryPoint = str("hazeVertex");
    fragment.entryPoint = str("hazeFragment");
    hazePipeline = own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
    hazeGroup = group(hazePipeline, {binding(2, sampler), binding(3, stageCamera),
                                     binding(5, view(stageCopy)), binding(8, view(opaqueZ))});
    d.vertex.entryPoint = str("cover");
    d.vertex.bufferCount = 0;
    d.vertex.buffers = nullptr;
    fragment.entryPoint = str("projectShadow");
    receiverPipeline = own(wgpuDeviceCreateRenderPipeline(device, &d), wgpuRenderPipelineRelease);
    receiverGroup =
        group(receiverPipeline, {binding(2, sampler), binding(3, stageCamera), binding(4, stageDepth),
                                 binding(9, casterDepth), binding(10, casterOpacity)});
}

void Renderer::drawStage(WGPUCommandEncoder encoder, const ParticleStage &stage)
{
    if (!stage.instances.empty())
        wgpuQueueWriteBuffer(queue, stageInstances, 0, stage.instances.data(),
                             stage.instances.size() * sizeof(SpatialInstance));
    WGPURenderPassColorAttachment image = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    image.view = color;
    image.loadOp = WGPULoadOp_Clear;
    image.storeOp = WGPUStoreOp_Store;
    image.clearValue = {.025, .04, .08, 1};
    WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view = stageDepth;
    z.depthLoadOp = WGPULoadOp_Clear;
    z.depthStoreOp = WGPUStoreOp_Store;
    z.depthClearValue = 1;
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &image;
    desc.depthStencilAttachment = &z;
    WGPURenderPassEncoder pass{};
    if (!liveStage)
    {
        pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
        wgpuRenderPassEncoderSetPipeline(pass, stagePipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, stageGroup, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, stage.room[0] > 0 ? 54 : 30, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }
    if (stage.instances.empty())
        return;
    WGPUExtent3D size{stageWidth, stageHeight, 1};
    auto copy = [&](WGPUTexture from, WGPUTexture to) {
        WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT,
                                 dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        src.texture = from;
        dst.texture = to;
        wgpuCommandEncoderCopyTextureToTexture(encoder, &src, &dst, &size);
    };
    auto finish = [&] {
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    };
    auto bind = [&](WGPURenderPipeline pipeline, WGPUBindGroup bindings) {
        wgpuRenderPassEncoderSetPipeline(pass, pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, bindings, 0, nullptr);
    };
    auto vertices = [](const SpatialInstance &item) -> unsigned {
        if (item.kind == 0)
            return 0;
        if (item.kind == 1)
            return 7 * 4 * 6;
        if (item.kind == 3)
            return 12 * 8 * 6;
        return (item.data[10] == 2 ? 120 : 40) * 24 * 6;
    };
    auto meshes = [&](unsigned first, unsigned limit) {
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, stageInstances, 0, WGPU_WHOLE_SIZE);
        for (unsigned begin = first, end; begin < limit; begin = end)
        {
            const auto count = vertices(stage.instances[begin]);
            end = begin + 1;
            while (end < limit && vertices(stage.instances[end]) == count)
                ++end;
            if (count)
                wgpuRenderPassEncoderDraw(pass, count, end - begin, 0, begin);
        }
    };
    const uint32_t total = uint32_t(stage.instances.size());
    uint32_t firstMesh = 0;
    while (firstMesh < total && stage.instances[firstMesh].kind == 0)
        ++firstMesh;
    uint32_t firstLiquid = firstMesh;
    while (firstLiquid < total && stage.instances[firstLiquid].kind == 1)
        ++firstLiquid;
    const bool shadow = stage.lightMatrix[15] != 0;
    if (shadow)
    {
        StageCamera light = stage;
        std::copy_n(stage.lightMatrix, 16, light.vp);
        wgpuQueueWriteBuffer(queue, castCamera, 0, &light, sizeof(light));
        image.view = casterOpacity;
        image.clearValue = {0, 0, 0, 0};
        z.view = casterDepth;
        pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
        bind(casterPipeline, casterGroup);
        meshes(firstMesh, total);
        finish();
    }
    image.view = color;
    image.loadOp = z.depthLoadOp = WGPULoadOp_Load;
    if (shadow || firstMesh)
    {
        desc.depthStencilAttachment = nullptr;
        pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
        if (shadow)
        {
            bind(receiverPipeline, receiverGroup);
            wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        }
        if (firstMesh)
        {
            bind(spatialPipeline, spatialGroup);
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, stageInstances, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDraw(pass, 6, firstMesh, 0, 0);
        }
        finish();
    }
    if (firstMesh == total)
        return;
    copy(stageZ, opaqueZ);
    desc.depthStencilAttachment = &z;
    z.view = stageDepth;
    auto drawMeshes = [&](unsigned first, unsigned limit) {
        pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
        bind(meshPipeline, meshGroup);
        meshes(first, limit);
        finish();
    };
    if (firstMesh < firstLiquid)
        drawMeshes(firstMesh, firstLiquid);
    if (firstLiquid < total)
    {
        // Refraction must include the freshly drawn basalt and projected decals.
        copy(target, stageCopy);
        drawMeshes(firstLiquid, total);
    }
}

void Renderer::drawHeat(WGPUCommandEncoder encoder, const ParticleStage &stage)
{
    unsigned first = 0;
    while (first < stage.instances.size() && stage.instances[first].kind == 0)
        ++first;
    unsigned end = first;
    bool haze = false;
    while (end < stage.instances.size() && stage.instances[end].kind == 1)
        haze |= stage.instances[end++].data[19] > 0;
    if (!haze)
        return;
    WGPUTexelCopyTextureInfo src = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT, dst = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture = target;
    dst.texture = stageCopy;
    WGPUExtent3D size{stageWidth, stageHeight, 1};
    wgpuCommandEncoderCopyTextureToTexture(encoder, &src, &dst, &size);
    WGPURenderPassColorAttachment image = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    image.view = color;
    image.loadOp = WGPULoadOp_Load;
    image.storeOp = WGPUStoreOp_Store;
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachments = &image;
    desc.colorAttachmentCount = 1;
    auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
    wgpuRenderPassEncoderSetPipeline(pass, hazePipeline);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, hazeGroup, 0, nullptr);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, stageInstances, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderDraw(pass, 6, end - first, 0, first);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}
