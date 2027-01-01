// Immutable bind data is uploaded once. Both the color and shadow passes use
// the same skinning function and the same pose for the lifetime of the frame.
ResidentMesh::~ResidentMesh()
{
    if (vertices)
        wgpuBufferRelease(vertices);
    if (indices)
        wgpuBufferRelease(indices);
}

std::shared_ptr<ResidentMesh> uploadMesh(WGPUDevice device, const std::vector<MeshVertex> &vertices,
                                         const std::vector<uint32_t> &indices)
{
    if (vertices.empty() || indices.empty() ||
        *std::max_element(indices.begin(), indices.end()) >= vertices.size())
        return {};
    WGPULimits limits = WGPU_LIMITS_INIT;
    if (wgpuDeviceGetLimits(device, &limits) != WGPUStatus_Success ||
        vertices.size() > limits.maxBufferSize / sizeof(MeshVertex) ||
        indices.size() > limits.maxBufferSize / sizeof(uint32_t))
        return {};
    auto buffer = [&](WGPUBufferUsage usage, const void *source, size_t bytes) {
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = bytes;
        desc.usage = usage;
        desc.mappedAtCreation = true;
        auto result = wgpuDeviceCreateBuffer(device, &desc);
        void *mapped = result ? wgpuBufferGetMappedRange(result, 0, bytes) : nullptr;
        if (!mapped)
        {
            if (result)
                wgpuBufferRelease(result);
            return WGPUBuffer{};
        }
        std::memcpy(mapped, source, bytes);
        wgpuBufferUnmap(result);
        return result;
    };
    auto mesh = std::make_shared<ResidentMesh>();
    mesh->device = device;
    mesh->vertices = buffer(WGPUBufferUsage_Vertex, vertices.data(), vertices.size() * sizeof(MeshVertex));
    mesh->indices = buffer(WGPUBufferUsage_Index, indices.data(), indices.size() * sizeof(uint32_t));
    if (!mesh->vertices || !mesh->indices)
        return {};
    mesh->count = uint32_t(indices.size());
    for (const auto &v : vertices)
        mesh->minimumAlpha = std::min(mesh->minimumAlpha, v.color[3]);
    std::map<int, ResidentMesh::Bounds> boxes;
    for (auto &v : vertices)
    {
        auto include = [&](int joint) {
            auto [it, fresh] = boxes.try_emplace(joint);
            auto &box = it->second;
            box.joint = joint;
            for (unsigned c = 0; c < 3; ++c)
            {
                box.low[c] = fresh ? v.position[c] : std::min(box.low[c], v.position[c]);
                box.high[c] = fresh ? v.position[c] : std::max(box.high[c], v.position[c]);
            }
        };
        float sum = 0;
        for (unsigned j = 0; j < 4; ++j)
        {
            if (!std::isfinite(v.weights[j]) || v.weights[j] < 0 || !std::isfinite(v.joints[j]) ||
                v.joints[j] < 0 || v.joints[j] > 65535)
                return {};
            if (v.weights[j] > 0)
                include(int(v.joints[j]));
            sum += v.weights[j];
        }
        if (sum <= .000001f)
            include(-1);
    }
    for (auto &entry : boxes)
        mesh->bounds.push_back(entry.second);
    return mesh;
}

void EditorViewport::updateInstances(const ViewportFrame &frame, const std::vector<MeshInstance> &draws)
{
    auto write = [&](WGPUBuffer &buffer, const auto &values) {
        const size_t bytes = values.size() * sizeof(values.front());
        if (!buffer || wgpuBufferGetSize(buffer) < bytes)
        {
            // Changing a storage buffer invalidates the camera bind groups.
            mapSize = 0;
            if (buffer)
                wgpuBufferRelease(buffer);
            WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
            desc.size = 16384;
            while (desc.size < bytes)
                desc.size *= 2;
            desc.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
            buffer = wgpuDeviceCreateBuffer(device, &desc);
        }
        if (bytes)
            wgpuQueueWriteBuffer(queue, buffer, 0, values.data(), bytes);
    };
    static_assert(sizeof(MeshInstance) == 304);
    write(instanceData, draws);
    write(jointData, frame.joints);
    const size_t bytes = frame.shapeWords * sizeof(float);
    if (!shapeData || wgpuBufferGetSize(shapeData) < bytes)
    {
        mapSize = 0;
        shapesHeld.clear();
        if (shapeData)
            wgpuBufferRelease(shapeData);
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = 16;
        while (desc.size < bytes)
            desc.size *= 2;
        desc.size = std::min<uint64_t>(desc.size, std::max<uint64_t>(bytes, uint64_t(128) << 20));
        desc.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        shapeData = wgpuDeviceCreateBuffer(device, &desc);
    }
    std::vector<std::pair<uint64_t, uint32_t>> now;
    for (const auto &shape : frame.shapes)
    {
        const std::pair<uint64_t, uint32_t> key{shape.id, shape.at};
        const size_t i = now.size();
        now.push_back(key);
        // An earlier block that moved or grew may have written over this one, so its place in the row counts too.
        const bool held = i < shapesHeld.size() && shapesHeld[i] == key;
        if (held)
            continue;
        const uint32_t range[]{shape.first, shape.count};
        wgpuQueueWriteBuffer(queue, shapeData, shape.at * sizeof(float), range, sizeof(range));
        wgpuQueueWriteBuffer(queue, shapeData, (shape.at + 2) * sizeof(float), shape.offsets.get(),
                             size_t(shape.count) * ShapeWords * sizeof(float));
    }
    shapesHeld = std::move(now);
}

static void useResidentShaders(std::string &code)
{
    const auto shadow = code.find("@vertex fn shadow(");
    code.replace(shadow, code.find("// Orthographic shadow", shadow) - shadow, R"WGSL(
struct MeshInstance {
    world:mat4x4f, normal:mat3x3f, node:mat4x4f, nodeNormal:mat3x3f,
    tint:vec4f, surface:vec4f, glow:vec4f,
    id:u32, palette:u32, jointCount:u32, flags:u32,
    program:f32, weather:f32, shape:u32, reach:f32,
}
@group(0) @binding(4) var<storage,read> objects:array<MeshInstance>;
@group(0) @binding(5) var<storage,read> bones:array<mat4x4f>;
@group(0) @binding(7) var<storage,read> shapeOffsets:array<u32>;
struct BindVertex {
    @location(0) position:vec3f, @location(1) normal:vec3f,
    @location(2) uv:vec2f, @location(3) color:vec4f,
    @location(4) joints:vec4f, @location(5) weights:vec4f,
    @builtin(vertex_index) index:u32,
}
// The sum of the active shape keys, added before the bones bend the result.
fn shaped(rest:BindVertex, i:u32) -> BindVertex {
    var v = rest;
    let at = objects[i].shape;
    if (at != 0u) {
        let k = v.index-shapeOffsets[at];
        if (k < shapeOffsets[at+1u]) {
            let o = at+2u+6u*k;
            v.position += bitcast<vec3f>(vec3u(shapeOffsets[o],shapeOffsets[o+1u],shapeOffsets[o+2u]));
            v.normal += bitcast<vec3f>(vec3u(shapeOffsets[o+3u],shapeOffsets[o+4u],shapeOffsets[o+5u]));
        }
    }
    return v;
}
fn influence(v:BindVertex, i:u32, k:u32, sum:f32) -> Pose {
    let j = u32(v.joints[k]);
    if (j >= objects[i].jointCount || v.weights[k] <= 0.) {
        return Pose(vec3f(0),vec3f(0));
    }
    let joint = bones[objects[i].palette+j];
    let weight = v.weights[k]/sum;
    return Pose((joint*vec4f(v.position,1)).xyz*weight,(joint*vec4f(v.normal,0)).xyz*weight);
}
fn localPose(rest:BindVertex, i:u32)->Pose {
    let v = shaped(rest,i);
    let count = objects[i].jointCount;
    if (count != 0u) {
        let sum = dot(v.weights,vec4f(1));
        if (sum > .000001) {
            // Constant component indices avoid dynamic vector indexing on Metal.
            let a = influence(v,i,0u,sum);
            let b = influence(v,i,1u,sum);
            let c = influence(v,i,2u,sum);
            let d = influence(v,i,3u,sum);
            let p = a.position+b.position+c.position+d.position;
            let n = a.normal+b.normal+c.normal+d.normal;
            return Pose(p,select(vec3f(0,1,0),normalize(n),dot(n,n)>0.));
        }
    } else if (objects[i].flags != 0u) {
        let n = objects[i].nodeNormal*v.normal;
        return Pose((objects[i].node*vec4f(v.position,1)).xyz,select(v.normal,normalize(n),dot(n,n)>1e-12));
    }
    return Pose(v.position,v.normal);
}
fn worldPose(local:Pose, uv:vec2f, i:u32)->Pose {
    let m = objects[i].world;
    return deform((m*vec4f(local.position,1)).xyz, objects[i].normal*local.normal, uv,
                  vec4f(local.position,objects[i].program),m[0].xyz,m[1].xyz,m[2].xyz);
}
@vertex fn shadow(v:BindVertex, @builtin(instance_index) draw:u32)->@builtin(position) vec4f {
    let i = draw >> 2u;
    let pose = worldPose(localPose(v,i),v.uv,i);
    let p = camera.shadowVP[draw & 3u] * vec4f(pose.position,1);
    return vec4f(p.xy,(p.z+p.w)*.5,p.w);
}
)WGSL");
    const auto model = code.find("@vertex fn model(");
    code.replace(model, code.find("struct Result", model) - model, R"WGSL(
// No material varyings are needed when seeding the depth attachment.
// Match the color pass position exactly, including skinning and projection.
@vertex fn prime(v:BindVertex, @builtin(instance_index) i:u32)->@builtin(position) @invariant vec4f {
    let pose = worldPose(localPose(v,i),v.uv,i);
    return project(pose.position);
}
@vertex fn model(v:BindVertex, @builtin(instance_index) i:u32)->Vertex {
    let local = localPose(v,i);
    let pose = worldPose(local,v.uv,i);
    let color = v.color*objects[i].tint;
    let m = objects[i].world;
    let program = objects[i].program;
    let scale = select(vec2f(0),vec2f(length(m[0].xyz),length(m[1].xyz)),program>0.);
    return Vertex(project(pose.position),pose.position,color.rgb,objects[i].id,select(saturate(color.a),v.color.a,program<-12.5 && program>-13.5),
                  v.uv,pose.normal,objects[i].surface,objects[i].glow,vec4f(0),
                  vec4f(local.position,program),scale,objects[i].weather);
}
)WGSL");
}

void EditorViewport::DrawList::reset()
{
    if (bundle)
        wgpuRenderBundleRelease(bundle);
    bundle = nullptr;
    keys.clear();
}

// Commands depend on draw order, meshes and texture identity. Animated poses,
// world transforms, lights and tints are read from refreshed buffers on replay.
// Recreating the camera group also invalidates every bundle that references it.
void EditorViewport::drawList(WGPURenderPassEncoder pass, DrawList &list, const ViewportFrame &frame, int layer,
                              bool recordIds)
{
    const bool shadow = layer >= 0;
    const auto &parts = shadow ? frame.shadowParts : frame.opaqueParts;
    // Compare in place so bundle replay doesn't churn shared ownership for every draw.
    bool rebuild = !list.bundle || list.keys.size() != parts.size();
    list.keys.resize(parts.size());
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const auto &part = parts[i];
        const auto &mesh = frame.meshes[part.first];
        auto &key = list.keys[i];
        const uint32_t first = shadow ? 4 * part.first + uint32_t(layer) : part.first;
        Pass pipeline = Shadow;
        if (!shadow)
        {
            const auto &maps = frame.materials[part.material];
            const bool simple =
                frame.instances[part.first].program == 0 &&
                std::none_of(maps.begin() + 1, maps.end(), [](const auto &map) { return bool(map); });
            const bool sunOnly = !frame.camera.lightCount && !frame.probes && pipelines[SunOnly];
            pipeline = !simple   ? Material
                       : sunOnly ? (recordIds ? SunOnly : SunHistory)
                                 : (recordIds ? AlbedoRecord : Albedo);
            if (key.maps != maps)
            {
                key.maps = maps;
                rebuild = true;
            }
        }
        if (key.mesh != mesh || key.first != first || key.count != part.count || key.from != part.from ||
            key.pipeline != pipeline)
        {
            key.mesh = mesh;
            key.first = first;
            key.count = part.count;
            key.from = part.from;
            key.pipeline = pipeline;
            rebuild = true;
        }
    }
    if (rebuild)
    {
        if (list.bundle)
            wgpuRenderBundleRelease(list.bundle);
        list.bundle = nullptr;
        WGPURenderBundleEncoderDescriptor desc = WGPU_RENDER_BUNDLE_ENCODER_DESCRIPTOR_INIT;
        desc.depthStencilFormat = WGPUTextureFormat_Depth32Float;
        const WGPUTextureFormat formats[]{WGPUTextureFormat_RGBA16Float, WGPUTextureFormat_R32Uint};
        if (!shadow)
        {
            desc.colorFormatCount = samples > 1 ? 1 : 2;
            desc.colorFormats = formats;
            desc.sampleCount = samples;
        }
#ifdef CANIS_XR_VULKAN
        // A bundle must use the view mask of its destination pass. Shared
        // shadow maps remain single-layer even when the eyes are paired.
        if (multiview && !shadow) canis_xr_pass(true, false, nullptr);
#endif
        auto encoder = wgpuDeviceCreateRenderBundleEncoder(device, &desc);
#ifdef CANIS_XR_VULKAN
        if (multiview && !shadow) canis_xr_pass(false, false, nullptr);
#endif
        Pass current = PassCount;
        const ResidentMesh *bound = nullptr;
        WGPUBindGroup textures{};
        std::map<std::pair<Pass, Maps>, WGPUBindGroup> materials;
        if (!shadow && pipelines[PrimeDepth] && !std::getenv("CANIS_SKIP_PRIME"))
        {
            // A small positive bias leaves the real, unbiased first winner
            // untouched even where coplanar triangles share a depth value.
            wgpuRenderBundleEncoderSetPipeline(encoder, pipelines[PrimeDepth]);
            wgpuRenderBundleEncoderSetBindGroup(encoder, 0, groups[PrimeDepth], 0, nullptr);
            for (const auto &draw : list.keys)
            {
                if (draw.pipeline < Albedo)
                    continue;
                wgpuRenderBundleEncoderSetVertexBuffer(encoder, 0, draw.mesh->vertices, 0, WGPU_WHOLE_SIZE);
                wgpuRenderBundleEncoderSetIndexBuffer(encoder, draw.mesh->indices, WGPUIndexFormat_Uint32, 0,
                                                      WGPU_WHOLE_SIZE);
                wgpuRenderBundleEncoderDrawIndexed(encoder, draw.count, 1, draw.from, 0, draw.first);
            }
        }
        for (const auto &draw : list.keys)
        {
            if (draw.pipeline != current)
            {
                current = draw.pipeline;
                wgpuRenderBundleEncoderSetPipeline(encoder, pipelines[current]);
                wgpuRenderBundleEncoderSetBindGroup(encoder, 0, groups[current], 0, nullptr);
                textures = nullptr;
            }
            if (!shadow)
            {
                auto &binding = materials[{current, draw.maps}];
                if (!binding)
                {
                    WGPUBindGroupEntry entries[12]{};
                    for (unsigned i = 0; i < draw.maps.size(); ++i)
                    {
                        const auto &map = draw.maps[i] ? draw.maps[i] : white;
                        entries[2 * i].binding = 2 * i;
                        entries[2 * i].textureView = map->view;
                        entries[2 * i + 1].binding = 2 * i + 1;
                        entries[2 * i + 1].sampler = map->sampler;
                    }
                    WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    group.layout = wgpuRenderPipelineGetBindGroupLayout(pipelines[current], 1);
                    group.entries = entries;
                    group.entryCount = current >= Albedo && !vertexTextures ? 2 : 12;
                    binding = wgpuDeviceCreateBindGroup(device, &group);
                    wgpuBindGroupLayoutRelease(group.layout);
                }
                if (textures != binding)
                {
                    textures = binding;
                    wgpuRenderBundleEncoderSetBindGroup(encoder, 1, binding, 0, nullptr);
                }
            }
            if (bound != draw.mesh.get())
            {
                bound = draw.mesh.get();
                wgpuRenderBundleEncoderSetVertexBuffer(encoder, 0, bound->vertices, 0, WGPU_WHOLE_SIZE);
                wgpuRenderBundleEncoderSetIndexBuffer(encoder, bound->indices, WGPUIndexFormat_Uint32, 0,
                                                      WGPU_WHOLE_SIZE);
            }
            wgpuRenderBundleEncoderDrawIndexed(encoder, draw.count, 1, draw.from, 0, draw.first);
        }
        list.bundle = wgpuRenderBundleEncoderFinish(encoder, nullptr);
        wgpuRenderBundleEncoderRelease(encoder);
        for (auto &entry : materials)
            wgpuBindGroupRelease(entry.second);
    }
    wgpuRenderPassEncoderExecuteBundles(pass, 1, &list.bundle);
}
