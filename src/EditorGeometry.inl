// Geometry inspection uses the renderer's live camera, LOD selection and
// hierarchical transforms. Decline the whole view if a pose would be lost.
if (!m_capturingProbe && !m_stereoFrame && WebGPU::editorActive())
{
    auto *request = _registry.ctx().find<SceneGrid>();
    if (request && request->requested)
    {
        size_t effectCount = 0;
        auto renderGeometry = [&]() -> uint64_t {
            WebGPU::ViewportFrame frame;
            const auto vp = projection * view;
            const auto ambient = scene->GetEnvironmentAmbientLight() * scene->GetEnvironmentAmbientLightIntensity();
            const auto background = window->GetClearColor();
            frame.clear = {background.r, background.g, background.b, 1};
            auto sun = GatherDirectionalLight(_registry);
            // Blockout maps often get their sun from a different runtime scene.
            // Provide a neutral inspection light without editing the environment.
            if (!sun.enabled)
            {
                sun.direction = glm::normalize(Vector3(-0.5f, -1, -0.35f));
                sun.color = Vector3(1);
                sun.intensity = 0.48f;
            }
            for (int i = 0; i < 4; ++i)
                for (int j = 0; j < 4; ++j)
                    frame.camera.vp[i * 4 + j] = vp[i][j];
            for (int i = 0; i < 3; ++i)
            {
                frame.camera.eyeSpacing[i] = cameraPosition[i];
                frame.camera.ambient[i] = ambient[i];
                frame.camera.light[i] = sun.direction[i];
                frame.camera.sun[i] = sun.color[i] * sun.intensity;
            }
            frame.camera.eyeSpacing[3] = request->scenePass ? request->spacing : 0.0f;
            frame.camera.light[3] = request->normals ? 1.f : 0.f;
            if (!request->normals && GetGraphicsSettings().postEffects && uint64_t(scene->GetEnvironmentPostProcessUUID()))
            {
                const auto path = AssetManager::GetPath(scene->GetEnvironmentPostProcessUUID());
                if (path == "Path was not found in AssetLibrary") return 0;
                auto *chain = AssetManager::GetPostProcess(path);
                if (!chain) return 0;
                const auto invP = glm::inverse(projection);
                const auto invV = glm::inverse(view);
                for (int i = 0; i < 16; ++i)
                {
                    frame.inverseProjection[i] = invP[i / 4][i % 4];
                    frame.inverseView[i] = invV[i / 4][i % 4];
                }
                for (const auto &pass : chain->GetPasses())
                {
                    if (!pass.enabled) continue;
                    if (frame.effects.size() >= 16) return 0;
                    using Effect = WebGPU::Renderer::Effect;
                    WebGPU::Renderer::PostPass stage{};
                    if (pass.shaderPath == "assets/shaders/postprocess_ssao") stage.effect = Effect::Occlusion;
                    else if (pass.shaderPath == "assets/shaders/postprocess_bloom") stage.effect = Effect::Bloom;
                    else if (pass.shaderPath == "assets/shaders/postprocess_color_correction") stage.effect = Effect::Correction;
                    else if (pass.shaderPath == "assets/shaders/postprocess_distance_fog") stage.effect = Effect::Fog;
                    else return 0;
                    stage.settings = {{pass.exposure, pass.contrast, pass.saturation},
                                      {pass.bloomThreshold, pass.bloomIntensity},
                                      {pass.ssaoRadius, pass.ssaoBias, pass.ssaoStrength},
                                      {pass.fogClearDistance, pass.fogDensity, pass.fogHeight, pass.fogHeightFalloff},
                                      {pass.fogColor.r, pass.fogColor.g, pass.fogColor.b, pass.fogMaxOpacity},
                                      {pass.blurStartDistance, pass.blurEndDistance, pass.distanceBlurRadius, pass.distanceBlurStrength}};
                    frame.effects.push_back(stage);
                }
            }
            std::vector<ModelAsset::PrimitiveBuild3D> primitives;
            for (const auto &candidate : m_batchCache->candidates)
            {
                const auto handle = candidate.handle;
                auto &model = _registry.get<Model>(handle);
                auto &transform = _registry.get<Transform>(handle);
                auto *entity = model.entity ? model.entity : transform.entity;
                const auto id = RenderModelId(handle, model);
                if (id < 0) continue;
                const auto &matrix = RenderMatrix(handle, transform);
                if (candidate.cullable && BoundsOutsideFrustum(vp * matrix, candidate.minimum, candidate.maximum))
                    continue;
                auto *asset = AssetManager::GetModel(id);
                if (!entity || !asset || candidate.transparent) return 0;
                const auto index = scene->GetEntityIndex(*entity);
                if (index < 0) return 0;
                const auto *pose = RenderPose(_registry.try_get<ModelAnimation>(handle), model, *asset);
                if (!asset->ExportInspectionPrimitives(primitives, pose, model.nodeIndex, model.applyNodeTransform))
                    return 0;

                // Replace resident overview ranges with their high-detail tiles.
                // Drawing both surfaces causes z-fighting at tile boundaries.
                if (auto *stream = _registry.try_get<TerrainStream>(handle); stream && !stream->tiles.empty())
                {
                    auto *terrain = _registry.try_get<Terrain>(handle);
                    if (!terrain || primitives.size() != 1) return 0;
                    auto *data = AssetManager::GetTerrain(AssetManager::ResolvePath(terrain->terrain));
                    if (!data) return 0;
                    stream->Update(*entity, *data, cameraPosition);
                    auto overview = std::move(primitives.front().indices);
                    primitives.front().indices.clear();
                    std::vector<ModelAsset::PrimitiveBuild3D> detail;
                    for (const auto &tile : stream->tiles)
                    {
                        if (BoundsOutsideFrustum(vp * matrix, tile.low, tile.high)) continue;
                        if (tile.detail)
                        {
                            if (!tile.detail->ExportStaticPrimitives(detail)) return 0;
                            for (auto &part : detail) primitives.push_back(std::move(part));
                        }
                        else
                        {
                            const size_t start = tile.range.first, end = start + tile.range.count;
                            if (end > overview.size()) return 0;
                            auto &indices = primitives.front().indices;
                            indices.insert(indices.end(), overview.begin() + start, overview.begin() + end);
                        }
                    }
                }
                const auto *material = _registry.try_get<Material>(handle);
                // Bare terrain has white vertices and no albedo. Mid-gray keeps
                // slopes legible under the scene's sun and bloom in Solid.
                const bool bareTerrain = _registry.try_get<Terrain>(handle) && !material;
                for (const auto &part : primitives)
                {
                    if (part.indices.empty()) continue;
                    if (frame.vertices.size() + part.vertices.size() > 4000000 ||
                        frame.indices.size() + part.indices.size() > 16000000)
                        return 0;
                    auto tint = LODColor(handle, model.color) * part.baseColor;
                    if (bareTerrain)
                        tint *= Color(0.42f, 0.42f, 0.42f, 1.0f);
                    if (material)
                    {
                        tint *= material->color;
                        auto id = material->materialId;
                        const auto slot = part.materialSlot;
                        if (slot >= 0 && size_t(slot) < material->materialIds.size() && material->materialIds[slot] >= 0)
                            id = material->materialIds[slot];
                        if (id >= 0)
                            if (auto *surface = AssetManager::GetMaterial(id))
                                tint *= surface->color;
                    }
                    const auto first = static_cast<uint32_t>(frame.vertices.size());
                    for (const auto &v : part.vertices)
                    {
                        const auto world = matrix * Vector4(v.position, 1);
                        const auto color = tint * v.color;
                        frame.vertices.push_back({{world.x, world.y, world.z}, {color.r, color.g, color.b}, uint32_t(index + 1)});
                    }
                    for (auto i : part.indices)
                    {
                        if (i >= part.vertices.size()) return 0;
                        frame.indices.push_back(first + i);
                    }
                }
            }
            effectCount = frame.effects.size();
            return WebGPU::drawViewport(request->scenePass, window->GetScreenWidth(), window->GetScreenHeight(), frame);
        };
        auto &image = request->scenePass ? request->sceneImage : request->gameImage;
        image = renderGeometry();
        if (image)
        {
            static bool reported[2]{};
            if (!reported[request->scenePass])
            {
                Debug::Log("WebGPU native geometry: %s (%s), effects=%u", request->scenePass ? "Scene" : "Game",
                           request->normals ? "normals" : "solid", unsigned(effectCount));
                reported[request->scenePass] = true;
            }
            glDisable(GL_CULL_FACE);
            glDisable(GL_BLEND);
            glDisable(GL_DEPTH_TEST);
            return;
        }
    }
}
