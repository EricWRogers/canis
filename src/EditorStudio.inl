// Independent views keep the Inspector, model turntable and animation pose
// alive until ImGui submits the frame. Thumbnail jobs reuse the fourth target.
namespace Canis::Studio
{
enum Slot { Inspector, Turntable, Animator, Thumbnail, Count };
static std::unique_ptr<WebGPU::EditorViewport> targets[Count];
static std::unordered_map<std::string, uint64_t> thumbnails;

static void discard(const std::string &path)
{
    auto it = thumbnails.find(path);
    if (it == thumbnails.end()) return;
    EditorGraphics::ReleaseImage(it->second);
    thumbnails.erase(it);
}

static bool replace(const std::string &path, const unsigned char *pixels, int width, int height)
{
    auto id = EditorGraphics::CreateImage(width, height, pixels);
    if (!id) return false;
    discard(path);
    thumbnails.emplace(path, id);
    return true;
}

static bool load(const std::string &path, const std::filesystem::path &png)
{
    int w = 0, h = 0;
    stbi_set_flip_vertically_on_load(false);
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        stbi_load(png.string().c_str(), &w, &h, nullptr, 4), stbi_image_free);
    return pixels && w == 256 && h == 256 && replace(path, pixels.get(), w, h);
}

static uint64_t render(Slot slot, ModelAsset &model, const ModelAsset::Pose3D *pose,
                       MaterialAsset *material, float yaw, float pitch, float zoom, float aspect)
{
    Vector3 lo, hi;
    std::vector<ModelAsset::PrimitiveBuild3D> parts;
    if (!model.GetLocalBounds(lo, hi) || !model.ExportInspectionPrimitives(parts, pose) || parts.empty())
        return 0;
    if (pose || model.HasDeformingGeometry())
    {
        // Imported rest bounds can be in bind space, while retargeting and
        // root motion move the displayed vertices into a different space.
        lo = Vector3(std::numeric_limits<float>::max());
        hi = -lo;
        for (const auto &part : parts)
            for (const auto &vertex : part.vertices)
            {
                lo = glm::min(lo, vertex.position);
                hi = glm::max(hi, vertex.position);
            }
        if (!std::isfinite(glm::length(hi-lo)) || glm::any(glm::greaterThan(lo,hi))) return 0;
    }
    WebGPU::ViewportFrame frame;
    frame.clear = {.075, .09, .12, 1};
    const bool sphere = material != nullptr;
    aspect = std::clamp(aspect, .5f, 4.f);
    const int height = pose ? 384 : 256, width = int(height * aspect);
    const auto size = hi - lo;
    const float extent = pose ? glm::length(size) : std::max({size.x, size.y, size.z});
    const float scale = (sphere ? 1.50f : 1.72f) * zoom * std::min(aspect, 1.f) / std::max(.0001f, extent);
    auto matrix = glm::rotate(Matrix4(1), pitch, Vector3(1,0,0));
    matrix = glm::rotate(matrix, yaw, Vector3(0,1,0));
    matrix = glm::translate(glm::scale(matrix, Vector3(scale)), -(lo + hi) * .5f);
    const Vector3 eye(0, sphere ? .1f : 0.f, sphere ? 2.7f : 3.2f);
    const auto projection = glm::perspective(35.f * DEG2RAD, aspect, .05f, 64.f);
    const auto inverseProjection = glm::inverse(projection);
    const auto vp = projection * glm::lookAt(eye, Vector3(0), Vector3(0,1,0));
    auto &camera = frame.camera;
    for (int i=0; i<16; ++i)
    {
        camera.vp[i] = vp[i/4][i%4];
        camera.inverseProjection[i] = inverseProjection[i/4][i%4];
    }
    camera.viewport[0] = float(width);
    camera.viewport[1] = float(height);
    camera.viewport[2] = float(ImGui::GetTime());
    const auto sun = glm::normalize(Vector3(-.4f,-1.f,-.6f));
    for (int c=0; c<3; ++c)
    {
        camera.eyeSpacing[c] = eye[c];
        camera.ambient[c] = Vector3(.24f,.26f,.32f)[c];
        camera.light[c] = sun[c];
        camera.sun[c] = Vector3(1,.95f,.85f)[c];
    }
    for (const auto &part : parts)
    {
        std::array<int,6> ids{part.textureId, part.normalTextureId, -1, -1, -1, part.emissionTextureId};
        float program = 0;
        bool readsScene = false;
        auto tint = part.baseColor;
        auto emission = part.emissionFactor;
        if (material)
        {
            if (material->shaderId < 0) return 0;
            const auto &code = WebGPU::surfaceCode(*material);
            if (!code.supported) return 0;
            readsScene = code.body.find("sgScene") != std::string::npos;
            ids = {material->albedoId, material->normalId, material->specularId,
                   material->roughnessId, material->metallicId, material->emissionId};
            if (!code.body.empty())
            {
                program = WebGPU::registerSurface(frame, code.body);
                if (AssetManager::Get<ShaderAsset>(material->shaderId)->IsShaderGraph()) ids = code.textures;
            }
            tint *= material->color;
            emission = glm::pow(glm::max(Vector3(material->emissionColor),Vector3(0)),Vector3(2.2f))
                     * material->emissionIntensity;
        }
        auto &maps = frame.materials.emplace_back();
        for (size_t i=0; i<ids.size(); ++i)
        {
            if (ids[i] < 0) continue;
            auto *image = AssetManager::GetTexture(ids[i]);
            if (!image || !(maps[i] = image->GetInspectionImage())) return 0;
        }
        const auto offset = uint32_t(frame.vertices.size());
        for (const auto &v : part.vertices)
        {
            auto p = matrix * Vector4(v.position,1);
            auto n = glm::mat3(matrix) * v.normal;
            auto color = v.color * tint;
            WebGPU::ViewportVertex out{{p.x,p.y,p.z},{color.r,color.g,color.b},1,color.a};
            out.uv[0] = v.uv.x;
            out.uv[1] = v.uv.y;
            out.object[3] = program;
            for (int c=0; c<3; ++c)
            {
                out.object[c] = v.position[c];
                out.normal[c] = n[c];
                out.emission[c] = emission[c];
                for (int axis=0; axis<3; ++axis) out.basis[axis][c] = matrix[axis][c];
            }
            if (maps[1]) out.normalScale = material ? material->normalScale : 1.f;
            if (material)
            {
                out.surface[0] = material->roughnessValue;
                out.surface[1] = material->specularValue;
                out.surface[2] = material->metallicValue;
                out.surface[3] = float(std::clamp(material->roughnessChannel, 0, 3));
            }
            frame.vertices.push_back(out);
        }
        auto &batches = readsScene ? frame.alpha : frame.opaqueParts;
        batches.push_back({uint32_t(frame.indices.size()), uint32_t(part.indices.size()),
                                     true, uint32_t(frame.materials.size()-1)});
        for (auto i : part.indices) frame.indices.push_back(offset+i);
    }
    auto &target = targets[slot];
    if (!target) target = std::make_unique<WebGPU::EditorViewport>();
    return target->draw(WebGPU::editorDevice(), width, height, frame);
}

static uint64_t asset(Slot slot, const std::string &path, bool model)
{
    auto *mesh = AssetManager::GetModel(model ? path : "assets/defaults/models/sphere.glb");
    auto *material = model ? nullptr : AssetManager::GetMaterial(path);
    if (!mesh || (!model && !material)) return 0;
    const float spin = slot == Turntable ? float(ImGui::GetTime()) : 0.f;
    return render(slot, *mesh, nullptr, material, (model ? 32.f : 28.f)*DEG2RAD+spin,
                  (model ? -18.f : -12.f)*DEG2RAD, 1.f, 1.f);
}
}
