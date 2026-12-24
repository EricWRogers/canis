    // The game camera already contains the HUD. A single triangle can present
    // it directly, without constructing an ImGui frame or streaming a quad.
    WGPURenderPipeline displayPipeline{};
    WGPUBindGroup displayGroup{};
    WGPUTextureView displaySource{};
    WGPUSampler displaySampler{};
    bool directDisplay = false;

    ~EditorSurface()
    {
        joinPlayerQueue();
        if (displayGroup)
            wgpuBindGroupRelease(displayGroup);
        if (displaySource)
            wgpuTextureViewRelease(displaySource);
        if (displaySampler)
            wgpuSamplerRelease(displaySampler);
        if (displayPipeline)
            wgpuRenderPipelineRelease(displayPipeline);
    }

    void selectDisplaySource(WGPUTextureView image)
    {
        if (image == displaySource)
            return;
        if (!displayPipeline)
        {
            auto module = gpu.compileShader(R"WGSL(
@group(0) @binding(0) var frame:texture_2d<f32>;
@group(0) @binding(1) var linearFilter:sampler;
struct Corner { @builtin(position) p:vec4f, @location(0) uv:vec2f }
@vertex fn vertexMain(@builtin(vertex_index) i:u32)->Corner {
    let uv = vec2f(f32((i<<1u)&2u), f32(i&2u));
    return Corner(vec4f(uv*vec2f(2.,-2.)+vec2f(-1.,1.),0.,1.),uv);
}
@fragment fn fragmentMain(v:Corner)->@location(0) vec4f {
    return textureSampleLevel(frame, linearFilter, v.uv, 0.);
}
)WGSL");
            WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
            blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
            blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
            blend.alpha.srcFactor = WGPUBlendFactor_One;
            blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
            WGPUColorTargetState color = WGPU_COLOR_TARGET_STATE_INIT;
            color.format = gpu.colorFormat;
            color.blend = &blend;
            WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
            fragment.module = module;
            fragment.entryPoint = {"fragmentMain", WGPU_STRLEN};
            fragment.targetCount = 1;
            fragment.targets = &color;
            WGPURenderPipelineDescriptor pipeline = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
            pipeline.vertex.module = module;
            pipeline.vertex.entryPoint = {"vertexMain", WGPU_STRLEN};
            pipeline.fragment = &fragment;
            displayPipeline = wgpuDeviceCreateRenderPipeline(device(), &pipeline);
            WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
            sampler.minFilter = sampler.magFilter = WGPUFilterMode_Linear;
            displaySampler = wgpuDeviceCreateSampler(device(), &sampler);
        }
        if (displayGroup)
            wgpuBindGroupRelease(displayGroup);
        if (displaySource)
            wgpuTextureViewRelease(displaySource);
        displaySource = image;
        wgpuTextureViewAddRef(image);
        WGPUBindGroupEntry entries[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].textureView = image;
        entries[1].binding = 1;
        entries[1].sampler = displaySampler;
        WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        desc.layout = wgpuRenderPipelineGetBindGroupLayout(displayPipeline, 0);
        desc.entries = entries;
        desc.entryCount = 2;
        displayGroup = wgpuDeviceCreateBindGroup(device(), &desc);
        wgpuBindGroupLayoutRelease(desc.layout);
    }
