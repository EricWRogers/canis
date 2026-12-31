// Unchanged opaque surfaces may reuse their fully shaded pixels while a
// camera is still. All geometry and both live depth maps are always rendered.
// The ID snapshot establishes which draw won the original depth test.
struct EditorViewport::LightingHistory
{
    ViewportCamera reference{};
    std::vector<MeshInstance> original, draws;
    std::vector<std::shared_ptr<ResidentMesh>> meshes;
    std::vector<Maps> maps;
    std::vector<bool> casting, current, matched;
    std::unordered_multimap<uint32_t, uint32_t> lookup;
    bool primed = false, ready = false;

    // Each skinned vertex is a convex combination of transformed influences.
    // Project the support interval of each bone box onto both orthographic
    // shadow axes. Six texels cover the four-texel filter and rounding.
    using Rectangles = std::array<std::array<float, 4>, 2>;
    std::vector<Rectangles> previousBounds;
    static Rectangles project(const ViewportCamera &camera, const ResidentMesh &mesh, const MeshInstance &obj,
                              const std::vector<std::array<float, 16>> &bones)
    {
        Rectangles rectangles{{{1, 1, 0, 0}, {1, 1, 0, 0}}};
        auto compose = [](const float *m, const std::array<float, 4> &row) {
            std::array<float, 4> out;
            for (int c = 0; c < 4; ++c)
                out[c] = row[0] * m[4 * c] + row[1] * m[4 * c + 1] + row[2] * m[4 * c + 2];
            out[3] += row[3];
            return out;
        };
        for (unsigned layer = 0; layer < camera.cascades; ++layer)
        {
            const auto &m = camera.shadowVP[layer];
            auto &rect = rectangles[layer];
            for (unsigned axis = 0; axis < 2; ++axis)
            {
                const float scale = axis ? -.5f : .5f;
                const auto row = compose(obj.world, {m[axis] * scale, m[4 + axis] * scale, m[8 + axis] * scale,
                                                     m[12 + axis] * scale + .5f});
                for (const auto &box : mesh.bounds)
                {
                    auto r = row;
                    if (obj.jointCount && box.joint >= 0)
                    {
                        if (unsigned(box.joint) >= obj.jointCount)
                            return {{{-1, -1, 2, 2}, {-1, -1, 2, 2}}};
                        r = compose(bones[obj.palette + box.joint].data(), row);
                    }
                    else if (obj.flags)
                        r = compose(obj.node, row);
                    float lo = r[3], hi = r[3];
                    for (int k = 0; k < 3; ++k)
                    {
                        const float x = r[k] * (box.low[k] - obj.reach), y = r[k] * (box.high[k] + obj.reach);
                        lo += std::min(x, y);
                        hi += std::max(x, y);
                    }
                    if (!std::isfinite(lo) || !std::isfinite(hi))
                        return {{{-1, -1, 2, 2}, {-1, -1, 2, 2}}};
                    rect[axis] = std::min(rect[axis], lo - 6.f / camera.shadowSize);
                    rect[axis + 2] = std::max(rect[axis + 2], hi + 6.f / camera.shadowSize);
                }
            }
        }
        return rectangles;
    }

    // Cluster old and current caster footprints by added area. Merging can
    // only enlarge coverage, so a full cluster still gives correct shadows.
    static void mark(ViewportCamera &camera, const Rectangles &rectangles)
    {
        for (unsigned layer = 0; layer < camera.cascades; ++layer)
        {
            const auto &box = rectangles[layer];
            float best = std::numeric_limits<float>::infinity();
            unsigned slot = layer;
            for (unsigned i = layer; i < 8; i += 2)
            {
                const auto &r = camera.shadowChanges[i];
                if (r[0] > r[2])
                {
                    slot = i;
                    break;
                }
                const float width = std::max(r[2], box[2]) - std::min(r[0], box[0]);
                const float height = std::max(r[3], box[3]) - std::min(r[1], box[1]);
                const float extra = width * height - (r[2] - r[0]) * (r[3] - r[1]);
                if (extra < best)
                {
                    best = extra;
                    slot = i;
                }
                if (extra <= (box[2] - box[0]) * (box[3] - box[1]))
                    break;
            }
            auto &r = camera.shadowChanges[slot];
            for (int c = 0; c < 2; ++c)
            {
                r[c] = std::min(r[c], box[c]);
                r[c + 2] = std::max(r[c + 2], box[c + 2]);
            }
        }
    }

    bool prepare(const ViewportFrame &frame, ViewportCamera &camera)
    {
        auto key = frame.camera;
        key.viewport[2] = 0; // No graph programs. Built-in opaque materials have no time input.
        if (!primed || std::memcmp(&key, &reference, sizeof(key)))
        {
            // Drop asset ownership when the camera moves or changes scenes.
            if (ready)
            {
                maps.clear();
                meshes.clear();
                lookup.clear();
            }
            reference = key;
            primed = true;
            ready = false;
            return false;
        }
        current.assign(frame.instances.size(), false);
        for (auto &part : frame.shadowParts)
            current[part.first] = true;
        draws = frame.instances;
        if (!ready)
        {
            original = draws;
            lookup.clear();
            for (auto &p : frame.opaqueParts)
                lookup.emplace(draws[p.first].id, p.first);
            casting = current;
            meshes = frame.meshes;
            previousBounds.resize(original.size());
            for (auto &p : frame.shadowParts)
                previousBounds[p.first] = project(camera, *meshes[p.first], original[p.first], frame.joints);
            maps.assign(draws.size(), Maps{});
            for (auto &part : frame.opaqueParts)
                maps[part.first] = frame.materials[part.material];
            for (unsigned i = 0; i < draws.size(); ++i)
                draws[i].id = i + 1;
            ready = true;
            return true;
        }
        camera.history[0] = 1;
        for (auto &rect : camera.shadowChanges)
        {
            rect[0] = rect[1] = 1;
            rect[2] = rect[3] = 0;
        }
        for (auto &draw : draws)
            draw.id = 0;
        matched.assign(original.size(), false);
        for (auto &part : frame.opaqueParts)
        {
            const auto i = part.first;
            if (frame.instances[i].jointCount || frame.instances[i].shape)
                continue;
            const auto range = lookup.equal_range(frame.instances[i].id);
            for (auto it = range.first; it != range.second; ++it)
            {
                const auto k = it->second;
                if (!matched[k] && meshes[k] == frame.meshes[i] &&
                    !std::memcmp(&original[k], &frame.instances[i], sizeof(MeshInstance)) &&
                    maps[k] == frame.materials[part.material] && casting[k] == current[i])
                {
                    draws[i].id = k + 1;
                    matched[k] = true;
                    break;
                }
            }
        }
        // Only skip hidden work when the order of all matched opaque
        // draws is unchanged, including ties on coincident geometry.
        uint32_t visible[3]{};
        uint32_t last = 0;
        for (auto &part : frame.opaqueParts)
        {
            const uint32_t id = draws[part.first].id;
            if (!id)
                continue;
            if (id <= last)
            {
                std::fill_n(visible, 3, 0u);
                break;
            }
            last = id;
            if (id <= 96)
                visible[(id - 1) / 32] |= 1u << ((id - 1) % 32);
        }
        std::memcpy(camera.history + 1, visible, sizeof(visible));
        for (unsigned i = 0; i < original.size(); ++i)
            if (casting[i] && !matched[i])
                mark(camera, previousBounds[i]);
        for (unsigned i = 0; i < draws.size(); ++i)
            if (current[i] && !draws[i].id)
                mark(camera, project(camera, *frame.meshes[i], draws[i], frame.joints));
        return false;
    }
};

// Cache the original FP16 RGB verbatim. For fully opaque pixels only, the
// unused alpha lane can hold an exact FP16 integer from 1 through 2048.
// Larger drawings and partial coverage take the normal full shading path.
void EditorViewport::recordLighting(WGPUCommandEncoder encoder)
{
    if (!packLighting)
    {
        WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
        source.code = {R"WGSL(
@group(0) @binding(0) var colors: texture_2d<f32>;
@group(0) @binding(1) var ids: texture_2d<u32>;
@vertex fn corner(@builtin(vertex_index) i:u32)->@builtin(position) vec4f {
    return vec4f(vec2f(f32((i<<1u)&2u),f32(i&2u))*2.-1.,0.,1.);
}
@fragment fn pack(@builtin(position) p:vec4f)->@location(0) vec4f {
    let pixel=vec2i(p.xy);
    let color=textureLoad(colors,pixel,0);
    let id=textureLoad(ids,pixel,0).x;
    return vec4f(color.rgb,select(0.,f32(id),color.a==1. && id<=2048u));
}
)WGSL",
                       WGPU_STRLEN};
        WGPUShaderModuleDescriptor sm = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        sm.nextInChain = &source.chain;
        auto module = wgpuDeviceCreateShaderModule(device, &sm);
        WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
        target.format = WGPUTextureFormat_RGBA16Float;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = module;
        fragment.entryPoint = {"pack", WGPU_STRLEN};
        fragment.targetCount = 1;
        fragment.targets = &target;
        WGPURenderPipelineDescriptor pipeline = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pipeline.vertex.module = module;
        pipeline.vertex.entryPoint = {"corner", WGPU_STRLEN};
        pipeline.fragment = &fragment;
        packLighting = wgpuDeviceCreateRenderPipeline(device, &pipeline);
        wgpuShaderModuleRelease(module);
    }
    WGPUBindGroupEntry inputs[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
    inputs[0].binding = 0;
    inputs[0].textureView = colorView;
    inputs[1].binding = 1;
    inputs[1].textureView = idView;
    WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    group.layout = wgpuRenderPipelineGetBindGroupLayout(packLighting, 0);
    group.entryCount = 2;
    group.entries = inputs;
    auto binding = wgpuDeviceCreateBindGroup(device, &group);
    wgpuBindGroupLayoutRelease(group.layout);
    WGPURenderPassColorAttachment output = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    output.view = sceneColorView;
    output.loadOp = WGPULoadOp_Clear;
    output.storeOp = WGPUStoreOp_Store;
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachments = &output;
    desc.colorAttachmentCount = 1;
    auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
    wgpuRenderPassEncoderSetPipeline(pass, packLighting);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, binding, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuBindGroupRelease(binding);
}
