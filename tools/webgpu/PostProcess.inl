// Per-stage uniform buffers keep repeated passes independent in a single submission.
struct PostUniforms
{
    float projection[16]{}, view[16]{};
    Renderer::PostSettings settings;
};
static_assert(sizeof(PostUniforms) == 224);

// Recover the two inverse matrices from a symmetric perspective camera. The
// exported VP uses zero-to-one depth, while the GLSL effects use minus-one to one.
static PostUniforms postCamera(const Camera &camera)
{
    PostUniforms u;
    auto rowDot = [&](int a, int b) {
        float sum = 0;
        for (int i = 0; i < 3; ++i)
            sum += camera.vp[4 * i + a] * camera.vp[4 * i + b];
        return sum;
    };
    const float sx = std::sqrt(rowDot(0, 0)), sy = std::sqrt(rowDot(1, 1));
    const float a = rowDot(2, 3), b = camera.vp[14] - a * camera.vp[15];
    if (sx <= 0 || sy <= 0 || std::abs(b) < 1.e-7f || std::abs(rowDot(3, 3) - 1) > 1.e-3f)
        throw std::runtime_error("Post-processing needs a perspective camera");
    u.projection[0] = 1 / sx;
    u.projection[5] = 1 / sy;
    u.projection[11] = .5f / b;
    u.projection[14] = -1;
    u.projection[15] = (.5f - a) / b;
    for (int i = 0; i < 3; ++i)
    {
        u.view[i] = camera.vp[4 * i] / sx;
        u.view[4 + i] = camera.vp[4 * i + 1] / sy;
        u.view[8 + i] = -camera.vp[4 * i + 3];
        u.view[12 + i] = camera.eye[i];
    }
    u.view[15] = 1;
    return u;
}

std::vector<Renderer::PostPass> Renderer::studyPasses()
{
    PostPass fog{Effect::Fog};
    fog.settings.fog[0] = 6;
    fog.settings.fog[1] = .055f;
    fog.settings.blur[0] = 9;
    fog.settings.blur[1] = 14;
    return {{Effect::Occlusion}, fog, {Effect::Bloom}, {Effect::Correction}};
}

void Renderer::setPostProcess(const char *shader, const std::vector<PostPass> &passes)
{
    if (passes.size() > 16)
        throw std::runtime_error("Exceeded post-process pass budget");
    if (!passes.empty() && !postLinear)
    {
        if (!postModule) postModule = loadShader(shader);
        const auto usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        if (!postColors[0])
        {
            postSource = texture(postWidth, postHeight, colorFormat, usage | WGPUTextureUsage_CopySrc);
            postColors[0] = view(postSource);
        }
        postTarget = texture(postWidth, postHeight, colorFormat, usage | WGPUTextureUsage_CopySrc);
        postColors[1] = view(postTarget);
        if (!postDepth) postDepth = view(texture(postWidth, postHeight, WGPUTextureFormat_Depth32Float, usage));
        WGPUSamplerDescriptor desc = WGPU_SAMPLER_DESCRIPTOR_INIT;
        postNearest = own(wgpuDeviceCreateSampler(device, &desc), wgpuSamplerRelease);
        desc.minFilter = desc.magFilter = WGPUFilterMode_Linear;
        postLinear = own(wgpuDeviceCreateSampler(device, &desc), wgpuSamplerRelease);
    }
    const char *names[] = {"ssao", "bloom", "colorCorrection", "distanceFog"};
    for (size_t i = 0; i < passes.size(); ++i)
    {
        if (i == postStages.size())
            postStages.emplace_back();
        auto &stage = postStages[i];
        auto index = static_cast<unsigned>(passes[i].effect);
        const bool custom = passes[i].effect == Effect::Custom;
        if (custom) index += unsigned(i);
        if (index >= postPipelines.size() || (!custom && index >= 4))
            throw std::runtime_error("Unknown effect");
        if (!stage.groups[index])
        {
            if (!stage.uniform)
                stage.uniform =
                    buffer(sizeof(PostUniforms), WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst);
            WGPUColorTargetState output = WGPU_COLOR_TARGET_STATE_INIT;
            output.format = colorFormat;
            WGPUFragmentState fs = WGPU_FRAGMENT_STATE_INIT;
            fs.module = postModule;
            const std::string entry = custom ? "custom" + std::to_string(i) : names[index];
            fs.entryPoint = str(entry.c_str());
            fs.targetCount = 1;
            fs.targets = &output;
            WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
            desc.vertex.module = postModule;
            desc.vertex.entryPoint = str("fullscreen");
            desc.fragment = &fs;
            if (!postPipelines[index])
                postPipelines[index] =
                    own(wgpuDeviceCreateRenderPipeline(device, &desc), wgpuRenderPipelineRelease);
            WGPUBindGroupEntry entries[] = {binding(0, postColors[i % 2]), binding(1, postLinear),
                                            binding(2, stage.uniform), binding(3, postDepth),
                                            binding(4, postNearest)};
            WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
            group.layout = own(wgpuRenderPipelineGetBindGroupLayout(postPipelines[index], 0),
                               wgpuBindGroupLayoutRelease);
            group.entryCount =
                (custom || passes[i].effect == Effect::Occlusion || passes[i].effect == Effect::Fog) ? 5 : 3;
            group.entries = entries;
            stage.groups[index] = own(wgpuDeviceCreateBindGroup(device, &group), wgpuBindGroupRelease);
        }
        stage.pipeline = postPipelines[index];
        stage.group = stage.groups[index];
        stage.pass = passes[i];
    }
    activeStages = passes.size();
}

void Renderer::composite(WGPUCommandEncoder encoder, const Camera &cameraData, const Sprites::Frame *sprites,
                         const float *inverseProjection, const float *inverseView, size_t first, size_t end)
{
    PostUniforms u{};
    if (inverseProjection && inverseView)
    {
        std::copy_n(inverseProjection, 16, u.projection);
        std::copy_n(inverseView, 16, u.view);
    }
    else
        u = postCamera(cameraData);
    auto viewport = [&](WGPURenderPassEncoder pass) {
        if (surface)
        {
            const auto x = (config.width - width) / 2, y = (config.height - height) / 2;
            wgpuRenderPassEncoderSetViewport(pass, float(x), float(y), width, height, 0, 1);
            wgpuRenderPassEncoderSetScissorRect(pass, x, y, width, height);
        }
    };
    WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    attachment.loadOp = WGPULoadOp_Clear;
    attachment.storeOp = WGPUStoreOp_Store;
    attachment.clearValue = {0, 0, 0, 1};
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachmentCount = 1;
    desc.colorAttachments = &attachment;
    for (size_t i = first; i < std::min(end, activeStages); ++i)
    {
        const auto &stage = postStages[i];
        u.settings = stage.pass.settings;
        wgpuQueueWriteBuffer(queue, stage.uniform, 0, &u, sizeof u);
        bool last = i + 1 == activeStages;
        attachment.view = last ? color : postColors[(i + 1) % 2];
        auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
        if (last)
            viewport(pass);
        wgpuRenderPassEncoderSetPipeline(pass, stage.pipeline);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, stage.group, 0, nullptr);
        wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }
    if (!sprites)
        return;
    // Screen-space UI is composited after fog and grading, never blurred.
    attachment.loadOp = WGPULoadOp_Load;
    WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view = depth;
    z.depthLoadOp = WGPULoadOp_Clear;
    z.depthClearValue = 1;
    z.depthStoreOp = WGPUStoreOp_Discard;
    desc.depthStencilAttachment = &z;
    auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
    viewport(pass);
    renderSprites(pass, *sprites, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}
