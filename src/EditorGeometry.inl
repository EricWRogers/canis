// Geometry inspection uses the renderer's live camera, LOD selection and
// hierarchical transforms. Decline the whole view if a pose would be lost.
if ((!m_capturingProbe || GraphicsBackend::webGPUOnly) && (!m_stereoFrame || GraphicsBackend::webGPUOnly) && WebGPU::editorActive())
{
    auto *request = _registry.ctx().find<SceneGrid>();
    if (request && request->requested)
    {
        const bool materials = request->mode == SceneGrid::Mode::Materials;
        unsigned programCount = 0, probeCount = 0, painted = 0, plants = 0;
        bool hasSky = false, hasClouds = false;
        size_t effectCount = 0;
        unsigned localLights = 0, cascades = 0;
        std::uint32_t effectLights = 0; // which of the lights come from effects, one bit each
        auto renderGeometry = [&](bool resident = false) -> uint64_t {
            WebGPU::ViewportFrame frame;
            frame.reuseStereoShadows = m_stereoFrame && m_stereoShadowReady;
            frame.useRates = m_stereoFrame && VR::GPU::useRates;
            frame.rateCapable = m_stereoFrame && VR::GPU::rateCapable;
            frame.otherX = VR::GPU::otherX;
            frame.otherY = VR::GPU::otherY;
            frame.rateX = VR::GPU::centerX;
            frame.rateY = VR::GPU::centerY;
            frame.camera.viewport[0] = float(window->GetScreenWidth());
            frame.camera.viewport[1] = float(window->GetScreenHeight());
            // Both eyes must evaluate animated materials at one instant.
            if (!m_stereoFrame || !m_stereoShadowReady)
                m_stereoShaderTime = float(Time::TimeSinceLaunch()) / 1000.f;
            frame.camera.viewport[2] = m_stereoShaderTime;
            auto wetness = scene->GetSurfaceWetnessSettings();
            wetness.Sanitize();
            frame.camera.weather[0] = wetness.enabled ? wetness.amount : -1.f;
            frame.camera.weather[1] = wetness.dryRoughness;
            frame.camera.weather[2] = wetness.wetRoughness;
            frame.camera.weather[3] = wetness.darkening;
            const auto vp = projection * view;
            auto ambient = scene->GetEnvironmentAmbientLight() * scene->GetEnvironmentAmbientLightIntensity();
            const auto ground = scene->GetEnvironmentGroundLight();
            for (int c = 0; c < 3; ++c) frame.camera.ground[c] = ground[c];
            const auto background = window->GetClearColor();
            frame.clear = {background.r, background.g, background.b, 1};
            auto sun = GatherDirectionalLight(_registry);
            const auto lighting = materials ? RenderLightingScenario() : LightingScenarioBlend{};
            const bool useBakes = materials && scene->GetBakingSettings().lightmaps;
            if (materials)
            {
                const float blend = lighting.from && lighting.to ? glm::clamp(lighting.blend, 0.f, 1.f) : 0.f;
                auto resolve = [&](const LightingScenario *scenario, auto &image) {
                    std::string path = scenario ? scenario->skyboxPath : std::string{};
                    const UUID id = scenario ? UUID(scenario->skyboxUUID) : scene->GetEnvironmentSkyboxUUID();
                    if (path.empty() && uint64_t(id)) path = AssetManager::GetPath(id);
                    if (path.empty() || path == "Path was not found in AssetLibrary") return true;
                    image = WebGPU::inspectionSky(path);
                    return bool(image);
                };
                if (!resolve(lighting.from, frame.sky)) return 0;
                if (lighting.to && !resolve(lighting.to, frame.targetSky)) return 0;
                auto &camera = frame.camera;
                camera.skyMix[0] = lighting.from ? lighting.from->skyboxIntensity : 1.f;
                camera.skyMix[1] = lighting.to ? lighting.to->skyboxIntensity : 1.f;
                camera.skyMix[2] = blend;
                float coverage = .4f, density = 1.f;
                if (lighting.from)
                {
                    const auto &a = *lighting.from;
                    const auto &b = lighting.to ? *lighting.to : a;
                    coverage = glm::mix(a.cloudCoverage, b.cloudCoverage, blend);
                    density = glm::mix(a.cloudDensity, b.cloudDensity, blend);
                    ambient = glm::mix(a.ambientLight * a.ambientIntensity, b.ambientLight * b.ambientIntensity, blend);
                    const auto direction = glm::mix(a.sunDirection, b.sunDirection, blend);
                    sun.direction = glm::length(direction) > .0001f ? glm::normalize(direction) : Vector3(0,-1,0);
                    sun.color = glm::mix(Vector3(a.sunColor), Vector3(b.sunColor), blend);
                    sun.intensity = glm::mix(a.sunEnabled ? a.sunIntensity : 0.f, b.sunEnabled ? b.sunIntensity : 0.f, blend);
                    sun.enabled = sun.intensity > 0;
                }
                if (!m_capturingProbe && !m_inspectionProbePixels.empty() && !m_inspectionProbes)
                {
                    m_inspectionProbes = WebGPU::makeProbes(m_inspectionProbePixels);
                    if (!m_inspectionProbes) return 0;
                    std::vector<float>().swap(m_inspectionProbePixels);
                }
                if (!m_capturingProbe && m_inspectionProbes)
                {
                    const auto count = m_probeSettings.size();
                    const auto &sh = lighting.from ? m_scenarioProbeIrradiance : m_probeIrradiance;
                    auto offset = [&](const LightingScenario *s) -> size_t {
                        if (!s) return 0;
                        auto it = std::find(m_scenarioProbeIds.begin(),m_scenarioProbeIds.end(),s->id);
                        return size_t(it-m_scenarioProbeIds.begin())*count;
                    };
                    const auto a = offset(lighting.from), b = offset(lighting.to);
                    if (count > 6 || std::max(a,b)+count > sh.size()) return 0;
                    frame.probes = m_inspectionProbes;
                    camera.probeInfo[0] = float(count);
                    camera.probeInfo[1] = float(a);
                    camera.probeInfo[2] = float(b);
                    camera.probeInfo[3] = blend;
                    for (size_t i=0; i<count; ++i)
                    {
                        auto &out = camera.probes[i];
                        const auto &p = m_probeSettings[i];
                        out.params[0] = p.blendDistance;
                        out.params[1] = p.diffuseIntensity;
                        out.params[2] = scene->GetEnvironmentReflectionsEnabled() ? p.specularIntensity : 0;
                        for (int c=0; c<3; ++c)
                        {
                            out.position[c] = p.position[c];
                            out.extent[c] = p.halfExtents[c];
                            for (int j=0; j<9; ++j)
                                out.sh[j][c] = glm::mix(sh[a+i][j][c],sh[b+i][j][c],blend);
                        }
                    }
                }
                auto clouds = scene->GetCloudVolumeSettings();
                clouds.Sanitize();
                if (clouds.enabled && coverage > .0001f && density > .0001f)
                {
                    frame.cloudNoise = CloudNoisePixels().data();
                    camera.skyMix[3] = float(clouds.steps);
                    camera.cloudMin[0] = clouds.center.x - clouds.halfExtents.x;
                    camera.cloudMin[1] = clouds.baseHeight;
                    camera.cloudMin[2] = clouds.center.y - clouds.halfExtents.y;
                    camera.cloudMin[3] = clouds.noiseScale;
                    camera.cloudMax[0] = clouds.center.x + clouds.halfExtents.x;
                    camera.cloudMax[1] = clouds.baseHeight + clouds.thickness;
                    camera.cloudMax[2] = clouds.center.y + clouds.halfExtents.y;
                    camera.cloudMax[3] = clouds.extinction;
                    const double time = EnvironmentPreview::RenderTime(*scene);
                    for (int i = 0; i < 2; ++i)
                        camera.cloudWind[i] = float(std::fmod(time * clouds.windVelocity[i], 1. / clouds.noiseScale));
                    camera.cloudWind[2] = glm::clamp(coverage, 0.f, 1.f);
                    camera.cloudWind[3] = glm::clamp(density, 0.f, 8.f);
                    for (int i = 0; i < 3; ++i)
                        camera.cloudSun[i] = sun.enabled ? sun.color[i] * sun.intensity : 0.f;
                    camera.cloudSun[3] = float(window->GetScreenHeight());
                }
                // Sky directions rotate with the camera but never translate.
                const auto ray = glm::inverse(projection * Matrix4(glm::mat3(view)));
                for (int i = 0; i < 16; ++i) camera.skyRay[i] = ray[i / 4][i % 4];
                hasSky = frame.sky || frame.targetSky;
                hasClouds = frame.cloudNoise != nullptr;
            }
            const auto &settings = GetGraphicsSettings();
            frame.antiAliasing = m_capturingProbe ? 1 : settings.antiAliasing;
            Matrix4 shadowFit[3]{Matrix4(1), Matrix4(1), Matrix4(1)};
            if (!request->normals)
            {
                static_assert(MaxRuntimePointLights <= 32);
                for (const auto &light : GatherPointLights(_registry, cameraPosition))
                {
                    if (light.effect) effectLights |= std::uint32_t(1) << frame.camera.lightCount;
                    auto &out = frame.camera.lights[frame.camera.lightCount++];
                    for (int i = 0; i < 3; ++i)
                    {
                        out.positionRange[i] = light.position[i];
                        out.colorIntensity[i] = light.color[i];
                        out.directionOuter[i] = light.direction[i];
                    }
                    out.positionRange[3] = light.range;
                    out.colorIntensity[3] = light.intensity;
                    out.directionOuter[3] = light.cone.y;
                    out.cone[0] = light.cone.x;
                    out.cone[1] = float(light.mode);
                }
                localLights = frame.camera.lightCount;
                if (sun.enabled && settings.shadowMapSize > 0)
                {
                    const auto size = std::min(settings.shadowMapSize, 2048);
                    const float distance = settings.shadowDistance;
                    const float reach = std::min(cameraFarClip, std::isfinite(distance) && distance > 0
                        ? std::max(1.f, distance) : std::clamp(cameraFarClip * .5f, 40.f, 120.f));
                    const auto invP = glm::inverse(projection);
                    const auto invV = glm::inverse(view);
                    const auto *views = m_stereoFrame ? m_stereoViews : nullptr;
                    const auto *projections = m_stereoFrame ? m_stereoProjections : nullptr;
                    const auto farFit = FitDirectionalShadow(invP, invV, cameraPosition, sun.direction,
                                                             reach, 20.f, 8.f, 50.f, size, views, projections);
                    shadowFit[0] = farFit.matrix;
                    cascades = settings.shadowCascades > 1 && reach >= 12.f ? 2 : 1;
                    const float nearEnd = std::min(24.f, reach / 3.f);
                    frame.camera.scale[0] = farFit.scale.x;
                    frame.camera.scale[1] = farFit.scale.y;
                    if (cascades == 2)
                    {
                        const auto nearFit = FitDirectionalShadow(invP, invV, cameraPosition, sun.direction,
                            nearEnd, 4.f, 2.f, (farFit.scale.y + .1f) * .5f, size, views, projections);
                        shadowFit[1] = nearFit.matrix;
                        frame.camera.scale[2] = nearFit.scale.x;
                        frame.camera.scale[3] = nearFit.scale.y;
                        if (const auto close = settings.shadowCascades > 2 ? FindCloseUp(_registry, projection, invV) : ShadowCloseUp{}; close.weight > 0)
                        {
                            const auto fit = PlaceDirectionalShadow(close.center, sun.direction, close.Extent(), 0.f,
                                                                    (farFit.scale.y + .1f) * .5f, size);
                            shadowFit[2] = fit.matrix;
                            frame.camera.closeUp[0] = close.weight;
                            frame.camera.closeUp[1] = fit.scale.x;
                            frame.camera.closeUp[2] = fit.scale.y;
                            cascades = 3;
                        }
                    }
                    for (int i = 0; i < 4; ++i)
                        frame.camera.viewDepth[i] = -view[i][2];
                    frame.camera.ranges[0] = nearEnd * .75f;
                    frame.camera.ranges[1] = nearEnd;
                    frame.camera.ranges[2] = reach * .85f;
                    frame.camera.ranges[3] = reach;
                    frame.camera.softness = std::isfinite(settings.shadowSoftness)
                        ? std::clamp(settings.shadowSoftness, 0.f, .1f) : 0.f;
                    frame.camera.cascades = cascades;
                    frame.camera.shadowSize = size;
                    for (unsigned layer = 0; layer < cascades; ++layer)
                        for (int i = 0; i < 16; ++i)
                            frame.camera.shadowVP[layer][i] = shadowFit[layer][i / 4][i % 4];
                }
            }
            // Blockout maps often get their sun from a different runtime scene.
            // Provide a neutral inspection light without editing the environment.
            if (!sun.enabled && !lighting.from)
            {
                sun.direction = glm::normalize(Vector3(-0.5f, -1, -0.35f));
                sun.color = Vector3(1);
                sun.intensity = 0.48f;
                // Only unbaked surfaces need a synthetic inspection light.
                frame.camera.sun[3] = 1.f;
            }
            else
                frame.camera.sun[3] = float(sun.mode);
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
            const auto inverseProjection = glm::inverse(projection);
            for (int i=0; i<16; ++i)
                frame.camera.inverseProjection[i] = inverseProjection[i/4][i%4];
            if (!m_capturingProbe && !request->normals && GetGraphicsSettings().postEffects && uint64_t(scene->GetEnvironmentPostProcessUUID()))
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
                    else
                    {
                        stage.effect = Effect::Custom;
                        stage.body = WebGPU::postBody(pass.shaderPath);
                        if (stage.body.empty())
                        {
                            if (GraphicsBackend::webGPUOnly) continue;
                            return 0;
                        }
                    }
                    stage.settings = {{pass.exposure, pass.contrast, pass.saturation},
                                      {pass.bloomThreshold, pass.bloomIntensity},
                                      {pass.ssaoRadius, pass.ssaoBias, pass.ssaoStrength, pass.ssaoDistance},
                                      {pass.fogClearDistance, pass.fogDensity, pass.fogHeight, pass.fogHeightFalloff},
                                      {pass.fogColor.r, pass.fogColor.g, pass.fogColor.b, pass.fogMaxOpacity},
                                      {pass.blurStartDistance, pass.blurEndDistance, pass.distanceBlurRadius, pass.distanceBlurStrength}};
                    frame.effects.push_back(stage);
                }
            }
            // Blended things come after the haze pass, unless bloom would miss them then.
            DistanceHaze haze;
            for (size_t i = 0; i < frame.effects.size() && !haze; ++i)
            {
                using Effect = WebGPU::Renderer::Effect;
                const auto &stage = frame.effects[i];
                if (stage.effect == Effect::Bloom) break;
                if (stage.effect != Effect::Fog) continue;
                const auto &s = stage.settings;
                haze = {s.fog[0], s.fog[1], s.fog[2], s.fog[3], s.colorOpacity[3], {s.colorOpacity[0], s.colorOpacity[1], s.colorOpacity[2]}};
                frame.effectsBeforeBlending = i + 1;
                std::copy_n(s.fog, 4, frame.camera.fog);
                std::copy_n(s.colorOpacity, 4, frame.camera.fogColor);
                break;
            }
            // Share only camera-independent data. The second eye still computes
            // its own projection, lighting, fog, trail facing and gaze position.
            auto &shared = m_batchCache->stereoGeometry;
            const bool share = m_stereoFrame && !request->scenePass && !request->probeFrame;
            if (share && !m_stereoShadowReady)
            {
                shared = {};
                m_batchCache->stereoGeometryReady = false;
            }
            auto moveGeometry = [](auto &to, auto &from) {
                to.vertices = std::move(from.vertices);
                to.meshes = std::move(from.meshes);
                to.instances = std::move(from.instances);
                to.joints = std::move(from.joints);
                to.shapes = std::move(from.shapes);
                to.shapeWords = from.shapeWords;
                to.indices = std::move(from.indices);
                to.shadowIndices = std::move(from.shadowIndices);
                to.shadowParts = std::move(from.shadowParts);
                to.opaqueParts = std::move(from.opaqueParts);
                to.alpha = std::move(from.alpha);
                to.materials = std::move(from.materials);
                to.surfaces = std::move(from.surfaces);
                to.surfaceUsed = std::move(from.surfaceUsed);
                to.readsScene = from.readsScene;
            };
            const bool reuse = share && m_stereoShadowReady && m_batchCache->stereoGeometryReady;
            if (!request->probeFrame && !reuse) m_batchCache->surfaces.begin(frame);
            if (reuse)
            {
                moveGeometry(frame, shared);
                frame.reuseGeometry = true;
                m_batchCache->stereoGeometryReady = false;
            }
            else
            {
                struct TranslucentPart
                {
                    int priority;
                    float distanceSquared;
                    bool writeDepth;
                    uint32_t material;
                    std::vector<uint32_t> indices;
                    uint32_t instance = 0;
                    WebGPU::ViewportFrame::Cull cull{};
                    uint32_t from = 0, count = 0;
                };
                // Blended materials show their far side unless they cull it, as with OpenGL.
                const auto cullOf = [](const MaterialAsset *surface) {
                    using Cull = WebGPU::ViewportFrame::Cull;
                    if (!surface) return Cull::None;
                    return surface->info & MATERIAL_BACK_FACE_CULLING ? Cull::Back :
                           surface->info & MATERIAL_FRONT_FACE_CULLING ? Cull::Front : Cull::None;
                };
                std::vector<TranslucentPart> translucent;
                if (resident)
                {
                    // Start with one part per candidate. Limit the initial
                    // allocation when most of a large level may be culled.
                    const size_t n = std::min<size_t>(m_batchCache->candidates.size(), 512);
                    frame.instances.reserve(n);
                    frame.meshes.reserve(n);
                    frame.materials.reserve(n);
                    frame.opaqueParts.reserve(n);
                    if (cascades) frame.shadowParts.reserve(n);
                }
                size_t indexCount = 0;
                std::vector<ModelAsset::PrimitiveBuild3D> primitives;
                const auto otherVP = share ? m_stereoProjections[1] * m_stereoViews[1] : vp;
                // Several primitives on one rig usually share a bone palette.
                // Skinning matrices stay immutable while we collect this frame.
                const Matrix4* lastPalette = nullptr;
                uint32_t lastOffset = 0;
                for (const auto &candidate : m_batchCache->candidates)
                {
                    const auto handle = candidate.handle;
                    auto &model = _registry.get<Model>(handle);
                    auto &transform = _registry.get<Transform>(handle);
                    auto *entity = model.entity ? model.entity : transform.entity;
                    const auto id = RenderModelId(handle, model);
                    if (id < 0) continue;
                    const auto &matrix = RenderMatrix(handle, transform);
                    // Keep off-camera casters whose shadows can fall into the view.
                    auto outside = [&](const Vector3 &low, const Vector3 &high) {
                        if (!BoundsOutsideFrustum(vp * matrix, low, high)) return false;
                        if (share && !BoundsOutsideFrustum(otherVP * matrix, low, high)) return false;
                        if (model.castShadow)
                            for (unsigned layer = 0; layer < cascades; ++layer)
                                if (!BoundsOutsideFrustum(shadowFit[layer] * matrix, low, high)) return false;
                        return true;
                    };
                    if (candidate.cullable && outside(candidate.minimum, candidate.maximum))
                        continue;
                    auto *asset = id == model.modelId ? candidate.asset : AssetManager::GetModel(id);
                    if (!entity || !asset) return 0;
                    const auto index = scene->GetEntityIndex(*entity);
                    if (index < 0) return 0;
                    const auto *pose = RenderPose(_registry.try_get<ModelAnimation>(handle), model, *asset);
                    if (resident && !pose && asset->HasDeformingGeometry()) pose = &asset->SharedPose();
                    if (!resident && !asset->ExportInspectionPrimitives(primitives, pose, model.nodeIndex, model.applyNodeTransform))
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
                            if (outside(tile.low, tile.high)) continue;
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
                    TerrainAsset *paint = nullptr;
                    if (materials)
                        if (const auto *terrain = _registry.try_get<Terrain>(handle))
                        {
                            auto *data = AssetManager::GetTerrain(AssetManager::ResolvePath(terrain->terrain));
                            if (data && std::any_of(std::begin(data->layers),std::end(data->layers),
                                [](const auto &layer){return !layer.texturePath.empty();})) paint = data;
                        }
                    const Color lodColor = LODColor(handle, model.color);
                    auto appendParts = [&](const auto &parts, const Matrix4 &matrix, bool plant) -> bool {
                        const auto basis = glm::mat3(matrix);
                        const auto normals = materials && std::abs(glm::determinant(basis)) > 1e-8f
                            ? glm::transpose(glm::inverse(basis)) : glm::mat3(1.f);
                        for (const auto &part : parts)
                        {
                            constexpr bool cached = std::is_same_v<std::decay_t<decltype(part)>, ModelAsset::Primitive3D>;
                            if constexpr (cached)
                            {
                                if (model.nodeIndex >= 0 && model.nodeIndex != part.nodeIndex) continue;
                                if (part.bakedLighting) return false;
                            }
                            if (part.indices.empty()) continue;
                            const auto &sourceVertices = [&]() -> const auto & {
                                if constexpr (std::is_same_v<std::decay_t<decltype(part)>, ModelAsset::Primitive3D>)
                                    return part.bindVertices;
                                else return part.vertices;
                            }();
                            // Meshes that stay on the device add nothing to the frame's own buffers.
                            if (!cached && (frame.vertices.size() + sourceVertices.size() > 4000000 ||
                                indexCount + part.indices.size() > 16000000))
                                return false;
                            auto tint = lodColor * part.baseColor;
                            if (bareTerrain && !paint && !plant)
                                tint *= Color(0.42f, 0.42f, 0.42f, 1.0f);
                            const MaterialAsset *surface = nullptr;
                            if (material)
                            {
                                tint *= material->color;
                                auto id = material->materialId;
                                const auto slot = part.materialSlot;
                                if (slot >= 0 && size_t(slot) < material->materialIds.size() && material->materialIds[slot] >= 0)
                                    id = material->materialIds[slot];
                                if (id >= 0)
                                    surface = AssetManager::GetMaterial(id);
                                if (surface)
                                    tint *= surface->color;
                            }
                            const auto first = static_cast<uint32_t>(frame.vertices.size());
                            bool blend = false;
                            uint32_t mapIndex = 0;
                            float program = 0;
                            float normalScale = 0;
                            Vector3 emission(0);
                            if (materials)
                            {
                                // Depth is kept in sixteenths, as in OpenGL. Below half a step it is plain in both.
                                const Vector4 skin = Material::SkinOf(material);
                                const bool living = skin.x > 0.f;
                                int maps[] = {
                                    surface && surface->albedoId >= 0 ? surface->albedoId : part.textureId,
                                    surface && surface->normalId >= 0 ? surface->normalId : part.normalTextureId,
                                    surface ? surface->specularId : -1,
                                    surface ? surface->roughnessId : living ? part.roughnessTextureId : -1,
                                    surface ? surface->metallicId : -1,
                                    surface && surface->emissionId >= 0 ? surface->emissionId : part.emissionTextureId
                                };
                                if (surface && surface->shaderId >= 0)
                                {
                                    const auto &code = WebGPU::surfaceCode(*surface);
                                    if (!code.supported) return false;
                                    if (!code.body.empty())
                                    {
                                        program = WebGPU::registerSurface(frame,code.body);
                                        blend = code.body.find("sgSceneColor(") != std::string::npos ||
                                                code.body.find("sgSceneDepthDifference(") != std::string::npos;
                                        frame.readsScene |= blend;
                                        const auto *shader = AssetManager::Get<ShaderAsset>(surface->shaderId);
                                        if (shader && shader->IsShaderGraph())
                                        {
                                            // The graph loader marks an unconnected alpha output as instancing-safe.
                                            blend |= !shader->SupportsGraphInstancing();
                                            std::copy(code.textures.begin(),code.textures.end(),maps);
                                        }
                                    }
                                }
                                mapIndex = uint32_t(frame.materials.size());
                                auto &images = frame.materials.emplace_back();
                                for (size_t m = 0; m < images.size(); ++m)
                                {
                                    if (maps[m] < 0) continue;
                                    auto *asset = AssetManager::GetTexture(maps[m]);
                                    if (!asset || !(images[m] = asset->GetInspectionImage())) return false;
                                }
                                if (paint && !plant && !program)
                                {
                                    images = {};
                                    images[0] = paint->GetInspectionSplatmap();
                                    if (!images[0]) return false;
                                    for (int l=0; l<4; ++l)
                                    {
                                        const auto &path = paint->layers[l].texturePath;
                                        if (path.empty()) continue;
                                        auto *texture = AssetManager::GetTexture(path);
                                        if (!texture || !(images[l+1]=texture->GetInspectionImage())) return false;
                                    }
                                    program = -1;
                                    ++painted;
                                }
                                const int slot = part.materialSlot;
                                const bool replaced = material && slot >= 0 && size_t(slot) < material->materialIds.size() &&
                                                      material->materialIds[slot] >= 0;
                                if (!program && part.skin && !replaced && living)
                                {
                                    // Four settings of four bits, below every other meaning of a program.
                                    int packed = 0;
                                    for (int k = 0; k < 4; ++k)
                                        packed |= int(skin[k] * 15 + .5f) << (4 * k);
                                    program = -float(16 + packed);
                                    if (images[1]) normalScale = surface ? surface->normalScale : 1.f;
                                }
                                else if (!program && !surface && images[3] && part.roughnessTextureId >= 0)
                                {
                                    program = part.groom ? -13 : -12; // locks of hair, or anything else a person wears or has
                                    if (images[1]) normalScale = 1.f;
                                }
                                blend |= (!program || program == -12) && images[0] && images[0]->translucent;
                                if (!program && images[1]) normalScale = surface ? surface->normalScale : 1.f;
                                emission = part.emissionFactor;
                                if (surface && surface->emissionIntensity > 0)
                                    emission = glm::pow(glm::max(Vector3(surface->emissionColor), Vector3(0)), Vector3(2.2f))
                                               * surface->emissionIntensity;
                            }
                            if constexpr (cached)
                            {
                                const uint32_t instance = uint32_t(frame.instances.size());
                                const auto *detail = ModelAsset::PoseDetail(pose, part);
                                if (detail && !detail->count) continue; // too small to see
                                const uint32_t from = detail ? detail->first : 0;
                                const uint32_t count = detail ? detail->count : uint32_t(part.indices.size());
                                if (!AppendInstance(frame, *asset, part, pose, model.nodeIndex < 0 || model.applyNodeTransform,
                                                    matrix, normals, tint, surface, uint32_t(index+1), program, normalScale,
                                                    emission, model.weatherSurface, blend, lastPalette, lastOffset)) return false;
                                if (blend)
                                {
                                    const auto delta = Vector3(matrix[3]) - cameraPosition;
                                    translucent.push_back({surface ? surface->transparentPriority : 0, glm::dot(delta, delta),
                                                           surface && surface->transparentDepthWrite, mapIndex, {}, instance, cullOf(surface), from, count});
                                }
                                else
                                {
                                    frame.opaqueParts.push_back({instance, count, true, mapIndex, {}, from});
                                    if (cascades && model.castShadow)
                                    {
                                        const auto *caster = ModelAsset::PoseDetail(pose, part, ModelAsset::ShadowDetail);
                                        if (!caster) frame.shadowParts.push_back({instance, count, true, mapIndex, {}, from});
                                        else if (caster->count)
                                            frame.shadowParts.push_back({instance, caster->count, true, mapIndex, {}, caster->first});
                                    }
                                }
                                indexCount += count;
                                continue;
                            }
                            // Baked meshes store linear light in COLOR_0 instead of pigment.
                            // Match the authored renderer's fallback when a channel is missing.
                            const bool baked = useBakes && part.bakedLighting;
                            auto channel = [&](const LightingScenario *scenario) -> const Vector3 * {
                                if (!baked || !scenario) return nullptr;
                                const auto it = part.lightingScenarios.find(scenario->id);
                                if (it == part.lightingScenarios.end() || it->second.size() != sourceVertices.size())
                                    return nullptr;
                                return it->second.data();
                            };
                            const auto *from = channel(lighting.from);
                            const auto *to = channel(lighting.to);
                            const float mix = glm::clamp(lighting.blend, 0.f, 1.f);
                            for (size_t i = 0; i < sourceVertices.size(); ++i)
                            {
                                const auto &v = sourceVertices[i];
                                const auto world = matrix * Vector4(v.position, 1);
                                const auto color = materials && part.bakedLighting ? tint : tint * v.color;
                                const float alpha = std::clamp(color.a, 0.f, 1.f);
                                blend |= alpha < .999f;
                                frame.vertices.push_back({{world.x, world.y, world.z}, {color.r, color.g, color.b},
                                                          uint32_t(index + 1), alpha});
                                if (materials)
                                {
                                    auto &vertex = frame.vertices.back();
                                    const auto n = normals * v.normal;
                                    vertex.weatherSurface = model.weatherSurface ? 1.f : 0.f;
                                    vertex.object[3] = program;
                                    if (program > 0)
                                        for (int axis=0; axis<3; ++axis)
                                            for (int c=0; c<3; ++c) vertex.basis[axis][c] = matrix[axis][c];
                                    for (int c=0; c<3; ++c) vertex.object[c] = v.position[c];
                                    vertex.uv[0] = v.uv.x;
                                    vertex.uv[1] = v.uv.y;
                                    for (int c = 0; c < 3; ++c)
                                    {
                                        vertex.normal[c] = n[c];
                                        vertex.emission[c] = emission[c];
                                    }
                                    if (baked)
                                    {
                                        const auto light = from && to ? glm::mix(from[i], to[i], mix) : Vector3(v.color);
                                        for (int c = 0; c < 3; ++c) vertex.baked[c] = light[c];
                                        vertex.baked[3] = 1.f;
                                    }
                                    vertex.normalScale = normalScale;
                                    if (surface)
                                    {
                                        vertex.surface[0] = surface->roughnessValue;
                                        vertex.surface[1] = surface->specularValue;
                                        vertex.surface[2] = surface->metallicValue;
                                        vertex.surface[3] = float(std::clamp(surface->roughnessChannel, 0, 3));
                                    }
                                }
                            }
                            auto *destination = &frame.indices;
                            if (blend)
                            {
                                const auto delta = Vector3(matrix[3]) - cameraPosition;
                                translucent.push_back({surface ? surface->transparentPriority : 0, glm::dot(delta, delta),
                                                       surface && surface->transparentDepthWrite, mapIndex, {}, 0, cullOf(surface)});
                                destination = &translucent.back().indices;
                                destination->reserve(part.indices.size());
                            }
                            else if (materials)
                            {
                                frame.opaqueParts.push_back({uint32_t(frame.indices.size()), uint32_t(part.indices.size()),
                                                             true, mapIndex});
                            }
                            if (cascades && model.castShadow && !blend && materials)
                                frame.shadowParts.push_back({uint32_t(frame.shadowIndices.size()),
                                                             uint32_t(part.indices.size()), true, mapIndex});
                            indexCount += part.indices.size();
                            for (auto i : part.indices)
                            {
                                if (i >= sourceVertices.size()) return false;
                                destination->push_back(first + i);
                                if (cascades && model.castShadow && !blend)
                                    frame.shadowIndices.push_back(first + i);
                            }
                        }
                        return true;
                    };
                    if (resident)
                    {
                        if (!appendParts(asset->BindPrimitives(), matrix, false)) return 0;
                    }
                    else if (!appendParts(primitives, matrix, false)) return 0;
                    if (auto *stream = _registry.try_get<TerrainStream>(handle); stream && !m_capturingProbe)
                    {
                        VisibilityView visibility{};
                        visibility.count = 1;
                        visibility.eye[0] = cameraPosition;
                        visibility.clip[0] = vp;
                        std::vector<ModelAsset::PrimitiveBuild3D> foliage;
                        auto appendPatch = [&](ModelAsset &mesh, const std::vector<Matrix4> &instances, Vector2 range) {
                            if (!mesh.ExportInspectionPrimitives(foliage, nullptr, -1, true)) return false;
                            for (const auto &root : instances)
                            {
                                const float distance = glm::distance(cameraPosition, Vector3(root[3]));
                                if (distance < range.x || distance >= range.y) continue;
                                if (!appendParts(foliage, root, true)) return false;
                                ++plants;
                            }
                            return true;
                        };
                        if (!stream->VisitVisibleFoliage(visibility, appendPatch)) return 0;
                    }
                }
                // Match the authored camera's priority and far-to-near ordering.
                std::stable_sort(translucent.begin(), translucent.end(), [](const auto &a, const auto &b) {
                    if (a.priority != b.priority) return a.priority < b.priority;
                    return a.distanceSquared > b.distanceSquared;
                });
                if (!resident) frame.indices.reserve(indexCount);
                for (const auto &part : translucent)
                {
                    if (resident)
                    {
                        frame.alpha.push_back({part.instance, part.count, part.writeDepth, part.material, part.cull, part.from});
                        continue;
                    }
                    frame.alpha.push_back({uint32_t(frame.indices.size()), uint32_t(part.indices.size()), part.writeDepth, part.material, part.cull});
                    frame.indices.insert(frame.indices.end(), part.indices.begin(), part.indices.end());
                }

            }
            auto lineVertex = [&](const Vector3 &v, const Color &color) {
                frame.vertices.push_back({{v.x, v.y, v.z}, {color.r, color.g, color.b}, 0, color.a});
            };
            if (!m_capturingProbe && !request->normals)
            {
                const auto trails = GatherTrails(_registry, view, cameraPosition, haze);
                if (frame.vertices.size() + trails.size() > 4000000) return 0;
                frame.trailVertices = uint32_t(trails.size());
                for (const auto &v : trails) lineVertex(v.position, v.color);
            }
            if (!m_capturingProbe && scene->GetShowColliders())
            {
                const auto lines = CollectColliderLines(_registry);
                if (frame.vertices.size() + lines.size() > 4000000) return 0;
                for (const auto &v : lines)
                    lineVertex(v, Color(.15f, .85f, 1.f, .9f));
                const auto *xray = std::getenv("CANIS_COLLIDER_XRAY");
                if (xray && std::string_view(xray) == "0")
                    frame.depthLineVertices = uint32_t(lines.size());
                else
                    frame.overlayVertices = uint32_t(lines.size());
            }
            if (request->scenePass)
            {
                for (const auto &line : scene->GetDebugGizmoLines())
                {
                    if (frame.vertices.size() + 2 > 4000000) return 0;
                    lineVertex(line.start, line.color);
                    lineVertex(line.end, line.color);
                    frame.overlayVertices += 2;
                }
            }
            if (request->probeFrame)
            {
                frame.camera.viewport[0] = frame.camera.viewport[1] = frame.camera.cloudSun[3] = 64;
                frame.camera.viewport[3] = 1; // Linear HDR, before display mapping.
                frame.camera.weather[0] = 0;
                frame.clear = {0,0,0,1};
                *request->probeFrame = std::move(frame);
                return 0;
            }
            if (materials && !_registry.view<VfxPlayer>().empty())
            {
                frame.particleShader = CANIS_PARTICLE_SHADER;
                frame.renderParticles = [&](WebGPU::Renderer &gpu) {
                    VfxLighting light;
                    light.fog = haze;
                    light.sunDirection = sun.direction;
                    light.sunColor = sun.enabled ? sun.color * sun.intensity : Vector3(0);
                    light.ambient = Vector3(ambient);
                    for (unsigned i = 0; i < frame.camera.lightCount && light.count < 4; ++i)
                    {
                        const auto &point = frame.camera.lights[i];
                        if (effectLights >> i & 1) continue; // it lights its own smoke already
                        if (point.cone[0] > -1.f || point.positionRange[3] <= 0) continue;
                        auto &out = light.points[light.count++];
                        out.range = point.positionRange[3];
                        for (int k = 0; k < 3; ++k)
                        {
                            out.position[k] = point.positionRange[k];
                            out.color[k] = point.colorIntensity[k] * point.colorIntensity[3];
                        }
                    }
                    for (auto [handle,player,transform] : _registry.view<VfxPlayer,Transform>().each())
                        if (player.playing && player.simulation && transform.IsActiveInHierarchy())
                            WebGPU::ParticlePreview::draw(gpu, *player.simulation, projection, view,
                                                          transform.GetModelMatrix(), light, true);
                };
            }
            if (!request->probeFrame && !frame.reuseGeometry) m_batchCache->surfaces.end(frame);
            programCount = unsigned(frame.surfaces.size());
            probeCount = unsigned(frame.camera.probeInfo[0]);
            effectCount = frame.effects.size();
            // The right camera is known before the first draw. Only batches with
            // camera-independent ordering can share one layered render pass.
            const bool compatible = share && frame.alpha.size() <= 1 && !frame.trailVertices &&
                !frame.depthLineVertices && !frame.overlayVertices && _registry.view<TerrainStream>().empty();
            frame.paired = compatible && !frame.renderParticles && VR::GPU::allowStereo && materials &&
                (!frame.indices.empty() || !frame.meshes.empty());
            if (frame.paired && !frame.reuseGeometry)
            {
                auto &right = frame.rightCamera;
                right = frame.camera;
                const auto &v = m_stereoViews[1];
                const auto &p = m_stereoProjections[1];
                const auto rightVP = p * v;
                const auto inv = glm::inverse(p);
                const auto sky = glm::inverse(p * Matrix4(glm::mat3(v)));
                for (int i = 0; i < 16; ++i)
                {
                    right.vp[i] = rightVP[i/4][i%4];
                    right.inverseProjection[i] = inv[i/4][i%4];
                    right.skyRay[i] = sky[i/4][i%4];
                }
                for (int i = 0; i < 4; ++i) right.viewDepth[i] = -v[i][2];
                for (int i = 0; i < 3; ++i) right.eyeSpacing[i] = m_stereoEyes[1][i];
            }
            // Effects read this view's own data while they draw, so their frames are never delayed.
            if (!request->scenePass && !m_stereoFrame && !frame.meshes.empty() && !frame.renderParticles &&
                WebGPU::queuePlayerGeometry(window->GetScreenWidth(), window->GetScreenHeight(), std::move(frame)))
                return WebGPU::deferredPlayerImage;
            const auto image = WebGPU::drawViewport(request->scenePass, window->GetScreenWidth(), window->GetScreenHeight(), frame);
            if (image && m_stereoFrame && !frame.meshes.empty())
            {
                static bool reportedResident = false;
                if (!reportedResident) Debug::Log("WebGPU stereo resident meshes active");
                reportedResident = true;
            }
            // Alpha order and streamed terrain can differ by eye. Keep the
            // independent path for those cases and for camera-facing ribbons.
            if (image && compatible && !m_stereoShadowReady)
            {
                moveGeometry(shared, frame);
                m_batchCache->stereoGeometryReady = true;
            }
            return image;
        };
        auto &image = request->scenePass ? request->sceneImage : request->gameImage;
        // Probe capture fills a private frame. Its caller validates the face
        // and submits it separately, without replacing a panel image.
        if (request->probeFrame)
        {
            renderGeometry();
            return;
        }
        // Streamed terrain and baked scenarios still use the expanded path.
        // Retry the entire view if an unsupported primitive is encountered.
        const bool useResident = !request->scenePass && materials &&
            _registry.view<TerrainStream>().empty() && !std::getenv("CANIS_WEBGPU_EXPANDED");
        image = useResident ? renderGeometry(true) : 0;
        if (!image) image = renderGeometry();
        if (m_stereoFrame && image) m_stereoShadowReady = true;
        if (!image && GraphicsBackend::webGPUOnly)
        {
            static bool warned[2]{};
            if (!warned[request->scenePass])
                Debug::Warning("WebGPU could not draw the %s viewport. Check shader and asset diagnostics.",
                               request->scenePass ? "Scene" : "Game");
            warned[request->scenePass] = true;
        }
        if (image)
        {
            static bool reported[2]{};
            if (!reported[request->scenePass])
            {
                Debug::Log("WebGPU native geometry: %s (%s), effects=%u lights=%u cascades=%u sky=%d clouds=%d programs=%u probes=%u painted=%u plants=%u", request->scenePass ? "Scene" : "Game",
                           request->normals ? "normals" : materials ? "materials" : "solid", unsigned(effectCount), localLights, cascades, int(hasSky), int(hasClouds), programCount, probeCount, painted, plants);
                reported[request->scenePass] = true;
            }
            if (GraphicsBackend::webGPUOnly) return;
            glDisable(GL_CULL_FACE);
            glDisable(GL_BLEND);
            glDisable(GL_DEPTH_TEST);
            return;
        }
    }
}
