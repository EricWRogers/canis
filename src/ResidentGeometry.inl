// The source primitive owns its immutable GPU buffers. Entity transforms,
// material overrides and skin palettes remain per draw, even for shared rigs.
static WebGPU::ResidentMesh *ResidentGeometry(const ModelAsset::Primitive3D &part)
{
    auto &mesh = part.residentMesh;
    const auto device = WebGPU::editorDevice();
    if (mesh && mesh->device == device)
        return mesh.get();
    if (!device || part.bindVertices.empty() || (part.dynamicVertices && !part.hasSkinning) ||
        (part.hasSkinning && part.skinVertices.size() != part.bindVertices.size()))
        return nullptr;
    std::vector<WebGPU::MeshVertex> vertices(part.bindVertices.size());
    for (size_t i = 0; i < vertices.size(); ++i)
    {
        auto &dst = vertices[i];
        const auto &src = part.bindVertices[i];
        for (int j = 0; j < 3; ++j)
        {
            dst.position[j] = src.position[j];
            dst.normal[j] = src.normal[j];
        }
        for (int j = 0; j < 2; ++j)
            dst.uv[j] = src.uv[j];
        for (int j = 0; j < 4; ++j)
        {
            dst.color[j] = src.color[j];
            if (!part.hasSkinning)
                continue;
            dst.joints[j] = part.skinVertices[i].joints[j];
            dst.weights[j] = part.skinVertices[i].weights[j];
        }
    }
    if (part.detailIndices.empty()) mesh = WebGPU::uploadMesh(device, vertices, part.indices);
    else
    {
        auto indices = part.indices;
        indices.insert(indices.end(), part.detailIndices.begin(), part.detailIndices.end());
        mesh = WebGPU::uploadMesh(device, vertices, indices);
    }
    return mesh.get();
}

static bool AppendInstance(WebGPU::ViewportFrame &frame, const ModelAsset &asset,
                           const ModelAsset::Primitive3D &part, const ModelAsset::Pose3D *pose, bool applyNode,
                           const Matrix4 &matrix, const glm::mat3 &normals, const Color &tint,
                           const MaterialAsset *surface, uint32_t id, float program, float normalScale,
                           Vector3 emission, bool weather, bool &blend, const Matrix4 *&lastPalette,
                           uint32_t &lastOffset)
{
    auto *mesh = ResidentGeometry(part);
    if (!mesh || frame.instances.size() >= 65536)
        return false;
    Matrix4 node(1);
    glm::mat3 nodeNormal(1);
    WebGPU::MeshInstance instance{};
    if (part.hasSkinning)
    {
        if (!pose || part.skinIndex < 0 || size_t(part.skinIndex) >= pose->skinMatricesScratch.size())
            return false;
        const auto &palette = pose->skinMatricesScratch[part.skinIndex];
        if (palette.empty())
            return false;
        if (lastPalette != palette.data())
        {
            if (frame.joints.size() + palette.size() > 262144)
                return false;
            lastOffset = uint32_t(frame.joints.size());
            lastPalette = palette.data();
            frame.joints.resize(frame.joints.size() + palette.size());
            static_assert(sizeof(Matrix4) == sizeof(frame.joints.front()));
            std::memcpy(frame.joints.data() + lastOffset, lastPalette, palette.size() * sizeof(Matrix4));
        }
        instance.palette = lastOffset;
        instance.jointCount = uint32_t(palette.size());
    }
    else if (applyNode && part.nodeIndex >= 0)
    {
        const auto *source = asset.GetNode(part.nodeIndex);
        if (!source || (pose && size_t(part.nodeIndex) >= pose->globalNodeMatrices.size()))
            return false;
        node = pose ? pose->globalNodeMatrices[part.nodeIndex] : source->globalMatrix;
        const float determinant = glm::determinant(glm::mat3(node));
        if (!std::isfinite(determinant) || determinant < 1e-8f)
            return false;
        nodeNormal = glm::transpose(glm::inverse(glm::mat3(node)));
        instance.flags = 1;
    }
    if (part.shapes && pose)
        if (const auto &shape = asset.PoseShapes(*pose, size_t(&part - asset.BindPrimitives().data())))
        {
            // Two people in the same held pose do not share one, but both passes of one person do.
            constexpr size_t limit = size_t(120) << 20; // WebGPU promises 128 MB for one binding
            static_assert(sizeof(ModelAsset::ShapeBlock3D::Offset) == WebGPU::ShapeWords * sizeof(float));
            const size_t words = 2 + shape->offsets.size() * WebGPU::ShapeWords;
            if ((frame.shapeWords + words) * sizeof(float) <= limit)
            {
                instance.shape = uint32_t(frame.shapeWords);
                instance.reach = shape->reach;
                frame.shapes.push_back({std::shared_ptr<const void>(shape, shape->offsets.data()), shape->id, instance.shape,
                                        shape->first, uint32_t(shape->offsets.size())});
                frame.shapeWords += words;
            }
            else
            {
                static bool warned = false;
                if (!warned) Debug::Warning("Too many shape keys in view. Some figures are drawn without them.");
                warned = true;
            }
        }
    std::memcpy(instance.world, &matrix[0][0], sizeof(instance.world));
    std::memcpy(instance.node, &node[0][0], sizeof(instance.node));
    for (int c = 0; c < 3; ++c)
    {
        instance.glow[c] = emission[c];
        for (int r = 0; r < 3; ++r)
        {
            instance.normal[4 * c + r] = normals[c][r];
            instance.nodeNormal[4 * c + r] = nodeNormal[c][r];
        }
    }
    instance.glow[3] = normalScale;
    instance.surface[0] = surface ? surface->roughnessValue : .5f;
    instance.surface[1] = surface ? surface->specularValue : .5f;
    instance.surface[2] = surface ? surface->metallicValue : 0.f;
    instance.surface[3] = surface ? float(std::clamp(surface->roughnessChannel, 0, 3)) : 0.f;
    instance.id = id;
    instance.program = program;
    instance.weather = weather ? 1.f : 0.f;
    for (int c = 0; c < 4; ++c)
        instance.tint[c] = tint[c];
    blend |= tint.a * mesh->minimumAlpha < .999f;
    frame.instances.push_back(instance);
    frame.meshes.push_back(part.residentMesh);
    return true;
}
