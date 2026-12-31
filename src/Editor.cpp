#include "GraphicsBackend.hpp"
#include "DialogGraphEditor.hpp"
#include <Canis/EditorGraphics.hpp>
#include <Canis/EditorWorkspace.hpp>
#include <Canis/VfxGraph.hpp>
#include <Canis/MaterialDesigner.hpp>
#include "SceneGrid.hpp"
#include <cstdlib>
#include <string_view>
#include "AnimatorMotion.hpp"
#include "AnimatorConnections.hpp"
#include <map>
#include <Canis/EnvironmentPreview.hpp>
#if CANIS_MCP
#include "../tools/mcp/Bridge.hpp"
#endif
#include <Canis/TileMap2D.hpp>
#include <Canis/ECS/Systems/Physics2DSystem.hpp>
#include <Canis/AnimationTimeline.hpp>
#include <Canis/Scripting/ManagedComponents.hpp>
#include "EditorGizmo.hpp"
#include "EditorToolbar.hpp"
#include <Canis/Editor.hpp>
#include <Canis/ScriptSync.hpp>
#include <Canis/ComponentPicker.hpp>
#include <Canis/EditorUI.hpp>
#include <Canis/Profiler.hpp>
#include "EditorHistoryEvent.hpp"
#include <Canis/RenderMetrics.hpp>
#include <Canis/EditorSpawnPlacement.hpp>
#include <Canis/EditorNavigation.hpp>
#include <Canis/ReloadLibraryBackup.hpp>

#include <Canis/Canis.hpp>
#include <Canis/Debug.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/Window.hpp>
#include <Canis/Scene.hpp>
#include <Canis/Components.hpp>
#include <Canis/App.hpp>
#include <Canis/VR/VRSystem.hpp>
#include "VR/WebGPUXR.hpp"
#include <Canis/Time.hpp>
#include <Canis/Shader.hpp>
#include <Canis/IOManager.hpp>
#include <Canis/InputManager.hpp>
#include <Canis/InputActionsEditor.hpp>
#include <Canis/GameCodeObject.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/AudioManager.hpp>
#include <Canis/Audio.hpp>
#include <Canis/AnimationRuntime.hpp>
#include <Canis/ShaderGraph.hpp>
#include "ShaderGraphPreparation.hpp"
#include <Canis/ShaderGraphGraphEditor.hpp>
#include <Canis/Yaml.hpp>
#include <Canis/PostProcessPipeline.hpp>
#include <Canis/Terrain.hpp>
#include <Canis/Blockout.hpp>
#include <Canis/ECS/Systems/ParticleEmitterSystem.hpp>
#include <Canis/ECS/Systems/MeshRenderer3DSystem.hpp>
#include <Canis/ECS/Systems/NavMeshSystem.hpp>
#include <Canis/ECS/Systems/CloudNavSystem.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_process.h>

#include <imgui.h>
#include <imgui_stdlib.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_opengl3.h>
#include <imgui_internal.h>

#include <ImGuizmo.h>
#include <ImSequencer.h>
#include <ImCurveEdit.h>

#define GLM_ENABLE_EXPERIMENTAL
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtx/matrix_decompose.hpp>
#include <glm/gtx/quaternion.hpp>

#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include <Canis/External/tinygltf/tiny_gltf.h>

#include <filesystem>
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <functional>
#include <cctype>
#include <limits>
#include <sstream>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <array>

#include <stb_image.h>
#include <stb_image_write.h>
#include "AssetBrowser.hpp"
#include "PreviewResources.hpp"
#ifdef CANIS_WEBGPU_PREVIEW
#include "EditorGPU.hpp"
#include "EditorViewport.hpp"
#include "EditorSurfaces.hpp"
#include "EditorStudio.inl"
#endif

namespace Canis
{
    void FlushPendingShaderGraphEdits();
    void ReleaseShaderGraphPreviews();
    // UI picking and gizmos run after viewport rendering has restored Game state.
    // Resolve their rects with the same 2D canvas preview dimensions and camera.
    class ScopedSceneCanvasLayout
    {
        Scene* scene = nullptr;
        Window* window = nullptr;
        bool previousOverride = false;
        Matrix4 previousProjection{1};
        Vector2 previousPosition{0}, previousSize{0};
    public:
        ScopedSceneCanvasLayout(Scene* target, Window* surface, bool enabled,
                                int width, int height, Vector2 position, float zoom)
        {
            if (!enabled || !target || !surface || width <= 0 || height <= 0) return;
            scene=target;window=surface;
            previousOverride=scene->HasEditorCamera2DOverride();
            previousProjection=scene->GetEditorCamera2DMatrix();
            previousPosition=scene->GetEditorCamera2DPosition();
            previousSize={float(window->GetScreenWidth()),float(window->GetScreenHeight())};
            window->SetRenderSize(width,height);
            auto projection=glm::ortho(-width*.5f,width*.5f,-height*.5f,height*.5f,-100.f,100.f)*
                glm::translate(Matrix4(1),Vector3(-position,0))*glm::scale(Matrix4(1),Vector3(zoom,zoom,1));
            scene->SetEditorCamera2DOverride(projection,position);
        }
        ~ScopedSceneCanvasLayout()
        {
            if (!scene) return;
            window->SetRenderSize(int(previousSize.x),int(previousSize.y));
            if(previousOverride)scene->SetEditorCamera2DOverride(previousProjection,previousPosition);
            else scene->ClearEditorCameraOverrides();
        }
    };
    using ScopedEditorFont = EditorUI::ScopedFont;

    static bool EditorSectionHeader(const char *_label, ImGuiTreeNodeFlags _flags = 0)
    {
        return EditorUI::SectionHeader(_label, _flags);
    }

    static void DrawEditorAssetHeading(const std::string &_name, const std::string &_path)
    {
        {
            ScopedEditorFont headingFont(20.0f);
            ImGui::TextWrapped("%s", _name.c_str());
        }
        if (!_path.empty())
        {
            ScopedEditorFont detailFont(EditorUI::DetailSize);
            ImGui::TextWrapped("Path: %s", _path.c_str());
        }
    }

    static void PushInspectorFieldID(const char *_label, const char *_idSuffix)
    {
        ImGui::PushID((_label != nullptr) ? _label : "");

        if (_idSuffix != nullptr && _idSuffix[0] != '\0')
            ImGui::PushID(_idSuffix);
    }

    static void PopInspectorFieldID(const char *_idSuffix)
    {
        if (_idSuffix != nullptr && _idSuffix[0] != '\0')
            ImGui::PopID();

        ImGui::PopID();
    }

    static std::filesystem::path GetMaterialPreviewCachePath(const std::string &_materialPath)
    {
        uint64_t cacheId = static_cast<uint64_t>(std::hash<std::string>{}(_materialPath));
        if (MetaFileAsset *meta = AssetManager::GetMetaFile(_materialPath))
        {
            if (static_cast<uint64_t>(meta->uuid) != 0u)
                cacheId = static_cast<uint64_t>(meta->uuid);
        }

        return std::filesystem::path("cache") /
            "editor" /
            "material_previews" /
            "v2" /
            (std::to_string(cacheId) + ".png");
    }

    static std::filesystem::path GetScenePreviewCachePath(const std::string &_scenePath)
    {
        uint64_t cacheId = static_cast<uint64_t>(std::hash<std::string>{}(_scenePath));
        std::error_code metaExistsError = {};
        if (std::filesystem::exists(_scenePath + ".meta", metaExistsError))
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(_scenePath))
            {
                if (static_cast<uint64_t>(meta->uuid) != 0u)
                    cacheId = static_cast<uint64_t>(meta->uuid);
            }
        }

        return std::filesystem::path("cache") /
            "editor" /
            "scene_previews" /
            (std::to_string(cacheId) + ".png");
    }

    static std::filesystem::path GetModelPreviewCachePath(const std::string &_modelPath)
    {
        uint64_t cacheId = static_cast<uint64_t>(std::hash<std::string>{}(_modelPath));
        if (MetaFileAsset *meta = AssetManager::GetMetaFile(_modelPath))
        {
            if (static_cast<uint64_t>(meta->uuid) != 0u)
                cacheId = static_cast<uint64_t>(meta->uuid);
        }

        return std::filesystem::path("cache") /
            "editor" /
            "model_previews" /
            "v2" /
            (std::to_string(cacheId) + ".png");
    }

    static std::filesystem::file_time_type GetAssetWriteTime(const std::string &_path)
    {
        if (_path.empty() || _path == "Path was not found in AssetLibrary")
            return std::filesystem::file_time_type::min();

        std::error_code ec = {};
        const std::filesystem::file_time_type writeTime = std::filesystem::last_write_time(_path, ec);
        return ec ? std::filesystem::file_time_type::min() : writeTime;
    }

    static std::filesystem::file_time_type GetMaterialPreviewSourceWriteTime(
        const std::string &_materialPath,
        const MaterialAsset &_material)
    {
        std::filesystem::file_time_type newestWriteTime = GetAssetWriteTime(_materialPath);
        const int textureIds[] =
        {
            _material.albedoId,
            _material.normalId,
            _material.specularId,
            _material.roughnessId,
            _material.metallicId,
            _material.emissionId,
        };

        for (const int textureId : textureIds)
        {
            if (textureId < 0)
                continue;
            newestWriteTime = std::max(newestWriteTime, GetAssetWriteTime(AssetManager::GetPath(textureId)));
        }
        for (const auto& texture : _material.materialFields.GetTextureUniforms())
            if (texture.textureId >= 0)
                newestWriteTime = std::max(newestWriteTime, GetAssetWriteTime(AssetManager::GetPath(texture.textureId)));

        if (_material.shaderId >= 0)
        {
            const std::string shaderBasePath = AssetManager::GetPath(_material.shaderId);
            newestWriteTime = std::max(newestWriteTime, GetAssetWriteTime(shaderBasePath));
            newestWriteTime = std::max(newestWriteTime, GetAssetWriteTime(shaderBasePath + ".vs"));
            newestWriteTime = std::max(newestWriteTime, GetAssetWriteTime(shaderBasePath + ".fs"));
            newestWriteTime = std::max(newestWriteTime, GetAssetWriteTime(shaderBasePath + ".wgsl"));
        }

        return newestWriteTime;
    }

    static bool WriteFramebufferToPng(
        const unsigned int _framebuffer,
        const int _width,
        const int _height,
        const std::filesystem::path &_outputPath, std::future<bool>* encoding = nullptr)
    {
        if (_framebuffer == 0 || _width <= 0 || _height <= 0)
            return false;

        std::error_code directoryError = {};
        std::filesystem::create_directories(_outputPath.parent_path(), directoryError);
        if (directoryError)
        {
            Debug::Warning(
                "Failed to create editor cache directory '%s': %s",
                _outputPath.parent_path().string().c_str(),
                directoryError.message().c_str());
            return false;
        }

        GLint previousReadFramebuffer = 0;
        GLint previousReadBuffer = GL_BACK;
        GLint previousPackAlignment = 4;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previousReadFramebuffer);
        glGetIntegerv(GL_READ_BUFFER, &previousReadBuffer);
        glGetIntegerv(GL_PACK_ALIGNMENT, &previousPackAlignment);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, _framebuffer);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);

        const size_t rowBytes = static_cast<size_t>(_width) * 4u;
        std::vector<unsigned char> pixels(rowBytes * static_cast<size_t>(_height));
        glReadPixels(0, 0, _width, _height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());

        glPixelStorei(GL_PACK_ALIGNMENT, previousPackAlignment);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, previousReadFramebuffer);
        glReadBuffer(previousReadBuffer);

        auto encode = [pixels=std::move(pixels),_width,_height,rowBytes,_outputPath]() mutable {
            for (int y = 0; y < _height / 2; ++y)
                std::swap_ranges(pixels.begin()+y*rowBytes, pixels.begin()+(y+1)*rowBytes,
                    pixels.begin()+(_height-y-1)*rowBytes);
            return stbi_write_png(_outputPath.string().c_str(), _width, _height, 4,
                                  pixels.data(), static_cast<int>(rowBytes)) != 0;
        };
        if (!encoding) return encode();
        *encoding = std::async(std::launch::async, std::move(encode));
        return true;
    }

    static bool LoadPngIntoRenderTarget(
        const std::filesystem::path &_cachePath,
        RenderTarget &_target)
    {
        if (_target.colorTexture == 0)
            return false;

        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_set_flip_vertically_on_load(true);
        unsigned char *pixels = stbi_load(_cachePath.string().c_str(), &width, &height, &channels, 4);
        if (pixels == nullptr)
            return false;

        const bool dimensionsMatch = width == _target.width && height == _target.height;
        if (dimensionsMatch)
        {
            GLint previousTexture = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
            glBindTexture(GL_TEXTURE_2D, _target.colorTexture);
            glTexSubImage2D(
                GL_TEXTURE_2D,
                0,
                0,
                0,
                width,
                height,
                GL_RGBA,
                GL_UNSIGNED_BYTE,
                pixels);
            glBindTexture(GL_TEXTURE_2D, previousTexture);
        }

        stbi_image_free(pixels);
        return dimensionsMatch;
    }

    static bool ExportHierarchyRootsToPrefabAsset(
        Canis::Scene &_scene,
        const std::vector<Canis::Entity*> &_roots,
        const std::string &_prefabPath);
    static void AssignPrefabHandle(Canis::Entity *_entity, const SceneAssetHandle &_prefabHandle);
    static bool InstantiateSceneAssetIntoHierarchy(
        Canis::Scene &_scene,
        const AssetDragData &_dropped,
        Canis::Entity *_parent,
        int _childIndex,
        std::vector<Canis::UUID> *_rootOrder,
        int _targetRootPos,
        Canis::Entity* &_outTopLevel);

    namespace
    {
        YAML::Node g_lastPlaySceneNode;
        std::string g_lastPlayScenePath;
        constexpr int kEditorThemeDark = 0;
        constexpr int kEditorThemeLight = 1;

        int NormalizeEditorThemeSelection(int _themeSelection)
        {
            if (_themeSelection == kEditorThemeDark || _themeSelection == kEditorThemeLight)
                return _themeSelection;

            return kEditorThemeDark;
        }

        float NormalizeEditorFontScale(float _fontScale)
        {
            if (!std::isfinite(_fontScale))
                return 1.0f;

            return std::clamp(_fontScale, 0.5f, 2.5f);
        }

        int NormalizeSceneCameraModeSelection(int _modeSelection)
        {
            if (_modeSelection == 0 || _modeSelection == 1)
                return _modeSelection;

            return 0;
        }

        float NormalizeSceneCameraPitch(float _pitch)
        {
            if (!std::isfinite(_pitch))
                return -12.0f;

            return std::clamp(_pitch, -89.0f, 89.0f);
        }

        float NormalizeSceneCameraFov(float _fovDegrees)
        {
            if (!std::isfinite(_fovDegrees))
                return 60.0f;

            return std::clamp(_fovDegrees, 1.0f, 179.0f);
        }

        float NormalizeSceneCamera2DScale(float _scale)
        {
            if (!std::isfinite(_scale))
                return 1.0f;

            return Clamp(_scale, EditorCamera2DMinScale, EditorCamera2DMaxScale);
        }

        Vector2 NormalizeFiniteVector2(Vector2 _value, Vector2 _fallback)
        {
            if (!std::isfinite(_value.x) || !std::isfinite(_value.y))
                return _fallback;

            return _value;
        }

        Vector3 NormalizeFiniteVector3(Vector3 _value, Vector3 _fallback)
        {
            if (!std::isfinite(_value.x) || !std::isfinite(_value.y) || !std::isfinite(_value.z))
                return _fallback;

            return _value;
        }

        bool NearlyEqual(float _a, float _b, float _epsilon = 0.0001f)
        {
            return std::abs(_a - _b) <= _epsilon;
        }

        bool NearlyEqual(const Vector2 &_a, const Vector2 &_b, float _epsilon = 0.0001f)
        {
            return NearlyEqual(_a.x, _b.x, _epsilon) && NearlyEqual(_a.y, _b.y, _epsilon);
        }

        enum class TerrainTileDirection
        {
            NORTH = 0,
            EAST = 1,
            SOUTH = 2,
            WEST = 3
        };

        struct TerrainTileInfo
        {
            Entity *entity = nullptr;
            TerrainAsset *asset = nullptr;
            std::string path = "";
            Vector3 center = Vector3(0.0f);
            Matrix4 model = Matrix4(1.0f);
            Matrix4 inverseModel = Matrix4(1.0f);
        };

        const char *TerrainTileDirectionName(TerrainTileDirection _direction)
        {
            switch (_direction)
            {
            case TerrainTileDirection::NORTH:
                return "north";
            case TerrainTileDirection::EAST:
                return "east";
            case TerrainTileDirection::SOUTH:
                return "south";
            case TerrainTileDirection::WEST:
                return "west";
            }

            return "tile";
        }

        Vector2 TerrainTileDirectionOffset(TerrainTileDirection _direction)
        {
            switch (_direction)
            {
            case TerrainTileDirection::NORTH:
                return Vector2(0.0f, 1.0f);
            case TerrainTileDirection::EAST:
                return Vector2(1.0f, 0.0f);
            case TerrainTileDirection::SOUTH:
                return Vector2(0.0f, -1.0f);
            case TerrainTileDirection::WEST:
                return Vector2(-1.0f, 0.0f);
            }

            return Vector2(0.0f);
        }

        float TerrainTileTolerance(const TerrainAsset &_asset)
        {
            return std::max(0.05f, std::max(_asset.cellSize, 0.01f) * 0.25f);
        }

        Vector3 TerrainTileNeighborCenter(const TerrainTileInfo &_tile, TerrainTileDirection _direction)
        {
            const Vector2 offset = TerrainTileDirectionOffset(_direction);
            return Vector3(
                _tile.center.x + offset.x * _tile.asset->size.x,
                _tile.center.y,
                _tile.center.z + offset.y * _tile.asset->size.y);
        }

        std::vector<TerrainTileInfo> CollectTerrainTiles(Scene *_scene)
        {
            std::vector<TerrainTileInfo> tiles = {};
            if (_scene == nullptr)
                return tiles;

            for (Entity *entity : _scene->GetEntities())
            {
                if (entity == nullptr || !entity->HasComponent<Terrain>() || !entity->HasComponent<Transform>())
                    continue;

                Terrain &terrainComponent = entity->GetComponent<Terrain>();
                const std::string terrainPath = AssetManager::ResolvePath(terrainComponent.terrain);
                if (terrainPath.empty())
                    continue;

                TerrainAsset *asset = AssetManager::GetTerrain(terrainPath);
                if (asset == nullptr)
                    continue;

                Transform &transform = entity->GetComponent<Transform>();
                TerrainTileInfo tile = {};
                tile.entity = entity;
                tile.asset = asset;
                tile.path = terrainPath;
                tile.center = transform.position;
                tile.model = transform.GetModelMatrix();
                tile.inverseModel = glm::inverse(tile.model);
                tiles.push_back(tile);
            }

            return tiles;
        }

        const TerrainTileInfo *FindTerrainTile(const std::vector<TerrainTileInfo> &_tiles, const Entity *_entity)
        {
            for (const TerrainTileInfo &tile : _tiles)
            {
                if (tile.entity == _entity)
                    return &tile;
            }

            return nullptr;
        }

        const TerrainTileInfo *FindTerrainTileAtCenter(
            const std::vector<TerrainTileInfo> &_tiles,
            const Vector3 &_center,
            const float _tolerance)
        {
            for (const TerrainTileInfo &tile : _tiles)
            {
                if (std::abs(tile.center.x - _center.x) <= _tolerance &&
                    std::abs(tile.center.z - _center.z) <= _tolerance)
                    return &tile;
            }

            return nullptr;
        }

        bool TerrainTileIntersectsWorldCircle(const TerrainTileInfo &_tile, const Vector3 &_worldCenter, const float _radius)
        {
            const float halfX = _tile.asset->size.x * 0.5f;
            const float halfZ = _tile.asset->size.y * 0.5f;
            const float dx = std::max(std::abs(_worldCenter.x - _tile.center.x) - halfX, 0.0f);
            const float dz = std::max(std::abs(_worldCenter.z - _tile.center.z) - halfZ, 0.0f);
            return (dx * dx + dz * dz) <= (_radius * _radius);
        }

        void DrawTerrainCellOutline(Scene *_scene, const Vector3 &_center, const Vector2 &_size, const Color &_color)
        {
            if (_scene == nullptr)
                return;

            const float y = _center.y + 0.06f;
            const float halfX = _size.x * 0.5f;
            const float halfZ = _size.y * 0.5f;
            const Vector3 a(_center.x - halfX, y, _center.z - halfZ);
            const Vector3 b(_center.x + halfX, y, _center.z - halfZ);
            const Vector3 c(_center.x + halfX, y, _center.z + halfZ);
            const Vector3 d(_center.x - halfX, y, _center.z + halfZ);

            _scene->DrawDebugGizmoLine(a, b, _color);
            _scene->DrawDebugGizmoLine(b, c, _color);
            _scene->DrawDebugGizmoLine(c, d, _color);
            _scene->DrawDebugGizmoLine(d, a, _color);
            _scene->DrawDebugGizmoLine(a, c, Color(_color.r, _color.g, _color.b, _color.a * 0.45f));
            _scene->DrawDebugGizmoLine(b, d, Color(_color.r, _color.g, _color.b, _color.a * 0.45f));
        }

        bool RayIntersectsTerrainCell(
            const Vector3 &_rayOrigin,
            const Vector3 &_rayDirection,
            const float _rayLength,
            const Vector3 &_center,
            const Vector2 &_size,
            Vector3 &_hit)
        {
            if (std::abs(_rayDirection.y) < 0.00001f)
                return false;

            const float t = (_center.y - _rayOrigin.y) / _rayDirection.y;
            if (t < 0.0f || t > _rayLength)
                return false;

            _hit = _rayOrigin + _rayDirection * t;
            return std::abs(_hit.x - _center.x) <= (_size.x * 0.5f) &&
                std::abs(_hit.z - _center.z) <= (_size.y * 0.5f);
        }

        bool TryIntersectTerrainTile(
            const TerrainTileInfo &_tile,
            const Vector3 &_worldNear,
            const Vector3 &_worldFar,
            Vector3 &_localPoint,
            Vector3 &_worldPoint,
            float &_worldDistance)
        {
            if (_tile.entity == nullptr || _tile.asset == nullptr)
                return false;

            const Vector3 localNear = Vector3(_tile.inverseModel * Vector4(_worldNear, 1.0f));
            const Vector3 localFar = Vector3(_tile.inverseModel * Vector4(_worldFar, 1.0f));
            const Vector3 localRay = localFar - localNear;
            const float rayLength = glm::length(localRay);
            if (rayLength < 0.00001f)
                return false;

            const Vector3 localDirection = localRay / rayLength;
            const float halfX = _tile.asset->size.x * 0.5f;
            const float halfZ = _tile.asset->size.y * 0.5f;
            float minHeight = 0.0f;
            float maxHeight = 0.0f;
            if (!_tile.asset->heights.empty())
            {
                const auto [minIt, maxIt] = std::minmax_element(_tile.asset->heights.begin(), _tile.asset->heights.end());
                minHeight = *minIt;
                maxHeight = *maxIt;
            }

            Vector3 boundsMin(-halfX, minHeight - 2.0f, -halfZ);
            Vector3 boundsMax(halfX, maxHeight + 2.0f, halfZ);
            float tEnter = 0.0f;
            float tExit = rayLength;
            auto intersectAxis = [&](float origin, float direction, float minValue, float maxValue) -> bool
            {
                if (std::abs(direction) < 0.00001f)
                    return origin >= minValue && origin <= maxValue;

                float t0 = (minValue - origin) / direction;
                float t1 = (maxValue - origin) / direction;
                if (t0 > t1)
                    std::swap(t0, t1);

                tEnter = std::max(tEnter, t0);
                tExit = std::min(tExit, t1);
                return tEnter <= tExit;
            };

            if (!intersectAxis(localNear.x, localDirection.x, boundsMin.x, boundsMax.x) ||
                !intersectAxis(localNear.y, localDirection.y, boundsMin.y, boundsMax.y) ||
                !intersectAxis(localNear.z, localDirection.z, boundsMin.z, boundsMax.z))
                return false;

            tEnter = std::clamp(tEnter, 0.0f, rayLength);
            tExit = std::clamp(tExit, 0.0f, rayLength);
            if (tExit < tEnter)
                return false;

            constexpr int marchSteps = 192;
            bool hasPrevious = false;
            float previousT = tEnter;
            float previousDistance = 0.0f;

            for (int step = 0; step <= marchSteps; ++step)
            {
                const float alpha = static_cast<float>(step) / static_cast<float>(marchSteps);
                const float t = glm::mix(tEnter, tExit, alpha);
                const Vector3 point = localNear + localDirection * t;

                float terrainHeight = 0.0f;
                if (!_tile.asset->SampleHeightBilinear(point.x, point.z, terrainHeight))
                    continue;

                const float distanceToSurface = point.y - terrainHeight;
                if (!hasPrevious)
                {
                    hasPrevious = true;
                    previousT = t;
                    previousDistance = distanceToSurface;
                    if (std::abs(distanceToSurface) < 0.0001f)
                    {
                        _localPoint = Vector3(point.x, terrainHeight, point.z);
                        _worldPoint = Vector3(_tile.model * Vector4(_localPoint, 1.0f));
                        _worldDistance = glm::distance(_worldNear, _worldPoint);
                        return true;
                    }
                    continue;
                }

                if ((previousDistance >= 0.0f && distanceToSurface <= 0.0f) ||
                    (previousDistance <= 0.0f && distanceToSurface >= 0.0f))
                {
                    float lowT = previousT;
                    float highT = t;
                    for (int refine = 0; refine < 12; ++refine)
                    {
                        const float midT = (lowT + highT) * 0.5f;
                        const Vector3 midPoint = localNear + localDirection * midT;
                        float midHeight = 0.0f;
                        if (!_tile.asset->SampleHeightBilinear(midPoint.x, midPoint.z, midHeight))
                            break;

                        const float midDistance = midPoint.y - midHeight;
                        if ((previousDistance >= 0.0f && midDistance >= 0.0f) ||
                            (previousDistance <= 0.0f && midDistance <= 0.0f))
                        {
                            lowT = midT;
                            previousDistance = midDistance;
                        }
                        else
                        {
                            highT = midT;
                        }
                    }

                    const float finalT = (lowT + highT) * 0.5f;
                    const Vector3 finalPoint = localNear + localDirection * finalT;
                    float finalHeight = 0.0f;
                    if (!_tile.asset->SampleHeightBilinear(finalPoint.x, finalPoint.z, finalHeight))
                        return false;

                    _localPoint = Vector3(finalPoint.x, finalHeight, finalPoint.z);
                    _worldPoint = Vector3(_tile.model * Vector4(_localPoint, 1.0f));
                    _worldDistance = glm::distance(_worldNear, _worldPoint);
                    return true;
                }

                previousT = t;
                previousDistance = distanceToSurface;
            }

            return false;
        }

        bool TrySampleTerrainWorldHeight(
            const std::vector<TerrainTileInfo> &_tiles,
            const Vector3 &_worldFlatPoint,
            float &_worldHeight)
        {
            for (const TerrainTileInfo &tile : _tiles)
            {
                if (tile.asset == nullptr)
                    continue;

                const Vector3 localFlat = Vector3(tile.inverseModel * Vector4(_worldFlatPoint, 1.0f));
                float localHeight = 0.0f;
                if (!tile.asset->SampleHeightBilinear(localFlat.x, localFlat.z, localHeight))
                    continue;

                const Vector3 worldPoint = Vector3(tile.model * Vector4(localFlat.x, localHeight, localFlat.z, 1.0f));
                _worldHeight = worldPoint.y;
                return true;
            }

            return false;
        }

        bool TryGetTerrainDirectionBetween(
            const TerrainTileInfo &_a,
            const TerrainTileInfo &_b,
            TerrainTileDirection &_direction)
        {
            if (_a.asset == nullptr || _b.asset == nullptr)
                return false;

            const float tolerance = TerrainTileTolerance(*_a.asset);
            const float dx = _b.center.x - _a.center.x;
            const float dz = _b.center.z - _a.center.z;
            if (std::abs(dx - _a.asset->size.x) <= tolerance && std::abs(dz) <= tolerance)
            {
                _direction = TerrainTileDirection::EAST;
                return true;
            }

            if (std::abs(dx + _a.asset->size.x) <= tolerance && std::abs(dz) <= tolerance)
            {
                _direction = TerrainTileDirection::WEST;
                return true;
            }

            if (std::abs(dz - _a.asset->size.y) <= tolerance && std::abs(dx) <= tolerance)
            {
                _direction = TerrainTileDirection::NORTH;
                return true;
            }

            if (std::abs(dz + _a.asset->size.y) <= tolerance && std::abs(dx) <= tolerance)
            {
                _direction = TerrainTileDirection::SOUTH;
                return true;
            }

            return false;
        }

        std::array<unsigned char, 4> GetTerrainSplatPixel(const TerrainAsset &_asset, const int _x, const int _z)
        {
            const int index = _asset.GetSplatIndex(_x, _z);
            if (index < 0 || index + 3 >= static_cast<int>(_asset.splatmap.size()))
                return {255, 0, 0, 0};

            return {
                _asset.splatmap[index + 0],
                _asset.splatmap[index + 1],
                _asset.splatmap[index + 2],
                _asset.splatmap[index + 3]};
        }

        void SetTerrainSplatPixel(TerrainAsset &_asset, const int _x, const int _z, const std::array<unsigned char, 4> &_value)
        {
            const int index = _asset.GetSplatIndex(_x, _z);
            if (index < 0 || index + 3 >= static_cast<int>(_asset.splatmap.size()))
                return;

            for (int channel = 0; channel < 4; ++channel)
                _asset.splatmap[index + channel] = _value[channel];
        }

        int RemapTerrainEdgeIndex(const int _index, const int _count, const int _targetCount)
        {
            if (_count <= 1 || _targetCount <= 1)
                return 0;

            return std::clamp(
                static_cast<int>(std::round((static_cast<float>(_index) / static_cast<float>(_count - 1)) * static_cast<float>(_targetCount - 1))),
                0,
                _targetCount - 1);
        }

        void SynchronizeTerrainHeightEdges(
            const std::vector<TerrainTileInfo> &_tiles,
            std::unordered_set<Entity*> &_changedEntities)
        {
            for (size_t i = 0; i < _tiles.size(); ++i)
            {
                for (size_t j = i + 1; j < _tiles.size(); ++j)
                {
                    const bool aChanged = _changedEntities.contains(_tiles[i].entity);
                    const bool bChanged = _changedEntities.contains(_tiles[j].entity);
                    if (!aChanged && !bChanged)
                        continue;

                    TerrainTileDirection direction = TerrainTileDirection::NORTH;
                    if (!TryGetTerrainDirectionBetween(_tiles[i], _tiles[j], direction))
                        continue;

                    TerrainAsset &a = *_tiles[i].asset;
                    TerrainAsset &b = *_tiles[j].asset;
                    const int aw = a.GetSampleWidth();
                    const int ad = a.GetSampleDepth();
                    const int bw = b.GetSampleWidth();
                    const int bd = b.GetSampleDepth();

                    if (direction == TerrainTileDirection::EAST || direction == TerrainTileDirection::WEST)
                    {
                        const int ax = direction == TerrainTileDirection::EAST ? aw - 1 : 0;
                        const int bx = direction == TerrainTileDirection::EAST ? 0 : bw - 1;
                        const int count = std::max(ad, bd);
                        for (int s = 0; s < count; ++s)
                        {
                            const int az = RemapTerrainEdgeIndex(s, count, ad);
                            const int bz = RemapTerrainEdgeIndex(s, count, bd);
                            const float height = (a.GetHeight(ax, az) + b.GetHeight(bx, bz)) * 0.5f;
                            a.SetHeight(ax, az, height);
                            b.SetHeight(bx, bz, height);
                        }
                    }
                    else
                    {
                        const int az = direction == TerrainTileDirection::NORTH ? ad - 1 : 0;
                        const int bz = direction == TerrainTileDirection::NORTH ? 0 : bd - 1;
                        const int count = std::max(aw, bw);
                        for (int s = 0; s < count; ++s)
                        {
                            const int ax = RemapTerrainEdgeIndex(s, count, aw);
                            const int bx = RemapTerrainEdgeIndex(s, count, bw);
                            const float height = (a.GetHeight(ax, az) + b.GetHeight(bx, bz)) * 0.5f;
                            a.SetHeight(ax, az, height);
                            b.SetHeight(bx, bz, height);
                        }
                    }

                    _changedEntities.insert(_tiles[i].entity);
                    _changedEntities.insert(_tiles[j].entity);
                }
            }
        }

        void SynchronizeTerrainPaintEdges(
            const std::vector<TerrainTileInfo> &_tiles,
            std::unordered_set<Entity*> &_changedEntities)
        {
            for (size_t i = 0; i < _tiles.size(); ++i)
            {
                for (size_t j = i + 1; j < _tiles.size(); ++j)
                {
                    const bool aChanged = _changedEntities.contains(_tiles[i].entity);
                    const bool bChanged = _changedEntities.contains(_tiles[j].entity);
                    if (!aChanged && !bChanged)
                        continue;

                    TerrainTileDirection direction = TerrainTileDirection::NORTH;
                    if (!TryGetTerrainDirectionBetween(_tiles[i], _tiles[j], direction))
                        continue;

                    TerrainAsset &a = *_tiles[i].asset;
                    TerrainAsset &b = *_tiles[j].asset;
                    const int aw = a.GetSplatmapWidth();
                    const int ah = a.GetSplatmapHeight();
                    const int bw = b.GetSplatmapWidth();
                    const int bh = b.GetSplatmapHeight();

                    if (direction == TerrainTileDirection::EAST || direction == TerrainTileDirection::WEST)
                    {
                        const int ax = direction == TerrainTileDirection::EAST ? aw - 1 : 0;
                        const int bx = direction == TerrainTileDirection::EAST ? 0 : bw - 1;
                        const int count = std::max(ah, bh);
                        for (int s = 0; s < count; ++s)
                        {
                            const int az = RemapTerrainEdgeIndex(s, count, ah);
                            const int bz = RemapTerrainEdgeIndex(s, count, bh);
                            const auto aPixel = GetTerrainSplatPixel(a, ax, az);
                            const auto bPixel = GetTerrainSplatPixel(b, bx, bz);
                            std::array<unsigned char, 4> value = {};
                            for (int channel = 0; channel < 4; ++channel)
                                value[channel] = static_cast<unsigned char>((static_cast<int>(aPixel[channel]) + static_cast<int>(bPixel[channel])) / 2);
                            SetTerrainSplatPixel(a, ax, az, value);
                            SetTerrainSplatPixel(b, bx, bz, value);
                        }
                    }
                    else
                    {
                        const int az = direction == TerrainTileDirection::NORTH ? ah - 1 : 0;
                        const int bz = direction == TerrainTileDirection::NORTH ? 0 : bh - 1;
                        const int count = std::max(aw, bw);
                        for (int s = 0; s < count; ++s)
                        {
                            const int ax = RemapTerrainEdgeIndex(s, count, aw);
                            const int bx = RemapTerrainEdgeIndex(s, count, bw);
                            const auto aPixel = GetTerrainSplatPixel(a, ax, az);
                            const auto bPixel = GetTerrainSplatPixel(b, bx, bz);
                            std::array<unsigned char, 4> value = {};
                            for (int channel = 0; channel < 4; ++channel)
                                value[channel] = static_cast<unsigned char>((static_cast<int>(aPixel[channel]) + static_cast<int>(bPixel[channel])) / 2);
                            SetTerrainSplatPixel(a, ax, az, value);
                            SetTerrainSplatPixel(b, bx, bz, value);
                        }
                    }

                    a.MarkSplatmapDirty();
                    b.MarkSplatmapDirty();
                    _changedEntities.insert(_tiles[i].entity);
                    _changedEntities.insert(_tiles[j].entity);
                }
            }
        }

        bool NearlyEqual(const Vector3 &_a, const Vector3 &_b, float _epsilon = 0.0001f)
        {
            return NearlyEqual(_a.x, _b.x, _epsilon) &&
                NearlyEqual(_a.y, _b.y, _epsilon) &&
                NearlyEqual(_a.z, _b.z, _epsilon);
        }

        std::string ResolveSceneHandlePath(const SceneAssetHandle &_scene)
        {
            if (!_scene.path.empty())
                return _scene.path;

            if (_scene.uuid == UUID(0))
                return "";

            const std::string path = AssetManager::GetPath(_scene.uuid);
            return path == "Path was not found in AssetLibrary" ? "" : path;
        }

        bool SceneAssetHandleMatches(const SceneAssetHandle &_left, const SceneAssetHandle &_right)
        {
            if (_left.uuid != UUID(0) && _right.uuid != UUID(0))
                return _left.uuid == _right.uuid;

            const std::string leftPath = ResolveSceneHandlePath(_left);
            const std::string rightPath = ResolveSceneHandlePath(_right);
            return !leftPath.empty() && leftPath == rightPath;
        }

        EditorSceneCameraConfig MakeDefaultSceneCameraConfig(const SceneAssetHandle &_scene)
        {
            EditorSceneCameraConfig sceneCamera = {};
            sceneCamera.scene = _scene;
            return sceneCamera;
        }

        const EditorSceneCameraConfig* FindSceneCameraConfig(
            const std::vector<EditorSceneCameraConfig> &_sceneCameras,
            const SceneAssetHandle &_scene)
        {
            for (const EditorSceneCameraConfig &sceneCamera : _sceneCameras)
            {
                if (SceneAssetHandleMatches(sceneCamera.scene, _scene))
                    return &sceneCamera;
            }

            return nullptr;
        }

        EditorSceneCameraConfig* FindSceneCameraConfig(
            std::vector<EditorSceneCameraConfig> &_sceneCameras,
            const SceneAssetHandle &_scene)
        {
            for (EditorSceneCameraConfig &sceneCamera : _sceneCameras)
            {
                if (SceneAssetHandleMatches(sceneCamera.scene, _scene))
                    return &sceneCamera;
            }

            return nullptr;
        }

        bool SceneCameraConfigEquals(const EditorSceneCameraConfig &_left, const EditorSceneCameraConfig &_right)
        {
            return SceneAssetHandleMatches(_left.scene, _right.scene) &&
                _left.sceneCameraMode == _right.sceneCameraMode &&
                NearlyEqual(_left.sceneCamera3DPosition, _right.sceneCamera3DPosition) &&
                NearlyEqual(_left.sceneCamera3DYaw, _right.sceneCamera3DYaw) &&
                NearlyEqual(_left.sceneCamera3DPitch, _right.sceneCamera3DPitch) &&
                NearlyEqual(_left.sceneCamera3DFovDegrees, _right.sceneCamera3DFovDegrees) &&
                NearlyEqual(_left.sceneCamera2DPosition, _right.sceneCamera2DPosition) &&
                NearlyEqual(_left.sceneCamera2DScale, _right.sceneCamera2DScale);
        }

        void ApplyEditorThemeStyle(int _themeSelection, float _uiScale)
        {
            const float normalizedUiScale = (std::isfinite(_uiScale) && _uiScale > 0.0f) ? _uiScale : 1.0f;
            const int normalizedTheme = NormalizeEditorThemeSelection(_themeSelection);
            ImGuiStyle &style = ImGui::GetStyle();

            // Reset to the default ImGui metrics before applying theme/scale so
            // repeated theme toggles don't multiply spacing and paddings.
            style = ImGuiStyle();
            if (normalizedTheme == kEditorThemeLight)
            {
                ImGui::StyleColorsLight(&style);
                auto *colors = style.Colors;
                colors[ImGuiCol_Text] = ImVec4(.09f, .14f, .20f, 1);
                colors[ImGuiCol_TextDisabled] = ImVec4(.33f, .38f, .45f, 1);
                colors[ImGuiCol_WindowBg] = ImVec4(.94f, .95f, .965f, 1);
                colors[ImGuiCol_Button] = ImVec4(.84f, .87f, .91f, 1);
                colors[ImGuiCol_ButtonHovered] = ImVec4(.72f, .83f, .95f, 1);
                colors[ImGuiCol_HeaderActive] = ImVec4(.55f, .76f, .97f, 1);
                colors[ImGuiCol_Header] = ImVec4(.81f, .86f, .92f, 1);
                colors[ImGuiCol_CheckMark] = ImVec4(.08f, .35f, .7f, 1);
            }
            else
            {
                ImGui::StyleColorsDark(&style);

                ImVec4 *colors = style.Colors;
                colors[ImGuiCol_Text]                 = ImVec4(0.86f, 0.89f, 0.93f, 1.00f);
                colors[ImGuiCol_TextDisabled]         = ImVec4(0.61f, 0.66f, 0.73f, 1.00f);
                colors[ImGuiCol_WindowBg]             = ImVec4(0.105f, 0.118f, 0.145f, 1.00f);
                colors[ImGuiCol_ChildBg]              = ImVec4(0.118f, 0.132f, 0.160f, 1.00f);
                colors[ImGuiCol_PopupBg]              = ImVec4(0.095f, 0.106f, 0.130f, 0.98f);
                colors[ImGuiCol_Border]               = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
                colors[ImGuiCol_BorderShadow]         = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
                colors[ImGuiCol_FrameBg]              = ImVec4(0.145f, 0.162f, 0.195f, 1.00f);
                colors[ImGuiCol_FrameBgHovered]       = ImVec4(0.19f, 0.24f, 0.30f, 1.00f);
                colors[ImGuiCol_FrameBgActive]        = ImVec4(0.22f, 0.31f, 0.40f, 1.00f);
                colors[ImGuiCol_TitleBg]              = ImVec4(0.085f, 0.095f, 0.118f, 1.00f);
                colors[ImGuiCol_TitleBgActive]        = ImVec4(0.115f, 0.132f, 0.162f, 1.00f);
                colors[ImGuiCol_TitleBgCollapsed]     = ImVec4(0.075f, 0.085f, 0.105f, 0.85f);
                colors[ImGuiCol_MenuBarBg]            = ImVec4(0.075f, 0.085f, 0.105f, 1.00f);
                colors[ImGuiCol_ScrollbarBg]          = ImVec4(0.075f, 0.085f, 0.105f, 0.75f);
                colors[ImGuiCol_ScrollbarGrab]        = ImVec4(0.25f, 0.28f, 0.34f, 1.00f);
                colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.32f, 0.36f, 0.43f, 1.00f);
                colors[ImGuiCol_ScrollbarGrabActive]  = ImVec4(0.38f, 0.44f, 0.52f, 1.00f);
                colors[ImGuiCol_CheckMark]            = ImVec4(0.29f, 0.55f, 0.78f, 1.00f);
                colors[ImGuiCol_SliderGrab]           = ImVec4(0.29f, 0.55f, 0.78f, 1.00f);
                colors[ImGuiCol_SliderGrabActive]     = ImVec4(0.38f, 0.66f, 0.90f, 1.00f);
                colors[ImGuiCol_Button]               = ImVec4(0.16f, 0.18f, 0.22f, 1.00f);
                colors[ImGuiCol_ButtonHovered]        = ImVec4(0.24f, 0.34f, 0.43f, 1.00f);
                colors[ImGuiCol_ButtonActive]         = ImVec4(0.29f, 0.55f, 0.78f, 1.00f);
                colors[ImGuiCol_Header]               = ImVec4(0.17f, 0.215f, 0.27f, 1.00f);
                colors[ImGuiCol_HeaderHovered]        = ImVec4(0.24f, 0.36f, 0.46f, 1.00f);
                colors[ImGuiCol_HeaderActive]         = ImVec4(0.29f, 0.55f, 0.78f, 1.00f);
                colors[ImGuiCol_Separator]            = ImVec4(0.20f, 0.22f, 0.27f, 1.00f);
                colors[ImGuiCol_SeparatorHovered]     = ImVec4(0.29f, 0.55f, 0.78f, 0.78f);
                colors[ImGuiCol_SeparatorActive]      = ImVec4(0.38f, 0.66f, 0.90f, 1.00f);
                colors[ImGuiCol_ResizeGrip]           = ImVec4(0.29f, 0.55f, 0.78f, 0.25f);
                colors[ImGuiCol_ResizeGripHovered]    = ImVec4(0.29f, 0.55f, 0.78f, 0.67f);
                colors[ImGuiCol_ResizeGripActive]     = ImVec4(0.29f, 0.55f, 0.78f, 0.95f);
                colors[ImGuiCol_Tab]                  = ImVec4(0.105f, 0.118f, 0.145f, 1.00f);
                colors[ImGuiCol_TabHovered]           = ImVec4(0.23f, 0.38f, 0.50f, 1.00f);
                colors[ImGuiCol_TabSelected]          = ImVec4(0.16f, 0.24f, 0.33f, 1.00f);
                colors[ImGuiCol_TabSelectedOverline]  = ImVec4(0.29f, 0.55f, 0.78f, 1.00f);
                colors[ImGuiCol_TabDimmed]            = ImVec4(0.085f, 0.095f, 0.118f, 1.00f);
                colors[ImGuiCol_TabDimmedSelected]    = ImVec4(0.14f, 0.20f, 0.26f, 1.00f);
                colors[ImGuiCol_DockingPreview]       = ImVec4(0.29f, 0.55f, 0.78f, 0.70f);
                colors[ImGuiCol_DockingEmptyBg]       = ImVec4(0.075f, 0.085f, 0.105f, 1.00f);
                colors[ImGuiCol_TableHeaderBg]        = ImVec4(0.14f, 0.16f, 0.20f, 1.00f);
                colors[ImGuiCol_TableBorderStrong]    = ImVec4(0.24f, 0.27f, 0.32f, 1.00f);
                colors[ImGuiCol_TableBorderLight]     = ImVec4(0.18f, 0.20f, 0.24f, 1.00f);
                colors[ImGuiCol_TableRowBg]           = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
                colors[ImGuiCol_TableRowBgAlt]        = ImVec4(0.14f, 0.16f, 0.20f, 0.35f);
                colors[ImGuiCol_TextSelectedBg]       = ImVec4(0.29f, 0.55f, 0.78f, 0.35f);
                colors[ImGuiCol_DragDropTarget]       = ImVec4(0.38f, 0.66f, 0.90f, 0.95f);
                colors[ImGuiCol_NavCursor]            = ImVec4(0.38f, 0.66f, 0.90f, 1.00f);
                colors[ImGuiCol_ModalWindowDimBg]     = ImVec4(0.03f, 0.04f, 0.06f, 0.70f);
            }
            // Shared metrics keep both themes aligned at every display scale.
            style.WindowPadding = ImVec2(8, 7);
            style.FramePadding = ImVec2(7, 4);
            style.CellPadding = ImVec2(6, 3);
            style.ItemSpacing = ImVec2(6, 4);
            style.ItemInnerSpacing = ImVec2(5, 4);
            style.IndentSpacing = 16;
            style.ScrollbarSize = 11;
            style.GrabMinSize = 10;
            style.WindowRounding = style.ChildRounding = style.PopupRounding = 4;
            style.FrameRounding = style.TabRounding = style.GrabRounding = 3;
            style.ScrollbarRounding = 5;
            style.TabBarBorderSize = 1;
            style.TabBarOverlineSize = 2;
            style.ScaleAllSizes(normalizedUiScale);

            ImGuiIO &io = ImGui::GetIO();
            if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
            {
                style.WindowRounding = 0.0f;
                style.Colors[ImGuiCol_WindowBg].w = 1.0f;
            }
        }

        Matrix4 ComposeTransformMatrix(const Vector3 &_position, const Vector3 &_rotation, const Vector3 &_scale)
        {
            Matrix4 matrix = Matrix4(1.0f);
            matrix = glm::translate(matrix, _position);
            matrix = glm::rotate(matrix, _rotation.z, Vector3(0.0f, 0.0f, 1.0f));
            matrix = glm::rotate(matrix, _rotation.y, Vector3(0.0f, 1.0f, 0.0f));
            matrix = glm::rotate(matrix, _rotation.x, Vector3(1.0f, 0.0f, 0.0f));
            matrix = glm::scale(matrix, _scale);
            return matrix;
        }

        bool BuildEntityModelWorldVertices(
            Entity *_entity,
            const Matrix4 &_modelMatrix,
            std::vector<Vector3> &_outVertices,
            std::size_t _maxVertices)
        {
            if (_entity == nullptr ||
                !_entity->HasComponent<Transform>() ||
                !_entity->GetComponent<Transform>().IsActiveInHierarchy() ||
                !_entity->HasComponent<Model>())
                return false;

            Model &modelRenderer = _entity->GetComponent<Model>();
            if (modelRenderer.modelId < 0)
                return false;

            ModelAsset *model = AssetManager::GetModel(modelRenderer.modelId);
            if (model == nullptr)
                return false;

            std::vector<Vector3> localVertices = {};
            std::vector<u32> indices = {};
            if (!model->BuildTriangleMesh(localVertices, indices, modelRenderer.nodeIndex, modelRenderer.applyNodeTransform))
                return false;

            if (localVertices.empty())
                return false;

            _outVertices.clear();
            _outVertices.reserve(std::min(localVertices.size(), _maxVertices));

            const std::size_t stride = localVertices.size() > _maxVertices ?
                static_cast<std::size_t>(std::ceil(static_cast<float>(localVertices.size()) / static_cast<float>(_maxVertices))) :
                1u;

            for (std::size_t i = 0; i < localVertices.size() && _outVertices.size() < _maxVertices; i += stride)
            {
                const Vector3 &localVertex = localVertices[i];
                const Vector4 world = _modelMatrix * Vector4(localVertex.x, localVertex.y, localVertex.z, 1.0f);
                _outVertices.push_back(Vector3(world.x, world.y, world.z));
            }

            return true;
        }

        bool BuildEntityModelWorldBounds(
            Entity *_entity,
            const Matrix4 &_modelMatrix,
            Vector3 &_outMin,
            Vector3 &_outMax)
        {
            if (_entity == nullptr ||
                !_entity->HasComponent<Transform>() ||
                !_entity->GetComponent<Transform>().IsActiveInHierarchy() ||
                !_entity->HasComponent<Model>())
                return false;

            Model &modelRenderer = _entity->GetComponent<Model>();
            if (modelRenderer.modelId < 0)
                return false;

            ModelAsset *model = AssetManager::GetModel(modelRenderer.modelId);
            if (model == nullptr)
                return false;

            Vector3 localMin(0.0f);
            Vector3 localMax(0.0f);
            if (!model->GetLocalBounds(localMin, localMax, modelRenderer.nodeIndex, modelRenderer.applyNodeTransform))
                return false;

            const Vector3 corners[8] = {
                Vector3(localMin.x, localMin.y, localMin.z),
                Vector3(localMax.x, localMin.y, localMin.z),
                Vector3(localMin.x, localMax.y, localMin.z),
                Vector3(localMax.x, localMax.y, localMin.z),
                Vector3(localMin.x, localMin.y, localMax.z),
                Vector3(localMax.x, localMin.y, localMax.z),
                Vector3(localMin.x, localMax.y, localMax.z),
                Vector3(localMax.x, localMax.y, localMax.z),
            };

            bool initialized = false;
            for (const Vector3 &corner : corners)
            {
                const Vector4 world = _modelMatrix * Vector4(corner.x, corner.y, corner.z, 1.0f);
                const Vector3 worldCorner(world.x, world.y, world.z);
                if (!initialized)
                {
                    _outMin = worldCorner;
                    _outMax = worldCorner;
                    initialized = true;
                    continue;
                }

                _outMin = glm::min(_outMin, worldCorner);
                _outMax = glm::max(_outMax, worldCorner);
            }

            return initialized;
        }

        void AccumulateSelectionSurfaceDistance(Entity *_entity, const Vector3 &_cameraPosition, float &_distance)
        {
            if (_entity == nullptr || !_entity->HasComponent<Transform>())
                return;

            const Transform &transform = _entity->GetComponent<Transform>();
            if (!transform.IsActiveInHierarchy())
                return;

            Vector3 minimum, maximum;
            if (BuildEntityModelWorldBounds(_entity, transform.GetModelMatrix(), minimum, maximum))
                _distance = std::min(_distance, EditorCameraBoundsDistance(_cameraPosition, minimum, maximum));

            // A prefab or group often has only a Transform on its root. Measure
            // its models individually, avoiding empty space between children.
            for (Entity child : transform.children)
                AccumulateSelectionSurfaceDistance(child, _cameraPosition, _distance);
        }

        bool RangesOverlap(float _minA, float _maxA, float _minB, float _maxB, float _padding)
        {
            return _maxA + _padding >= _minB && _maxB + _padding >= _minA;
        }

        void RefreshMetaFileTimestamp(const std::string &_path)
        {
            MetaFileAsset *meta = AssetManager::GetMetaFile(_path);
            if (meta == nullptr)
                return;

            SDL_PathInfo info;
            if (!SDL_GetPathInfo(_path.c_str(), &info))
                return;

            meta->path = _path;
            meta->name = GetFileName(_path);
            meta->extension = GetFileExtension(_path);
            std::transform(meta->extension.begin(), meta->extension.end(), meta->extension.begin(), [](unsigned char c)
            {
                return static_cast<char>(std::tolower(c));
            });
            meta->size = info.size;
            meta->modified = info.modify_time;
            meta->Save();
        }

        bool IsHotReloadEligibleAsset(const std::string &_path)
        {
            if (_path.empty() || std::filesystem::path(_path).extension() == ".meta")
                return false;

            MetaFileAsset *meta = AssetManager::GetMetaFile(_path);
            if (meta == nullptr)
                return false;

            switch (meta->type)
            {
                case MetaFileAsset::FileType::TEXTURE:
                case MetaFileAsset::FileType::AUDIO:
                case MetaFileAsset::FileType::ANIMATIONCLIP:
                case MetaFileAsset::FileType::ANIMATORCONTROLLER:
                case MetaFileAsset::FileType::MODEL:
                case MetaFileAsset::FileType::MATERIAL:
                case MetaFileAsset::FileType::SKYBOX:
                case MetaFileAsset::FileType::POSTPROCESS:
                case MetaFileAsset::FileType::TERRAIN:
                case MetaFileAsset::FileType::VERTEX:
                case MetaFileAsset::FileType::FRAGMENT:
                    return true;
                default:
                    return false;
            }
        }

        float GetEditorToolbarHeight()
        {
            const ImGuiStyle &style = ImGui::GetStyle();
            return ImGui::GetFrameHeight() + (style.WindowPadding.y * 2.0f);
        }

        std::filesystem::path GetEditorRuntimeBasePath()
        {
            const char* basePath = SDL_GetBasePath();
            if (basePath != nullptr)
                return std::filesystem::path(basePath);

            return std::filesystem::current_path();
        }

        std::filesystem::path GetDefaultStandaloneExecutablePath()
        {
            // The editor is compiled into the product executable. Launching
            // that same binary with CANIS_EDITOR_RUNTIME=0 is the most reliable
            // default for renamed projects and cannot select a stale template
            // executable left in the runtime directory.
#if defined(__linux__)
            std::error_code executablePathError = {};
            const std::filesystem::path runningExecutable =
                std::filesystem::read_symlink("/proc/self/exe", executablePathError);
            if (!executablePathError && !runningExecutable.empty())
                return runningExecutable;
#endif
#if defined(_WIN32)
            return GetEditorRuntimeBasePath() / "c-engine.exe";
#else
            return GetEditorRuntimeBasePath() / "c-engine";
#endif
        }

        bool IsRegularFilePath(const std::filesystem::path &_path)
        {
            std::error_code ec;
            return !_path.empty() && std::filesystem::exists(_path, ec) && std::filesystem::is_regular_file(_path, ec);
        }

        bool IsDirectoryPath(const std::filesystem::path &_path)
        {
            std::error_code ec;
            return !_path.empty() && std::filesystem::exists(_path, ec) && std::filesystem::is_directory(_path, ec);
        }

        std::vector<std::filesystem::path> BuildPathCandidates(const std::string &_configuredPath)
        {
            namespace fs = std::filesystem;

            std::vector<fs::path> candidates = {};
            if (_configuredPath.empty())
                return candidates;

            const fs::path rawPath(_configuredPath);
            if (rawPath.is_absolute())
            {
                candidates.push_back(rawPath);
                return candidates;
            }

            candidates.push_back(rawPath);
            candidates.push_back(fs::current_path() / rawPath);
            candidates.push_back(GetEditorRuntimeBasePath() / rawPath);
            candidates.push_back(GetEditorRuntimeBasePath() / "project" / rawPath);
            return candidates;
        }

        std::filesystem::path ResolveLaunchExecutablePath(const std::string &_configuredPath)
        {
            namespace fs = std::filesystem;

            std::vector<fs::path> candidates = BuildPathCandidates(_configuredPath);
            if (_configuredPath.empty())
                candidates.push_back(GetDefaultStandaloneExecutablePath());

#if defined(_WIN32)
            const std::size_t originalCount = candidates.size();
            for (std::size_t i = 0; i < originalCount; ++i)
            {
                if (!candidates[i].has_extension())
                    candidates.push_back(candidates[i].string() + ".exe");
            }
#endif

            for (const fs::path &candidate : candidates)
            {
                if (IsRegularFilePath(candidate))
                {
                    std::error_code absoluteError = {};
                    const fs::path absoluteCandidate = fs::absolute(candidate, absoluteError);
                    return (absoluteError ? candidate : absoluteCandidate).lexically_normal();
                }
            }

            return {};
        }

        std::filesystem::path ResolveLaunchWorkingDirectory(const std::string &_configuredPath, const std::filesystem::path &_executablePath)
        {
            namespace fs = std::filesystem;

            if (_configuredPath.empty())
            {
                // Standalone products load their project settings, assets, and
                // game-code library relative to the executable directory.  The
                // editor itself is often started from the repository root, so
                // inheriting its current directory makes the launched process
                // start and then immediately exit before opening a window.
                if (!_executablePath.empty() && IsDirectoryPath(_executablePath.parent_path()))
                    return _executablePath.parent_path();

                const fs::path currentDirectory = fs::current_path();
                if (IsDirectoryPath(currentDirectory))
                    return currentDirectory;

                return GetEditorRuntimeBasePath();
            }

            for (const fs::path &candidate : BuildPathCandidates(_configuredPath))
            {
                if (IsDirectoryPath(candidate))
                    return candidate.lexically_normal();
            }

            return {};
        }

        std::vector<std::string> TokenizeLaunchArguments(const std::string &_arguments)
        {
            std::vector<std::string> tokens = {};
            std::string current = "";
            bool inQuotes = false;
            char quoteChar = '\0';
            bool escapeNext = false;

            for (char c : _arguments)
            {
                if (escapeNext)
                {
                    current.push_back(c);
                    escapeNext = false;
                    continue;
                }

                if (c == '\\' && inQuotes)
                {
                    escapeNext = true;
                    continue;
                }

                if (c == '"' || c == '\'')
                {
                    if (inQuotes && c == quoteChar)
                    {
                        inQuotes = false;
                        quoteChar = '\0';
                    }
                    else if (!inQuotes)
                    {
                        inQuotes = true;
                        quoteChar = c;
                    }
                    else
                    {
                        current.push_back(c);
                    }
                    continue;
                }

                if (!inQuotes && std::isspace(static_cast<unsigned char>(c)))
                {
                    if (!current.empty())
                    {
                        tokens.push_back(current);
                        current.clear();
                    }
                    continue;
                }

                current.push_back(c);
            }

            if (escapeNext)
                current.push_back('\\');

            if (!current.empty())
                tokens.push_back(current);

            return tokens;
        }

        bool LaunchStandaloneGameFromProjectConfig(std::string &_outMessage)
        {
            const ProjectConfig &projectConfig = GetProjectConfig();
            const std::filesystem::path executablePath = ResolveLaunchExecutablePath(projectConfig.launchExecutablePath);
            if (executablePath.empty())
            {
                _outMessage = "Launch failed. Set a valid launch executable in Project Settings or place c-engine next to the editor executable.";
                return false;
            }

            const std::filesystem::path workingDirectory = ResolveLaunchWorkingDirectory(projectConfig.launchWorkingDirectory, executablePath);
            if (workingDirectory.empty())
            {
                _outMessage = "Launch failed. The configured working directory does not exist.";
                return false;
            }

            std::vector<std::string> argvStorage = {};
            argvStorage.push_back(executablePath.string());
            const std::vector<std::string> extraArguments = TokenizeLaunchArguments(projectConfig.launchArguments);
            argvStorage.insert(argvStorage.end(), extraArguments.begin(), extraArguments.end());

            std::vector<const char*> argv = {};
            argv.reserve(argvStorage.size() + 1u);
            for (const std::string &argument : argvStorage)
                argv.push_back(argument.c_str());
            argv.push_back(nullptr);

            SDL_Environment *launchEnvironment = SDL_CreateEnvironment(true);
            if (launchEnvironment == nullptr)
            {
                _outMessage = "Launch failed. Unable to create process environment: " + std::string(SDL_GetError());
                return false;
            }

            bool success = SDL_SetEnvironmentVariable(launchEnvironment, "CANIS_EDITOR_RUNTIME", "0", true);
            success = success && SDL_SetEnvironmentVariable(launchEnvironment, "CANIS_EDITOR", "0", true);
            if (!success)
            {
                _outMessage = "Launch failed. Unable to set no-editor environment override: " + std::string(SDL_GetError());
                SDL_DestroyEnvironment(launchEnvironment);
                return false;
            }

            SDL_PropertiesID launchProperties = SDL_CreateProperties();
            if (launchProperties == 0)
            {
                _outMessage = "Launch failed. Unable to create process properties: " + std::string(SDL_GetError());
                SDL_DestroyEnvironment(launchEnvironment);
                return false;
            }

            success = SDL_SetPointerProperty(
                launchProperties,
                SDL_PROP_PROCESS_CREATE_ARGS_POINTER,
                const_cast<const char**>(argv.data()));
            success = success && SDL_SetPointerProperty(
                launchProperties,
                SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER,
                launchEnvironment);
            success = success && SDL_SetStringProperty(
                launchProperties,
                SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING,
                workingDirectory.string().c_str());
            success = success && SDL_SetBooleanProperty(
                launchProperties,
                SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN,
                true);
            success = success && SDL_SetNumberProperty(
                launchProperties,
                SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,
                SDL_PROCESS_STDIO_INHERITED);
            success = success && SDL_SetNumberProperty(
                launchProperties,
                SDL_PROP_PROCESS_CREATE_STDERR_NUMBER,
                SDL_PROCESS_STDIO_INHERITED);

            if (!success)
            {
                _outMessage = "Launch failed. Unable to configure process properties: " + std::string(SDL_GetError());
                SDL_DestroyProperties(launchProperties);
                SDL_DestroyEnvironment(launchEnvironment);
                return false;
            }

            SDL_Process *process = SDL_CreateProcessWithProperties(launchProperties);
            SDL_DestroyProperties(launchProperties);
            SDL_DestroyEnvironment(launchEnvironment);

            if (process == nullptr)
            {
                _outMessage = "Launch failed. SDL could not create the process: " + std::string(SDL_GetError());
                return false;
            }

            const SDL_PropertiesID processProperties = SDL_GetProcessProperties(process);
            const Sint64 processId = processProperties != 0
                ? SDL_GetNumberProperty(processProperties, SDL_PROP_PROCESS_PID_NUMBER, 0)
                : 0;
            SDL_DestroyProcess(process);
            _outMessage = "Launched standalone game";
            if (processId > 0)
                _outMessage += " (PID " + std::to_string(processId) + ")";
            _outMessage += ": " + executablePath.generic_string();
            return true;
        }

        bool HasSupportedFontExtension(const std::filesystem::path &_path)
        {
            std::string extension = _path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
            {
                return static_cast<char>(std::tolower(c));
            });

            return extension == ".ttf" || extension == ".otf";
        }

        std::filesystem::path ResolveEditorFontPath(const std::string &_fontPath)
        {
            namespace fs = std::filesystem;

            if (_fontPath.empty())
                return {};

            std::error_code ec;
            const fs::path rawPath = fs::path(_fontPath);
            if (rawPath.is_absolute())
            {
                if (fs::exists(rawPath, ec))
                    return rawPath;

                return {};
            }

            std::vector<fs::path> candidates =
            {
                rawPath,
                GetEditorRuntimeBasePath() / rawPath,
                GetEditorRuntimeBasePath() / "project" / rawPath
            };

            for (const fs::path &candidate : candidates)
            {
                ec.clear();
                if (fs::exists(candidate, ec))
                    return candidate;
            }

            return {};
        }

        std::filesystem::path BuildDuplicateAssetPath(const std::filesystem::path &_sourcePath)
        {
            namespace fs = std::filesystem;

            const fs::path parentPath = _sourcePath.parent_path();
            const std::string stem = _sourcePath.stem().string();
            const std::string extension = _sourcePath.extension().string();

            fs::path candidatePath = parentPath / (stem + "_copy" + extension);
            int index = 1;
            while (fs::exists(candidatePath) || fs::exists(candidatePath.string() + ".meta"))
            {
                candidatePath = parentPath / (stem + "_copy_" + std::to_string(index) + extension);
                ++index;
            }

            return candidatePath;
        }

        std::filesystem::path BuildUniqueAssetPath(
            const std::filesystem::path &_folderPath,
            const std::string &_stem,
            const std::string &_extension)
        {
            namespace fs = std::filesystem;

            fs::path candidatePath = _folderPath / (_stem + _extension);
            int index = 1;
            while (fs::exists(candidatePath) || fs::exists(candidatePath.string() + ".meta"))
            {
                candidatePath = _folderPath / (_stem + "_" + std::to_string(index) + _extension);
                ++index;
            }

            return candidatePath;
        }

        bool IsPathAtOrInsidePrefix(const std::string &_path, const std::string &_prefix)
        {
            if (_path == _prefix)
                return true;

            return _path.rfind(_prefix + "/", 0) == 0;
        }

        std::string RemapPathPrefix(
            const std::string &_path,
            const std::string &_oldPrefix,
            const std::string &_newPrefix)
        {
            if (!IsPathAtOrInsidePrefix(_path, _oldPrefix))
                return _path;

            return _newPrefix + _path.substr(_oldPrefix.size());
        }

        bool RefreshDuplicatedMetaFile(const std::string &_assetPath)
        {
            const std::string metaPath = _assetPath + ".meta";
            if (!FileExists(metaPath.c_str()))
                return false;

            MetaFileAsset meta;
            meta.Load(_assetPath);
            meta.uuid = UUID();
            meta.path = _assetPath;
            meta.name = GetFileName(_assetPath);

            SDL_PathInfo info;
            if (SDL_GetPathInfo(_assetPath.c_str(), &info))
            {
                meta.size = info.size;
                meta.modified = info.modify_time;
            }

            meta.Save();
            return true;
        }

        bool WriteSolidTerrainTexture(const std::filesystem::path &_path, const unsigned char _r, const unsigned char _g, const unsigned char _b)
        {
            namespace fs = std::filesystem;
            std::error_code ec;
            fs::create_directories(_path.parent_path(), ec);
            if (ec)
                return false;

            constexpr int size = 16;
            unsigned char pixels[size * size * 4] = {};
            for (int i = 0; i < size * size; ++i)
            {
                const int checker = ((i % size) / 4 + (i / size) / 4) % 2;
                const float shade = checker == 0 ? 1.0f : 0.82f;
                pixels[i * 4 + 0] = static_cast<unsigned char>(static_cast<float>(_r) * shade);
                pixels[i * 4 + 1] = static_cast<unsigned char>(static_cast<float>(_g) * shade);
                pixels[i * 4 + 2] = static_cast<unsigned char>(static_cast<float>(_b) * shade);
                pixels[i * 4 + 3] = 255;
            }

            return stbi_write_png(_path.generic_string().c_str(), size, size, 4, pixels, size * 4) != 0;
        }

        std::array<std::string, TerrainAsset::MaxLayers> EnsureDefaultTerrainLayerTextures()
        {
            namespace fs = std::filesystem;
            const std::array<std::string, TerrainAsset::MaxLayers> paths = {
                "assets/defaults/textures/terrain_grass.png",
                "assets/defaults/textures/terrain_dirt.png",
                "assets/defaults/textures/terrain_stone.png",
                "assets/defaults/textures/terrain_sand.png"
            };
            const unsigned char colors[TerrainAsset::MaxLayers][3] = {
                {70, 142, 54},
                {126, 85, 43},
                {112, 118, 124},
                {173, 154, 97}
            };

            for (int i = 0; i < TerrainAsset::MaxLayers; ++i)
            {
                fs::path path(paths[i]);
                std::error_code ec;
                if (!fs::exists(path, ec))
                    (void)WriteSolidTerrainTexture(path, colors[i][0], colors[i][1], colors[i][2]);
                (void)AssetManager::GetMetaFile(paths[i]);
            }

            return paths;
        }

        bool UploadTerrainSplatmapTexture(TerrainAsset &_terrain)
        {
#ifdef CANIS_WEBGPU_PREVIEW
            if (GraphicsBackend::webGPUOnly)
                return bool(_terrain.GetInspectionSplatmap());
#endif
            return _terrain.GetSplatmapTexture().id != 0;
        }

        bool IsValidCppIdentifier(const std::string &_value)
        {
            if (_value.empty())
                return false;

            const unsigned char first = static_cast<unsigned char>(_value.front());
            if (!(std::isalpha(first) || _value.front() == '_'))
                return false;

            for (char c : _value)
            {
                const unsigned char value = static_cast<unsigned char>(c);
                if (!(std::isalnum(value) || c == '_'))
                    return false;
            }

            return true;
        }

        std::string NormalizeScriptTarget(const std::string &_rawTarget)
        {
            std::string normalized = _rawTarget;

            size_t position = 0;
            while ((position = normalized.find("::", position)) != std::string::npos)
                normalized.replace(position, 2, "/");

            std::replace(normalized.begin(), normalized.end(), '\\', '/');

            while (!normalized.empty() && normalized.front() == '/')
                normalized.erase(normalized.begin());

            while (!normalized.empty() && normalized.back() == '/')
                normalized.pop_back();

            return normalized;
        }

        std::vector<std::string> SplitScriptTarget(const std::string &_normalizedTarget)
        {
            std::vector<std::string> parts = {};
            std::stringstream stream(_normalizedTarget);
            std::string part = "";

            while (std::getline(stream, part, '/'))
            {
                if (!part.empty())
                    parts.push_back(part);
            }

            return parts;
        }

        std::string JoinStringParts(const std::vector<std::string> &_parts, const std::string &_separator)
        {
            std::string value = "";
            for (size_t i = 0; i < _parts.size(); ++i)
            {
                if (i > 0)
                    value += _separator;

                value += _parts[i];
            }

            return value;
        }

        std::string MakeIndent(int _amount)
        {
            return std::string(static_cast<size_t>(std::max(_amount, 0)), ' ');
        }

        void AppendNamespaceOpens(std::ostringstream &_stream, const std::vector<std::string> &_namespaceParts)
        {
            if (!_namespaceParts.empty())
                _stream << "namespace " << JoinStringParts(_namespaceParts, "::") << "\n{\n";
        }

        void AppendNamespaceCloses(std::ostringstream &_stream, const std::vector<std::string> &_namespaceParts)
        {
            if (!_namespaceParts.empty())
                _stream << "}\n";
        }

        enum class GameScriptType
        {
            ScriptableEntity = 0,
            Component = 1,
            System = 2
        };

        constexpr const char* kGameScriptTypeLabels[] =
        {
            "ScriptableEntity",
            "Component",
            "System"
        };

        GameScriptType GetGameScriptTypeFromSelection(int _selection)
        {
            if (_selection < 0 || _selection >= static_cast<int>(IM_ARRAYSIZE(kGameScriptTypeLabels)))
                return GameScriptType::ScriptableEntity;

            return static_cast<GameScriptType>(_selection);
        }

        bool CreateGameScriptFiles(
            const std::filesystem::path &_repoRoot,
            const std::string &_rawTarget,
            GameScriptType _scriptType,
            const std::vector<std::string> &_requiredComponents,
            bool _forceOverwrite,
            std::string &_outHeaderPath,
            std::string &_outSourcePath,
            std::string &_outError)
        {
            namespace fs = std::filesystem;

            const std::string normalizedTarget = NormalizeScriptTarget(_rawTarget);
            if (normalizedTarget.empty())
            {
                _outError = "Script name cannot be empty.";
                return false;
            }

            std::vector<std::string> pathParts = SplitScriptTarget(normalizedTarget);
            if (pathParts.empty())
            {
                _outError = "Invalid script target.";
                return false;
            }

            const std::string className = pathParts.back();
            pathParts.pop_back();

            if (!IsValidCppIdentifier(className))
            {
                _outError = "Script class name must be a valid C++ identifier.";
                return false;
            }

            for (const std::string &namespacePart : pathParts)
            {
                if (!IsValidCppIdentifier(namespacePart))
                {
                    _outError = "Namespace segments must be valid C++ identifiers.";
                    return false;
                }
            }

            const std::string relativeDir = JoinStringParts(pathParts, "/");
            const std::string scriptSymbolName = pathParts.empty() ? className : JoinStringParts(pathParts, "::") + "::" + className;
            const std::string relativeHeader = relativeDir.empty() ? className + ".hpp" : relativeDir + "/" + className + ".hpp";
            const std::string relativeSource = relativeDir.empty() ? className + ".cpp" : relativeDir + "/" + className + ".cpp";

            const fs::path headerPath = _repoRoot / "game" / "include" / relativeHeader;
            const fs::path sourcePath = _repoRoot / "game" / "src" / relativeSource;

            if ((fs::exists(headerPath) || fs::exists(sourcePath)) && !_forceOverwrite)
            {
                _outError = "Target script files already exist.";
                return false;
            }

            std::error_code ec;
            fs::create_directories(headerPath.parent_path(), ec);
            if (ec)
            {
                _outError = "Failed to create header directory: " + ec.message();
                return false;
            }

            fs::create_directories(sourcePath.parent_path(), ec);
            if (ec)
            {
                _outError = "Failed to create source directory: " + ec.message();
                return false;
            }

            std::ostringstream header;
            header << "#pragma once\n\n";
            if (_scriptType == GameScriptType::System)
                header << "#include <Canis/System.hpp>\n\n";
            else
                header << "#include <Canis/Components.hpp>\n\n";
            header << "namespace Canis\n{\n    class App;\n}\n";

            if (!pathParts.empty())
                header << "\n";

            AppendNamespaceOpens(header, pathParts);

            const int classIndentLevel = pathParts.empty() ? 0 : 4;
            const std::string classIndent = MakeIndent(classIndentLevel);
            const std::string bodyIndent = MakeIndent(classIndentLevel + 4);

            if (_scriptType == GameScriptType::ScriptableEntity)
            {
                header << classIndent << "class " << className << " : public Canis::ScriptableEntity\n";
                header << classIndent << "{\n";
                header << classIndent << "public:\n";
                header << bodyIndent << "static constexpr const char* ScriptName = \"" << scriptSymbolName << "\";\n\n";
                header << bodyIndent << "explicit " << className << "(Canis::Entity& _entity) : Canis::ScriptableEntity(_entity) {}\n\n";
                header << bodyIndent << "// CANIS_EDITOR_EXPORT float exampleValue = 1.0f;\n";
                header << bodyIndent << "// CANIS_EDITOR_EXPORT void OnExample();\n\n";
                header << bodyIndent << "void Create() override;\n";
                header << bodyIndent << "void Ready() override;\n";
                header << bodyIndent << "void Destroy() override;\n";
                header << bodyIndent << "void Update(float _dt) override;\n";
                header << classIndent << "};\n\n";
                header << classIndent << "void Register" << className << "Script(Canis::App& _app);\n";
                header << classIndent << "void UnRegister" << className << "Script(Canis::App& _app);\n";
            }
            else if (_scriptType == GameScriptType::Component)
            {
                header << classIndent << "struct " << className << "\n";
                header << classIndent << "{\n";
                header << classIndent << "public:\n";
                header << bodyIndent << "static constexpr const char* ScriptName = \"" << scriptSymbolName << "\";\n\n";
                header << bodyIndent << className << "() = default;\n";
                header << bodyIndent << "explicit " << className << "(Canis::Entity& _entity) : entity(&_entity) {}\n\n";
                header << bodyIndent << "void Create() {}\n";
                header << bodyIndent << "Canis::Entity* entity = nullptr;\n";
                header << bodyIndent << "CANIS_EDITOR_EXPORT bool active = true;\n";
                header << classIndent << "};\n\n";
                header << classIndent << "void Register" << className << "Component(Canis::App& _app);\n";
                header << classIndent << "void UnRegister" << className << "Component(Canis::App& _app);\n";
            }
            else
            {
                header << classIndent << "class " << className << " : public Canis::System\n";
                header << classIndent << "{\n";
                header << classIndent << "public:\n";
                header << bodyIndent << "static constexpr const char* ScriptName = \"" << scriptSymbolName << "\";\n\n";
                header << bodyIndent << className << "() : Canis::System() { m_name = type_name<" << className << ">(); }\n\n";
                header << bodyIndent << "// CANIS_EDITOR_EXPORT float exampleValue = 1.0f;\n";
                header << bodyIndent << "// CANIS_EDITOR_EXPORT void OnExample();\n\n";
                header << bodyIndent << "void Create() override;\n";
                header << bodyIndent << "void Ready() override;\n";
                header << bodyIndent << "void Update(entt::registry &_registry, float _deltaTime) override;\n";
                header << bodyIndent << "void OnDestroy() override;\n";
                header << classIndent << "};\n\n";
                header << classIndent << "void Register" << className << "System(Canis::App& _app);\n";
                header << classIndent << "void UnRegister" << className << "System(Canis::App& _app);\n";
            }

            if (!pathParts.empty())
                AppendNamespaceCloses(header, pathParts);

            std::ostringstream source;
            source << "#include <" << relativeHeader << ">\n\n";
            source << "#include <Canis/App.hpp>\n";
            source << "#include <Canis/ConfigHelper.hpp>\n\n";

            AppendNamespaceOpens(source, pathParts);

            const std::string sourceIndent = MakeIndent(classIndentLevel);
            const std::string blockIndent = MakeIndent(classIndentLevel + 4);

            if (_scriptType == GameScriptType::ScriptableEntity)
            {
                source << sourceIndent << "void " << className << "::Create() {}\n\n";
                source << sourceIndent << "void " << className << "::Ready() {}\n\n";
                source << sourceIndent << "void " << className << "::Destroy() {}\n\n";
                source << sourceIndent << "void " << className << "::Update(float _dt) {}\n\n";
            }
            else if (_scriptType == GameScriptType::System)
            {
                source << sourceIndent << "void " << className << "::Create() {}\n\n";
                source << sourceIndent << "void " << className << "::Ready() {}\n\n";
                source << sourceIndent << "void " << className << "::Update(entt::registry &, float) {}\n\n";
                source << sourceIndent << "void " << className << "::OnDestroy() {}\n\n";
            }

            source << sourceIndent << "namespace\n";
            source << sourceIndent << "{\n";
            if (_scriptType == GameScriptType::ScriptableEntity)
                source << blockIndent << "Canis::ScriptConf scriptConf = {};\n";
            else if (_scriptType == GameScriptType::Component)
                source << blockIndent << "Canis::ComponentConf componentConf = {};\n";
            else
                source << blockIndent << "Canis::SystemConf systemConf = {};\n";
            source << sourceIndent << "}\n\n";
            if (_scriptType == GameScriptType::ScriptableEntity)
            {
                std::string configMacro = "DEFAULT_CONFIG(scriptConf, " + scriptSymbolName + ");";
                if (!_requiredComponents.empty())
                    configMacro = "DEFAULT_CONFIG_AND_REQUIRED(scriptConf, " + scriptSymbolName + ", " + JoinStringParts(_requiredComponents, ", ") + ");";

                source << sourceIndent << "void Register" << className << "Script(Canis::App& _app)\n";
                source << sourceIndent << "{\n";
                source << blockIndent << "// Mark editor fields and Signal actions with CANIS_EDITOR_EXPORT in the header.\n\n";
                source << blockIndent << configMacro << "\n\n";
                source << blockIndent << "scriptConf.DEFAULT_DRAW_INSPECTOR(" << scriptSymbolName << ");\n\n";
                source << blockIndent << "_app.RegisterScript(scriptConf);\n";
                source << sourceIndent << "}\n\n";
                source << sourceIndent << "DEFAULT_UNREGISTER_SCRIPT(scriptConf, " << className << ")\n\n";
            }
            else if (_scriptType == GameScriptType::Component)
            {
                std::string configMacro = "DEFAULT_COMPONENT_CONFIG(componentConf, " + scriptSymbolName + ");";
                if (!_requiredComponents.empty())
                    configMacro = "DEFAULT_COMPONENT_CONFIG_AND_REQUIRED(componentConf, " + scriptSymbolName + ", " + JoinStringParts(_requiredComponents, ", ") + ");";

                source << sourceIndent << "void Register" << className << "Component(Canis::App& _app)\n";
                source << sourceIndent << "{\n";
                source << blockIndent << "// Mark editor fields and Signal actions with CANIS_EDITOR_EXPORT in the header.\n\n";
                source << blockIndent << configMacro << "\n\n";
                source << blockIndent << "componentConf.DEFAULT_DRAW_COMPONENT_INSPECTOR(" << scriptSymbolName << ");\n\n";
                source << blockIndent << "_app.RegisterComponent(componentConf);\n";
                source << sourceIndent << "}\n\n";
                source << sourceIndent << "DEFAULT_UNREGISTER_COMPONENT(componentConf, " << className << ")\n";
            }
            else
            {
                source << sourceIndent << "void Register" << className << "System(Canis::App& _app)\n";
                source << sourceIndent << "{\n";
                source << blockIndent << "DEFAULT_SYSTEM_CONFIG(systemConf, " << scriptSymbolName << ", Canis::SystemPipeline::Update);\n";
                source << blockIndent << "_app.RegisterSystem(systemConf);\n";
                source << sourceIndent << "}\n\n";
                source << sourceIndent << "DEFAULT_UNREGISTER_SYSTEM(systemConf, " << className << ")\n\n";
            }

            if (!pathParts.empty())
                AppendNamespaceCloses(source, pathParts);

            const auto exports = ScriptEditing::SynchronizeHeader(header.str(), source.str(), false);
            if (!exports.error.empty())
            {
                _outError = exports.error;
                return false;
            }
            source.str(exports.source);

            {
                std::ofstream headerFile(headerPath);
                if (!headerFile.is_open())
                {
                    _outError = "Failed to write header file.";
                    return false;
                }
                headerFile << header.str();
            }

            {
                std::ofstream sourceFile(sourcePath);
                if (!sourceFile.is_open())
                {
                    _outError = "Failed to write source file.";
                    return false;
                }
                sourceFile << source.str();
            }

            _outHeaderPath = headerPath.string();
            _outSourcePath = sourcePath.string();
            return true;
        }

        std::filesystem::path FindGameCodeRoot()
        {
            namespace fs = std::filesystem;

            auto isGameCodeRoot = [](const fs::path &_path) -> bool
            {
                std::error_code ec;
                return fs::is_directory(_path / "game" / "include", ec) &&
                    fs::is_directory(_path / "game" / "src", ec);
            };

            std::vector<fs::path> startPaths = { fs::current_path() };
            if (const char *basePath = SDL_GetBasePath())
                startPaths.emplace_back(basePath);

            for (fs::path currentPath : startPaths)
            {
                while (!currentPath.empty())
                {
                    if (isGameCodeRoot(currentPath))
                        return currentPath;

                    if (currentPath == currentPath.root_path())
                        break;

                    currentPath = currentPath.parent_path();
                }
            }

            return {};
        }

        struct GameCodeBuildConfigInfo
        {
            std::string singleConfigType = "";
            std::string multiConfigTypes = "";
        };

        GameCodeBuildConfigInfo ReadGameCodeBuildConfigInfo(const std::filesystem::path &_buildDir)
        {
            namespace fs = std::filesystem;

            GameCodeBuildConfigInfo info = {};
            const fs::path cachePath = _buildDir / "CMakeCache.txt";
            std::ifstream cache(cachePath);
            if (!cache.is_open())
                return info;

            std::string line = "";
            while (std::getline(cache, line))
            {
                if (line.rfind("CMAKE_BUILD_TYPE:STRING=", 0) == 0)
                {
                    info.singleConfigType = line.substr(std::string("CMAKE_BUILD_TYPE:STRING=").size());
                }
                else if (line.rfind("CMAKE_CONFIGURATION_TYPES:STRING=", 0) == 0)
                {
                    info.multiConfigTypes = line.substr(std::string("CMAKE_CONFIGURATION_TYPES:STRING=").size());
                }
            }

            return info;
        }

        std::string ReloadTiming(const char* label, Uint64 start)
        {
            char text[160];
            std::snprintf(text, sizeof(text), "[timing] %s: %.3f s\n", label,
                static_cast<double>(SDL_GetTicks() - start) / 1000.0);
            return text;
        }

        bool BuildGameCodeForReload(
            const std::filesystem::path &_buildDir,
            std::string &_outCommand,
            std::string &_outError,
            int &_outExitCode,
            const std::function<void(const std::string&)> &_onOutput = nullptr)
        {
#if defined(__EMSCRIPTEN__)
            (void)_buildDir;
            (void)_outCommand;
            (void)_outError;
            (void)_outExitCode;
            (void)_onOutput;
            return true;
#else
            _outCommand = "cmake --build \"" + _buildDir.generic_string() + "\" --target GameCode --parallel --";
            _outExitCode = -1;

            if (_onOutput != nullptr)
            {
                const std::string pipedCommand = _outCommand + " 2>&1";
    #if defined(_WIN32)
                FILE *pipe = _popen(pipedCommand.c_str(), "r");
    #else
                FILE *pipe = popen(pipedCommand.c_str(), "r");
    #endif
                if (pipe == nullptr)
                {
                    _outError = "Failed to start build command.";
                    return false;
                }

                char buffer[1024] = {};
                while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
                    _onOutput(std::string(buffer));

    #if defined(_WIN32)
                _outExitCode = _pclose(pipe);
    #else
                _outExitCode = pclose(pipe);
    #endif
            }
            else
            {
                _outExitCode = std::system(_outCommand.c_str());
            }

            if (_outExitCode != 0)
            {
                _outError = "Build command failed with exit code " + std::to_string(_outExitCode) + ".";
                return false;
            }

            return true;
#endif
        }

        bool UnloadGameCodeForReload(GameCodeObject *_gameCodeObject, App *_app, std::string &_outError, std::string &_outBackupPath)
        {
#if defined(__EMSCRIPTEN__)
            (void)_gameCodeObject;
            (void)_app;
            (void)_outError;
            (void)_outBackupPath;
            return true;
#else
            _outBackupPath.clear();

            if (_gameCodeObject == nullptr)
            {
                _outError = "GameCodeObject was null.";
                return false;
            }

            if (_gameCodeObject->path != nullptr && _gameCodeObject->path[0] != '\0')
            {
                std::error_code ec;
                const std::filesystem::path sharedObjectPath(_gameCodeObject->path);
                if (std::filesystem::exists(sharedObjectPath))
                {
                    const std::filesystem::path backupPath = sharedObjectPath.string() + ".reload.bak";
                    if (!ReloadBuild::CopyLibrary(sharedObjectPath, backupPath, _outError))
                    {
                        return false;
                    }

                    _outBackupPath = backupPath.string();
                }
            }

            _app->scene.tweens.Clear();
            GameCodeObjectShutdownFunction(_gameCodeObject, _app);
            _app->scene.tweens.Clear();

            if (_gameCodeObject->sharedObjectHandle != nullptr)
            {
                SDL_UnloadObject(_gameCodeObject->sharedObjectHandle);
                _gameCodeObject->sharedObjectHandle = nullptr;
            }

            _gameCodeObject->gameData = nullptr;
            _gameCodeObject->GameInitFunction = nullptr;
            _gameCodeObject->GameUpdateFunction = nullptr;
            _gameCodeObject->GameShutdownFunction = nullptr;
            return true;
#endif
        }

        bool LoadGameCodeAfterReload(GameCodeObject *_gameCodeObject, App *_app, std::string &_outError)
        {
#if defined(__EMSCRIPTEN__)
            (void)_gameCodeObject;
            (void)_app;
            (void)_outError;
            return true;
#else
            if (_gameCodeObject == nullptr)
            {
                _outError = "GameCodeObject was null.";
                return false;
            }

            const char *path = _gameCodeObject->path;
            if (path == nullptr || path[0] == '\0')
            {
                _outError = "Game code shared library path is empty.";
                return false;
            }

            *_gameCodeObject = GameCodeObjectInit(path);
            if (_gameCodeObject->sharedObjectHandle == nullptr)
            {
                _outError = SDL_GetError();
                if (_outError.empty())
                    _outError = "Failed to reload game shared library.";
                return false;
            }

            _app->BeginGameCodeRegistration();
            GameCodeObjectInitFunction(_gameCodeObject, _app);
            _app->EndGameCodeRegistration();
            return true;
#endif
        }

        std::filesystem::path MakeUniqueDirectoryPath(const std::filesystem::path &_parentPath, const std::string &_baseName)
        {
            namespace fs = std::filesystem;

            fs::path candidatePath = _parentPath / _baseName;
            int index = 1;
            while (fs::exists(candidatePath))
            {
                candidatePath = _parentPath / (_baseName + "_" + std::to_string(index));
                ++index;
            }

            return candidatePath;
        }

        bool ReplaceAll(std::string &_value, const std::string &_from, const std::string &_to)
        {
            if (_from.empty())
                return false;

            bool replaced = false;
            size_t position = 0;
            while ((position = _value.find(_from, position)) != std::string::npos)
            {
                _value.replace(position, _from.length(), _to);
                position += _to.length();
                replaced = true;
            }

            return replaced;
        }

        bool IsGameCodeFilePath(const std::filesystem::path &_path)
        {
            std::string extension = _path.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
            {
                return static_cast<char>(std::tolower(c));
            });

            return extension == ".hpp" ||
                extension == ".h" ||
                extension == ".cpp" ||
                extension == ".cc" ||
                extension == ".cxx";
        }

        bool TryMakeLexicalRelative(
            const std::filesystem::path &_path,
            const std::filesystem::path &_basePath,
            std::filesystem::path &_outRelativePath)
        {
            namespace fs = std::filesystem;

            const fs::path relativePath = _path.lexically_normal().lexically_relative(_basePath.lexically_normal());
            if (relativePath.empty())
                return false;

            for (const fs::path &part : relativePath)
            {
                if (part == "..")
                    return false;
            }

            _outRelativePath = relativePath;
            return true;
        }

        bool UpdateScriptIncludePathPrefixes(
            const std::filesystem::path &_includeRoot,
            const std::filesystem::path &_sourceRoot,
            const std::filesystem::path &_oldRelativeDir,
            const std::filesystem::path &_newRelativeDir,
            std::string &_outError)
        {
            namespace fs = std::filesystem;

            const std::string oldPrefix = _oldRelativeDir.generic_string() + "/";
            const std::string newPrefix = _newRelativeDir.generic_string() + "/";

            const std::vector<std::pair<std::string, std::string>> replacements =
            {
                { "#include <" + oldPrefix, "#include <" + newPrefix },
                { "#include \"" + oldPrefix, "#include \"" + newPrefix }
            };

            const std::vector<fs::path> roots = { _includeRoot, _sourceRoot };
            for (const fs::path &root : roots)
            {
                std::error_code iterEc;
                fs::recursive_directory_iterator it(root, iterEc);
                const fs::recursive_directory_iterator end;
                if (iterEc)
                {
                    _outError = iterEc.message();
                    return false;
                }

                while (it != end)
                {
                    const fs::path path = it->path();
                    if (it->is_regular_file(iterEc) && IsGameCodeFilePath(path))
                    {
                        std::ifstream input(path, std::ios::binary);
                        if (!input.is_open())
                        {
                            _outError = "Failed to read " + path.string();
                            return false;
                        }

                        std::ostringstream stream;
                        stream << input.rdbuf();
                        std::string contents = stream.str();

                        bool changed = false;
                        for (const auto &replacement : replacements)
                            changed |= ReplaceAll(contents, replacement.first, replacement.second);

                        if (changed)
                        {
                            std::ofstream output(path, std::ios::binary | std::ios::trunc);
                            if (!output.is_open())
                            {
                                _outError = "Failed to write " + path.string();
                                return false;
                            }

                            output << contents;
                        }
                    }

                    iterEc.clear();
                    it.increment(iterEc);
                    if (iterEc)
                    {
                        _outError = iterEc.message();
                        return false;
                    }
                }
            }

            return true;
        }

        bool RenameScriptFolderPair(
            const std::filesystem::path &_includeRoot,
            const std::filesystem::path &_sourceRoot,
            const std::filesystem::path &_includeFolderPath,
            const std::string &_newFolderName,
            std::filesystem::path &_outNewIncludeFolderPath,
            std::string &_outError)
        {
            namespace fs = std::filesystem;

            if (!IsValidCppIdentifier(_newFolderName))
            {
                _outError = "Folder name must be a valid C++ identifier.";
                return false;
            }

            std::error_code ec;
            if (!fs::is_directory(_includeFolderPath, ec))
            {
                _outError = "Script folder does not exist.";
                return false;
            }

            const fs::path oldIncludeFolderPath = _includeFolderPath;
            const fs::path newIncludeFolderPath = oldIncludeFolderPath.parent_path() / _newFolderName;
            if (newIncludeFolderPath == oldIncludeFolderPath)
            {
                _outNewIncludeFolderPath = oldIncludeFolderPath;
                return true;
            }

            if (fs::exists(newIncludeFolderPath, ec))
            {
                _outError = "A script folder with that name already exists.";
                return false;
            }

            std::error_code relativeEc;
            const fs::path oldRelativeDir = fs::relative(oldIncludeFolderPath, _includeRoot, relativeEc);
            if (relativeEc || oldRelativeDir.empty() || oldRelativeDir == ".")
            {
                _outError = "Could not resolve script folder relative path.";
                return false;
            }

            const fs::path newRelativeDir = oldRelativeDir.parent_path() / _newFolderName;
            const fs::path oldSourceFolderPath = _sourceRoot / oldRelativeDir;
            const fs::path newSourceFolderPath = _sourceRoot / newRelativeDir;

            const bool hasSourceFolder = fs::is_directory(oldSourceFolderPath, ec);
            if (hasSourceFolder && fs::exists(newSourceFolderPath, ec))
            {
                _outError = "A matching source folder with that name already exists.";
                return false;
            }

            ec.clear();
            fs::rename(oldIncludeFolderPath, newIncludeFolderPath, ec);
            if (ec)
            {
                _outError = "Failed to rename script folder: " + ec.message();
                return false;
            }

            if (hasSourceFolder)
            {
                ec.clear();
                fs::rename(oldSourceFolderPath, newSourceFolderPath, ec);
                if (ec)
                {
                    std::error_code rollbackEc;
                    fs::rename(newIncludeFolderPath, oldIncludeFolderPath, rollbackEc);
                    _outError = "Failed to rename matching source folder: " + ec.message();
                    if (rollbackEc)
                        _outError += " Also failed to restore include folder: " + rollbackEc.message();
                    return false;
                }
            }

            std::string includeUpdateError = "";
            if (!UpdateScriptIncludePathPrefixes(_includeRoot, _sourceRoot, oldRelativeDir, newRelativeDir, includeUpdateError))
                Debug::Warning("Renamed script folder, but failed to update include paths: %s", includeUpdateError.c_str());

            _outNewIncludeFolderPath = newIncludeFolderPath;
            return true;
        }

        std::string MakeUniqueScriptTarget(
            const std::filesystem::path &_includeRoot,
            const std::filesystem::path &_currentDir,
            const std::filesystem::path &_sourceRoot,
            const std::string &_baseClassName)
        {
            namespace fs = std::filesystem;

            std::error_code ec;
            fs::path relativeDir = fs::relative(_currentDir, _includeRoot, ec);
            if (ec)
                relativeDir.clear();

            std::string className = _baseClassName;
            int index = 1;

            while (true)
            {
                const fs::path headerPath = _currentDir / (className + ".hpp");
                const fs::path sourcePath = _sourceRoot / relativeDir / (className + ".cpp");

                if (!fs::exists(headerPath) && !fs::exists(sourcePath))
                    break;

                className = _baseClassName + "_" + std::to_string(index);
                ++index;
            }

            if (relativeDir.empty() || relativeDir == ".")
                return className;

            return relativeDir.generic_string() + "/" + className;
        }

        int PlaceRenameCursorAtEnd(ImGuiInputTextCallbackData *_data)
        {
            bool *shouldPlaceCursor = static_cast<bool *>(_data->UserData);
            if (shouldPlaceCursor != nullptr && *shouldPlaceCursor)
            {
                _data->CursorPos = _data->BufTextLen;
                _data->SelectionStart = _data->BufTextLen;
                _data->SelectionEnd = _data->BufTextLen;
                *shouldPlaceCursor = false;
            }

            return 0;
        }

        bool ShouldHideScriptBrowserEntry(const std::filesystem::path &_path)
        {
            const std::string filename = _path.filename().string();
            return filename == ".DS_Store" ||
                filename == "GamePCH.hpp" ||
                filename == "RegisterScripts.generated.hpp";
        }

        bool CompareDirectoryEntries(const std::filesystem::directory_entry &a, const std::filesystem::directory_entry &b)
        {
            const bool aIsDirectory = a.is_directory();
            const bool bIsDirectory = b.is_directory();
            if (aIsDirectory != bIsDirectory)
                return aIsDirectory;
            return a.path().filename().string() < b.path().filename().string();
        }

        std::filesystem::path GetPairedScriptPath(
            const std::filesystem::path &_includeRoot,
            const std::filesystem::path &_sourceRoot,
            const std::filesystem::path &_filePath)
        {
            namespace fs = std::filesystem;

            fs::path pairedPath = {};
            std::string extension = _filePath.extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c)
            {
                return static_cast<char>(std::tolower(c));
            });

            if (extension == ".hpp")
            {
                std::error_code relativeEc;
                const fs::path relativeHeaderPath = fs::relative(_filePath, _includeRoot, relativeEc);
                if (!relativeEc && !relativeHeaderPath.empty())
                {
                    pairedPath = _sourceRoot / relativeHeaderPath.parent_path() /
                        (relativeHeaderPath.stem().string() + ".cpp");
                }
            }
            else if (extension == ".cpp")
            {
                std::error_code relativeEc;
                const fs::path relativeSourcePath = fs::relative(_filePath, _sourceRoot, relativeEc);
                if (!relativeEc && !relativeSourcePath.empty())
                {
                    pairedPath = _includeRoot / relativeSourcePath.parent_path() /
                        (relativeSourcePath.stem().string() + ".hpp");
                }
            }

            return pairedPath;
        }

        std::filesystem::path GetScriptHeaderPathFromName(
            const std::filesystem::path &_includeRoot,
            const std::string &_scriptName)
        {
            namespace fs = std::filesystem;

            if (_scriptName.empty())
                return {};

            const std::string normalizedName = NormalizeScriptTarget(_scriptName);
            std::vector<std::string> nameParts = SplitScriptTarget(normalizedName);
            if (nameParts.empty())
                return {};

            fs::path relativePath;
            for (std::size_t i = 0; i + 1 < nameParts.size(); ++i)
                relativePath /= nameParts[i];

            relativePath /= nameParts.back() + ".hpp";
            return _includeRoot / relativePath;
        }

        bool DeleteScriptPair(
            const std::filesystem::path &_includeRoot,
            const std::filesystem::path &_sourceRoot,
            const std::filesystem::path &_filePath,
            std::string &_error)
        {
            namespace fs = std::filesystem;

            std::vector<fs::path> pathsToDelete = { _filePath };
            const fs::path pairedPath = GetPairedScriptPath(_includeRoot, _sourceRoot, _filePath);

            if (!pairedPath.empty() && pairedPath != _filePath && fs::exists(pairedPath))
                pathsToDelete.push_back(pairedPath);

            for (const fs::path &pathToDelete : pathsToDelete)
            {
                std::error_code removeEc;
                const bool removed = fs::remove(pathToDelete, removeEc);
                if (removeEc || !removed)
                {
                    _error = removeEc ? removeEc.message() : "File could not be removed.";
                    return false;
                }
            }

            return true;
        }

        Shader &GetDebugLineShader()
        {
            static Shader debugLineShader("assets/shaders/debug_line.vs", "assets/shaders/debug_line.fs");
            return debugLineShader;
        }

        Shader &GetModelPickingShader()
        {
            static Shader modelPickingShader("assets/shaders/editor_model_pick.vs", "assets/shaders/editor_model_pick.fs");
            return modelPickingShader;
        }

        Color EncodeEntityIdColor(const uint32_t _entityId)
        {
            return Color(
                static_cast<float>(_entityId & 0xFFu) / 255.0f,
                static_cast<float>((_entityId >> 8u) & 0xFFu) / 255.0f,
                static_cast<float>((_entityId >> 16u) & 0xFFu) / 255.0f,
                static_cast<float>((_entityId >> 24u) & 0xFFu) / 255.0f);
        }

        uint32_t DecodeEntityIdColor(const unsigned char _pixel[4])
        {
            return static_cast<uint32_t>(_pixel[0]) |
                (static_cast<uint32_t>(_pixel[1]) << 8u) |
                (static_cast<uint32_t>(_pixel[2]) << 16u) |
                (static_cast<uint32_t>(_pixel[3]) << 24u);
        }

        void ReloadEditorShaders()
        {
            AssetManager::ReloadLoadedShaders();
            if (GraphicsBackend::webGPUOnly) return;

            Shader &debugLineShader = GetDebugLineShader();
            debugLineShader.Compile("assets/shaders/debug_line.vs", "assets/shaders/debug_line.fs");
            debugLineShader.Link();

            Shader &modelPickingShader = GetModelPickingShader();
            modelPickingShader.Compile("assets/shaders/editor_model_pick.vs", "assets/shaders/editor_model_pick.fs");
            modelPickingShader.Link();
        }

        PostProcessResult ApplyScenePostProcess(
            Scene *_scene,
            unsigned int _sourceFramebuffer,
            unsigned int _sourceColorTexture,
            unsigned int _sourceDepthTexture,
            int _width,
            int _height,
            const Matrix4 &_projection,
            const Matrix4 &_view,
            int _firstPass,
            RenderTarget *_outputTarget,
            bool _editorOnly=false)
        {
            RenderMetrics::Scope timing(_editorOnly ? "Scene post processing" : "Game post processing",_editorOnly);
            const PostProcessAsset *postProcess = _scene ? ScenePostProcess(*_scene) : nullptr;
            const auto *renderer = _scene ? _scene->GetSystem<MeshRenderer3DSystem>() : nullptr;
            auto environment = renderer ? renderer->GetPostProcessEnvironment() : PostProcessEnvironment{};
            environment.firstPass = _firstPass;
            return ApplyPostProcessChain(
                postProcess,
                _sourceFramebuffer,
                _sourceColorTexture,
                _sourceDepthTexture,
                _width,
                _height,
                _projection,
                _outputTarget,
                _view,
                environment);
        }

        constexpr const char* kDefaultImguiIniContents = R"([Window][DockSpaceViewport_11111111]
Size=1920,1057
Collapsed=0

[Window][Debug##Default]
Pos=60,60
Size=400,400
Collapsed=0

[Window][Dear ImGui Demo]
Pos=650,20
Size=550,680
Collapsed=0

[Window][Hello, world!]
Pos=30,465
Size=339,180
Collapsed=0

[Window][Another Window]
Pos=70,430
Size=198,71
Collapsed=0

[Window][Dear ImGui Style Editor]
Pos=60,60
Size=353,794
Collapsed=0

[Window][Example: Log]
Pos=60,60
Size=500,400
Collapsed=0

[Window][Example: Simple layout]
Pos=60,60
Size=500,440
Collapsed=0

[Window][MainMenuBar]
ViewportPos=0,0
ViewportId=0xDFA0D2E0
Size=1920,24
Collapsed=0

[Window][Game]
Pos=0,44
Size=687,320
Collapsed=0
DockId=0x0000000A,0

[Window][Hierarchy]
Pos=1329,0
Size=275,617
Collapsed=0
DockId=0x00000004,0

[Window][Inspector]
Pos=897,44
Size=383,365
Collapsed=0
DockId=0x0000000C,0

[Window][Assets]
Pos=689,411
Size=591,309
Collapsed=0
DockId=0x00000008,0

[Window][###Systems]
Pos=689,411
Size=591,309
Collapsed=0
DockId=0x00000008,1

[Window][Environment]
Pos=897,44
Size=383,365
Collapsed=0
DockId=0x0000000C,1

[Window][ProjectSettings]
Pos=897,44
Size=383,365
Collapsed=0
DockId=0x0000000C,2

[Window][Canis Component Registry]
Pos=320,74
Size=1280,800
Collapsed=0

[Window][Canis Console]
Pos=0,610
Size=687,110
Collapsed=0
DockId=0x00000007,0

[Window][Text Texture Preview]
Pos=534,157
Size=851,743
Collapsed=0

[Window][texture]
Pos=34,209
Size=1819,619
Collapsed=0

[Window][MainDockspace]
Pos=0,44
Size=1280,676
Collapsed=0

[Window][Scene]
Pos=0,44
Size=687,564
Collapsed=0
DockId=0x0000000A,4

[Window][ShaderGraph]
Pos=0,44
Size=687,320
Collapsed=0
DockId=0x0000000A,1

[Window][Canis Editor]
Size=1327,52
Collapsed=0
DockId=0x00000009,0

[Window][###Hierarchy]
Pos=689,44
Size=206,365
Collapsed=0
DockId=0x0000000B,0

[Window][Animation]
Pos=0,44
Size=687,320
Collapsed=0
DockId=0x0000000A,3

[Window][Animator]
Pos=0,44
Size=687,320
Collapsed=0
DockId=0x0000000A,2

[Window][Scripts]
Pos=689,411
Size=591,309
Collapsed=0
DockId=0x00000008,2

[Table][0xA0A1C938,2]
RefScale=18
Column 0  Width=132
Column 1  Weight=1.0000

[Table][0x80D23677,2]
RefScale=18
Column 0  Width=178
Column 1  Weight=1.0000

[Table][0x80EEBDF8,4]
Column 0  Weight=1.0000
Column 1  Weight=1.0000
Column 2  Weight=1.0000
Column 3  Weight=1.0000

[Docking][Data]
DockSpace         ID=0x11111111 Pos=0,25 Size=1920,1032 CentralNode=1 Selected=0x79A00B04
DockSpace         ID=0x49B9F6FE Window=0x1C358F53 Pos=0,44 Size=1280,676 Split=X Selected=0xE601B12F
  DockNode        ID=0x00000001 Parent=0x49B9F6FE SizeRef=1327,1142 Split=Y Selected=0xE601B12F
    DockNode      ID=0x00000006 Parent=0x00000001 SizeRef=1327,564 Split=Y Selected=0xE601B12F
      DockNode    ID=0x00000009 Parent=0x00000006 SizeRef=1327,52 Selected=0xAD07D0E7
      DockNode    ID=0x0000000A Parent=0x00000006 SizeRef=1327,517 CentralNode=1 Selected=0xE601B12F
    DockNode      ID=0x00000007 Parent=0x00000001 SizeRef=1327,110 Selected=0x42C24103
  DockNode        ID=0x00000002 Parent=0x49B9F6FE SizeRef=591,1142 Split=Y Selected=0x73E3D51F
    DockNode      ID=0x00000003 Parent=0x00000002 SizeRef=319,617 Split=X Selected=0x73E3D51F
      DockNode    ID=0x00000004 Parent=0x00000003 SizeRef=275,617 Selected=0xBABDAE5E
      DockNode    ID=0x00000005 Parent=0x00000003 SizeRef=314,617 Split=X Selected=0x13B2DC32
        DockNode  ID=0x0000000B Parent=0x00000005 SizeRef=206,365 Selected=0x42E466D2
        DockNode  ID=0x0000000C Parent=0x00000005 SizeRef=383,365 Selected=0x36DC96AB
    DockNode      ID=0x00000008 Parent=0x00000002 SizeRef=319,523 Selected=0x42C24103
)";

        void EnsureDefaultImguiIniFile(const std::filesystem::path& _path)
        {
            namespace fs = std::filesystem;

            std::error_code ec;
            if (fs::exists(_path, ec))
                return;

            if (_path.has_parent_path())
                fs::create_directories(_path.parent_path(), ec);

            if (ec)
            {
                Debug::Warning("Failed to create ImGui user settings directory: %s", _path.parent_path().string().c_str());
                return;
            }

            std::ofstream file(_path);
            if (!file.is_open())
            {
                Debug::Warning("Failed to create default ImGui settings file: %s", _path.string().c_str());
                return;
            }

            file << kDefaultImguiIniContents;
        }

        SceneAssetHandle MakeSceneAssetHandleFromPath(const std::string& _path)
        {
            SceneAssetHandle handle = {};
            if (_path.empty())
                return handle;

            handle.path = _path;

            if (MetaFileAsset* meta = AssetManager::GetMetaFile(_path))
            {
                if (meta->type == MetaFileAsset::FileType::SCENE)
                    handle.uuid = meta->uuid;
            }

            return handle;
        }

        ShaderGraphAssetHandle MakeShaderGraphAssetHandleFromPath(const std::string& _path)
        {
            ShaderGraphAssetHandle handle = {};
            if (_path.empty())
                return handle;

            if (MetaFileAsset* meta = AssetManager::GetMetaFile(_path))
            {
                if (meta->type == MetaFileAsset::FileType::SHADERGRAPH)
                {
                    handle.path = meta->path;
                    handle.uuid = meta->uuid;
                }
            }

            return handle;
        }

        AnimationClipAssetHandle MakeAnimationClipAssetHandleFromPath(const std::string& _path)
        {
            AnimationClipAssetHandle handle = {};
            if (_path.empty())
                return handle;

            if (MetaFileAsset* meta = AssetManager::GetMetaFile(_path))
            {
                if (meta->type == MetaFileAsset::FileType::ANIMATIONCLIP)
                {
                    handle.path = meta->path;
                    handle.uuid = meta->uuid;
                }
            }

            return handle;
        }

        AnimatorControllerAssetHandle MakeAnimatorControllerAssetHandleFromPath(const std::string& _path)
        {
            AnimatorControllerAssetHandle handle = {};
            if (_path.empty())
                return handle;

            if (MetaFileAsset* meta = AssetManager::GetMetaFile(_path))
            {
                if (meta->type == MetaFileAsset::FileType::ANIMATORCONTROLLER)
                {
                    handle.path = meta->path;
                    handle.uuid = meta->uuid;
                }
            }

            return handle;
        }

        TerrainAssetHandle MakeTerrainAssetHandleFromPath(const std::string& _path)
        {
            TerrainAssetHandle handle = {};
            if (_path.empty())
                return handle;

            if (MetaFileAsset* meta = AssetManager::GetMetaFile(_path))
            {
                if (meta->type == MetaFileAsset::FileType::TERRAIN)
                {
                    handle.path = meta->path;
                    handle.uuid = meta->uuid;
                }
            }

            if (handle.path.empty())
                handle.path = _path;

            return handle;
        }

        bool SceneAssetHandleChanged(const SceneAssetHandle& _left, const SceneAssetHandle& _right)
        {
            return _left.uuid != _right.uuid || _left.path != _right.path;
        }

        bool ShaderGraphAssetHandleChanged(const ShaderGraphAssetHandle& _left, const ShaderGraphAssetHandle& _right)
        {
            return _left.uuid != _right.uuid || _left.path != _right.path;
        }

        bool AnimationClipAssetHandleChanged(const AnimationClipAssetHandle& _left, const AnimationClipAssetHandle& _right)
        {
            return _left.uuid != _right.uuid || _left.path != _right.path;
        }

        bool AnimatorControllerAssetHandleChanged(const AnimatorControllerAssetHandle& _left, const AnimatorControllerAssetHandle& _right)
        {
            return _left.uuid != _right.uuid || _left.path != _right.path;
        }

        bool DrawAnimatorModelMotionField(
            Editor& _editor,
            const char* _label,
            const char* _idSuffix,
            std::string& _modelPath,
            const char *emptyLabel = "Drop model")
        {
            namespace fs = std::filesystem;

            bool changed = false;
            std::string label = emptyLabel;
            if (!_modelPath.empty())
            {
                label = fs::path(_modelPath).stem().string();
                if (MetaFileAsset* meta = AssetManager::GetMetaFile(_modelPath))
                {
                    if (!meta->name.empty())
                        label = meta->name;
                }
            }

            EditorUI::PropertyLabel(_label);
            ImGui::PushID(_idSuffix);
            ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(_modelPath.empty() ? 0.f : EditorUI::TrailingButtonWidth("Clear")), 0.0f));
            _editor.NavigateAssetReference(_modelPath);
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip(
                    "%s\nDrop an imported model containing a compatible skeleton animation.",
                    _modelPath.empty() ? "No 3D motion assigned" : _modelPath.c_str());
            }

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const AssetDragData dropped =
                        *static_cast<const AssetDragData*>(payload->Data);
                    const std::string path = AssetManager::GetPath(dropped.uuid);
                    if (MetaFileAsset* meta = AssetManager::GetMetaFile(path);
                        meta != nullptr &&
                        meta->type == MetaFileAsset::FileType::MODEL)
                    {
                        _modelPath = meta->path.empty() ? path : meta->path;
                        changed = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (!_modelPath.empty())
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear"))
                {
                    _modelPath.clear();
                    changed = true;
                }
            }
            ImGui::PopID();
            return changed;
        }

        constexpr float kAnimationEditorFramesPerSecond = 60.0f;
        constexpr float kAnimationEditorKeyTimeEpsilon = 0.0001f;

        int AnimationFrameFromTime(float time) { return AnimationTimeline::Frame(time); }
        float AnimationTimeFromFrame(int frame) { return AnimationTimeline::Time(frame); }
        float NormalizeAnimationSampleTime(float time, float length, bool loop)
        {
            return AnimationTimeline::Normalize(time, length, loop);
        }

        AnimationValue MakeDefaultAnimationValue(AnimationValueType _type)
        {
            switch (_type)
            {
                case AnimationValueType::FLOAT: return AnimationValue::Float(0.0f);
                case AnimationValueType::INT: return AnimationValue::Int(0);
                case AnimationValueType::BOOL: return AnimationValue::Bool(false);
                case AnimationValueType::VEC2: return AnimationValue::Vec2(Vector2(0.0f));
                case AnimationValueType::VEC3: return AnimationValue::Vec3(Vector3(0.0f));
                case AnimationValueType::VEC4: return AnimationValue::Vec4(Vector4(0.0f));
                case AnimationValueType::NONE:
                default:
                    return {};
            }
        }

        AnimationValue MakeDefaultAnimatorParameterValue(AnimatorParameterType _type)
        {
            switch (_type)
            {
                case AnimatorParameterType::INT: return AnimationValue::Int(0);
                case AnimatorParameterType::BOOL:
                case AnimatorParameterType::TRIGGER: return AnimationValue::Bool(false);
                case AnimatorParameterType::FLOAT:
                default: return AnimationValue::Float(0.0f);
            }
        }

        float GetAnimationValueComponent(const AnimationValue& _value, int _componentIndex)
        {
            switch (_value.type)
            {
                case AnimationValueType::FLOAT:
                    return _value.AsFloat();
                case AnimationValueType::INT:
                    return static_cast<float>(_value.AsInt());
                case AnimationValueType::BOOL:
                    return _value.AsBool() ? 1.0f : 0.0f;
                case AnimationValueType::VEC2:
                case AnimationValueType::VEC3:
                case AnimationValueType::VEC4:
                {
                    const int index = std::clamp(_componentIndex, 0, 3);
                    return _value.vector[index];
                }
                case AnimationValueType::NONE:
                default:
                    return 0.0f;
            }
        }

        void SetAnimationValueComponent(AnimationValue& _value, int _componentIndex, float _componentValue)
        {
            switch (_value.type)
            {
                case AnimationValueType::FLOAT:
                    _value = AnimationValue::Float(_componentValue);
                    break;
                case AnimationValueType::INT:
                    _value = AnimationValue::Int(static_cast<int>(std::round(_componentValue)));
                    break;
                case AnimationValueType::BOOL:
                    _value = AnimationValue::Bool(_componentValue >= 0.5f);
                    break;
                case AnimationValueType::VEC2:
                case AnimationValueType::VEC3:
                case AnimationValueType::VEC4:
                {
                    const int index = std::clamp(_componentIndex, 0, 3);
                    _value.vector[index] = _componentValue;
                    break;
                }
                case AnimationValueType::NONE:
                default:
                    break;
            }
        }

        const char* GetAnimationValueComponentName(AnimationValueType _type, int _componentIndex)
        {
            static const char* scalarComponent = "value";
            static const char* xyzwComponents[] = {"x", "y", "z", "w"};

            if (_type == AnimationValueType::FLOAT || _type == AnimationValueType::INT || _type == AnimationValueType::BOOL)
                return scalarComponent;

            if (_componentIndex >= 0 && _componentIndex < 4)
                return xyzwComponents[_componentIndex];

            return scalarComponent;
        }

        ImU32 GetAnimationCurveColor(int _componentIndex)
        {
            static constexpr ImU32 colors[] = {
                IM_COL32(255, 96, 96, 255),
                IM_COL32(96, 220, 96, 255),
                IM_COL32(96, 160, 255, 255),
                IM_COL32(240, 210, 96, 255),
            };

            return colors[std::clamp(_componentIndex, 0, 3)];
        }

        void SortAnimationTrackKeys(AnimationTrack &_track)
        {
            std::sort(_track.keys.begin(), _track.keys.end(), [](const AnimationKeyframe &_left, const AnimationKeyframe &_right)
            {
                return _left.time < _right.time;
            });
        }

        void RefreshAnimationClipLength(AnimationClipAsset &_clip)
        {
            float maxTrackTime = 0.0f;
            for (const AnimationTrack &track : _clip.tracks)
            {
                if (!track.keys.empty())
                    maxTrackTime = std::max(maxTrackTime, track.keys.back().time);
            }

            float maxEventTime = 0.0f;
            for (const AnimationEvent &event : _clip.events)
                maxEventTime = std::max(maxEventTime, event.time);

            _clip.length = std::max({_clip.length, maxTrackTime, maxEventTime, 0.0f});
        }

        AnimationTrack* FindAnimationTrack(
            AnimationClipAsset &_clip,
            const std::string &_path,
            const std::string &_component,
            const std::string &_property)
        {
            for (AnimationTrack &track : _clip.tracks)
            {
                if (track.path == _path &&
                    track.component == _component &&
                    track.property == _property)
                {
                    return &track;
                }
            }

            return nullptr;
        }

        AnimationTrack* FindOrCreateAnimationTrack(
            AnimationClipAsset &_clip,
            const std::string &_path,
            const std::string &_component,
            const std::string &_property,
            AnimationValueType _type,
            AnimationInterpolation _interpolation)
        {
            if (AnimationTrack *track = FindAnimationTrack(_clip, _path, _component, _property))
            {
                track->type = _type;
                track->interpolation = _interpolation;
                return track;
            }

            AnimationTrack track = {};
            track.path = _path;
            track.component = _component;
            track.property = _property;
            track.type = _type;
            track.interpolation = _interpolation;
            _clip.tracks.push_back(track);
            return &_clip.tracks.back();
        }

        std::string BuildAnimationTrackLabel(const AnimationTrack &_track)
        {
            std::string label = _track.component + "." + _track.property;
            if (!_track.path.empty())
                label += "  [" + _track.path + "]";
            return label;
        }

        struct AnimationPropertyCandidate
        {
            Entity* entity = nullptr;
            std::string path = "";
            std::string component = "";
            std::string property = "";
            AnimationValueType type = AnimationValueType::NONE;
            AnimationInterpolation interpolation = AnimationInterpolation::LINEAR;
            std::string label = "";
        };

        void CollectAnimationPropertyCandidatesRecursive(
            App &_app,
            Entity &_root,
            Entity &_current,
            std::vector<AnimationPropertyCandidate> &_outCandidates)
        {
            std::string relativePath = {};
            if (&_root != &_current && !BuildAnimationRelativePath(_root, _current, relativePath))
                return;

            const std::string entityLabel = relativePath.empty() ? _current.GetName() : relativePath;
            for (ScriptConf &conf : _app.GetScriptRegistry())
            {
                if (conf.Has == nullptr || conf.Get == nullptr || conf.registry.animationGetters.empty())
                    continue;

                if (!conf.Has(_current))
                    continue;

                for (const std::string &propertyName : conf.registry.propertyOrder)
                {
                    auto typeIt = conf.registry.animationTypes.find(propertyName);
                    auto interpolationIt = conf.registry.animationInterpolations.find(propertyName);
                    if (typeIt == conf.registry.animationTypes.end() ||
                        interpolationIt == conf.registry.animationInterpolations.end())
                    {
                        continue;
                    }

                    AnimationPropertyCandidate candidate = {};
                    candidate.entity = &_current;
                    candidate.path = relativePath;
                    candidate.component = conf.name;
                    candidate.property = propertyName;
                    candidate.type = typeIt->second;
                    candidate.interpolation = interpolationIt->second;
                    candidate.label = entityLabel + " / " + conf.name + "." + propertyName;
                    _outCandidates.push_back(candidate);
                }
            }

            for (Entity *child : GetAnimationChildren(_current))
            {
                if (child != nullptr)
                    CollectAnimationPropertyCandidatesRecursive(_app, _root, *child, _outCandidates);
            }
        }

        namespace GraphEditor = CanisGraphEditor;

        constexpr GraphEditor::NodeIndex kInvalidAnimatorGraphNodeIndex = static_cast<GraphEditor::NodeIndex>(-1);
        constexpr float kAnimatorGraphNodeWidth = 220.0f;
        constexpr float kAnimatorGraphNodeHeight = 80.0f;

        enum AnimatorGraphTemplateIndex : GraphEditor::TemplateIndex
        {
            AnimatorGraphTemplate_State = 0,
            AnimatorGraphTemplate_EntryState,
            AnimatorGraphTemplate_ActiveState,
            AnimatorGraphTemplate_ActiveEntryState,
            AnimatorGraphTemplate_Count
        };

        struct AnimatorGraphLinkInfo
        {
            GraphEditor::Link graphLink = {};
            int fromStateIndex = -1;
            int transitionIndex = -1;
        };

        struct AnimatorGraphViewState
        {
            int connect=-1, target=-1, shown=-100;
            bool dragging=false, finish=false, overview=false, parameters=false, details=false, map=false, hadSidebar=false;
            ImVec2 lastSize{};
            std::string filter, machine, previewState;
            float previewTime = 0, previewBlend = 0, previewAngle = .4f;
            bool previewPlaying = false, skeleton = false;
            float previewY = 0, pitch = -.12f, zoom = 1;
            int previewFrame = -1;
            ModelAsset::Pose3D previewPose;
            std::string previewTarget, rigFilter, sourceFilter;
            AnimatorContacts previewContacts;
            int boundModel = -1;
            int previewTrack = 0;
            GraphEditor::Options options = {};
            GraphEditor::ViewState viewState = {};
            ImVec2 contextMousePos = ImVec2(0.0f, 0.0f);
            bool fitted = false;
            int contextStateIndex = -1;
        };

        std::unordered_map<std::string, AnimatorGraphViewState> g_animatorGraphViewStates = {};

        bool IsAnimatorControllerAssetPath(const std::string &_path, MetaFileAsset **_outMeta = nullptr)
        {
            MetaFileAsset *meta = AssetManager::GetMetaFile(_path);
            if (meta == nullptr || meta->type != MetaFileAsset::FileType::ANIMATORCONTROLLER)
                return false;

            if (_outMeta != nullptr)
                *_outMeta = meta;
            return true;
        }

        int FindAnimatorStateIndex(const AnimatorControllerAsset &_controller, const std::string &_stateName)
        {
            for (std::size_t i = 0; i < _controller.states.size(); ++i)
            {
                if (_controller.states[i].name == _stateName)
                    return static_cast<int>(i);
            }

            return -1;
        }

        std::string MakeUniqueAnimatorStateName(const AnimatorControllerAsset &_controller, const std::string &_baseName)
        {
            std::string baseName = _baseName.empty() ? "State" : _baseName;
            std::string candidate = baseName;
            int suffix = 1;
            while (FindAnimatorStateIndex(_controller, candidate) >= 0)
            {
                candidate = baseName + " " + std::to_string(suffix);
                ++suffix;
            }

            return candidate;
        }

        Vector2 GetDefaultAnimatorStatePosition(std::size_t _index)
        {
            const float column = static_cast<float>(_index % 3);
            const float row = static_cast<float>(_index / 3);
            return Vector2(70.0f + (column * 320.0f), 90.0f + (row * 190.0f));
        }

        Vector2 GetNextAnimatorStatePosition(const AnimatorControllerAsset &_controller, const std::string &machine = {})
        {
            if (_controller.states.empty())
                return GetDefaultAnimatorStatePosition(0);

            float maxX = -FLT_MAX;
            float minY = FLT_MAX;
            for (const AnimatorState &state : _controller.states)
            {
                if (state.parentMachine != machine) continue;
                maxX = std::max(maxX, state.editorPosition.x);
                minY = std::min(minY, state.editorPosition.y);
            }

            return minY == FLT_MAX ? GetDefaultAnimatorStatePosition(0) : Vector2(maxX + 320.0f, minY);
        }

        bool EnsureAnimatorStateLayout(AnimatorControllerAsset &_controller)
        {
            if (_controller.states.empty())
                return false;

            bool hasMeaningfulPosition = false;
            for (const AnimatorState &state : _controller.states)
            {
                if (std::fabs(state.editorPosition.x) > 0.001f || std::fabs(state.editorPosition.y) > 0.001f)
                {
                    hasMeaningfulPosition = true;
                    break;
                }
            }

            if (hasMeaningfulPosition)
                return false;

            for (std::size_t i = 0; i < _controller.states.size(); ++i)
                _controller.states[i].editorPosition = GetDefaultAnimatorStatePosition(i);

            return true;
        }

        void RenameAnimatorParameterReferences(
            AnimatorControllerAsset &_controller,
            const std::string &_oldName,
            const std::string &_newName)
        {
            if (_oldName.empty() || _oldName == _newName)
                return;

            for (AnimatorState &state : _controller.states)
            {
                if (state.blendParameter == _oldName) state.blendParameter = _newName;
                if (state.blendParameterY == _oldName) state.blendParameterY = _newName;
                if (state.speedParameter == _oldName) state.speedParameter = _newName;
                for (AnimatorTransition &transition : state.transitions)
                {
                    for (AnimatorTransitionCondition &condition : transition.conditions)
                    {
                        if (condition.parameter == _oldName)
                            condition.parameter = _newName;
                    }
                }
            }
        }

        void ResetAnimatorParameterReferenceValues(
            AnimatorControllerAsset &_controller,
            const std::string &_parameterName,
            AnimatorParameterType _parameterType)
        {
            for (AnimatorState &state : _controller.states)
            {
                for (AnimatorTransition &transition : state.transitions)
                {
                    for (AnimatorTransitionCondition &condition : transition.conditions)
                    {
                        if (condition.parameter == _parameterName)
                            condition.value = MakeDefaultAnimatorParameterValue(_parameterType);
                    }
                }
            }
        }

        void RemoveAnimatorParameterReferences(
            AnimatorControllerAsset &_controller,
            const std::string &_parameterName)
        {
            for (AnimatorState &state : _controller.states)
            {
                if (state.blendParameter == _parameterName) state.blendParameter.clear();
                if (state.blendParameterY == _parameterName) state.blendParameterY.clear();
                if (state.speedParameter == _parameterName) state.speedParameter.clear();
                for (AnimatorTransition &transition : state.transitions)
                {
                    transition.conditions.erase(
                        std::remove_if(
                            transition.conditions.begin(),
                            transition.conditions.end(),
                            [&](const AnimatorTransitionCondition &_condition)
                            {
                                return _condition.parameter == _parameterName;
                            }),
                        transition.conditions.end());
                }
            }
        }

        void RenameAnimatorStateReferences(
            AnimatorControllerAsset &_controller,
            const std::string &_oldName,
            const std::string &_newName)
        {
            if (_oldName.empty() || _oldName == _newName)
                return;

            if (_controller.entryState == _oldName)
                _controller.entryState = _newName;

            for (AnimatorState &state : _controller.states)
            {
                if (state.parentMachine == _oldName) state.parentMachine = _newName;
                if (state.childEntry == _oldName) state.childEntry = _newName;
                for (AnimatorTransition &transition : state.transitions)
                {
                    if (transition.toState == _oldName)
                        transition.toState = _newName;
                }
            }
        }

        bool RemoveAnimatorStateAtIndex(
            AnimatorControllerAsset &_controller,
            int _stateIndex,
            int &_selectedStateIndex,
            int &_selectedTransitionIndex)
        {
            if (_stateIndex < 0 ||
                _stateIndex >= static_cast<int>(_controller.states.size()))
            {
                return false;
            }

            if (!RemoveAnimatorState(
                    _controller,
                    static_cast<std::size_t>(_stateIndex)))
                return false;

            if (_controller.states.empty())
            {
                _selectedStateIndex = -1;
            }
            else if (_selectedStateIndex == _stateIndex)
            {
                _selectedStateIndex = std::min(
                    _stateIndex,
                    static_cast<int>(_controller.states.size()) - 1);
            }
            else if (_selectedStateIndex > _stateIndex)
            {
                --_selectedStateIndex;
            }

            _selectedTransitionIndex = -1;
            return true;
        }

        AnimatorParameterType FindAnimatorParameterType(
            const AnimatorControllerAsset &_controller,
            const std::string &_parameterName)
        {
            for (const AnimatorParameterDefinition &parameter : _controller.parameters)
            {
                if (parameter.name == _parameterName)
                    return parameter.type;
            }

            return AnimatorParameterType::FLOAT;
        }

        GraphEditor::Template GetAnimatorGraphTemplate(GraphEditor::TemplateIndex _index)
        {
            GraphEditor::Template graphTemplate{};
            switch (static_cast<AnimatorGraphTemplateIndex>(_index))
            {
                case AnimatorGraphTemplate_EntryState:
                    graphTemplate.mHeaderColor = IM_COL32(114, 190, 145, 255);
                    graphTemplate.mBackgroundColor = IM_COL32(46, 67, 58, 235);
                    graphTemplate.mBackgroundColorOver = IM_COL32(56, 79, 68, 245);
                    return graphTemplate;
                case AnimatorGraphTemplate_ActiveState:
                    graphTemplate.mHeaderColor = IM_COL32(255, 198, 92, 255);
                    graphTemplate.mBackgroundColor = IM_COL32(76, 62, 38, 235);
                    graphTemplate.mBackgroundColorOver = IM_COL32(90, 72, 43, 245);
                    return graphTemplate;
                case AnimatorGraphTemplate_ActiveEntryState:
                    graphTemplate.mHeaderColor = IM_COL32(120, 214, 176, 255);
                    graphTemplate.mBackgroundColor = IM_COL32(54, 76, 66, 235);
                    graphTemplate.mBackgroundColorOver = IM_COL32(64, 90, 77, 245);
                    return graphTemplate;
                case AnimatorGraphTemplate_State:
                default:
                    graphTemplate.mHeaderColor = IM_COL32(126, 167, 222, 255);
                    graphTemplate.mBackgroundColor = IM_COL32(48, 56, 70, 235);
                    graphTemplate.mBackgroundColorOver = IM_COL32(58, 67, 84, 245);
                    return graphTemplate;
            }
        }

        Vector2 ScreenToAnimatorGraphPosition(
            const ImVec2 &_screenPos,
            const ImVec2 &_canvasScreenPos,
            const GraphEditor::ViewState &_viewState)
        {
            const float localX = (_screenPos.x - _canvasScreenPos.x) / _viewState.mFactor;
            const float localY = (_screenPos.y - _canvasScreenPos.y) / _viewState.mFactor;
            return Vector2(localX - _viewState.mPosition.x, localY - _viewState.mPosition.y);
        }


        std::string AnimatorConditionLabel(const AnimatorTransitionCondition &c)
        {
            std::ostringstream label;
            label << (c.parameter.empty() ? "Parameter" : c.parameter);
            switch (c.mode)
            {
                case AnimatorConditionMode::IF_TRUE: return label.str()+" is true";
                case AnimatorConditionMode::IF_FALSE: return label.str()+" is false";
                case AnimatorConditionMode::TRIGGERED: return label.str()+" triggered";
                case AnimatorConditionMode::GREATER: label << " > "; break;
                case AnimatorConditionMode::LESS: label << " < "; break;
                case AnimatorConditionMode::EQUAL: label << " == "; break;
                case AnimatorConditionMode::NOT_EQUAL: label << " != "; break;
            }
            if (c.value.type == AnimationValueType::INT) label << c.value.intValue;
            else if (c.value.type == AnimationValueType::BOOL) label << (c.value.boolValue ? "true" : "false");
            else label << c.value.vector.x;
            return label.str();
        }

        class AnimatorGraphDelegate final : public GraphEditor::Delegate
        {
        public:
            AnimatorGraphDelegate(
                AnimatorControllerAsset &_controller,
                int &_selectedStateIndex,
                int &_selectedTransitionIndex,
                bool &_controllerChanged,
                const Animator *runtime, AnimatorGraphViewState &view)
                : m_controller(_controller)
                , m_selectedStateIndex(_selectedStateIndex)
                , m_selectedTransitionIndex(_selectedTransitionIndex)
                , m_controllerChanged(_controllerChanged)
                , m_activeStateName(runtime ? runtime->currentState : std::string{}), m_runtime(runtime), m_scope(view.machine)
                , m_view(view)
            {
                for (size_t i=0; i<m_controller.states.size(); ++i)
                    if (m_controller.states[i].parentMachine == view.machine) m_visible.push_back(i);
                m_links = BuildLinks();
            }

            bool AllowedLink(GraphEditor::NodeIndex _from, GraphEditor::NodeIndex _to) override
            {
                return _from != _to;
            }

            void SelectNode(GraphEditor::NodeIndex _nodeIndex, bool _selected) override
            {
                _nodeIndex = m_visible.at(_nodeIndex);
                if (_selected)
                {
                    m_view.overview=false;
                    m_selectedStateIndex = static_cast<int>(_nodeIndex);
                    m_selectedTransitionIndex = -1;
                }
                else if (m_selectedStateIndex == static_cast<int>(_nodeIndex))
                {
                    m_selectedStateIndex = -1;
                    m_selectedTransitionIndex = -1;
                }
            }

            void MoveSelectedNodes(const ImVec2 _delta) override
            {
                if (m_view.connect>=0 || m_view.machine != m_scope) return;
                if (m_selectedStateIndex < 0 || m_selectedStateIndex >= static_cast<int>(m_controller.states.size()))
                    return;

                AnimatorState &state = m_controller.states[static_cast<std::size_t>(m_selectedStateIndex)];
                state.editorPosition.x += _delta.x;
                state.editorPosition.y += _delta.y;
                m_controllerChanged = true;
            }

            void AddLink(
                GraphEditor::NodeIndex _sourceNodeIndex,
                GraphEditor::SlotIndex,
                GraphEditor::NodeIndex _targetNodeIndex,
                GraphEditor::SlotIndex) override
            {
                if (_sourceNodeIndex >= m_controller.states.size() ||
                    _targetNodeIndex >= m_controller.states.size() ||
                    _sourceNodeIndex == _targetNodeIndex)
                {
                    return;
                }

                AnimatorState &sourceState = m_controller.states[_sourceNodeIndex];
                const std::string targetStateName = m_controller.states[_targetNodeIndex].name;
                m_view.overview=false;
                m_selectedStateIndex=int(_sourceNodeIndex);
                for (size_t i=0;i<sourceState.transitions.size();++i)
                {
                    if (sourceState.transitions[i].toState == targetStateName)
                    {
                        m_selectedTransitionIndex=int(i);
                        return;
                    }
                }

                AnimatorTransition transition = {};
                transition.toState = targetStateName;
                sourceState.transitions.push_back(transition);
                m_selectedStateIndex = static_cast<int>(_sourceNodeIndex);
                m_selectedTransitionIndex = static_cast<int>(sourceState.transitions.size()) - 1;
                m_controllerChanged = true;
            }

            void DelLink(GraphEditor::LinkIndex _linkIndex) override
            {
                const auto &links = Links();
                if (_linkIndex >= links.size())
                    return;

                const AnimatorGraphLinkInfo &linkInfo = links[_linkIndex];
                if (linkInfo.fromStateIndex < 0 || linkInfo.transitionIndex < 0)
                    return;

                if (linkInfo.fromStateIndex >= static_cast<int>(m_controller.states.size()))
                    return;

                AnimatorState &state = m_controller.states[static_cast<std::size_t>(linkInfo.fromStateIndex)];
                if (linkInfo.transitionIndex >= static_cast<int>(state.transitions.size()))
                    return;

                state.transitions.erase(state.transitions.begin() + linkInfo.transitionIndex);
                if (m_selectedStateIndex == linkInfo.fromStateIndex)
                {
                    if (m_selectedTransitionIndex == linkInfo.transitionIndex)
                        m_selectedTransitionIndex = -1;
                    else if (m_selectedTransitionIndex > linkInfo.transitionIndex)
                        --m_selectedTransitionIndex;
                }
                m_controllerChanged = true;
            }

            void SelectLink(GraphEditor::LinkIndex _linkIndex) override
            {
                const auto &links = Links();
                if (_linkIndex >= links.size())
                    return;

                const AnimatorGraphLinkInfo &linkInfo = links[_linkIndex];
                m_view.overview=false;
                m_selectedStateIndex = linkInfo.fromStateIndex;
                m_selectedTransitionIndex = linkInfo.transitionIndex;
            }

            bool IsLinkSelected(GraphEditor::LinkIndex _linkIndex) const override
            {
                const auto &links = Links();
                if (_linkIndex >= links.size())
                    return false;

                const AnimatorGraphLinkInfo &linkInfo = links[_linkIndex];
                return
                    m_selectedStateIndex == linkInfo.fromStateIndex &&
                    m_selectedTransitionIndex == linkInfo.transitionIndex;
            }

#include "AnimatorCanvas.inl"
            const char *GetNodeTitleTooltip(GraphEditor::NodeIndex _nodeIndex) override
            {
                if (_nodeIndex >= m_controller.states.size())
                    return nullptr;

                const AnimatorState &state = m_controller.states[_nodeIndex];
                const std::string clipPath = AssetManager::ResolvePath(state.clip);
                m_tooltipCache = state.name;
                if (!state.modelPath.empty())
                    m_tooltipCache += "\n3D Motion: " + state.modelPath;
                else if (!clipPath.empty())
                    m_tooltipCache += "\nClip: " + clipPath;
                if (!state.transitions.empty())
                    m_tooltipCache += "\nTransitions: " + std::to_string(state.transitions.size());
                return m_tooltipCache.c_str();
            }

            void RightClick(
                GraphEditor::NodeIndex _nodeIndex,
                GraphEditor::SlotIndex,
                GraphEditor::SlotIndex) override
            {
                if (_nodeIndex < m_visible.size()) _nodeIndex = m_visible[_nodeIndex];
                m_contextNodeIndex = _nodeIndex;
                if (_nodeIndex < m_controller.states.size())
                {
                    m_view.overview=false;
                    m_selectedTransitionIndex=-1;
                    m_selectedStateIndex = static_cast<int>(_nodeIndex);
                }
                m_contextMenuRequested = true;
                m_contextMenuScreenPos = ImGui::GetMousePos();
            }

            const size_t GetTemplateCount() override
            {
                return AnimatorGraphTemplate_Count;
            }

            const GraphEditor::Template GetTemplate(GraphEditor::TemplateIndex _index) override
            {
                return GetAnimatorGraphTemplate(_index);
            }

            const size_t GetNodeCount() override
            {
                return m_visible.size();
            }

            const GraphEditor::Node GetNode(GraphEditor::NodeIndex _index) override
            {
                _index = m_visible.at(_index);
                if (_index >= m_controller.states.size())
                    return GraphEditor::Node{"Invalid", AnimatorGraphTemplate_State, ImRect(ImVec2(0.0f, 0.0f), ImVec2(kAnimatorGraphNodeWidth, kAnimatorGraphNodeHeight)), false};

                const AnimatorState &state = m_controller.states[_index];
                const bool isEntryState = m_controller.entryState == state.name;
                const bool isActiveState = !m_activeStateName.empty() && m_activeStateName == state.name;

                GraphEditor::TemplateIndex templateIndex = AnimatorGraphTemplate_State;
                if (isEntryState && isActiveState)
                    templateIndex = AnimatorGraphTemplate_ActiveEntryState;
                else if (isEntryState)
                    templateIndex = AnimatorGraphTemplate_EntryState;
                else if (isActiveState)
                    templateIndex = AnimatorGraphTemplate_ActiveState;

                return GraphEditor::Node{
                    state.name.c_str(),
                    templateIndex,
                    ImRect(
                        ImVec2(state.editorPosition.x, state.editorPosition.y),
                        ImVec2(state.editorPosition.x + kAnimatorGraphNodeWidth, state.editorPosition.y + kAnimatorGraphNodeHeight)),
                    m_selectedStateIndex == static_cast<int>(_index)};
            }

            const size_t GetLinkCount() override
            {
                return Links().size();
            }

            const GraphEditor::Link GetLink(GraphEditor::LinkIndex _index) override
            {
                return Links()[_index].graphLink;
            }

            bool ConsumeContextMenuRequest(ImVec2 &_screenPos)
            {
                if (!m_contextMenuRequested)
                    return false;

                _screenPos = m_contextMenuScreenPos;
                m_contextMenuRequested = false;
                return true;
            }

            GraphEditor::NodeIndex GetContextNodeIndex() const
            {
                return m_contextNodeIndex;
            }

        private:
            std::vector<AnimatorGraphLinkInfo> BuildLinks() const
            {
                std::vector<AnimatorGraphLinkInfo> links = {};
                std::unordered_map<std::string,int> indices;
                for (auto i : m_visible)
                    indices.emplace(m_controller.states[i].name,int(i));
                for (size_t stateIndex : m_visible)
                {
                    const AnimatorState &state = m_controller.states[stateIndex];
                    for (std::size_t transitionIndex = 0; transitionIndex < state.transitions.size(); ++transitionIndex)
                    {
                        const AnimatorTransition &transition = state.transitions[transitionIndex];
                        auto found=indices.find(transition.toState);
                        if (found==indices.end()) continue;
                        const int targetStateIndex=found->second;
                        if (targetStateIndex < 0)
                            continue;

                        AnimatorGraphLinkInfo linkInfo = {};
                        linkInfo.graphLink = GraphEditor::Link{
                            stateIndex,
                            0u,
                            static_cast<GraphEditor::NodeIndex>(targetStateIndex),
                            0u};
                        linkInfo.fromStateIndex = static_cast<int>(stateIndex);
                        linkInfo.transitionIndex = static_cast<int>(transitionIndex);
                        links.push_back(linkInfo);
                    }
                }

                return links;
            }

            AnimatorControllerAsset &m_controller;
            int &m_selectedStateIndex;
            int &m_selectedTransitionIndex;
            bool &m_controllerChanged;
            std::string m_activeStateName;
            const Animator *m_runtime;
            std::string m_scope;
            std::vector<size_t> m_visible;
            AnimatorGraphViewState &m_view;
            std::vector<AnimatorGraphLinkInfo> m_links;
            const std::vector<AnimatorGraphLinkInfo> &Links() const { return m_links; }
            GraphEditor::NodeIndex m_contextNodeIndex = kInvalidAnimatorGraphNodeIndex;
            bool m_contextMenuRequested = false;
            ImVec2 m_contextMenuScreenPos = ImVec2(0.0f, 0.0f);
            mutable std::string m_tooltipCache = {};
        };

        // Match the component Inspector: label column first, full-width value
        // column second. Hidden widget labels retain distinct property IDs.
        std::string AnimationPropertyLabel(const char* label)
        {
            EditorUI::PropertyLabel(label);
            return std::string("##") + label;
        }

        bool DrawAnimationValueEditor(const char *_label, AnimationValue &_value)
        {
            const std::string widgetLabel = _value.type == AnimationValueType::NONE
                ? _label : AnimationPropertyLabel(_label);
            _label = widgetLabel.c_str();
            switch (_value.type)
            {
                case AnimationValueType::FLOAT:
                {
                    float floatValue = _value.AsFloat();
                    if (ImGui::InputFloat(_label, &floatValue, 0.0f, 0.0f, "%.3f"))
                    {
                        _value = AnimationValue::Float(floatValue);
                        return true;
                    }
                    return false;
                }
                case AnimationValueType::INT:
                {
                    int intValue = _value.AsInt();
                    if (ImGui::InputInt(_label, &intValue))
                    {
                        _value = AnimationValue::Int(intValue);
                        return true;
                    }
                    return false;
                }
                case AnimationValueType::BOOL:
                {
                    bool boolValue = _value.AsBool();
                    if (ImGui::Checkbox(_label, &boolValue))
                    {
                        _value = AnimationValue::Bool(boolValue);
                        return true;
                    }
                    return false;
                }
                case AnimationValueType::VEC2:
                {
                    Vector2 vecValue = _value.AsVec2();
                    if (ImGui::InputFloat2(_label, &vecValue.x, "%.3f"))
                    {
                        _value = AnimationValue::Vec2(vecValue);
                        return true;
                    }
                    return false;
                }
                case AnimationValueType::VEC3:
                {
                    Vector3 vecValue = _value.AsVec3();
                    if (ImGui::InputFloat3(_label, &vecValue.x, "%.3f"))
                    {
                        _value = AnimationValue::Vec3(vecValue);
                        return true;
                    }
                    return false;
                }
                case AnimationValueType::VEC4:
                {
                    Vector4 vecValue = _value.AsVec4();
                    if (ImGui::InputFloat4(_label, &vecValue.x, "%.3f"))
                    {
                        _value = AnimationValue::Vec4(vecValue);
                        return true;
                    }
                    return false;
                }
                case AnimationValueType::NONE:
                default:
                    ImGui::TextDisabled("%s", _label);
                    return false;
            }
        }

        enum class HierarchyCreateType
        {
            Empty,
            Empty3D,
            Empty2D,
            Canvas,
            Text,
            Button,
            Image,
            Cube,
            Sphere,
            Capsule,
            BlockoutBox,
            BlockoutPlane,
            BlockoutRamp,
            BlockoutCylinder,
            BlockoutStairs,
            DirectionalLight,
            PointLight,
            SpotLight,
        };

        struct RectLayoutRenderBounds
        {
            Vector2 min = Vector2(0.0f);
            Vector2 size = Vector2(0.0f);
            Vector2 rotationPivot = Vector2(0.0f);
        };

        RectLayoutRenderBounds GetRenderBounds(const Entity& _entity, const RectLayout& _transform)
        {
            RectLayoutRenderBounds bounds = {};
            bounds.min = _transform.GetRectMin() + _transform.originOffset;
            bounds.size = _transform.GetResolvedSize();
            bounds.rotationPivot = _transform.GetPosition();

            if (_entity.HasComponent<Text>())
                bounds.rotationPivot += _transform.rotationOriginOffset;

            return bounds;
        }

        bool SceneHasEntityWithName(Scene &_scene, const std::string &_name)
        {
            for (Entity *entity : _scene.GetEntities())
            {
                if (entity != nullptr && entity->GetName() == _name)
                    return true;
            }

            return false;
        }

        std::string MakeUniqueEntityName(Scene &_scene, const std::string &_baseName)
        {
            if (!SceneHasEntityWithName(_scene, _baseName))
                return _baseName;

            for (int suffix = 2;; ++suffix)
            {
                const std::string candidate = _baseName + " " + std::to_string(suffix);
                if (!SceneHasEntityWithName(_scene, candidate))
                    return candidate;
            }
        }

        void ParentNewHierarchyEntity(Entity *_entity, Entity *_parent)
        {
            if (_entity == nullptr || _parent == nullptr)
                return;

            if (_entity->HasComponent<RectLayout>() && _parent->HasComponent<RectLayout>())
            {
                RectLayout &rect = _entity->GetComponent<RectLayout>();
                rect.Spatial().SetParent(_parent, false);
                rect.SetLocalPosition(Vector2(0.0f));
                return;
            }

            if (_entity->HasComponent<Transform>() && _parent->HasComponent<Transform>())
            {
                Transform &transform = _entity->GetComponent<Transform>();
                transform.SetParent(_parent);
                transform.position = Vector3(0.0f);
                transform.rotation = Quaternion(Vector3(0.0f));
            }
        }

        Entity *CreateHierarchyEntity(Editor &_editor, App &_app, Scene &_scene, HierarchyCreateType _type, Entity *_parent)
        {
            auto addRequired = [&](Entity &_entity, const char *_scriptName) -> void
            {
                (void)_app.AddRequiredScript(_entity, _scriptName);
            };

            std::string baseName = "Entity";
            switch (_type)
            {
            case HierarchyCreateType::Canvas:
                baseName = "Canvas";
                break;
            case HierarchyCreateType::Empty3D:
                baseName = "3D Empty";
                break;
            case HierarchyCreateType::Empty2D:
                baseName = "2D Empty";
                break;
            case HierarchyCreateType::Text:
                baseName = "Text";
                break;
            case HierarchyCreateType::Button:
                baseName = "Button";
                break;
            case HierarchyCreateType::Image:
                baseName = "Image";
                break;
            case HierarchyCreateType::Cube:
                baseName = "Cube";
                break;
            case HierarchyCreateType::Sphere:
                baseName = "Sphere";
                break;
            case HierarchyCreateType::Capsule:
                baseName = "Capsule";
                break;
            case HierarchyCreateType::BlockoutBox:
                baseName = "Blockout Box";
                break;
            case HierarchyCreateType::BlockoutPlane:
                baseName = "Blockout Plane";
                break;
            case HierarchyCreateType::BlockoutRamp:
                baseName = "Blockout Ramp";
                break;
            case HierarchyCreateType::BlockoutCylinder:
                baseName = "Blockout Cylinder";
                break;
            case HierarchyCreateType::BlockoutStairs:
                baseName = "Blockout Stairs";
                break;
            case HierarchyCreateType::DirectionalLight:
                baseName = "Directional Light";
                break;
            case HierarchyCreateType::PointLight:
                baseName = "Point Light";
                break;
            case HierarchyCreateType::SpotLight:
                baseName = "Spot Light";
                break;
            case HierarchyCreateType::Empty:
            default:
                break;
            }

            Entity *entity = _scene.CreateEntity(MakeUniqueEntityName(_scene, baseName));
            if (entity == nullptr)
                return nullptr;

            switch (_type)
            {
            case HierarchyCreateType::Empty:
            {
                if (_parent != nullptr)
                {
                    if (_parent->HasComponent<RectLayout>())
                        addRequired(*entity, RectLayout::ScriptName);
                    else if (_parent->HasComponent<Transform>())
                        addRequired(*entity, Transform::ScriptName);
                }
                break;
            }
            case HierarchyCreateType::Empty3D:
            {
                addRequired(*entity, Transform::ScriptName);
                break;
            }
            case HierarchyCreateType::Empty2D:
            {
                addRequired(*entity, RectLayout::ScriptName);
                break;
            }
            case HierarchyCreateType::Canvas:
            {
                addRequired(*entity, Canvas::ScriptName);
                RectLayout &rect = entity->GetComponent<RectLayout>();
                rect.SetLocalPosition(Vector2(0.0f));
                rect.size = Vector2(0.0f);
                rect.anchorMin = Vector2(0.0f);
                rect.anchorMax = Vector2(1.0f);
                rect.pivot = Vector2(0.5f);
                break;
            }
            case HierarchyCreateType::Text:
            {
                addRequired(*entity, Text::ScriptName);
                RectLayout &rect = entity->GetComponent<RectLayout>();
                rect.SetLocalPosition(Vector2(0.0f));
                rect.size = Vector2(0.0f);
                Text &text = entity->GetComponent<Text>();
                text.SetText("Text");
                text.alignment = TextAlignment::CENTER;
                break;
            }
            case HierarchyCreateType::Button:
            {
                addRequired(*entity, UIButton::ScriptName);
                addRequired(*entity, Sprite2D::ScriptName);

                RectLayout &rect = entity->GetComponent<RectLayout>();
                rect.SetLocalPosition(Vector2(0.0f));
                rect.size = Vector2(160.0f, 48.0f);

                const Color baseColor = Color(0.14f, 0.18f, 0.24f, 0.98f);
                const Color hoverColor = Color(0.19f, 0.25f, 0.34f, 1.0f);
                const Color pressedColor = Color(0.10f, 0.14f, 0.18f, 1.0f);

                Sprite2D &sprite = entity->GetComponent<Sprite2D>();
                sprite.color = baseColor;

                UIButton &button = entity->GetComponent<UIButton>();
                button.baseColor = baseColor;
                button.hoverColor = hoverColor;
                button.pressedColor = pressedColor;

                ParentNewHierarchyEntity(entity, _parent);

                Entity *label = _scene.CreateEntity(MakeUniqueEntityName(_scene, entity->GetName() + " Label"));
                if (label != nullptr)
                {
                    addRequired(*label, Text::ScriptName);

                    RectLayout &labelRect = label->GetComponent<RectLayout>();
                    labelRect.SetLocalPosition(Vector2(0.0f));
                    labelRect.size = Vector2(0.0f);
                    labelRect.anchorMin = Vector2(0.5f);
                    labelRect.anchorMax = Vector2(0.5f);
                    labelRect.pivot = Vector2(0.5f);
                    labelRect.Spatial().position.z = rect.Spatial().position.z - 0.0001f;

                    Text &labelText = label->GetComponent<Text>();
                    labelText.SetText("Button");
                    labelText.alignment = TextAlignment::CENTER;

                    ParentNewHierarchyEntity(label, entity);
                }

                _editor.FocusEntity(entity);
                return entity;
            }
            case HierarchyCreateType::Image:
            {
                addRequired(*entity, RectLayout::ScriptName);
                addRequired(*entity, Sprite2D::ScriptName);

                RectLayout &rect = entity->GetComponent<RectLayout>();
                rect.SetLocalPosition(Vector2(0.0f));
                rect.size = Vector2(96.0f, 96.0f);
                break;
            }
            case HierarchyCreateType::Cube:
            case HierarchyCreateType::Sphere:
            case HierarchyCreateType::Capsule:
            {
                addRequired(*entity, Model::ScriptName);

                Transform &transform = entity->GetComponent<Transform>();
                transform.position = Vector3(0.0f);

                Model &model = entity->GetComponent<Model>();
                switch (_type)
                {
                case HierarchyCreateType::Sphere:
                    model.modelId = AssetManager::LoadModel("assets/defaults/models/sphere.glb");
                    break;
                case HierarchyCreateType::Capsule:
                    model.modelId = AssetManager::LoadModel("assets/defaults/models/capsule.glb");
                    break;
                case HierarchyCreateType::Cube:
                default:
                    model.modelId = AssetManager::LoadModel("assets/defaults/models/cube.glb");
                    break;
                }
                break;
            }
            case HierarchyCreateType::BlockoutBox:
            case HierarchyCreateType::BlockoutPlane:
            case HierarchyCreateType::BlockoutRamp:
            case HierarchyCreateType::BlockoutCylinder:
            case HierarchyCreateType::BlockoutStairs:
            {
                addRequired(*entity, BlockoutShape::ScriptName);
                BlockoutShape &shape = entity->GetComponent<BlockoutShape>();
                switch (_type)
                {
                case HierarchyCreateType::BlockoutPlane:
                    shape.type = BlockoutShapeType::PLANE;
                    shape.size = Vector3(4.0f, 0.1f, 4.0f);
                    break;
                case HierarchyCreateType::BlockoutRamp:
                    shape.type = BlockoutShapeType::RAMP;
                    shape.size = Vector3(2.0f, 1.0f, 3.0f);
                    break;
                case HierarchyCreateType::BlockoutCylinder:
                    shape.type = BlockoutShapeType::CYLINDER;
                    shape.size = Vector3(2.0f, 2.0f, 2.0f);
                    break;
                case HierarchyCreateType::BlockoutStairs:
                    shape.type = BlockoutShapeType::STAIRS;
                    shape.size = Vector3(2.0f, 2.0f, 4.0f);
                    shape.stepCount = 8;
                    break;
                case HierarchyCreateType::BlockoutBox:
                default:
                    shape.type = BlockoutShapeType::BOX;
                    shape.size = Vector3(2.0f, 2.0f, 2.0f);
                    break;
                }
                shape.MarkDirty();
                RebuildBlockoutEntity(*entity);
                break;
            }
            case HierarchyCreateType::DirectionalLight:
            {
                addRequired(*entity, DirectionalLight::ScriptName);
                break;
            }
            case HierarchyCreateType::SpotLight:
            {
                addRequired(*entity, SpotLight::ScriptName);
                break;
            }
            case HierarchyCreateType::PointLight:
            {
                addRequired(*entity, PointLight::ScriptName);

                if (entity->HasComponent<Transform>())
                {
                    Transform &transform = entity->GetComponent<Transform>();
                    transform.position = Vector3(2.0f, 2.5f, 2.0f);
                }
                break;
            }
            }

            ParentNewHierarchyEntity(entity, _parent);
            _editor.FocusEntity(entity);
            return entity;
        }

        bool DrawHierarchyCreateMenu(Editor &_editor, App &_app, Scene &_scene, Entity *_parent, bool &_refresh)
        {
            bool created = false;

            if (ImGui::BeginMenu("Create"))
            {
                auto create = [&](HierarchyCreateType _type) -> void
                {
                    if (CreateHierarchyEntity(_editor, _app, _scene, _type, _parent) != nullptr)
                    {
                        _refresh = true;
                        created = true;
                    }
                };

                if (ImGui::MenuItem("Empty"))
                    create(HierarchyCreateType::Empty);

                ImGui::Separator();

                if (ImGui::BeginMenu("2D"))
                {
                    if (ImGui::MenuItem("Empty"))
                        create(HierarchyCreateType::Empty2D);
                    ImGui::EndMenu();
                }

                if (ImGui::BeginMenu("UI"))
                {
                    if (ImGui::MenuItem("Canvas"))
                        create(HierarchyCreateType::Canvas);
                    if (ImGui::MenuItem("Text"))
                        create(HierarchyCreateType::Text);
                    if (ImGui::MenuItem("Button"))
                        create(HierarchyCreateType::Button);
                    if (ImGui::MenuItem("Image"))
                        create(HierarchyCreateType::Image);
                    ImGui::EndMenu();
                }

                if (ImGui::BeginMenu("3D"))
                {
                    if (ImGui::MenuItem("Empty"))
                        create(HierarchyCreateType::Empty3D);
                    ImGui::Separator();
                    if (ImGui::MenuItem("Cube"))
                        create(HierarchyCreateType::Cube);
                    if (ImGui::MenuItem("Sphere"))
                        create(HierarchyCreateType::Sphere);
                    if (ImGui::MenuItem("Capsule"))
                        create(HierarchyCreateType::Capsule);
                    if (ImGui::BeginMenu("Blockout"))
                    {
                        if (ImGui::MenuItem("Box"))
                            create(HierarchyCreateType::BlockoutBox);
                        if (ImGui::MenuItem("Plane"))
                            create(HierarchyCreateType::BlockoutPlane);
                        if (ImGui::MenuItem("Ramp"))
                            create(HierarchyCreateType::BlockoutRamp);
                        if (ImGui::MenuItem("Cylinder"))
                            create(HierarchyCreateType::BlockoutCylinder);
                        if (ImGui::MenuItem("Stairs"))
                            create(HierarchyCreateType::BlockoutStairs);
                        ImGui::EndMenu();
                    }
                    if (ImGui::MenuItem("Directional Light"))
                        create(HierarchyCreateType::DirectionalLight);
                    if (ImGui::MenuItem("Point Light"))
                        create(HierarchyCreateType::PointLight);
                    if (ImGui::MenuItem("Spot Light"))
                        create(HierarchyCreateType::SpotLight);
                    ImGui::EndMenu();
                }

                ImGui::EndMenu();
            }

            return created;
        }
    }

    static std::string ResolveAssetRefPath(const YAML::Node &_node)
    {
        if (!_node)
            return "";

        if (_node.IsMap())
        {
            if (YAML::Node uuidNode = _node["uuid"])
            {
                UUID uuid = uuidNode.as<uint64_t>(0);
                if ((uint64_t)uuid != 0)
                {
                    std::string path = AssetManager::GetPath(uuid);
                    if (path != "Path was not found in AssetLibrary")
                        return path;
                }
            }

            if (YAML::Node pathNode = _node["path"])
                return pathNode.as<std::string>("");

            return "";
        }

        if (_node.IsScalar())
        {
            std::string raw = _node.as<std::string>("");
            if (raw.empty())
                return "";

            bool isNumeric = std::all_of(raw.begin(), raw.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
            if (isNumeric)
            {
                UUID uuid = (UUID)std::stoull(raw);
                std::string path = AssetManager::GetPath(uuid);
                if (path != "Path was not found in AssetLibrary")
                    return path;
            }

            return raw;
        }

        return "";
    }

    static std::string NormalizeShaderAssetPath(std::string _path)
    {
        if (_path.size() > 5 && _path.ends_with(".wgsl"))
            return _path.substr(0, _path.size() - 5);

        if (_path.size() > 3 && _path.ends_with(".vs"))
            return _path.substr(0, _path.size() - 3);

        if (_path.size() > 3 && _path.ends_with(".fs"))
            return _path.substr(0, _path.size() - 3);

        return _path;
    }

    static std::string ToLowerCopy(std::string _value)
    {
        std::transform(_value.begin(), _value.end(), _value.begin(), [](unsigned char c)
        {
            return static_cast<char>(std::tolower(c));
        });

        return _value;
    }

    static std::string NormalizeAssetSearchQuery(const std::string &_query)
    {
        if (_query.find_first_not_of(" \t\r\n") == std::string::npos)
            return {};

        return ToLowerCopy(_query);
    }

    static bool ConsoleLogLevelEnabled(
        Canis::Debug::LogLevel _level,
        bool _showLogs,
        bool _showWarnings,
        bool _showErrors,
        bool _showFatal)
    {
        switch (_level)
        {
            case Canis::Debug::LogLevel::Warning: return _showWarnings;
            case Canis::Debug::LogLevel::Error: return _showErrors;
            case Canis::Debug::LogLevel::Fatal: return _showFatal;
            case Canis::Debug::LogLevel::Log:
            default: return _showLogs;
        }
    }

    static bool ConsoleEntryMatchesSearch(const Canis::Debug::LogEntry &_entry, const std::string &_lowerQuery)
    {
        if (_lowerQuery.empty())
            return true;

        const std::string level = ToLowerCopy(Canis::Debug::LogLevelName(_entry.level));
        const std::string message = ToLowerCopy(_entry.message);
        const std::string file = ToLowerCopy(_entry.file);
        return level.find(_lowerQuery) != std::string::npos ||
            message.find(_lowerQuery) != std::string::npos ||
            file.find(_lowerQuery) != std::string::npos;
    }

    static ImVec4 ConsoleLogLevelColor(Canis::Debug::LogLevel _level)
    {
        if (ImGui::GetStyleColorVec4(ImGuiCol_WindowBg).x > .5f)
        {
            switch (_level)
            {
                case Canis::Debug::LogLevel::Warning: return ImVec4(.48f, .30f, .02f, 1);
                case Canis::Debug::LogLevel::Error: return ImVec4(.72f, .13f, .08f, 1);
                case Canis::Debug::LogLevel::Fatal: return ImVec4(.62f, .03f, .18f, 1);
                default: return ImVec4(.04f, .38f, .23f, 1);
            }
        }
        switch (_level)
        {
            case Canis::Debug::LogLevel::Warning: return ImVec4(1.0f, 0.78f, 0.24f, 1.0f);
            case Canis::Debug::LogLevel::Error: return ImVec4(1.0f, 0.38f, 0.36f, 1.0f);
            case Canis::Debug::LogLevel::Fatal: return ImVec4(1.0f, 0.18f, 0.18f, 1.0f);
            case Canis::Debug::LogLevel::Log:
            default: return ImVec4(0.72f, 0.92f, 0.72f, 1.0f);
        }
    }

    struct ConsoleDisplayEntry
    {
        Canis::Debug::LogEntry entry = {};
        int count = 1;
        std::string openTarget, displayPath;
        int scriptColumn = 0;
    };

    static bool ConsoleEntriesAreDuplicates(const Canis::Debug::LogEntry &_left, const Canis::Debug::LogEntry &_right)
    {
        return _left.level == _right.level &&
            _left.message == _right.message &&
            _left.file == _right.file &&
            _left.line == _right.line;
    }

    static std::string MakeConsoleSourceDisplayPath(const std::string &_file)
    {
        if (_file.empty())
            return "";

        namespace fs = std::filesystem;
        const fs::path filePath(_file);
        if (!filePath.is_absolute())
            return filePath.generic_string();

        std::error_code ec;
        const fs::path currentPath = fs::current_path(ec);
        if (!ec && !currentPath.empty())
        {
            ec.clear();
            const fs::path relativePath = fs::relative(filePath, currentPath, ec);
            if (!ec && !relativePath.empty() && relativePath.begin()->string() != "..")
                return relativePath.generic_string();
        }

        return filePath.filename().generic_string();
    }

    static std::string MakeConsoleOpenTarget(const Canis::Debug::LogEntry &_entry)
    {
        if (_entry.file.empty())
            return "";

        namespace fs = std::filesystem;
        fs::path filePath(_entry.file);

        std::error_code ec;
        if (!filePath.is_absolute() && !fs::exists(filePath, ec))
        {
            const fs::path currentCandidate = fs::current_path(ec) / filePath;
            if (fs::exists(currentCandidate, ec))
                filePath = currentCandidate;
            else
            {
                const fs::path runtimeCandidate = GetEditorRuntimeBasePath() / filePath;
                if (fs::exists(runtimeCandidate, ec))
                    filePath = runtimeCandidate;
            }
        }

        std::string target = filePath.generic_string();
        if (_entry.line > 0)
            target += ":" + std::to_string(_entry.line);
        return target;
    }

    static bool IsReservedMaterialKey(const std::string &_key)
    {
        return _key == "shader" || _key == "albedo" || _key == "normal" || _key == "normalScale" || _key == "specular" || _key == "roughness" || _key == "metallic" ||
               _key == "emission" || _key == "color" || _key == "specularValue" || _key == "roughnessValue" || _key == "roughnessChannel" || _key == "metallicValue" ||
               _key == "transparentPriority" || _key == "transparentDepthWrite" || _key == "backFaceCulling" || _key == "frontFaceCulling" || _key == "uniforms";
    }

    static YAML::Node MakeAssetRefNode(const std::string &_path)
    {
        YAML::Node node(YAML::NodeType::Map);
        if (MetaFileAsset *meta = AssetManager::GetMetaFile(_path))
        {
            node["uuid"] = (uint64_t)meta->uuid;
            node["path"] = _path;
        }
        return node;
    }

    static bool ApplyTypedMaterialUniform(MaterialFields &_fields, const std::string &_uniformName, const std::string &_type, const YAML::Node &_valueNode)
    {
        const std::string type = ToLowerCopy(_type);
        try
        {
            if (type == "int" || type == "integer")
            {
                _fields.SetInt(_uniformName, _valueNode.as<int>(0));
                return true;
            }

            if (type == "float")
            {
                _fields.SetFloat(_uniformName, _valueNode.as<float>(0.0f));
                return true;
            }

            if (type == "vector2" || type == "vec2")
            {
                _fields.SetVec2(_uniformName, _valueNode.as<Vector2>(Vector2(0.0f)));
                return true;
            }

            if (type == "vector3" || type == "vec3")
            {
                _fields.SetVec3(_uniformName, _valueNode.as<Vector3>(Vector3(0.0f)));
                return true;
            }

            if (type == "vector4" || type == "vec4")
            {
                _fields.SetVec4(_uniformName, _valueNode.as<Vector4>(Vector4(0.0f)));
                return true;
            }

            if (type == "color")
            {
                _fields.SetColor(_uniformName, _valueNode.as<Color>(Color(1.0f)));
                return true;
            }

            if (type == "texture" || type == "sampler2d")
            {
                const std::string texturePath = ResolveAssetRefPath(_valueNode);
                i32 textureId = -1;
                if (!texturePath.empty())
                    textureId = AssetManager::LoadTexture(texturePath);
                _fields.SetTexture(_uniformName, textureId);
                return true;
            }
        }
        catch (const YAML::Exception &)
        {
        }

        return false;
    }

    static bool ApplyInferredMaterialUniform(MaterialFields &_fields, const std::string &_uniformName, const YAML::Node &_valueNode)
    {
        if (!_valueNode)
            return false;

        if (_valueNode.IsMap())
        {
            const std::string texturePath = ResolveAssetRefPath(_valueNode);
            i32 textureId = -1;
            if (!texturePath.empty())
                textureId = AssetManager::LoadTexture(texturePath);
            _fields.SetTexture(_uniformName, textureId);
            return true;
        }

        if (_valueNode.IsSequence())
        {
            try
            {
                if (_valueNode.size() == 2u)
                {
                    _fields.SetVec2(_uniformName, _valueNode.as<Vector2>(Vector2(0.0f)));
                    return true;
                }

                if (_valueNode.size() == 3u)
                {
                    _fields.SetVec3(_uniformName, _valueNode.as<Vector3>(Vector3(0.0f)));
                    return true;
                }

                if (_valueNode.size() == 4u)
                {
                    _fields.SetVec4(_uniformName, _valueNode.as<Vector4>(Vector4(0.0f)));
                    return true;
                }
            }
            catch (const YAML::Exception &)
            {
            }
        }

        if (_valueNode.IsScalar())
        {
            try
            {
                _fields.SetFloat(_uniformName, _valueNode.as<float>());
                return true;
            }
            catch (const YAML::Exception &)
            {
            }
        }

        return false;
    }

    static void ReadMaterialUniformsFromNode(const YAML::Node &_root, MaterialFields &_fields)
    {
        _fields.Clear();

        if (YAML::Node uniformsNode = _root["uniforms"]; uniformsNode && uniformsNode.IsMap())
        {
            for (const auto &uniformEntry : uniformsNode)
            {
                const std::string uniformName = uniformEntry.first.as<std::string>("");
                if (uniformName.empty())
                    continue;

                const YAML::Node uniformNode = uniformEntry.second;
                if (!uniformNode)
                    continue;

                bool loaded = false;
                if (uniformNode.IsMap())
                {
                    const std::string type = uniformNode["type"].as<std::string>("");
                    YAML::Node valueNode = uniformNode["value"];
                    if (!valueNode && uniformNode["texture"])
                        valueNode = uniformNode["texture"];
                    if (!valueNode && uniformNode["data"])
                        valueNode = uniformNode["data"];
                    if (!valueNode)
                        valueNode = uniformNode;

                    if (!type.empty())
                        loaded = ApplyTypedMaterialUniform(_fields, uniformName, type, valueNode);

                    if (!loaded)
                        loaded = ApplyInferredMaterialUniform(_fields, uniformName, valueNode);
                }
                else
                {
                    loaded = ApplyInferredMaterialUniform(_fields, uniformName, uniformNode);
                }

                if (!loaded && uniformNode.IsScalar())
                {
                    try
                    {
                        _fields.SetFloat(uniformName, uniformNode.as<float>());
                    }
                    catch (const YAML::Exception &)
                    {
                    }
                }
            }
        }

        // Backward compatibility for old material files with root-level float uniforms.
        for (const auto &entry : _root)
        {
            const std::string key = entry.first.as<std::string>("");
            if (IsReservedMaterialKey(key) || !entry.second.IsScalar())
                continue;

            if (YAML::Node uniformsNode = _root["uniforms"]; uniformsNode && uniformsNode.IsMap() && uniformsNode[key])
                continue;

            try
            {
                _fields.SetFloat(key, entry.second.as<float>());
            }
            catch (const YAML::Exception &)
            {
            }
        }
    }

    static void WriteMaterialUniformsToNode(YAML::Node &_root, const MaterialFields &_fields)
    {
        std::vector<std::string> legacyKeysToRemove = {};
        for (const auto &entry : _root)
        {
            const std::string key = entry.first.as<std::string>("");
            if (IsReservedMaterialKey(key))
                continue;

            if (entry.second.IsScalar())
                legacyKeysToRemove.push_back(key);
        }

        for (const std::string &key : legacyKeysToRemove)
            _root.remove(key);

        YAML::Node uniformsNode(YAML::NodeType::Map);

        for (const MaterialFields::IntUniformData &uniform : _fields.GetIntUniforms())
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            uniformNode["type"] = "int";
            uniformNode["value"] = uniform.value;
            uniformsNode[uniform.name] = uniformNode;
        }

        for (const MaterialFields::FloatUniformData &uniform : _fields.GetFloatUniforms())
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            uniformNode["type"] = "float";
            uniformNode["value"] = uniform.value;
            uniformsNode[uniform.name] = uniformNode;
        }

        for (const MaterialFields::Vec2UniformData &uniform : _fields.GetVec2Uniforms())
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            uniformNode["type"] = "vector2";
            uniformNode["value"] = uniform.value;
            uniformsNode[uniform.name] = uniformNode;
        }

        for (const MaterialFields::Vec3UniformData &uniform : _fields.GetVec3Uniforms())
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            uniformNode["type"] = "vector3";
            uniformNode["value"] = uniform.value;
            uniformsNode[uniform.name] = uniformNode;
        }

        for (const MaterialFields::Vec4UniformData &uniform : _fields.GetVec4Uniforms())
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            uniformNode["type"] = "vector4";
            uniformNode["value"] = uniform.value;
            uniformsNode[uniform.name] = uniformNode;
        }

        for (const MaterialFields::ColorUniformData &uniform : _fields.GetColorUniforms())
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            uniformNode["type"] = "color";
            uniformNode["value"] = uniform.value;
            uniformsNode[uniform.name] = uniformNode;
        }

        for (const MaterialFields::TextureUniformData &uniform : _fields.GetTextureUniforms())
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            uniformNode["type"] = "texture";
            if (uniform.textureId >= 0)
            {
                const std::string texturePath = AssetManager::GetPath(uniform.textureId);
                if (texturePath.rfind("Path was not found", 0) != 0)
                    uniformNode["value"] = MakeAssetRefNode(texturePath);
                else
                    uniformNode["value"] = YAML::Node();
            }
            else
            {
                uniformNode["value"] = YAML::Node();
            }
            uniformsNode[uniform.name] = uniformNode;
        }

        if (uniformsNode.size() > 0u)
            _root["uniforms"] = uniformsNode;
        else
            _root.remove("uniforms");
    }

    static void SetAssetRefUUID(YAML::Node &_root, const std::string &_key, const std::string &_path)
    {
        YAML::Node node(YAML::NodeType::Map);
        if (MetaFileAsset *meta = AssetManager::GetMetaFile(_path))
        {
            node["uuid"] = (uint64_t)meta->uuid;
            node["path"] = _path;
        }
        _root[_key] = node;
    }

    static bool LoadTinyGLTFImageDataForEditor(
        tinygltf::Image *_image,
        const int /*_imageIndex*/,
        std::string *_error,
        std::string* /*_warning*/,
        int /*_reqWidth*/,
        int /*_reqHeight*/,
        const unsigned char *_bytes,
        int _size,
        void* /*_userPointer*/)
    {
        if (_image == nullptr || _bytes == nullptr || _size <= 0)
        {
            if (_error != nullptr)
                *_error += "Invalid glTF image payload.\n";
            return false;
        }

        int width = 0;
        int height = 0;
        int channels = 0;
        stbi_uc *decoded = stbi_load_from_memory(_bytes, _size, &width, &height, &channels, 4);
        if (decoded == nullptr)
        {
            if (_error != nullptr)
            {
                *_error += "Failed to decode glTF image data";
                if (const char *reason = stbi_failure_reason())
                {
                    *_error += ": ";
                    *_error += reason;
                }
                *_error += "\n";
            }
            return false;
        }

        _image->width = width;
        _image->height = height;
        _image->component = 4;
        _image->bits = 8;
        _image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
        _image->image.assign(decoded, decoded + (width * height * 4));

        stbi_image_free(decoded);
        return true;
    }

    static bool IsGltfModelAssetPath(const std::filesystem::path &_path)
    {
        const std::string extension = ToLowerCopy(_path.extension().string());
        return extension == ".glb" || extension == ".gltf";
    }

    static std::string SanitizeAssetFileStem(std::string _name, const std::string &_fallback)
    {
        if (_name.empty())
            _name = _fallback.empty() ? "asset" : _fallback;

        for (char &c : _name)
        {
            const bool valid =
                (c >= 'a' && c <= 'z') ||
                (c >= 'A' && c <= 'Z') ||
                (c >= '0' && c <= '9') ||
                c == '_' ||
                c == '-';

            if (!valid)
                c = '_';
        }

        if (_name.empty())
            return _fallback.empty() ? "asset" : _fallback;

        return _name;
    }

    static std::filesystem::path MakeUniqueFilePath(const std::filesystem::path &_desiredPath)
    {
        namespace fs = std::filesystem;

        if (!fs::exists(_desiredPath))
            return _desiredPath;

        const fs::path parent = _desiredPath.parent_path();
        const std::string stem = _desiredPath.stem().string();
        const std::string extension = _desiredPath.extension().string();

        int index = 1;
        fs::path candidate;
        do
        {
            candidate = parent / (stem + "_" + std::to_string(index) + extension);
            ++index;
        } while (fs::exists(candidate));

        return candidate;
    }

    static bool AreEquivalentPaths(const std::filesystem::path &_a, const std::filesystem::path &_b)
    {
        std::error_code ec;
        const bool equivalent = std::filesystem::equivalent(_a, _b, ec);
        return !ec && equivalent;
    }

    static std::string MakeEditorAssetPath(const std::filesystem::path &_path)
    {
        namespace fs = std::filesystem;

        fs::path normalized = _path.lexically_normal();
        if (!normalized.is_absolute())
            return normalized.generic_string();

        std::error_code ec;
        const fs::path runtimeBasePath = GetEditorRuntimeBasePath();
        const fs::path currentPath = fs::current_path(ec);
        const std::vector<fs::path> roots =
        {
            runtimeBasePath,
            runtimeBasePath / "project",
            currentPath,
            currentPath / "project"
        };

        for (const fs::path &root : roots)
        {
            if (root.empty())
                continue;

            ec.clear();
            fs::path relativePath = fs::relative(normalized, root, ec);
            if (ec || relativePath.empty())
                continue;

            const auto firstPart = relativePath.begin();
            if (firstPart != relativePath.end() && firstPart->string() != "..")
                return relativePath.lexically_normal().generic_string();
        }

        return normalized.generic_string();
    }

    static bool WriteEditorRgbaTga(
        const std::filesystem::path &_path,
        int _width,
        int _height,
        const std::vector<unsigned char> &_rgbaPixels)
    {
        if (_width <= 0 || _height <= 0 || _rgbaPixels.size() < static_cast<std::size_t>(_width * _height * 4))
            return false;

        std::ofstream out(_path, std::ios::binary);
        if (!out.is_open())
            return false;

        unsigned char header[18] = {};
        header[2] = 2;
        header[12] = static_cast<unsigned char>(_width & 0xFF);
        header[13] = static_cast<unsigned char>((_width >> 8) & 0xFF);
        header[14] = static_cast<unsigned char>(_height & 0xFF);
        header[15] = static_cast<unsigned char>((_height >> 8) & 0xFF);
        header[16] = 32;
        header[17] = 0x20;
        out.write(reinterpret_cast<const char *>(header), sizeof(header));

        for (int y = 0; y < _height; ++y)
        {
            for (int x = 0; x < _width; ++x)
            {
                const std::size_t offset = static_cast<std::size_t>((y * _width + x) * 4);
                const unsigned char bgra[4] =
                {
                    _rgbaPixels[offset + 2],
                    _rgbaPixels[offset + 1],
                    _rgbaPixels[offset + 0],
                    _rgbaPixels[offset + 3]
                };
                out.write(reinterpret_cast<const char *>(bgra), sizeof(bgra));
            }
        }

        return out.good();
    }

    static bool ExportGltfImageToFolder(
        const tinygltf::Image &_image,
        int _imageIndex,
        const std::filesystem::path &_modelPath,
        const std::filesystem::path &_targetFolder,
        std::string &_outAssetPath,
        std::string &_outError)
    {
        namespace fs = std::filesystem;

        _outAssetPath.clear();

        std::string textureName = _image.name;
        fs::path sourcePath;
        std::string extension = ".tga";

        if (!_image.uri.empty() && _image.uri.rfind("data:", 0) != 0)
        {
            sourcePath = (_modelPath.parent_path() / _image.uri).lexically_normal();
            const fs::path uriPath(_image.uri);
            if (textureName.empty())
                textureName = uriPath.stem().string();
            if (!uriPath.extension().empty())
                extension = uriPath.extension().string();
        }
        else if (_image.mimeType == "image/png")
        {
            extension = ".png";
        }
        else if (_image.mimeType == "image/jpeg" || _image.mimeType == "image/jpg")
        {
            extension = ".jpg";
        }

        textureName = SanitizeAssetFileStem(textureName, "texture_" + std::to_string(_imageIndex));

        std::error_code ec;
        if (!sourcePath.empty() && fs::exists(sourcePath, ec) && !ec)
        {
            fs::path targetPath = (_targetFolder / (textureName + extension)).lexically_normal();
            if (!AreEquivalentPaths(sourcePath, targetPath))
                targetPath = MakeUniqueFilePath(targetPath);

            if (!AreEquivalentPaths(sourcePath, targetPath))
            {
                ec.clear();
                fs::copy_file(sourcePath, targetPath, ec);
                if (ec)
                {
                    _outError = "Failed to copy texture '" + sourcePath.generic_string() + "': " + ec.message();
                    return false;
                }
            }

            _outAssetPath = MakeEditorAssetPath(targetPath);
            (void)AssetManager::GetMetaFile(_outAssetPath);
            return true;
        }

        if (_image.image.empty() || _image.width <= 0 || _image.height <= 0)
        {
            _outError = "Texture image data was empty.";
            return false;
        }

        fs::path targetPath = MakeUniqueFilePath((_targetFolder / (textureName + ".tga")).lexically_normal());
        if (!WriteEditorRgbaTga(targetPath, _image.width, _image.height, _image.image))
        {
            _outError = "Failed to write embedded texture '" + targetPath.generic_string() + "'.";
            return false;
        }

        _outAssetPath = MakeEditorAssetPath(targetPath);
        (void)AssetManager::GetMetaFile(_outAssetPath);
        return true;
    }

    static bool ExportGltfTextureToFolder(
        const tinygltf::Model &_gltfModel,
        int _textureIndex,
        const std::filesystem::path &_modelPath,
        const std::filesystem::path &_targetFolder,
        std::unordered_map<int, std::string> &_exportedImagePaths,
        std::string &_outAssetPath,
        int &_textureExportCount,
        std::string &_outError)
    {
        _outAssetPath.clear();

        if (_textureIndex < 0 || _textureIndex >= static_cast<int>(_gltfModel.textures.size()))
            return false;

        const tinygltf::Texture &texture = _gltfModel.textures[_textureIndex];
        if (texture.source < 0 || texture.source >= static_cast<int>(_gltfModel.images.size()))
            return false;

        auto existing = _exportedImagePaths.find(texture.source);
        if (existing != _exportedImagePaths.end())
        {
            _outAssetPath = existing->second;
            return !_outAssetPath.empty();
        }

        if (!ExportGltfImageToFolder(_gltfModel.images[texture.source], texture.source, _modelPath, _targetFolder, _outAssetPath, _outError))
            return false;

        _exportedImagePaths[texture.source] = _outAssetPath;
        ++_textureExportCount;
        return true;
    }

    struct ModelMaterialExportResult
    {
        int materialCount = 0;
        int textureCount = 0;
        std::string error = {};
    };

    static ModelMaterialExportResult ExportModelMaterialsAndTextures(
        const std::string &_modelPath,
        const std::string &_targetFolder)
    {
        namespace fs = std::filesystem;

        ModelMaterialExportResult result = {};
        const fs::path modelPath(_modelPath);
        const fs::path targetFolder(_targetFolder);

        std::error_code ec;
        fs::create_directories(targetFolder, ec);
        if (ec)
        {
            result.error = "Failed to create export folder '" + targetFolder.generic_string() + "': " + ec.message();
            return result;
        }

        tinygltf::TinyGLTF loader;
        loader.SetImageLoader(LoadTinyGLTFImageDataForEditor, nullptr);

        tinygltf::Model gltfModel;
        std::string error;
        std::string warning;
        bool loaded = false;
        const std::string extension = ToLowerCopy(modelPath.extension().string());
        if (extension == ".glb")
            loaded = loader.LoadBinaryFromFile(&gltfModel, &error, &warning, modelPath.string());
        else if (extension == ".gltf")
            loaded = loader.LoadASCIIFromFile(&gltfModel, &error, &warning, modelPath.string());
        else
        {
            result.error = "Only .glb and .gltf model assets can export materials.";
            return result;
        }

        if (!warning.empty())
            Debug::Warning("tinygltf: %s", warning.c_str());

        if (!loaded)
        {
            result.error = error.empty() ? "Failed to load glTF model." : error;
            return result;
        }

        if (gltfModel.materials.empty())
        {
            result.error = "Model has no glTF materials to export.";
            return result;
        }

        std::unordered_map<int, std::string> exportedImagePaths = {};
        const std::string modelStem = SanitizeAssetFileStem(modelPath.stem().string(), "model");

        for (std::size_t materialIndex = 0; materialIndex < gltfModel.materials.size(); ++materialIndex)
        {
            const tinygltf::Material &gltfMaterial = gltfModel.materials[materialIndex];
            const tinygltf::PbrMetallicRoughness &pbr = gltfMaterial.pbrMetallicRoughness;

            const std::string materialName = SanitizeAssetFileStem(
                gltfMaterial.name,
                modelStem + "_material_" + std::to_string(materialIndex));
            const fs::path materialPath = MakeUniqueFilePath((targetFolder / (materialName + ".material")).lexically_normal());

            YAML::Node root(YAML::NodeType::Map);
            if (MetaFileAsset *shaderMeta = AssetManager::GetMetaFile("assets/shaders/model3d.vs"))
            {
                YAML::Node shaderNode(YAML::NodeType::Map);
                shaderNode["uuid"] = (uint64_t)shaderMeta->uuid;
                shaderNode["path"] = shaderMeta->path;
                root["shader"] = shaderNode;
            }

            Color color(1.0f);
            if (pbr.baseColorFactor.size() == 4u)
            {
                color = Color(
                    static_cast<float>(pbr.baseColorFactor[0]),
                    static_cast<float>(pbr.baseColorFactor[1]),
                    static_cast<float>(pbr.baseColorFactor[2]),
                    static_cast<float>(pbr.baseColorFactor[3]));
            }
            root["color"] = color;
            Color emissionColor(1.0f);
            float emissionIntensity = 0.0f;
            if (gltfMaterial.emissiveFactor.size() == 3u)
            {
                emissionColor = Color(
                    static_cast<float>(gltfMaterial.emissiveFactor[0]),
                    static_cast<float>(gltfMaterial.emissiveFactor[1]),
                    static_cast<float>(gltfMaterial.emissiveFactor[2]),
                    1.0f);
                if (emissionColor.r > 0.0f || emissionColor.g > 0.0f || emissionColor.b > 0.0f)
                    emissionIntensity = 1.0f;
            }
            root["emissionColor"] = emissionColor;
            root["emissionIntensity"] = emissionIntensity;
            root["specularValue"] = 0.5f;
            root["roughnessValue"] = static_cast<float>(pbr.roughnessFactor);
            root["metallicValue"] = static_cast<float>(pbr.metallicFactor);
            root["backFaceCulling"] = !gltfMaterial.doubleSided;

            std::string texturePath;
            std::string textureError;
            if (ExportGltfTextureToFolder(gltfModel, pbr.baseColorTexture.index, modelPath, targetFolder, exportedImagePaths, texturePath, result.textureCount, textureError))
                root["albedo"] = MakeAssetRefNode(texturePath);
            else if (!textureError.empty())
                Debug::Warning("%s", textureError.c_str());

            textureError.clear();
            if (ExportGltfTextureToFolder(gltfModel, pbr.metallicRoughnessTexture.index, modelPath, targetFolder, exportedImagePaths, texturePath, result.textureCount, textureError))
            {
                root["roughness"] = MakeAssetRefNode(texturePath);
                root["roughnessChannel"] = 1; // glTF metallic-roughness packs roughness into green.
                root["metallic"] = MakeAssetRefNode(texturePath);
            }
            else if (!textureError.empty())
            {
                Debug::Warning("%s", textureError.c_str());
            }

            textureError.clear();
            if (ExportGltfTextureToFolder(gltfModel, gltfMaterial.emissiveTexture.index, modelPath, targetFolder, exportedImagePaths, texturePath, result.textureCount, textureError))
                root["emission"] = MakeAssetRefNode(texturePath);
            else if (!textureError.empty())
                Debug::Warning("%s", textureError.c_str());

            auto setTextureUniform = [&](const char *_uniformName, const std::string &_texturePath) -> void
            {
                YAML::Node uniformNode(YAML::NodeType::Map);
                uniformNode["type"] = "texture";
                uniformNode["value"] = MakeAssetRefNode(_texturePath);
                root["uniforms"][_uniformName] = uniformNode;
            };

            textureError.clear();
            if (ExportGltfTextureToFolder(gltfModel, gltfMaterial.normalTexture.index, modelPath, targetFolder, exportedImagePaths, texturePath, result.textureCount, textureError))
            {
                root["normal"] = MakeAssetRefNode(texturePath);
                const float strength = static_cast<float>(gltfMaterial.normalTexture.scale);
                root["normalScale"] = std::isfinite(strength) ? std::clamp(strength, 0.0f, 4.0f) : 1.0f;
            }
            else if (!textureError.empty())
                Debug::Warning("%s", textureError.c_str());

            textureError.clear();
            if (ExportGltfTextureToFolder(gltfModel, gltfMaterial.occlusionTexture.index, modelPath, targetFolder, exportedImagePaths, texturePath, result.textureCount, textureError))
                setTextureUniform("occlusionTexture", texturePath);
            else if (!textureError.empty())
                Debug::Warning("%s", textureError.c_str());

            std::ofstream out(materialPath);
            if (!out.is_open())
            {
                result.error = "Failed to create material '" + materialPath.generic_string() + "'.";
                return result;
            }

            out << root;
            if (!out.good())
            {
                result.error = "Failed to write material '" + materialPath.generic_string() + "'.";
                return result;
            }

            const std::string materialAssetPath = MakeEditorAssetPath(materialPath);
            (void)AssetManager::GetMetaFile(materialAssetPath);
            ++result.materialCount;
        }

        return result;
    }

    static void ApplyMaterialNodeToAsset(const YAML::Node &sourceRoot, MaterialAsset *_material)
    {
        const auto _root=ResolveShaderGraphMaterial(sourceRoot);
        if (_material == nullptr)
            return;

        _material->info = 0u;
        _material->shaderId = -1;
        _material->albedoId = -1;
        _material->normalId = -1;
        _material->specularId = -1;
        _material->roughnessId = -1;
        _material->metallicId = -1;
        _material->emissionId = -1;
        _material->color = Color(1.0f);
        _material->emissionColor = Color(1.0f);
        _material->emissionIntensity = 0.0f;
        _material->specularValue = 0.5f;
        _material->roughnessValue = 0.5f;
        _material->roughnessChannel = 0;
        _material->metallicValue = 0.0f;
        _material->normalScale = 1.0f;
        _material->materialFields = MaterialFields();

        if (YAML::Node shaderNode = _root["shader"])
        {
            std::string shaderPath = ResolveAssetRefPath(shaderNode);
            if (!shaderPath.empty())
            {
                shaderPath = NormalizeShaderAssetPath(shaderPath);

                _material->shaderId = AssetManager::LoadShader(shaderPath);
                if (_material->shaderId >= 0)
                    _material->info |= MATERIAL_HAS_SHADER;
            }
        }

        if (YAML::Node albedoNode = _root["albedo"])
        {
            std::string path = ResolveAssetRefPath(albedoNode);
            if (!path.empty())
            {
                _material->albedoId = AssetManager::LoadTexture(path);
                if (_material->albedoId >= 0)
                    _material->info |= MATERIAL_HAS_ALBEDO;
            }
        }

        if (YAML::Node specularNode = _root["specular"])
        {
            std::string path = ResolveAssetRefPath(specularNode);
            if (!path.empty())
            {
                _material->specularId = AssetManager::LoadTexture(path);
                if (_material->specularId >= 0)
                    _material->info |= MATERIAL_HAS_SPECULAR;
            }
        }

        if (YAML::Node normalNode = _root["normal"])
        {
            const std::string path = ResolveAssetRefPath(normalNode);
            if (!path.empty())
            {
                _material->normalId = AssetManager::LoadTexture(path);
                if (_material->normalId >= 0)
                    _material->info |= MATERIAL_HAS_NORMAL;
            }
        }

        if (YAML::Node roughnessNode = _root["roughness"])
        {
            std::string path = ResolveAssetRefPath(roughnessNode);
            if (!path.empty())
            {
                _material->roughnessId = AssetManager::LoadTexture(path);
                if (_material->roughnessId >= 0)
                    _material->info |= MATERIAL_HAS_ROUGHNESS;
            }
        }

        if (YAML::Node metallicNode = _root["metallic"])
        {
            std::string path = ResolveAssetRefPath(metallicNode);
            if (!path.empty())
            {
                _material->metallicId = AssetManager::LoadTexture(path);
                if (_material->metallicId >= 0)
                    _material->info |= MATERIAL_HAS_METALLIC;
            }
        }

        if (YAML::Node emissionNode = _root["emission"])
        {
            std::string path = ResolveAssetRefPath(emissionNode);
            if (!path.empty())
            {
                _material->emissionId = AssetManager::LoadTexture(path);
                if (_material->emissionId >= 0)
                    _material->info |= MATERIAL_HAS_EMISSION;
            }
        }

        if (YAML::Node colorNode = _root["color"])
        {
            _material->color = colorNode.as<Color>(Color(1.0f));
            _material->info |= MATERIAL_HAS_COLOR;
        }

        _material->emissionColor = _root["emissionColor"].as<Color>(Color(1.0f));
        _material->emissionIntensity = std::max(0.0f, _root["emissionIntensity"].as<float>(0.0f));
        _material->specularValue = _root["specularValue"].as<float>(0.5f);
        _material->roughnessValue = _root["roughnessValue"].as<float>(0.5f);
        _material->roughnessChannel = std::clamp(_root["roughnessChannel"].as<int>(0), 0, 3);
        _material->metallicValue = _root["metallicValue"].as<float>(0.0f);
        _material->transparentPriority = _root["transparentPriority"].as<int>(0);
        _material->transparentDepthWrite = _root["transparentDepthWrite"].as<bool>(false);
        const float normalScale = _root["normalScale"].as<float>(1.0f);
        _material->normalScale = std::isfinite(normalScale) ? std::clamp(normalScale, 0.0f, 4.0f) : 1.0f;

        if (YAML::Node cullNode = _root["backFaceCulling"]; cullNode.as<bool>(false))
            _material->info |= MATERIAL_BACK_FACE_CULLING;

        if (YAML::Node cullNode = _root["frontFaceCulling"]; cullNode.as<bool>(false))
            _material->info |= MATERIAL_FRONT_FACE_CULLING;

        ReadMaterialUniformsFromNode(_root, _material->materialFields);
    }

    void Editor::Init(Window *_window)
    {
#if CANIS_EDITOR
        // if (GetProjectConfig().editor == false)
        //     return;
        //{

        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        RestoreScriptSession();
        if (const char* script = std::getenv("CANIS_EDITOR_SCRIPT"))
            OpenScriptDocument(script);
        ImGuiIO &io = ImGui::GetIO();
        (void)io;
        //ImGui::LoadIniSettingsFromMemory("");
        static std::string imguiIniPath = []() -> std::string
        {
            namespace fs = std::filesystem;

            const char* basePath = SDL_GetBasePath();
            const fs::path runtimeBasePath = basePath != nullptr ? fs::path(basePath) : fs::current_path();

            const fs::path userSettingsDir = runtimeBasePath / "user_settings";
            std::error_code ec;
            fs::create_directories(userSettingsDir, ec);
            const fs::path imguiPath = userSettingsDir / "imgui.ini";
            EnsureDefaultImguiIniFile(imguiPath);
            return imguiPath.string();
        }();
        EditorWorkspace::ConfigureIO(imguiIniPath.c_str());

        // Setup Dear ImGui style and scaling.
        m_editorUiScale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
        if (m_editorUiScale <= 0.0f)
            m_editorUiScale = 1.0f;

        m_editorThemeSelection = NormalizeEditorThemeSelection(Canis::GetEditorConfig().theme);
        Canis::GetEditorConfig().theme = m_editorThemeSelection;
        m_editorFontScale = NormalizeEditorFontScale(Canis::GetEditorConfig().fontScale);
        Canis::GetEditorConfig().fontScale = m_editorFontScale;
        m_reloadBuildAutoCloseOnSuccess = Canis::GetEditorConfig().reloadBuildAutoCloseOnSuccess;
        SyncPanelVisibility(true);
        m_showBlockoutGrid = Canis::GetEditorConfig().showBlockoutGrid;
        m_gridSnappingEnabled = Canis::GetEditorConfig().gridSnappingEnabled;
        m_translationSnap = std::max(0.01f, Canis::GetEditorConfig().translationSnap);
        m_rotationSnapDegrees = std::clamp(Canis::GetEditorConfig().rotationSnapDegrees, 1.0f, 180.0f);
        m_scaleSnap = std::max(0.01f, Canis::GetEditorConfig().scaleSnap);
        LoadSceneCameraConfig();
        EditorWorkspace::ApplyTheme(m_editorThemeSelection, m_editorUiScale);
        RefreshEditorFontOptions();

        // Setup Platform/Renderer backends
        if (!EditorGraphics::Initialize(static_cast<SDL_Window *>(_window->GetSDLWindow()), _window->GetGLContext()))
            throw std::runtime_error("Cannot initialize editor graphics");

        const std::string initialFontPath =
            (m_editorFontSelection > 0 && m_editorFontSelection < static_cast<int>(m_editorFontPaths.size())) ?
            m_editorFontPaths[m_editorFontSelection] : std::string();
        ApplyEditorFont(initialFontPath);

        m_assetPaths = FindFilesInFolder("assets", "");
        PrimeAssetHotReloadState();

        m_gameViewportWidth = _window->GetWindowWidth();
        m_gameViewportHeight = _window->GetWindowHeight();
        EnsureGameRenderTarget(m_gameViewportWidth, m_gameViewportHeight);
        m_playViewportWidth = _window->GetWindowWidth();
        m_playViewportHeight = _window->GetWindowHeight();
        EnsurePlayRenderTarget(m_playViewportWidth, m_playViewportHeight);
#endif
    }

    void Editor::SyncPanelVisibility(bool _restore)
    {
        // ImGui remembers docking and geometry. Script Editor owns its own session.
        const std::pair<const char*, bool*> panels[] = {
            {"Scene", &m_showScenePanel},
            {"Game", &m_showGamePanel},
            {"Hierarchy", &m_showHierarchyPanel},
            {"Inspector", &m_showInspectorPanel},
            {"Environment", &m_showEnvironmentPanel},
            {"Profiler", &m_showSystemsPanel},
            {"Assets", &m_showAssetsPanel},
            {"Scripts", &m_showScriptsPanel},
            {"Animation", &m_showAnimationPanel},
            {"Animator", &m_showAnimatorPanel},
            {"ShaderGraph", &m_showShaderGraphPanel},
            {"ProjectSettings", &m_showProjectSettingsPanel},
            {"InputActions", &m_showInputActionsPanel},
            {"Console", &m_showConsolePanel},
        };
        auto &saved = Canis::GetEditorConfig().panelVisibility;
        bool changed = false;
        for (const auto &[name, visible] : panels)
        {
            auto [entry, inserted] = saved.try_emplace(name, *visible);
            if (_restore)
                *visible = entry->second;
            else if (inserted || entry->second != *visible)
            {
                entry->second = *visible;
                changed = true;
            }
        }
        if (changed)
            Canis::SaveEditorConfig();
    }

    Editor::~Editor()
    {
        if(m_assetHotReloadScan.valid())m_assetHotReloadScan.wait();
        m_lightingScenarioBakeCancel=true;
        if(m_lightingScenarioBakeJob.valid())m_lightingScenarioBakeJob.wait();
        if(m_lightingScenarioCheckJob.valid())m_lightingScenarioCheckJob.wait();
        m_environmentBakeCancel=true;
        if(m_environmentBakeJob.valid())m_environmentBakeJob.wait();
#if CANIS_CSHARP
        m_csharp.reset();
#endif
#if CANIS_EDITOR
#ifdef CANIS_WEBGPU_PREVIEW
        for (auto &target : Studio::targets) target.reset();
#endif
        if (EditorGraphics::UsesWebGPU())
            EditorGraphics::Shutdown();
        SaveScriptSession();
        m_panelMaximizer.Restore();
#endif
        SaveSceneCameraConfig();

        if (m_reloadBuildThread.joinable())
            m_reloadBuildThread.join();

        DestroyAssetPreviewCache();
        DestroyGameRenderTarget();
        DestroyGamePickingRenderTarget();
        DestroyPlayRenderTarget();
        ReleaseShaderGraphPreviews();
        DestroyRenderTarget(m_gameViewPostProcessTarget);
        DestroyRenderTarget(m_sceneThumbnailTarget);
        DestroyRenderTarget(m_animatorPreviewTarget);
        g_animatorGraphViewStates.clear();
        DestroyRenderTarget(m_playViewPostProcessTarget);
    }

    void Editor::LoadSceneCameraConfig()
    {
        const EditorConfig &config = Canis::GetEditorConfig();
        const EditorSceneCameraConfig *storedSceneCamera = FindSceneCameraConfig(config.sceneCameras, config.lastEditorScene);
        const EditorSceneCameraConfig sceneCamera = storedSceneCamera != nullptr ?
            *storedSceneCamera : MakeDefaultSceneCameraConfig(config.lastEditorScene);

        m_sceneCameraMode = static_cast<SceneCameraMode>(NormalizeSceneCameraModeSelection(sceneCamera.sceneCameraMode));
        m_editorCamera3DPosition = NormalizeFiniteVector3(sceneCamera.sceneCamera3DPosition, Vector3(0.0f, 2.0f, 8.0f));
        m_editorCamera3DYaw = std::isfinite(sceneCamera.sceneCamera3DYaw) ? sceneCamera.sceneCamera3DYaw : -90.0f;
        m_editorCamera3DPitch = NormalizeSceneCameraPitch(sceneCamera.sceneCamera3DPitch);
        m_editorCamera3DFovDegrees = NormalizeSceneCameraFov(sceneCamera.sceneCamera3DFovDegrees);
        m_editorCamera2DPosition = NormalizeFiniteVector2(sceneCamera.sceneCamera2DPosition, Vector2(0.0f));
        m_editorCamera2DScale = NormalizeSceneCamera2DScale(sceneCamera.sceneCamera2DScale);
        m_sceneCameraConfigDirty = false;
        m_sceneCameraConfigSaveDelay = 0.0f;
    }

    void Editor::SaveSceneCameraConfig()
    {
        EditorConfig &config = Canis::GetEditorConfig();
        SceneAssetHandle currentScene = config.lastEditorScene;
        if ((currentScene.Empty() || currentScene.path.empty()) && m_scene != nullptr)
            currentScene = MakeSceneAssetHandleFromPath(m_scene->GetPath());

        if (currentScene.Empty())
        {
            m_sceneCameraConfigDirty = false;
            m_sceneCameraConfigSaveDelay = 0.0f;
            return;
        }

        EditorSceneCameraConfig sceneCamera = {};
        sceneCamera.scene = currentScene;

        sceneCamera.sceneCameraMode = static_cast<int>(m_sceneCameraMode);
        if (sceneCamera.sceneCameraMode < 0 || sceneCamera.sceneCameraMode > 1)
            sceneCamera.sceneCameraMode = 0;

        sceneCamera.sceneCamera3DPosition = NormalizeFiniteVector3(m_editorCamera3DPosition, Vector3(0.0f, 2.0f, 8.0f));
        sceneCamera.sceneCamera3DYaw = std::isfinite(m_editorCamera3DYaw) ? m_editorCamera3DYaw : -90.0f;
        sceneCamera.sceneCamera3DPitch = NormalizeSceneCameraPitch(m_editorCamera3DPitch);
        sceneCamera.sceneCamera3DFovDegrees = NormalizeSceneCameraFov(m_editorCamera3DFovDegrees);
        sceneCamera.sceneCamera2DPosition = NormalizeFiniteVector2(m_editorCamera2DPosition, Vector2(0.0f));
        sceneCamera.sceneCamera2DScale = NormalizeSceneCamera2DScale(m_editorCamera2DScale);

        // Keep these mirrors around for old config files and any code that still
        // reads the fallback values directly.
        config.sceneCameraMode = sceneCamera.sceneCameraMode;
        config.sceneCamera3DPosition = sceneCamera.sceneCamera3DPosition;
        config.sceneCamera3DYaw = sceneCamera.sceneCamera3DYaw;
        config.sceneCamera3DPitch = sceneCamera.sceneCamera3DPitch;
        config.sceneCamera3DFovDegrees = sceneCamera.sceneCamera3DFovDegrees;
        config.sceneCamera2DPosition = sceneCamera.sceneCamera2DPosition;
        config.sceneCamera2DScale = sceneCamera.sceneCamera2DScale;

        bool changed = false;
        if (EditorSceneCameraConfig *storedSceneCamera = FindSceneCameraConfig(config.sceneCameras, currentScene))
        {
            if (!SceneCameraConfigEquals(*storedSceneCamera, sceneCamera))
            {
                *storedSceneCamera = sceneCamera;
                changed = true;
            }
        }
        else
        {
            config.sceneCameras.push_back(sceneCamera);
            changed = true;
        }

        if (changed)
            Canis::SaveEditorConfig();

        m_sceneCameraConfigDirty = false;
        m_sceneCameraConfigSaveDelay = 0.0f;
    }

    void Editor::MarkSceneCameraConfigDirty()
    {
        m_sceneCameraConfigDirty = true;
        m_sceneCameraConfigSaveDelay = 0.75f;
    }

    void Editor::UpdateSceneCameraConfigAutosave(float _deltaTime)
    {
        if (!m_sceneCameraConfigDirty)
            return;

        m_sceneCameraConfigSaveDelay -= std::max(_deltaTime, 0.0f);
        if (m_sceneCameraConfigSaveDelay <= 0.0f)
            SaveSceneCameraConfig();
    }

    bool Editor::SaveSceneTerrainAssets()
    {
        if (m_scene == nullptr)
            return false;

        bool succeeded = true;
        std::unordered_set<std::string> savedTerrainPaths = {};
        for (Entity *entity : m_scene->GetEntities())
        {
            if (entity == nullptr || !entity->HasComponent<Terrain>())
                continue;

            Terrain &terrainComponent = entity->GetComponent<Terrain>();
            const std::string terrainPath = AssetManager::ResolvePath(terrainComponent.terrain);
            if (terrainPath.empty() || !savedTerrainPaths.insert(terrainPath).second)
                continue;

            TerrainAsset *terrainAsset = AssetManager::GetTerrain(terrainPath);
            if (terrainAsset == nullptr)
            {
                Debug::Warning("Scene save skipped missing terrain asset '%s'.", terrainPath.c_str());
                succeeded = false;
                continue;
            }

            if (terrainAsset->Save(terrainPath))
            {
                RefreshMetaFileTimestamp(terrainPath);
            }
            else
            {
                Debug::Warning("Scene save failed to write terrain asset '%s'.", terrainPath.c_str());
                succeeded = false;
            }
        }
        return succeeded;
    }

    void Editor::BeginGameRender(Window* _window)
    {
#if CANIS_EDITOR
        int targetWidth = (m_gameViewportWidth > 0) ? m_gameViewportWidth : _window->GetWindowWidth();
        int targetHeight = (m_gameViewportHeight > 0) ? m_gameViewportHeight : _window->GetWindowHeight();

        EnsureGameRenderTarget(targetWidth, targetHeight);
        if (GraphicsBackend::webGPUOnly)
        {
            _window->SetRenderSize(targetWidth, targetHeight);
            return;
        }
        if (m_gameFramebuffer == 0)
            return;

        _window->SetRenderSize(targetWidth, targetHeight);

        glBindFramebuffer(GL_FRAMEBUFFER, m_gameFramebuffer);
        glViewport(0, 0, targetWidth, targetHeight);

        Color clear = _window->GetClearColor();
        glClearColor(clear.r, clear.g, clear.b, clear.a);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
#endif
    }

    void Editor::BeginPlayRender(Window* _window)
    {
#if CANIS_EDITOR
        int targetWidth = (m_playViewportWidth > 0) ? m_playViewportWidth : _window->GetWindowWidth();
        int targetHeight = (m_playViewportHeight > 0) ? m_playViewportHeight : _window->GetWindowHeight();

        EnsurePlayRenderTarget(targetWidth, targetHeight);
        if (GraphicsBackend::webGPUOnly)
        {
            _window->SetRenderSize(targetWidth, targetHeight);
            return;
        }
        if (m_playFramebuffer == 0)
            return;

        _window->SetRenderSize(targetWidth, targetHeight);

        glBindFramebuffer(GL_FRAMEBUFFER, m_playFramebuffer);
        glViewport(0, 0, targetWidth, targetHeight);

        Color clear = _window->GetClearColor();
        glClearColor(clear.r, clear.g, clear.b, clear.a);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
#endif
    }

    void Editor::EndGameRender(Window* _window)
    {
#if CANIS_EDITOR
        if (GraphicsBackend::webGPUOnly) return;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, _window->GetWindowWidth(), _window->GetWindowHeight());
#endif
    }

    void Editor::CacheSceneCameraFrameIfNeeded()
    {
#if CANIS_EDITOR
        if (m_scene == nullptr ||
            m_window == nullptr ||
            m_mode == EditorMode::HIDDEN)
            return;

        const std::filesystem::path cachePath = GetScenePreviewCachePath(m_scene->m_path);
        const std::string cachePathString = cachePath.generic_string();
        const bool sceneChanged = cachePathString != m_lastSceneCameraCachePath;
        const double nowSeconds = static_cast<double>(Time::TimeSinceLaunch()) / 1000.0;
        constexpr double cacheIntervalSeconds = 5.0;
        if (!sceneChanged &&
            m_lastSceneCameraCacheSeconds >= 0.0 &&
            (nowSeconds - m_lastSceneCameraCacheSeconds) < cacheIntervalSeconds)
        {
            return;
        }

        m_lastSceneCameraCacheSeconds = nowSeconds;
        m_lastSceneCameraCachePath = cachePathString;

        constexpr int thumbnailSize = 256;
#ifdef CANIS_WEBGPU_PREVIEW
        const auto *views = m_scene->GetRegistry().ctx().find<SceneGrid>();
        if (views && views->sceneImage)
        {
            // Reuse the live camera. A second render here would run systems
            // again and could replace the viewport's selection buffer.
            constexpr int stride = thumbnailSize * 4;
            std::vector<unsigned char> pixels(thumbnailSize * stride);
            if (!WebGPU::captureEditor(nullptr, views->sceneImage, thumbnailSize, thumbnailSize,
                                       pixels.data(), float(m_gameTextureWidth) / std::max(1, m_gameTextureHeight)))
                return;
            std::error_code error;
            std::filesystem::create_directories(cachePath.parent_path(), error);
            if (error || !stbi_write_png(cachePath.string().c_str(), thumbnailSize, thumbnailSize, 4,
                                         pixels.data() + (thumbnailSize-1)*stride, -stride))
                Debug::Warning("Could not save native Scene preview '%s'", cachePath.string().c_str());
            return;
        }
#endif
        EnsureRenderTarget(m_sceneThumbnailTarget, thumbnailSize, thumbnailSize);
        if (m_sceneThumbnailTarget.framebuffer == 0)
            return;

        const bool hadLastRenderCamera = m_scene->HasLastRenderCamera();
        const Matrix4 previousLastView = m_scene->GetLastRenderView();
        const Matrix4 previousLastProjection = m_scene->GetLastRenderProjection();
        const Vector3 previousLastCameraPosition = m_scene->GetLastRenderCameraPosition();
        const float previousLastNearClip = m_scene->GetLastRenderCameraNearClip();
        const float previousLastFarClip = m_scene->GetLastRenderCameraFarClip();

        const Matrix4 previousEditor3DView = m_scene->GetEditorCamera3DView();
        const Matrix4 previousEditor3DProjection = m_scene->GetEditorCamera3DProjection();
        const Matrix4 previousEditor2DMatrix = m_scene->GetEditorCamera2DMatrix();
        const Vector2 previousEditor2DPosition = m_scene->GetEditorCamera2DPosition();

        if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D)
        {
            const Matrix4 thumbnailProjection = glm::perspective(
                DEG2RAD * m_editorCamera3DFovDegrees,
                1.0f,
                0.05f,
                2000.0f);
            m_scene->SetEditorCamera3DOverride(previousEditor3DView, thumbnailProjection);
        }
        else
        {
            const float size = static_cast<float>(thumbnailSize);
            Matrix4 projection = glm::ortho(0.0f, size, 0.0f, size, 0.0f, 100.0f);
            Matrix4 view(1.0f);
            view = glm::translate(
                view,
                Vector3(
                    -m_editorCamera2DPosition.x + size * 0.5f,
                    -m_editorCamera2DPosition.y + size * 0.5f,
                    0.0f));
            view = glm::scale(view, Vector3(m_editorCamera2DScale, m_editorCamera2DScale, 0.0f));
            m_scene->SetEditorCamera2DOverride(projection * view, m_editorCamera2DPosition);
        }

        m_window->SetRenderSize(thumbnailSize, thumbnailSize);
        glBindFramebuffer(GL_FRAMEBUFFER, m_sceneThumbnailTarget.framebuffer);
        glViewport(0, 0, thumbnailSize, thumbnailSize);
        const Color clear = m_window->GetClearColor();
        glClearColor(clear.r, clear.g, clear.b, clear.a);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        m_scene->Render(0.0f);

        if (!WriteFramebufferToPng(
                m_sceneThumbnailTarget.framebuffer,
                thumbnailSize,
                thumbnailSize,
                cachePath))
        {
            Debug::Warning(
                "Failed to cache Scene camera image '%s'.",
                cachePath.string().c_str());
        }

        if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D)
            m_scene->SetEditorCamera3DOverride(previousEditor3DView, previousEditor3DProjection);
        else
            m_scene->SetEditorCamera2DOverride(previousEditor2DMatrix, previousEditor2DPosition);

        if (hadLastRenderCamera)
        {
            m_scene->SetLastRenderCamera(
                previousLastView,
                previousLastProjection,
                previousLastCameraPosition,
                previousLastNearClip,
                previousLastFarClip);
        }
        else
        {
            m_scene->ClearLastRenderCamera();
        }

        const int sceneWidth = std::max(1, m_gameTextureWidth);
        const int sceneHeight = std::max(1, m_gameTextureHeight);
        m_window->SetRenderSize(sceneWidth, sceneHeight);
        glBindFramebuffer(GL_FRAMEBUFFER, m_gameFramebuffer);
        glViewport(0, 0, sceneWidth, sceneHeight);
#endif
    }

    void Editor::Draw(Scene *_scene, Window *_window, App *_app, GameCodeObject *_gameSharedLib, float _deltaTime)
    {
#if CANIS_MCP
        Mcp::BeginFrame();
#endif
#if CANIS_EDITOR
        // if (GetProjectConfig().editor)
        //{
        const bool sceneChanged = m_scene != _scene;
        if (sceneChanged)
        {
            Debug::Log("new scene");
            m_hierarchyRootOrder.clear();
            m_animationRestoreBindings.clear();
            m_animationLightingPreview = {};
            m_animationPreviewTargetUUID = UUID(0);
            m_animationPreviewClipPath.clear();
        }
        m_app = _app;
        m_scene = _scene;
        m_window = _window;
        m_gameSharedLib = _gameSharedLib;
        m_gameInputWindowID = SDL_GetWindowID((SDL_Window *)m_window->GetSDLWindow());
        if (sceneChanged)
        {
            ResetSceneHistory();
            InitializeSceneTabs();
        }
        else if (m_sceneTabs.empty())
        {
            InitializeSceneTabs();
        }
        m_scene->GetRegistry().ctx().emplace<EnvironmentPreview>().Update(m_mode == EditorMode::EDIT, _deltaTime);
        PollAssetHotReload(_deltaTime);
        ProcessModelMaterialExportDialog();

        auto& grid = m_scene->GetRegistry().ctx().emplace<SceneGrid>();
        grid.spacing = m_mode == EditorMode::EDIT && !m_terrainToolEnabled &&
                       m_showBlockoutGrid && m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D
            ? std::max(0.01f, m_translationSnap) : 0.0f;

        if (m_mode == EditorMode::EDIT)
        {
            Entity* selectedEmitter = nullptr;
            const std::vector<Entity*>& entities = m_scene->GetEntities();
            if (m_selectedAssetPath.empty() &&
                m_index >= 0 &&
                m_index < static_cast<int>(entities.size()))
            {
                selectedEmitter = entities[m_index];
            }

            if (ParticleEmitterSystem* particleSystem = m_scene->GetSystem<ParticleEmitterSystem>())
                particleSystem->UpdateEditorPreview(m_scene->GetRegistry(), _deltaTime, selectedEmitter);

            // Navigation surfaces are visualized only in the editor Scene view.
            // A selected build-on-ready surface refreshes when its settings or
            // transform change, while the game view stays free of debug geometry.
            if (!m_terrainToolEnabled)
            {
                m_scene->ClearDebugGizmoLines();

                Entity* selectedSurface = nullptr;
                if (m_index >= 0 && m_index < static_cast<int>(entities.size()))
                {
                    Entity* selected = entities[m_index];
                    if (selected != nullptr &&
                        (selected->HasComponent<NavMeshSurface>() ||
                         selected->HasComponent<CloudNavSurface>()))
                        selectedSurface = selected;
                }
                if (selectedSurface != nullptr)
                {
                    if (NavMeshSystem* navMeshSystem = m_scene->GetSystem<NavMeshSystem>())
                    {
                        if (selectedSurface->HasComponent<NavMeshSurface>())
                        {
                            const NavMeshSurface& surface = selectedSurface->GetComponent<NavMeshSurface>();
                            if (surface.active && surface.buildOnReady && navMeshSystem->NeedsBuild(*selectedSurface))
                                (void)m_scene->BuildNavMesh(*selectedSurface);
                            navMeshSystem->DrawVisualization(m_scene->GetRegistry(), selectedSurface);
                        }
                    }
                    if (CloudNavSystem* cloudNavSystem = m_scene->GetSystem<CloudNavSystem>())
                    {
                        if (selectedSurface->HasComponent<CloudNavSurface>())
                        {
                            const CloudNavSurface& surface = selectedSurface->GetComponent<CloudNavSurface>();
                            if (surface.active && surface.buildOnReady && cloudNavSystem->NeedsBuild(*selectedSurface))
                                (void)m_scene->BuildCloudNav(*selectedSurface);
                            cloudNavSystem->DrawVisualization(m_scene->GetRegistry(), selectedSurface);
                        }
                    }
                }
            }
        }

        // Scene and Game are independent. A 2D Scene camera must not
        // switch the playing Game camera back to the authored renderer.
        grid.sceneImage = grid.gameImage = 0;
        if (!grid.initialized)
        {
            grid.initialized = true;
            if (EditorGraphics::UsesWebGPU()) grid.mode = SceneGrid::Mode::Materials;
            if (const auto *mode = std::getenv("CANIS_WEBGPU_VIEWPORT"))
            {
                if (!GraphicsBackend::webGPUOnly && std::string_view(mode) == "authored") grid.mode = SceneGrid::Mode::Authored;
                if (std::string_view(mode) == "materials") grid.mode = SceneGrid::Mode::Materials;
                if (std::string_view(mode) == "solid") grid.mode = SceneGrid::Mode::Solid;
                if (std::string_view(mode) == "normals") grid.mode = SceneGrid::Mode::Normals;
            }
        }
        grid.normals = grid.mode == SceneGrid::Mode::Normals;
        const bool nativeEditor = EditorGraphics::UsesWebGPU() && m_mode != EditorMode::HIDDEN &&
                                  (GraphicsBackend::webGPUOnly || m_app->GetVR() == nullptr);
        const bool canvasView = nativeEditor && m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D;
        const bool inspect = nativeEditor && (canvasView || grid.mode != SceneGrid::Mode::Authored);

        // The panels run the post passes later. Returns the first one left to them.
        const auto renderBeforePost = [&](int width, int height) {
            auto* renderer = m_scene->GetSystem<MeshRenderer3DSystem>();
            if (renderer) renderer->SetPostProcess(ScenePostProcess(*m_scene), width, height);
            m_scene->Render(_deltaTime, true);
            if (renderer) renderer->SetPostProcess(nullptr);
            return renderer ? renderer->GetPostProcessEnvironment().firstPass : 0;
        };

        // Pass 1: runtime/game camera (used by Game panel).
        m_scene->ClearEditorCameraOverrides();
        if (m_app->GetVR() == nullptr && m_panelMaximizer.ShouldRender("Game", m_showGamePanel))
        {
            RenderMetrics::Scope timing("Game viewport");
            grid.scenePass = false;
            grid.requested = inspect && (GraphicsBackend::webGPUOnly || m_mode == EditorMode::EDIT || grid.mode == SceneGrid::Mode::Materials);
            BeginPlayRender(m_window);
            m_playFirstPass = renderBeforePost(m_playTextureWidth, m_playTextureHeight);
            grid.requested = false;
#ifdef CANIS_WEBGPU_PREVIEW
            // Empty menu scenes may have neither a mesh renderer nor a canvas.
            if (inspect && !grid.gameImage && (GraphicsBackend::webGPUOnly || !m_scene->GetSystem<MeshRenderer3DSystem>()))
            {
                WebGPU::ViewportFrame frame;
                const auto clear = m_window->GetClearColor();
                frame.clear = {clear.r,clear.g,clear.b,1};
                grid.gameImage = WebGPU::drawViewport(false,m_playTextureWidth,m_playTextureHeight,frame);
            }
#endif
            m_playRenderProjection = m_scene->GetLastRenderProjection();
            m_playRenderView = m_scene->GetLastRenderView();
            EndGameRender(m_window);
        }

        // Pass 2: editor scene camera (used by Scene panel + gizmos).
        if (m_panelMaximizer.ShouldRender("Scene", m_showScenePanel)) {
            RenderMetrics::Scope timing("Scene viewport", true);
            ApplyInternalSceneCamera(_deltaTime);
            grid.scenePass = true;
            grid.requested = inspect;
            BeginGameRender(m_window);
#ifdef CANIS_WEBGPU_PREVIEW
            if (canvasView)
            {
                // The Scene canvas uses its own projection and render size.
                // Composite here while the camera override is still active.
                WebGPU::ViewportFrame frame;
                const auto clear = m_window->GetClearColor();
                frame.clear = {clear.r, clear.g, clear.b, 1};
                grid.sceneImage = WebGPU::drawViewport(true, m_gameTextureWidth, m_gameTextureHeight, frame);
                if (grid.sceneImage)
                    m_scene->CompositeScreenSpaceUI(0, m_gameTextureWidth, m_gameTextureHeight);
            }
            if (!grid.sceneImage)
#endif
                m_gameFirstPass = renderBeforePost(m_gameTextureWidth, m_gameTextureHeight);
            grid.requested = false;
            m_gameRenderProjection = m_scene->GetLastRenderProjection();
            m_gameRenderView = m_scene->GetLastRenderView();
            if (!grid.sceneImage && !GraphicsBackend::webGPUOnly)
            {
                RenderGameDebug();
                CacheSceneCameraFrameIfNeeded();
            }
            EndGameRender(m_window);
        }
        m_scene->ClearEditorCameraOverrides();
        UpdateSceneCameraConfigAutosave(_deltaTime);

        // Keep logical gameplay size set to Game panel size for scripts/input math between frames.
        const int gameplayWidth = (m_playViewportWidth > 0) ? m_playViewportWidth : m_window->GetWindowWidth();
        const int gameplayHeight = (m_playViewportHeight > 0) ? m_playViewportHeight : m_window->GetWindowHeight();
        m_window->SetRenderSize(gameplayWidth, gameplayHeight);

        BeginSceneHistoryFrame();
        UpdateEnvironmentBake();

        if (m_editorFontApplyQueued)
        {
            ApplyEditorFont(m_queuedEditorFontPath);
            m_editorFontApplyQueued = false;

            if (m_editorFontApplyShouldSaveConfig)
            {
                Canis::SaveEditorConfig();
                m_editorFontApplyShouldSaveConfig = false;
            }
        }

        // Gameplay owns editor input while relative mouse capture is active.
        // This prevents keyboard navigation and the invisible relative-mode
        // pointer from activating widgets behind the Game panel.
        ImGuiIO& captureIo = ImGui::GetIO();
        const bool gameplayOwnsEditorInput =
            m_mode == EditorMode::PLAY &&
            m_app->GetVR() == nullptr &&
            m_showGamePanel &&
            m_window != nullptr &&
            m_window->IsMouseLocked();
        if (gameplayOwnsEditorInput)
        {
            captureIo.ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
            captureIo.ConfigFlags |= ImGuiConfigFlags_NoMouse;
            captureIo.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
            captureIo.ClearInputKeys();
            captureIo.ClearInputMouse();
        }
        else
        {
            captureIo.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
            captureIo.ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
            captureIo.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        }

        const int uiFrameTiming=Profiler::Get().Begin("Editor UI frame setup",Profiler::Category::Editor,Profiler::Now());
        // Start the Dear ImGui frame
        EditorGraphics::NewFrame();
        if (gameplayOwnsEditorInput)
        {
            captureIo.ClearInputMouse();
            captureIo.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        }
        ImGui::NewFrame();
        // Native thumbnail capture uses ImGui GPU buffers allocated by NewFrame.
        if (grid.sceneImage) CacheSceneCameraFrameIfNeeded();
        Profiler::Get().End(uiFrameTiming,Profiler::Now());
        const int uiPanelTiming=Profiler::Get().Begin("Editor panels",Profiler::Category::Editor,Profiler::Now());
        const auto* panelViewport = ImGui::GetMainViewport();
        const float panelToolbarHeight = GetEditorToolbarHeight();
        const auto& panelToggle = m_scene->GetInputManager().EditorPanelToggle();
        m_panelMaximizer.Update(panelViewport->WorkPos.x, panelViewport->WorkPos.y + panelToolbarHeight,
            panelViewport->WorkSize.x, panelViewport->WorkSize.y - panelToolbarHeight, panelViewport->ID,
            !gameplayOwnsEditorInput && panelToggle.has_value(),
            panelToggle ? panelToggle->x : 0.f,panelToggle ? panelToggle->y : 0.f);
        DrawMainDockspace();

        bool refresh = false;
        if (m_showHierarchyPanel)
            refresh = DrawHierarchyPanel();
        if (m_showAnimationPanel)
            DrawAnimationWindow(_deltaTime);
        else
            RestoreAnimationPreviewState();
        if (m_showAnimatorPanel)
            DrawAnimatorWindow();
        if (m_showAssetsPanel || m_browser) UpdateAssetBrowser();
        if (m_showInspectorPanel)
            DrawInspectorPanel(refresh);
        if (m_showEnvironmentPanel)
            DrawEnvironment();
        if (m_showSystemsPanel)
            DrawSystemPanel();
        if (!Browser::dropped.empty()) m_showAssetsPanel = m_focusAssetsPanel = true;
        if (m_showAssetsPanel)
        {
            if (!m_browser) UpdateAssetBrowser();
            DrawAssetsPanel();
        }
        DrawSpriteEditor();
        if (m_showShaderGraphPanel)
            DrawShaderGraphWindow();
        FlushPendingShaderGraphEdits();
        DrawVfxGraphWindow(m_panelMaximizer);
        DrawDialogGraph(m_panelMaximizer);
        DrawMaterialDesigner(m_panelMaximizer);
        if (m_showScriptsPanel)
            DrawScriptsPanel();
#if CANIS_CSHARP
        if (!m_csharp)
        {
            m_csharp = m_app->GetCSharp();
            m_csharp->SetReloadOnSave(m_csharpReloadOnSave);
        }
        if (m_playPending)
        {
            if (m_mode != EditorMode::EDIT || !m_scene || m_scene->ScriptingEpoch() != m_pendingPlayEpoch)
            {
                m_playPending = false;
                m_playStatus.clear();
            }
            else if (m_csharp->HasBuildError() && !m_csharp->Busy())
            {
                m_playPending = false;
                m_playStatus = "C# build failed";
            }
            else if (m_csharp->ReadyToPlay())
            {
                StartPlayModeAt(m_pendingPlayHasPosition ? &m_pendingPlayPosition : nullptr);
            }
            else if (!m_csharp->Busy() && !m_csharp->ReloadOnSave())
            {
                // A Play-requested scan may discover edits after the button
                // handler returns. Manual reload still compiles them for Play.
                m_csharp->RequestBuild();
            }
        }
#endif
        TickScriptWorkspace();
        if (m_showScriptEditor)
            DrawScriptEditor();
        if (m_showProjectSettingsPanel)
            DrawProjectSettings();
        if (m_showInputActionsPanel && m_scene)
            DrawInputActionsEditor(m_scene->GetInputManager(), m_showInputActionsPanel, &m_panelMaximizer);
        if (m_showConsolePanel)
            DrawConsolePanel();
        if (m_showScenePanel)
            DrawSceneView();
        else
        {
            m_gameViewHovered = false;
            m_sceneViewClicked = false;
            m_sceneViewFocused = false;
        }

        if (m_showGamePanel)
            DrawGameView();
        else
        {
            m_playViewHovered = false;
            if (m_scene != nullptr)
                m_scene->GetInputManager().ClearGameMouseViewport();
        }

        UpdatePlayMouseCapture();
        DrawEditorPanel(); // draw last
        SyncPanelVisibility(false);
        ProcessQueuedPrefabRebuilds();
        UpdateTerrainBrush();

        if (!m_terrainToolEnabled && m_meshEditEntity == UUID(0))
        {
            if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D)
                SelectModel3D();
            else
                SelectSprite2D();
        }

        if (m_meshEditEntity == UUID(0) && m_sceneViewFocused && m_mode == EditorMode::EDIT && !ImGui::GetIO().WantTextInput && !ImGui::IsAnyItemActive())
        {
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_D, false))
                (void)DuplicateSelectedEntities();
            if (ImGui::IsKeyPressed(ImGuiKey_End, false))
                (void)DropSelectedEntitiesToFloor();
        }

        if (m_meshEditEntity == UUID(0)) (void)HandleSceneViewDeleteShortcut();
        EndSceneHistoryFrame();

        // find camera and verfy target entity
        m_debugDraw = DebugDraw::NONE;
        Camera2D *camera2D = nullptr;

        if (m_index > -1 && m_index < m_scene->GetEntities().size() && m_scene->GetEntities()[m_index] != nullptr)
        {
            Entity &entity = *m_scene->GetEntities()[m_index];

            std::vector<Entity *> &entities = m_scene->GetEntities();

            for (Entity *entity : entities)
            {
                if (entity == nullptr)
                    continue;

                Camera2D *camera = (entity != nullptr && entity->HasComponent<Camera2D>() ? &entity->GetComponent<Camera2D>() : nullptr);

                if (camera == nullptr)
                    continue;

                camera2D = camera;
            }

            if (entity.HasComponent<RectLayout>() && camera2D)
            {
                m_debugDraw = DebugDraw::RECT;
            }
        }

        Profiler::Get().End(uiPanelTiming,Profiler::Now());
        // rendering
        m_panelMaximizer.Finish();
        ImGui::Render();
        {
        RenderMetrics::Scope timing("Editor UI", true);
        EditorGraphics::Render();
        }

        ImGuiIO &io = ImGui::GetIO();
        (void)io;

        // Update and Render additional Platform Windows
        // (Platform functions may change the current OpenGL context, so we save/restore it to make it easier to paste this code elsewhere.
        //  For this specific demo app we could also call SDL_GL_MakeCurrent(window, gl_context) directly)
        if (!EditorGraphics::UsesWebGPU() && (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable))
        {
            Profiler::Scope platformTiming("Editor platform windows",Profiler::Category::Editor);
            SDL_Window *backup_current_window = SDL_GL_GetCurrentWindow();
            SDL_GLContext backup_current_context = SDL_GL_GetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            SDL_GL_MakeCurrent(backup_current_window, backup_current_context);
        }

#endif
    }

    void EditorWorkspace::ApplyTheme(int theme, float scale)
    {
        ApplyEditorThemeStyle(theme, scale);
        ImGui::GetStyle().FontScaleDpi = scale;
        auto &io = ImGui::GetIO();
        io.ConfigDpiScaleFonts = true;
        io.ConfigDpiScaleViewports = true;
    }

    void EditorWorkspace::ConfigureIO(const char* iniPath)
    {
        auto &io = ImGui::GetIO();
        io.IniFilename = iniPath;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad |
                          ImGuiConfigFlags_DockingEnable;
        io.ConfigWindowsMoveFromTitleBarOnly = true;
        io.ConfigFlags &= ~ImGuiConfigFlags_ViewportsEnable;
    }

    float EditorWorkspace::ToolbarHeight() { return GetEditorToolbarHeight(); }

    void EditorWorkspace::BeginToolbar()
    {
        const auto* viewport = ImGui::GetMainViewport();
        const float toolbarHeight = GetEditorToolbarHeight();
        ImGuiWindowFlags toolbarFlags = ImGuiWindowFlags_NoTitleBar
            | ImGuiWindowFlags_NoCollapse
            | ImGuiWindowFlags_NoResize
            | ImGuiWindowFlags_NoMove
            | ImGuiWindowFlags_NoDocking
            | ImGuiWindowFlags_NoSavedSettings
            | ImGuiWindowFlags_NoNavFocus;
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x, toolbarHeight));
        ImGui::SetNextWindowViewport(viewport->ID);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleColor(
            ImGuiCol_WindowBg,
            ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg));
        ImGui::Begin("##EditorToolbar", nullptr, toolbarFlags);
        ImGui::PopStyleColor();
        ImGui::PopStyleVar(2);

    }

    void Editor::DrawMainDockspace()
    {
        m_mainDockspaceID = EditorWorkspace::Dockspace();
    }

    unsigned int EditorWorkspace::Dockspace(const char* profile, const Layout& initialize, bool reset)
    {
        ImGuiDockNodeFlags dockspaceFlags = ImGuiDockNodeFlags_None;
        ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoDocking;

        const ImGuiViewport *viewport = ImGui::GetMainViewport();
        ImVec2 dockspacePos = viewport->WorkPos;
        ImVec2 dockspaceSize = viewport->WorkSize;
        const float toolbarHeight = GetEditorToolbarHeight();
        dockspacePos.y += toolbarHeight;
        dockspaceSize.y = std::max(0.0f, dockspaceSize.y - toolbarHeight);
        ImGui::SetNextWindowPos(dockspacePos);
        ImGui::SetNextWindowSize(dockspaceSize);
        ImGui::SetNextWindowViewport(viewport->ID);

        windowFlags |= ImGuiWindowFlags_NoTitleBar;
        windowFlags |= ImGuiWindowFlags_NoCollapse;
        windowFlags |= ImGuiWindowFlags_NoResize;
        windowFlags |= ImGuiWindowFlags_NoMove;
        windowFlags |= ImGuiWindowFlags_NoBringToFrontOnFocus;
        windowFlags |= ImGuiWindowFlags_NoNavFocus;

        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::Begin("MainDockspace", nullptr, windowFlags);
        ImGui::PopStyleVar(3);

        const auto id = ImGui::GetID(profile);
        if (initialize && (reset || !ImGui::DockBuilderGetNode(id)))
        {
            ImGui::DockBuilderRemoveNode(id);
            ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
            ImGui::DockBuilderSetNodeSize(id, dockspaceSize);
            initialize(id, dockspaceSize.x, dockspaceSize.y);
            ImGui::DockBuilderFinish(id);
        }
        ImGui::DockSpace(id, ImVec2(0.0f, 0.0f), dockspaceFlags);
        ImGui::End();
        return id;
    }

    void Editor::ApplyInternalSceneCamera(float _deltaTime)
    {
        (void)_deltaTime;

        if (m_scene == nullptr || m_window == nullptr)
            return;

        m_scene->ClearEditorCameraOverrides();

        // Scene view should always use the editor camera.
        // Game panel already renders with runtime/game cameras in pass 1.
        if (m_mode == EditorMode::HIDDEN)
            return;

        const Vector3 previousCamera3DPosition = m_editorCamera3DPosition;
        const float previousCamera3DYaw = m_editorCamera3DYaw;
        const float previousCamera3DPitch = m_editorCamera3DPitch;
        const Vector2 previousCamera2DPosition = m_editorCamera2DPosition;
        const float previousCamera2DScale = m_editorCamera2DScale;

        InputManager& input = m_scene->GetInputManager();
        // Gameplay mouse events are scoped to the Game viewport. Scene navigation
        // must use the unfiltered editor mouse stream or right-drag is discarded
        // whenever the cursor is over the Scene viewport.
        const bool rightClickNavigation =
            m_gameViewHovered && m_meshOperation == 0 && input.GetUnfilteredRightClick();
        const Vector2 sceneMouseRel = input.GetUnfilteredMouseDelta();

        const int renderWidth = std::max(1, (m_gameViewportWidth > 0) ? m_gameViewportWidth : m_window->GetWindowWidth());
        const int renderHeight = std::max(1, (m_gameViewportHeight > 0) ? m_gameViewportHeight : m_window->GetWindowHeight());

        if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D)
        {
            if (rightClickNavigation)
            {
                m_editorCamera3DYaw += sceneMouseRel.x * m_editorCamera3DLookSensitivity;
                m_editorCamera3DPitch -= sceneMouseRel.y * m_editorCamera3DLookSensitivity;
                m_editorCamera3DPitch = std::clamp(m_editorCamera3DPitch, -89.0f, 89.0f);
            }

            const float yaw = DEG2RAD * m_editorCamera3DYaw;
            const float pitch = DEG2RAD * m_editorCamera3DPitch;

            Vector3 forward = Vector3(
                std::cos(pitch) * std::cos(yaw),
                std::sin(pitch),
                std::cos(pitch) * std::sin(yaw));
            forward = glm::normalize(forward);

            const Vector3 worldUp = Vector3(0.0f, 1.0f, 0.0f);
            Vector3 right = glm::normalize(glm::cross(forward, worldUp));
            Vector3 up = glm::normalize(glm::cross(right, forward));

            if (rightClickNavigation)
            {
                Vector3 movement(0.0f);
                if (input.GetKey(Canis::Key::W)) movement += forward;
                if (input.GetKey(Canis::Key::S)) movement -= forward;
                if (input.GetKey(Canis::Key::A)) movement -= right;
                if (input.GetKey(Canis::Key::D)) movement += right;
                if (input.GetKey(Canis::Key::Q)) movement -= worldUp;
                if (input.GetKey(Canis::Key::E)) movement += worldUp;

                float selectionSpeedScale = 1.0f;
                const auto &entities = m_scene->GetEntities();
                if (glm::dot(movement, movement) > 0.000001f && m_selectedAssetPath.empty() &&
                    !m_selectedEntityUUIDs.empty() && m_index >= 0 && m_index < static_cast<int>(entities.size()))
                {
                    Entity *selected = entities[m_index];
                    if (selected != nullptr && selected->HasComponent<Transform>())
                    {
                        float distance = std::numeric_limits<float>::infinity();
                        AccumulateSelectionSurfaceDistance(selected, m_editorCamera3DPosition, distance);
                        if (!std::isfinite(distance))
                            distance = glm::distance(m_editorCamera3DPosition, selected->GetComponent<Transform>().GetGlobalPosition());
                        selectionSpeedScale = EditorCameraSelectionSpeedScale(distance);
                    }
                }

                float moveSpeed = m_editorCamera3DMoveSpeed * selectionSpeedScale * Time::UnscaledDeltaTime();
                if (input.GetKey(Canis::Key::LSHIFT) || input.GetKey(Canis::Key::RSHIFT))
                    moveSpeed *= 3.0f;

                if (glm::dot(movement, movement) > 0.000001f)
                    m_editorCamera3DPosition += glm::normalize(movement) * moveSpeed;
            }

            const Matrix4 view = glm::lookAt(m_editorCamera3DPosition, m_editorCamera3DPosition + forward, up);
            const float aspect = static_cast<float>(renderWidth) / static_cast<float>(renderHeight);
            const Matrix4 projection = glm::perspective(DEG2RAD * m_editorCamera3DFovDegrees, aspect, 0.05f, 2000.0f);

            m_scene->SetEditorCamera3DOverride(view, projection);
            if (std::getenv("CANIS_PREVIEW_TRACE"))
            {
                const auto& preview = m_scene->GetRegistry().ctx().emplace<EnvironmentPreview>();
                static int frames = 0;
                if (frames++ % 600 == 0)
                    Debug::Log("Scene preview %dx%d eye=(%.7g,%.7g,%.7g) yaw=%.7g pitch=%.7g fov=%.7g time=%.3f",
                        renderWidth, renderHeight, m_editorCamera3DPosition.x, m_editorCamera3DPosition.y,
                        m_editorCamera3DPosition.z, m_editorCamera3DYaw, m_editorCamera3DPitch,
                        m_editorCamera3DFovDegrees, preview.time);
            }
        }
        else
        {
            if (rightClickNavigation)
            {
                m_editorCamera2DPosition.x -= sceneMouseRel.x;
                m_editorCamera2DPosition.y += sceneMouseRel.y;
            }

            Matrix4 projection = glm::ortho(0.0f, static_cast<float>(renderWidth), 0.0f,
                                            static_cast<float>(renderHeight), -100.0f, 100.0f);
            Matrix4 view = Matrix4(1.0f);
            view = glm::translate(view, Vector3(-m_editorCamera2DPosition.x + renderWidth * 0.5f,
                                                -m_editorCamera2DPosition.y + renderHeight * 0.5f, 0.0f));
            view = glm::scale(view, Vector3(m_editorCamera2DScale, m_editorCamera2DScale, 1.0f));
            m_scene->SetEditorCamera2DOverride(projection * view, m_editorCamera2DPosition);
        }

        if (!NearlyEqual(previousCamera3DPosition, m_editorCamera3DPosition) ||
            !NearlyEqual(previousCamera3DYaw, m_editorCamera3DYaw) ||
            !NearlyEqual(previousCamera3DPitch, m_editorCamera3DPitch) ||
            !NearlyEqual(previousCamera2DPosition, m_editorCamera2DPosition) ||
            !NearlyEqual(previousCamera2DScale, m_editorCamera2DScale))
        {
            MarkSceneCameraConfigDirty();
        }
    }

    void Editor::RenderGameDebug()
    {
#if CANIS_EDITOR
        if (!m_scene)
            return;

        Camera2D *camera2D = nullptr;
        std::vector<Entity *> &entities = m_scene->GetEntities();

        for (Entity *entity : entities)
        {
            if (entity == nullptr)
                continue;

            Camera2D *camera = (entity != nullptr && entity->HasComponent<Camera2D>() ? &entity->GetComponent<Camera2D>() : nullptr);
            if (camera)
            {
                camera2D = camera;
                break;
            }
        }

        if (!camera2D)
            return;

        DrawSelectionMouseDebug(camera2D);

        if (m_index >= 0 && m_index < m_scene->GetEntities().size() && m_scene->GetEntities()[m_index] != nullptr)
        {
            Entity &selected = *m_scene->GetEntities()[m_index];
            if (selected.HasComponent<RectLayout>())
                DrawBoundingBox(camera2D);
        }
        
        //ImGui::Render();
        //ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
#endif
    }

    void Editor::StopPlayMode()
    {
        if (m_mode != EditorMode::PLAY && m_mode != EditorMode::PAUSE)
            return;

        ReleasePlayMouseCapture();

        AudioManager::StopMusic();
        AudioManager::StopAllSounds();

        if (!g_lastPlaySceneNode || m_scene == nullptr || m_app == nullptr)
            return;

        m_stopPlayModeRequested = false;
        Time::SetTargetFPS(Canis::GetProjectConfig().frameLimitEditor + 0.0f);
        Time::SetTimeScale(1.0f);
        m_scene->SetPaused(false);
        m_mode = EditorMode::EDIT;
        m_scene->Unload();
        m_app->RequestStopEditorVR();
        m_scene->m_path = g_lastPlayScenePath;
        m_scene->LoadSceneNode(g_lastPlaySceneNode);
        ResetSceneHistory();
    }

    void Editor::ReleasePlayMouseCapture()
    {
        m_playMouseCaptured = false;

        if (m_window != nullptr && m_window->IsMouseLocked())
            m_window->LockMouse(false);
    }

    void Editor::UpdatePlayMouseCapture()
    {
        if (m_window == nullptr)
            return;

        if (m_app != nullptr && m_app->GetVR() != nullptr)
        {
            ReleasePlayMouseCapture();
            return;
        }

        if (m_mode != EditorMode::PLAY || !m_showGamePanel)
        {
            ReleasePlayMouseCapture();
            return;
        }

        if (!m_window->IsMouseLocked())
        {
            m_playMouseCaptured = false;
            return;
        }

        m_playMouseCaptured = true;
        m_window->RefreshMouseLock();
    }

    void Editor::ResetVertexSnapDrag()
    {
        m_vertexSnapDragActive = false;
        m_vertexSnapAxesMask = 0;
        m_vertexSnapDragDirection = Vector3(0.0f);
    }

    bool Editor::TryApplyVertexSnap(Entity *_selected, const Matrix4 &_selectedWorldMatrix, Vector3 &_worldPosition, const Vector3 &_dragDelta)
    {
        if (_selected == nullptr || m_scene == nullptr)
            return false;

        static constexpr std::size_t kMaxSnapVerticesPerModel = 1024u;
        static constexpr std::size_t kMaxSnapPairChecks = 2000000u;
        static constexpr float kMaxSnapDistance = 0.75f;

        const float maxDragComponent = std::max({ std::abs(_dragDelta.x), std::abs(_dragDelta.y), std::abs(_dragDelta.z) });
        if (maxDragComponent <= 0.00001f)
            return false;

        const float axisThreshold = std::max(0.0005f, maxDragComponent * 0.15f);
        const int detectedAxesMask =
            (std::abs(_dragDelta.x) >= axisThreshold ? 1 : 0) |
            (std::abs(_dragDelta.y) >= axisThreshold ? 2 : 0) |
            (std::abs(_dragDelta.z) >= axisThreshold ? 4 : 0);
        if (detectedAxesMask == 0)
            return false;

        if (!m_vertexSnapDragActive)
        {
            m_vertexSnapDragActive = true;
            m_vertexSnapAxesMask = detectedAxesMask;
            m_vertexSnapDragDirection = Vector3(
                (detectedAxesMask & 1) != 0 ? (_dragDelta.x < 0.0f ? -1.0f : 1.0f) : 0.0f,
                (detectedAxesMask & 2) != 0 ? (_dragDelta.y < 0.0f ? -1.0f : 1.0f) : 0.0f,
                (detectedAxesMask & 4) != 0 ? (_dragDelta.z < 0.0f ? -1.0f : 1.0f) : 0.0f);
        }

        const int axesMask = (m_vertexSnapAxesMask != 0) ? m_vertexSnapAxesMask : detectedAxesMask;
        const bool useX = (axesMask & 1) != 0;
        const bool useY = (axesMask & 2) != 0;
        const bool useZ = (axesMask & 4) != 0;
        const int activeAxisCount = (useX ? 1 : 0) + (useY ? 1 : 0) + (useZ ? 1 : 0);
        auto lockedDirection = [&](int _axis) -> float
        {
            const float direction = m_vertexSnapDragDirection[_axis];
            if (direction != 0.0f)
                return direction < 0.0f ? -1.0f : 1.0f;

            return _dragDelta[_axis] < 0.0f ? -1.0f : 1.0f;
        };

        if (activeAxisCount == 1)
        {
            const int axis = useX ? 0 : (useY ? 1 : 2);
            static constexpr float kBoundsOverlapPadding = 0.05f;
            static constexpr float kOppositeFaceTolerance = 0.05f;

            Vector3 selectedMin(0.0f);
            Vector3 selectedMax(0.0f);
            if (BuildEntityModelWorldBounds(_selected, _selectedWorldMatrix, selectedMin, selectedMax))
            {
                const float direction = lockedDirection(axis);
                const bool movingNegative = direction < 0.0f;
                float bestDistance = kMaxSnapDistance;
                float bestAxisDelta = 0.0f;
                bool foundBoundsSnap = false;

                for (Entity *target : m_scene->GetEntities())
                {
                    if (target == nullptr || target == _selected || !target->HasComponents<Transform, Model>())
                        continue;

                    Vector3 targetMin(0.0f);
                    Vector3 targetMax(0.0f);
                    Transform &targetTransform = target->GetComponent<Transform>();
                    if (!targetTransform.IsActiveInHierarchy())
                        continue;

                    const Matrix4 targetMatrix = targetTransform.GetModelMatrix();
                    if (!BuildEntityModelWorldBounds(target, targetMatrix, targetMin, targetMax))
                        continue;

                    bool overlapsInactiveAxes = true;
                    for (int inactiveAxis = 0; inactiveAxis < 3; ++inactiveAxis)
                    {
                        if (inactiveAxis == axis)
                            continue;

                        if (!RangesOverlap(
                            selectedMin[inactiveAxis],
                            selectedMax[inactiveAxis],
                            targetMin[inactiveAxis],
                            targetMax[inactiveAxis],
                            kBoundsOverlapPadding))
                        {
                            overlapsInactiveAxes = false;
                            break;
                        }
                    }

                    if (!overlapsInactiveAxes)
                        continue;

                    const float selectedSurface = movingNegative ? selectedMin[axis] : selectedMax[axis];
                    const float targetSurface = movingNegative ? targetMax[axis] : targetMin[axis];
                    const float axisDelta = targetSurface - selectedSurface;
                    if (axisDelta * direction < -kOppositeFaceTolerance)
                        continue;

                    const float distance = std::abs(axisDelta);
                    if (distance < bestDistance)
                    {
                        bestDistance = distance;
                        bestAxisDelta = axisDelta;
                        foundBoundsSnap = true;
                    }
                }

                if (foundBoundsSnap)
                {
                    _worldPosition[axis] += bestAxisDelta;
                    return true;
                }
            }
        }

        std::vector<Vector3> selectedVertices = {};
        if (!BuildEntityModelWorldVertices(_selected, _selectedWorldMatrix, selectedVertices, kMaxSnapVerticesPerModel))
            return false;

        float bestDistanceSquared = kMaxSnapDistance * kMaxSnapDistance;
        Vector3 bestConstrainedDelta = Vector3(0.0f);
        bool found = false;

        std::vector<Entity *> &entities = m_scene->GetEntities();
        for (Entity *target : entities)
        {
            if (target == nullptr || target == _selected || !target->HasComponents<Transform, Model>())
                continue;

            std::vector<Vector3> targetVertices = {};
            Transform &targetTransform = target->GetComponent<Transform>();
            if (!targetTransform.IsActiveInHierarchy())
                continue;

            const Matrix4 targetMatrix = targetTransform.GetModelMatrix();
            if (!BuildEntityModelWorldVertices(target, targetMatrix, targetVertices, kMaxSnapVerticesPerModel))
                continue;

            if (selectedVertices.size() * targetVertices.size() > kMaxSnapPairChecks)
                continue;

            for (const Vector3 &selectedVertex : selectedVertices)
            {
                for (const Vector3 &targetVertex : targetVertices)
                {
                    const Vector3 delta = targetVertex - selectedVertex;
                    const Vector3 constrainedDelta(
                        useX ? delta.x : 0.0f,
                        useY ? delta.y : 0.0f,
                        useZ ? delta.z : 0.0f);
                    const float distanceSquared = glm::dot(constrainedDelta, constrainedDelta);
                    if (distanceSquared < bestDistanceSquared)
                    {
                        bestDistanceSquared = distanceSquared;
                        bestConstrainedDelta = constrainedDelta;
                        found = true;
                    }
                }
            }
        }

        if (!found)
            return false;

        if (glm::dot(bestConstrainedDelta, bestConstrainedDelta) <= 0.0000001f)
            return false;

        _worldPosition += bestConstrainedDelta;
        return true;
    }

    void Editor::PrimeAssetHotReloadState()
    {
        if(m_assetHotReloadScan.valid()) { m_assetHotReloadScan.wait();m_assetHotReloadScan={}; }
        m_assetHotReloadWriteTimes.clear();
        m_pendingHotReloadAssets.clear();
        m_assetHotReloadPollTimer = 0.0f;

        m_assetHotReloadSnapshot=ReadAssetDirectorySnapshot("assets");
        m_assetPaths = m_assetHotReloadSnapshot->paths;
        for (const std::string &path : m_assetPaths)
        {
            if (!IsHotReloadEligibleAsset(path))
                continue;

            m_assetHotReloadWriteTimes[path] = m_assetHotReloadSnapshot->writeTimes.at(path);
        }
    }

    void Editor::PollAssetHotReload(float _deltaTime)
    {
        Profiler::Scope timing("Editor asset hot reload", Profiler::Category::Editor);
        if (!m_hotReloadAssets)
            return;

        for (auto it = m_pendingHotReloadAssets.begin(); it != m_pendingHotReloadAssets.end();)
        {
            std::error_code ec;
            const auto currentWriteTime = std::filesystem::last_write_time(it->first, ec);
            if (ec)
            {
                it = m_pendingHotReloadAssets.erase(it);
                continue;
            }

            if (currentWriteTime != it->second.writeTime)
            {
                it->second.writeTime = currentWriteTime;
                it->second.debounceSeconds = 0.35f;
                ++it;
                continue;
            }

            it->second.debounceSeconds -= std::max(0.0f, _deltaTime);
            if (it->second.debounceSeconds > 0.0f)
            {
                ++it;
                continue;
            }

            const std::string path = it->first;
            const bool reloaded = AssetManager::ReloadAsset(path);
            if (reloaded)
            {
                RefreshMetaFileTimestamp(path);
                Debug::Log("Hot reloaded asset: %s", path.c_str());
            }
            else
            {
                Debug::Warning("Failed to hot reload asset: %s", path.c_str());
            }

            m_assetHotReloadWriteTimes[path] = currentWriteTime;
            it = m_pendingHotReloadAssets.erase(it);
        }

        if(m_assetHotReloadScan.valid() &&
           m_assetHotReloadScan.wait_for(std::chrono::seconds(0))==std::future_status::ready)
        {
            try
            {
                auto snapshot=m_assetHotReloadScan.get();
                if(!snapshot->added.empty() || !snapshot->removed.empty())m_assetPaths=snapshot->paths;
                // Eligibility/metadata registration and actual asset reloads stay on
                // the editor thread. Unchanged assets need no main-thread work.
                for(const auto& path:snapshot->added)
                    if(IsHotReloadEligibleAsset(path))m_assetHotReloadWriteTimes[path]=snapshot->writeTimes.at(path);
                for(const auto& path:snapshot->changed)
                    if(m_assetHotReloadWriteTimes.contains(path))
                    {
                        PendingHotReloadAsset pending={};
                        pending.writeTime=snapshot->writeTimes.at(path);pending.debounceSeconds=.35f;
                        m_pendingHotReloadAssets[path]=pending;
                    }
                for(const auto& path:snapshot->removed)
                {
                    m_assetHotReloadWriteTimes.erase(path);m_pendingHotReloadAssets.erase(path);
                }
                m_assetHotReloadSnapshot=std::move(snapshot);
            }
            catch(const std::exception& error) { Debug::Warning("Asset watcher: %s",error.what()); }
        }
        m_assetHotReloadPollTimer -= std::max(0.0f, _deltaTime);
        if(m_assetHotReloadPollTimer<=0 && !m_assetHotReloadScan.valid())
        {
            m_assetHotReloadPollTimer=.5f;
            m_assetHotReloadScan=std::async(std::launch::async,ReadAssetDirectorySnapshot,
                                          std::string("assets"),m_assetHotReloadSnapshot);
        }
    }

    void Editor::RequestModelMaterialExport(const std::string &_modelPath)
    {
        if (m_window == nullptr)
            return;

        {
            std::lock_guard<std::mutex> lock(m_modelMaterialExportDialog.mutex);
            if (m_modelMaterialExportDialog.active)
            {
                Debug::Warning("A model material export folder picker is already open.");
                return;
            }

            namespace fs = std::filesystem;
            fs::path modelPath(_modelPath);
            if (!modelPath.is_absolute())
                modelPath = fs::absolute(modelPath);

            m_modelMaterialExportDialog.modelPath = _modelPath;
            m_modelMaterialExportDialog.defaultLocation = modelPath.parent_path().string();
            m_modelMaterialExportDialog.selectedFolder.clear();
            m_modelMaterialExportDialog.error.clear();
            m_modelMaterialExportDialog.pending = false;
            m_modelMaterialExportDialog.canceled = false;
            m_modelMaterialExportDialog.active = true;
        }

        auto onFolderSelected = [](void *_userdata, const char * const *_filelist, int)
        {
            ModelMaterialExportDialogState *dialog = static_cast<ModelMaterialExportDialogState*>(_userdata);
            if (dialog == nullptr)
                return;

            std::lock_guard<std::mutex> lock(dialog->mutex);
            dialog->selectedFolder.clear();
            dialog->error.clear();
            dialog->canceled = false;
            dialog->pending = true;
            dialog->active = false;

            if (_filelist == nullptr)
            {
                dialog->error = SDL_GetError();
                if (dialog->error.empty())
                    dialog->error = "Could not open folder dialog.";
                return;
            }

            if (_filelist[0] == nullptr)
            {
                dialog->canceled = true;
                return;
            }

            dialog->selectedFolder = _filelist[0];
        };

        std::string defaultLocationStorage;
        {
            std::lock_guard<std::mutex> lock(m_modelMaterialExportDialog.mutex);
            defaultLocationStorage = m_modelMaterialExportDialog.defaultLocation;
        }
        const char *defaultLocation = defaultLocationStorage.empty() ? nullptr : defaultLocationStorage.c_str();

        SDL_ShowOpenFolderDialog(
            onFolderSelected,
            &m_modelMaterialExportDialog,
            static_cast<SDL_Window*>(m_window->GetSDLWindow()),
            defaultLocation,
            false);
    }

    void Editor::ProcessModelMaterialExportDialog()
    {
        std::string modelPath;
        std::string selectedFolder;
        std::string error;
        bool pending = false;
        bool canceled = false;

        {
            std::lock_guard<std::mutex> lock(m_modelMaterialExportDialog.mutex);
            pending = m_modelMaterialExportDialog.pending;
            if (!pending)
                return;

            modelPath = m_modelMaterialExportDialog.modelPath;
            selectedFolder = m_modelMaterialExportDialog.selectedFolder;
            error = m_modelMaterialExportDialog.error;
            canceled = m_modelMaterialExportDialog.canceled;

            m_modelMaterialExportDialog.pending = false;
            m_modelMaterialExportDialog.modelPath.clear();
            m_modelMaterialExportDialog.selectedFolder.clear();
            m_modelMaterialExportDialog.error.clear();
            m_modelMaterialExportDialog.canceled = false;
        }

        if (!error.empty())
        {
            Debug::Warning("Model material export failed: %s", error.c_str());
            return;
        }

        if (canceled || selectedFolder.empty())
            return;

        const ModelMaterialExportResult result = ExportModelMaterialsAndTextures(modelPath, selectedFolder);
        if (!result.error.empty())
        {
            Debug::Warning("Model material export failed: %s", result.error.c_str());
            return;
        }

        Debug::Log(
            "Exported %d material(s) and %d texture(s) from '%s' to '%s'.",
            result.materialCount,
            result.textureCount,
            modelPath.c_str(),
            selectedFolder.c_str());

        m_assetPaths = FindFilesInFolder("assets", "");
    }

    bool Editor::CanTrackSceneHistory() const
    {
        return m_scene != nullptr &&
            m_mode == EditorMode::EDIT &&
            !m_sceneHistoryRestoring;
    }

    Editor::SceneHistoryState Editor::CaptureSceneHistoryState() const
    {
        SceneHistoryState state = {};
        if (m_scene == nullptr)
            return state;

        YAML::Emitter out;
        out << m_scene->EncodeScene();
        state.sceneYaml = out.c_str();
        state.hierarchyRootOrder = m_hierarchyRootOrder;
        state.terrainAssets = CaptureTerrainAssetHistory();
        state.meshEntity = m_meshEditEntity;
        state.meshSelectionMode = m_meshSelectMode;
        state.meshSelection = m_meshSelection;

        const std::vector<Entity*> &entities = m_scene->GetEntities();
        if (m_index >= 0 && m_index < static_cast<int>(entities.size()) && entities[m_index] != nullptr)
            state.selectedEntityUUID = entities[m_index]->GetUUID();
        state.selectedEntityUUIDs = m_selectedEntityUUIDs;

        return state;
    }

    std::vector<Editor::SceneHistoryState::TerrainAssetSnapshot> Editor::CaptureTerrainAssetHistory() const
    {
        std::vector<SceneHistoryState::TerrainAssetSnapshot> snapshots = {};
        if (m_scene == nullptr)
            return snapshots;

        std::unordered_set<std::string> capturedPaths = {};
        for (Entity *entity : m_scene->GetEntities())
        {
            if (entity == nullptr || !entity->HasComponent<Terrain>())
                continue;

            const std::string terrainPath = AssetManager::ResolvePath(entity->GetComponent<Terrain>().terrain);
            if (terrainPath.empty() || !capturedPaths.insert(terrainPath).second)
                continue;

            TerrainAsset *asset = AssetManager::GetTerrain(terrainPath);
            if (asset == nullptr)
                continue;

            SceneHistoryState::TerrainAssetSnapshot snapshot = {};
            snapshot.path = terrainPath;
            snapshot.version = asset->version;
            snapshot.size = asset->size;
            snapshot.cellSize = asset->cellSize;
            snapshot.heights = asset->heights;
            snapshot.layers.reserve(TerrainAsset::MaxLayers);
            for (int i = 0; i < TerrainAsset::MaxLayers; ++i)
                snapshot.layers.push_back(asset->layers[i]);
            snapshot.materialUUID = asset->materialUUID;
            snapshot.materialPath = asset->materialPath;
            snapshot.selectedTool = asset->selectedTool;
            snapshot.selectedLayer = asset->selectedLayer;
            snapshot.brushRadius = asset->brushRadius;
            snapshot.brushStrength = asset->brushStrength;
            snapshot.flattenHeight = asset->flattenHeight;
            snapshot.splatmapWidth = asset->GetSplatmapWidth();
            snapshot.splatmapHeight = asset->GetSplatmapHeight();
            snapshot.splatmap = asset->splatmap;
            snapshots.push_back(std::move(snapshot));
        }

        return snapshots;
    }

    bool Editor::TerrainAssetSnapshotEquals(
        const SceneHistoryState::TerrainAssetSnapshot &_left,
        const SceneHistoryState::TerrainAssetSnapshot &_right) const
    {
        if (_left.path != _right.path ||
            _left.version != _right.version ||
            _left.size != _right.size ||
            _left.cellSize != _right.cellSize ||
            _left.heights != _right.heights ||
            _left.materialUUID != _right.materialUUID ||
            _left.materialPath != _right.materialPath ||
            _left.selectedTool != _right.selectedTool ||
            _left.selectedLayer != _right.selectedLayer ||
            _left.brushRadius != _right.brushRadius ||
            _left.brushStrength != _right.brushStrength ||
            _left.flattenHeight != _right.flattenHeight ||
            _left.splatmapWidth != _right.splatmapWidth ||
            _left.splatmapHeight != _right.splatmapHeight ||
            _left.splatmap != _right.splatmap ||
            _left.layers.size() != _right.layers.size())
            return false;

        for (std::size_t i = 0; i < _left.layers.size(); ++i)
        {
            if (_left.layers[i].textureUUID != _right.layers[i].textureUUID ||
                _left.layers[i].texturePath != _right.layers[i].texturePath)
                return false;
        }

        return true;
    }

    bool Editor::TerrainAssetHistoryEquals(
        const std::vector<SceneHistoryState::TerrainAssetSnapshot> &_left,
        const std::vector<SceneHistoryState::TerrainAssetSnapshot> &_right) const
    {
        if (_left.size() != _right.size())
            return false;

        for (std::size_t i = 0; i < _left.size(); ++i)
        {
            if (!TerrainAssetSnapshotEquals(_left[i], _right[i]))
                return false;
        }

        return true;
    }

    void Editor::RestoreTerrainAssetHistory(const std::vector<SceneHistoryState::TerrainAssetSnapshot> &_snapshots)
    {
        std::unordered_set<std::string> restoredPaths = {};
        for (const SceneHistoryState::TerrainAssetSnapshot &snapshot : _snapshots)
        {
            if (snapshot.path.empty())
                continue;

            TerrainAsset *asset = AssetManager::GetTerrain(snapshot.path);
            if (asset == nullptr)
                continue;

            asset->version = snapshot.version;
            asset->size = snapshot.size;
            asset->cellSize = snapshot.cellSize;
            asset->heights = snapshot.heights;
            asset->MarkHeightmapDirty();
            asset->SetSplatmapSize(snapshot.splatmapWidth, snapshot.splatmapHeight);
            asset->splatmap = snapshot.splatmap;
            for (int i = 0; i < TerrainAsset::MaxLayers; ++i)
            {
                asset->layers[i] = i < static_cast<int>(snapshot.layers.size())
                    ? snapshot.layers[static_cast<std::size_t>(i)]
                    : TerrainAsset::Layer{};
            }
            asset->materialUUID = snapshot.materialUUID;
            asset->materialPath = snapshot.materialPath;
            asset->selectedTool = snapshot.selectedTool;
            asset->selectedLayer = snapshot.selectedLayer;
            asset->brushRadius = snapshot.brushRadius;
            asset->brushStrength = snapshot.brushStrength;
            asset->flattenHeight = snapshot.flattenHeight;
            asset->MarkSplatmapDirty();
            restoredPaths.insert(snapshot.path);
        }

        if (m_scene == nullptr || restoredPaths.empty())
            return;

        for (Entity *entity : m_scene->GetEntities())
        {
            if (entity == nullptr || !entity->HasComponent<Terrain>())
                continue;

            const std::string terrainPath = AssetManager::ResolvePath(entity->GetComponent<Terrain>().terrain);
            if (restoredPaths.contains(terrainPath))
                RebuildTerrainEntity(*entity);
        }
    }

    bool Editor::SceneHistoryContentEquals(const SceneHistoryState &_left, const SceneHistoryState &_right) const
    {
        return _left.sceneYaml == _right.sceneYaml &&
            _left.hierarchyRootOrder == _right.hierarchyRootOrder &&
            TerrainAssetHistoryEquals(_left.terrainAssets, _right.terrainAssets);
    }

    void Editor::ResetSceneHistory()
    {
        m_sceneUndoStack.clear();
        m_sceneRedoStack.clear();
        m_sceneHistoryPendingBeforeState = {};
        m_hasSceneHistoryPendingBeforeState = false;
        m_sceneHistoryEditWasActive = false;
        m_sceneHistoryCurrentState = CaptureSceneHistoryState();
        m_hasSceneHistoryCurrentState = m_scene != nullptr && !m_sceneHistoryCurrentState.sceneYaml.empty();
    }

    void Editor::PushSceneUndoState(const SceneHistoryState &_state)
    {
        if (_state.sceneYaml.empty())
            return;

        if (!m_sceneUndoStack.empty() && SceneHistoryContentEquals(m_sceneUndoStack.back(), _state))
            return;

        constexpr size_t maxSceneHistoryStates = 100;
        m_sceneUndoStack.push_back(_state);
        if (m_sceneUndoStack.size() > maxSceneHistoryStates)
            m_sceneUndoStack.erase(m_sceneUndoStack.begin());
    }

    bool Editor::IsSceneHistoryEditInProgress() const
    {
        return (m_tileBrushTarget != UUID(0) && ImGui::IsMouseDown(ImGuiMouseButton_Left)) ||
            ImGuizmo::IsUsing() || ImGui::IsAnyItemActive() ||
            ImGui::IsMouseDragging(ImGuiMouseButton_Left) ||
            ImGui::IsMouseDragging(ImGuiMouseButton_Right);
    }

    void Editor::CommitSceneHistoryPendingChange()
    {
        if (!m_hasSceneHistoryPendingBeforeState)
            return;

        if (!SceneHistoryContentEquals(m_sceneHistoryPendingBeforeState, m_sceneHistoryCurrentState))
        {
            PushSceneUndoState(m_sceneHistoryPendingBeforeState);
            m_sceneRedoStack.clear();
        }

        m_sceneHistoryPendingBeforeState = {};
        m_hasSceneHistoryPendingBeforeState = false;
    }

    void Editor::CommitSceneHistoryImmediateChange(const SceneHistoryState &_beforeState)
    {
        if (!CanTrackSceneHistory() || _beforeState.sceneYaml.empty())
            return;

        SceneHistoryState afterState = CaptureSceneHistoryState();
        if (SceneHistoryContentEquals(_beforeState, afterState))
            return;

        PushSceneUndoState(_beforeState);
        m_sceneRedoStack.clear();
        m_sceneHistoryCurrentState = afterState;
        m_hasSceneHistoryCurrentState = true;
        m_sceneHistoryPendingBeforeState = {};
        m_hasSceneHistoryPendingBeforeState = false;
        m_sceneHistoryEditWasActive = false;
    }

    void Editor::BeginSceneHistoryFrame()
    {
        Profiler::Scope timing("Editor history begin", Profiler::Category::Editor);
        if (!CanTrackSceneHistory())
            return;

        if (!m_hasSceneHistoryCurrentState)
        {
            m_sceneHistoryCurrentState = CaptureSceneHistoryState();
            m_hasSceneHistoryCurrentState = !m_sceneHistoryCurrentState.sceneYaml.empty();
        }
    }

    void Editor::EndSceneHistoryFrame()
    {
        Profiler::Scope timing("Editor history end", Profiler::Category::Editor);
        if (!CanTrackSceneHistory())
            return;

        if (!m_hasSceneHistoryCurrentState)
        {
            BeginSceneHistoryFrame();
            return;
        }

        // Only opted-in scene properties and explicit commands set this flag.
        // Keep an entire drag/text edit in one undo transaction.
        m_sceneHistoryEditWasActive |= ImGuizmo::IsUsing();
        if (m_sceneHistoryEditWasActive && !IsSceneHistoryEditInProgress())
        {
            m_sceneHistoryEditWasActive = false;
            FlushSceneHistoryPendingChange();
        }
    }

    void Editor::FlushSceneHistoryPendingChange()
    {
        if (!CanTrackSceneHistory())
            return;

        if (!m_hasSceneHistoryCurrentState)
            BeginSceneHistoryFrame();

        SceneHistoryState afterState = CaptureSceneHistoryState();
        if (!SceneHistoryContentEquals(afterState, m_sceneHistoryCurrentState))
        {
            if (!m_hasSceneHistoryPendingBeforeState)
            {
                m_sceneHistoryPendingBeforeState = m_sceneHistoryCurrentState;
                m_hasSceneHistoryPendingBeforeState = true;
            }

            m_sceneHistoryCurrentState = afterState;
        }
        else
        {
            m_sceneHistoryCurrentState.selectedEntityUUID = afterState.selectedEntityUUID;
            m_sceneHistoryCurrentState.meshEntity = afterState.meshEntity;
            m_sceneHistoryCurrentState.meshSelectionMode = afterState.meshSelectionMode;
            m_sceneHistoryCurrentState.meshSelection = afterState.meshSelection;
        }

        CommitSceneHistoryPendingChange();
    }

    void Editor::RestoreSceneHistoryState(const SceneHistoryState &_state, bool keepTileBrush)
    {
        FinishMeshOperation(false);
        if (m_scene == nullptr || _state.sceneYaml.empty())
            return;

        YAML::Node sceneRoot;
        try
        {
            sceneRoot = YAML::Load(_state.sceneYaml);
        }
        catch (const YAML::Exception &_exception)
        {
            Debug::Warning("Failed to restore editor undo state: %s", _exception.what());
            return;
        }

        const std::string scenePath = m_scene->m_path;
        // Undo rebuilds entities. Carry the active tool across that rebuild so the next stroke can start immediately.
        Entity* brushOwner = keepTileBrush ? m_scene->GetEntityWithUUID(_state.selectedEntityUUID) : nullptr;
        const auto* oldMap = brushOwner ? brushOwner->TryGetComponent<TileMap2D>() : nullptr;
        const bool painting = oldMap && oldMap->paintInScene;
        const bool autoPaint = painting && oldMap->terrainBrush;
        const int brushTile = painting ? oldMap->brush : 1;
        const TextureAssetHandle brushAtlas = painting ? oldMap->atlas : TextureAssetHandle{};
        const int brushTileSize = painting ? oldMap->tileSize : 0;
        m_tileBrushTarget = UUID(0);
        m_sceneHistoryRestoring = true;
        m_scene->Unload();
        m_scene->m_path = scenePath;
        m_scene->LoadSceneNode(sceneRoot);
        if (painting)
        {
            Entity* restored = m_scene->GetEntityWithUUID(_state.selectedEntityUUID);
            if (auto* map = restored ? restored->TryGetComponent<TileMap2D>() : nullptr)
            {
                map->paintInScene = true;
                map->terrainBrush = autoPaint && !map->terrainRules.Empty();
                if (map->atlas.uuid == brushAtlas.uuid && map->atlas.path == brushAtlas.path && map->tileSize == brushTileSize)
                    map->brush = brushTile;
            }
        }
        RestoreTerrainAssetHistory(_state.terrainAssets);
        m_sceneHistoryRestoring = false;

        m_hierarchyRootOrder = _state.hierarchyRootOrder;
        m_meshEditEntity = _state.meshEntity;
        m_meshSelectMode = _state.meshSelectionMode;
        m_meshSelection = _state.meshSelection;
        m_meshBoxSelect = false;
        m_queuedPrefabInstanceRebuilds.clear();
        m_rebuildAllPrefabInstancesRequested = false;
        m_hierarchyRevealTargetUUID = UUID(0);
        m_hierarchyRevealPath.clear();
        m_selectedAssetPath.clear();
        m_selectedScriptPath.clear();

        m_index = -1;
        m_selectedEntityUUIDs.clear();
        std::vector<Entity*> &entities = m_scene->GetEntities();
        for (const UUID uuid : _state.selectedEntityUUIDs)
        {
            if (m_scene->GetEntityWithUUID(uuid) != nullptr)
                m_selectedEntityUUIDs.push_back(uuid);
        }
        if ((uint64_t)_state.selectedEntityUUID != 0)
        {
            for (int i = 0; i < static_cast<int>(entities.size()); ++i)
            {
                if (entities[i] != nullptr && entities[i]->GetUUID() == _state.selectedEntityUUID)
                {
                    m_index = i;
                    if (m_selectedEntityUUIDs.empty())
                        m_selectedEntityUUIDs.push_back(entities[i]->GetUUID());
                    break;
                }
            }
        }

        if (m_index < 0)
        {
            for (int i = 0; i < static_cast<int>(entities.size()); ++i)
            {
                if (entities[i] != nullptr)
                {
                    m_index = i;
                    m_selectedEntityUUIDs.push_back(entities[i]->GetUUID());
                    break;
                }
            }
        }

        m_sceneHistoryCurrentState = CaptureSceneHistoryState();
        m_hasSceneHistoryCurrentState = !m_sceneHistoryCurrentState.sceneYaml.empty();
        m_sceneHistoryPendingBeforeState = {};
        m_hasSceneHistoryPendingBeforeState = false;
        m_forceRefresh = true;
    }

    bool Editor::CanUndoSceneEdit() const
    {
        return m_hasSceneHistoryPendingBeforeState || !m_sceneUndoStack.empty();
    }

    bool Editor::CanRedoSceneEdit() const
    {
        return !m_hasSceneHistoryPendingBeforeState && !m_sceneRedoStack.empty();
    }

    void Editor::UndoSceneEdit()
    {
        FinishMeshOperation(false);
        if (!CanTrackSceneHistory())
            return;

        FlushSceneHistoryPendingChange();
        if (m_sceneUndoStack.empty() || !m_hasSceneHistoryCurrentState)
            return;

        SceneHistoryState targetState = m_sceneUndoStack.back();
        m_sceneUndoStack.pop_back();
        m_sceneRedoStack.push_back(m_sceneHistoryCurrentState);
        RestoreSceneHistoryState(targetState, true);
    }

    void Editor::RedoSceneEdit()
    {
        FinishMeshOperation(false);
        if (!CanTrackSceneHistory())
            return;

        if (m_sceneRedoStack.empty() || !m_hasSceneHistoryCurrentState)
            return;

        SceneHistoryState targetState = m_sceneRedoStack.back();
        m_sceneRedoStack.pop_back();
        PushSceneUndoState(m_sceneHistoryCurrentState);
        RestoreSceneHistoryState(targetState, true);
    }

    bool Editor::HandleSceneHistoryShortcuts(float &_hotKeyCoolDown, float _hotKeyReset)
    {
        if (!CanTrackSceneHistory() || _hotKeyCoolDown >= 0.0f)
            return false;

        ImGuiIO &io = ImGui::GetIO();
        if (io.WantTextInput || !io.KeyCtrl)
            return false;

        if (ImGui::IsKeyPressed(ImGuiKey_Z))
        {
            _hotKeyCoolDown = _hotKeyReset;
            if (io.KeyShift)
                RedoSceneEdit();
            else
                UndoSceneEdit();
            return true;
        }

        if (ImGui::IsKeyPressed(ImGuiKey_Y))
        {
            _hotKeyCoolDown = _hotKeyReset;
            RedoSceneEdit();
            return true;
        }

        return false;
    }

    bool Editor::RemoveSceneEntity(Canis::Entity *_entity)
    {
        if (!CanTrackSceneHistory() || _entity == nullptr || _entity->EditorLocked())
            return false;

        std::vector<Entity*> &entities = m_scene->GetEntities();
        const int entityIndex = m_scene->GetEntityIndex(*_entity);
        if (entityIndex < 0 ||
            entityIndex >= static_cast<int>(entities.size()) ||
            entities[entityIndex] != _entity)
        {
            return false;
        }

        const UUID removedUUID = _entity->GetUUID();
        const SceneHistoryState beforeRemoveState = CaptureSceneHistoryState();
        m_scene->Destroy(entityIndex);

        m_hierarchyRootOrder.erase(
            std::remove(
                m_hierarchyRootOrder.begin(),
                m_hierarchyRootOrder.end(),
                removedUUID),
            m_hierarchyRootOrder.end());
        m_selectedEntityUUIDs.erase(
            std::remove(m_selectedEntityUUIDs.begin(), m_selectedEntityUUIDs.end(), removedUUID),
            m_selectedEntityUUIDs.end());

        if (m_index < 0 ||
            m_index >= static_cast<int>(entities.size()) ||
            entities[m_index] == nullptr)
        {
            m_index = -1;
        }

        const bool revealTargetStillExists =
            std::any_of(
                entities.begin(),
                entities.end(),
                [&](Entity *_candidate)
                {
                    return _candidate != nullptr &&
                        _candidate->GetUUID() == m_hierarchyRevealTargetUUID;
                });
        if (!revealTargetStillExists)
        {
            m_hierarchyRevealTargetUUID = UUID(0);
            m_hierarchyRevealPath.clear();
        }

        CommitSceneHistoryImmediateChange(beforeRemoveState);
        m_forceRefresh = true;
        return true;
    }

    bool Editor::HandleSceneViewDeleteShortcut()
    {
        if (!m_sceneViewFocused ||
            !CanTrackSceneHistory() ||
            m_index < 0 ||
            ImGui::GetIO().WantTextInput ||
            ImGui::IsAnyItemActive() ||
            ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId) ||
            !ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            return false;
        }

        std::vector<Entity*> &entities = m_scene->GetEntities();
        if (m_index >= static_cast<int>(entities.size()))
            return false;

        const std::vector<Entity*> selected = GetSelectedEntities();
        if (selected.size() > 1)
        {
            const SceneHistoryState beforeState = CaptureSceneHistoryState();
            std::vector<UUID> targets = {};
            for (Entity *entity : selected)
                targets.push_back(entity->GetUUID());
            for (const UUID uuid : targets)
            {
                if (Entity *entity = m_scene->GetEntityWithUUID(uuid))
                {
                    if (!entity->EditorLocked())
                    {
                        m_hierarchyRootOrder.erase(
                            std::remove(m_hierarchyRootOrder.begin(), m_hierarchyRootOrder.end(), uuid),
                            m_hierarchyRootOrder.end());
                        m_scene->Destroy(*entity);
                    }
                }
            }
            m_selectedEntityUUIDs.clear();
            m_index = -1;
            CommitSceneHistoryImmediateChange(beforeState);
            m_forceRefresh = true;
            return true;
        }

        return RemoveSceneEntity(entities[m_index]);
    }

    void Editor::InitializeSceneTabs()
    {
        m_pendingSceneTabClose = -1;
        m_sceneTabCloseError.clear();
        m_sceneTabs.clear();
        m_activeSceneTab = -1;
        m_sceneTabSelectionRequest = -1;
        if (m_scene == nullptr || m_scene->GetPath().empty())
            return;

        SceneTabState tab = {};
        tab.path = std::filesystem::path(m_scene->GetPath()).lexically_normal().generic_string();
        tab.workingState = CaptureSceneHistoryState();
        tab.savedState = tab.workingState;
        tab.historyCurrentState = m_sceneHistoryCurrentState;
        tab.historyPendingBeforeState = m_sceneHistoryPendingBeforeState;
        tab.hasHistoryCurrentState = m_hasSceneHistoryCurrentState;
        tab.hasHistoryPendingBeforeState = m_hasSceneHistoryPendingBeforeState;
        tab.historyEditWasActive = m_sceneHistoryEditWasActive;
        m_sceneTabs.push_back(std::move(tab));
        m_activeSceneTab = 0;
        m_sceneTabSelectionRequest = 0;
    }

    void Editor::StoreActiveSceneTab()
    {
        RestoreAnimationPreviewState();
        FinishMeshOperation(false);
        if (m_scene == nullptr || m_activeSceneTab < 0 ||
            m_activeSceneTab >= static_cast<int>(m_sceneTabs.size()))
            return;

        FlushSceneHistoryPendingChange();
        SceneTabState &tab = m_sceneTabs[static_cast<std::size_t>(m_activeSceneTab)];
        tab.path = std::filesystem::path(m_scene->GetPath()).lexically_normal().generic_string();
        tab.workingState = CaptureSceneHistoryState();
        tab.undoStack = m_sceneUndoStack;
        tab.meshEntity = m_meshEditEntity;
        tab.meshMode = m_meshSelectMode;
        tab.meshSelection = m_meshSelection;
        tab.redoStack = m_sceneRedoStack;
        tab.historyCurrentState = m_sceneHistoryCurrentState;
        tab.historyPendingBeforeState = m_sceneHistoryPendingBeforeState;
        tab.hasHistoryCurrentState = m_hasSceneHistoryCurrentState;
        tab.hasHistoryPendingBeforeState = m_hasSceneHistoryPendingBeforeState;
        tab.historyEditWasActive = m_sceneHistoryEditWasActive;
    }

    bool Editor::IsSceneTabDirty(int _index) const
    {
        if (_index < 0 || _index >= static_cast<int>(m_sceneTabs.size()))
            return false;

        const SceneTabState &tab = m_sceneTabs[static_cast<std::size_t>(_index)];
        const SceneHistoryState &working =
            (_index == m_activeSceneTab && m_hasSceneHistoryCurrentState) ?
            m_sceneHistoryCurrentState : tab.workingState;
        return working.sceneYaml != tab.savedState.sceneYaml ||
            !TerrainAssetHistoryEquals(working.terrainAssets, tab.savedState.terrainAssets);
    }

    void Editor::SwitchSceneTab(int _index)
    {
        if (m_scene == nullptr || m_mode != EditorMode::EDIT ||
            _index < 0 || _index >= static_cast<int>(m_sceneTabs.size()) ||
            _index == m_activeSceneTab)
            return;

        StoreActiveSceneTab();
        SaveSceneCameraConfig();

        m_activeSceneTab = _index;
        SceneTabState &tab = m_sceneTabs[static_cast<std::size_t>(_index)];
        m_scene->m_path = tab.path;
        RestoreSceneHistoryState(tab.workingState);

        m_sceneUndoStack = tab.undoStack;
        m_sceneRedoStack = tab.redoStack;
        m_sceneHistoryCurrentState = tab.historyCurrentState.sceneYaml.empty() ?
            tab.workingState : tab.historyCurrentState;
        m_sceneHistoryPendingBeforeState = tab.historyPendingBeforeState;
        m_hasSceneHistoryCurrentState = tab.hasHistoryCurrentState;
        m_hasSceneHistoryPendingBeforeState = tab.hasHistoryPendingBeforeState;
        m_sceneHistoryEditWasActive = tab.historyEditWasActive;
        m_meshEditEntity = tab.meshEntity;
        m_meshSelectMode = tab.meshMode;
        m_meshSelection = tab.meshSelection;

        m_animationRestoreBindings.clear();
        m_animationLightingPreview = {};
        m_animationPreviewTargetUUID = UUID(0);
        m_animationPreviewClipPath.clear();
        m_blockoutDrawType = -1;
        m_blockoutDrawActive = false;
        m_blockoutDrawEntity = UUID(0);
        m_marqueeSelectActive = false;
        ResetVertexSnapDrag();

        Canis::GetEditorConfig().lastEditorScene = MakeSceneAssetHandleFromPath(tab.path);
        Canis::SaveEditorConfig();
        LoadSceneCameraConfig();
        m_sceneTabSelectionRequest = _index;
        m_forceRefresh = true;
    }

    void Editor::OpenSceneTab(const std::string &_path)
    {
        if (m_scene == nullptr || m_mode != EditorMode::EDIT || _path.empty())
            return;

        const std::string normalizedPath =
            std::filesystem::path(_path).lexically_normal().generic_string();
        for (int i = 0; i < static_cast<int>(m_sceneTabs.size()); ++i)
        {
            if (m_sceneTabs[static_cast<std::size_t>(i)].path == normalizedPath)
            {
                SwitchSceneTab(i);
                m_sceneTabSelectionRequest = i;
                return;
            }
        }

        StoreActiveSceneTab();
        SaveSceneCameraConfig();
        m_scene->Unload();
        m_scene->Load(normalizedPath);
        m_meshEditEntity = UUID(0);
        m_meshSelection.clear();
        m_hierarchyRootOrder.clear();
        m_selectedEntityUUIDs.clear();
        m_index = -1;
        ResetSceneHistory();

        SceneTabState tab = {};
        tab.path = normalizedPath;
        tab.workingState = CaptureSceneHistoryState();
        tab.savedState = tab.workingState;
        tab.historyCurrentState = m_sceneHistoryCurrentState;
        tab.hasHistoryCurrentState = m_hasSceneHistoryCurrentState;
        m_sceneTabs.push_back(std::move(tab));
        m_activeSceneTab = static_cast<int>(m_sceneTabs.size()) - 1;
        m_sceneTabSelectionRequest = m_activeSceneTab;

        m_animationRestoreBindings.clear();
        m_animationLightingPreview = {};
        m_animationPreviewTargetUUID = UUID(0);
        m_animationPreviewClipPath.clear();
        m_blockoutDrawType = -1;
        m_blockoutDrawActive = false;
        m_blockoutDrawEntity = UUID(0);
        m_marqueeSelectActive = false;
        ResetVertexSnapDrag();

        Canis::GetEditorConfig().lastEditorScene = MakeSceneAssetHandleFromPath(normalizedPath);
        Canis::SaveEditorConfig();
        LoadSceneCameraConfig();
        if (normalizedPath.find("/prefabs/") != std::string::npos ||
            !FindSceneCameraConfig(Canis::GetEditorConfig().sceneCameras, Canis::GetEditorConfig().lastEditorScene))
            FrameEntityInScene(nullptr);
        m_forceRefresh = true;
    }

    void Editor::CloseSceneTab(int _index, bool _discard)
    {
        if (m_mode != EditorMode::EDIT || _index < 0 || _index >= static_cast<int>(m_sceneTabs.size()) ||
            m_sceneTabs.size() <= 1u)
            return;

        if (_index == m_activeSceneTab)
            StoreActiveSceneTab();
        if (!_discard && IsSceneTabDirty(_index))
        {
            m_pendingSceneTabClose = _index;
            m_sceneTabCloseError.clear();
            m_sceneTabSelectionRequest = m_activeSceneTab;
            return;
        }

        if (_index == m_activeSceneTab)
        {
            const int replacement = (_index > 0) ? _index - 1 : _index + 1;
            SwitchSceneTab(replacement);
        }

        m_sceneTabs.erase(m_sceneTabs.begin() + _index);
        if (m_activeSceneTab > _index)
            --m_activeSceneTab;
        m_sceneTabSelectionRequest = m_activeSceneTab;
    }

    bool Editor::SaveActiveSceneTab()
    {
        RestoreAnimationPreviewState();
        FinishMeshOperation(false);
        if (m_scene == nullptr)
            return false;

        FlushSceneHistoryPendingChange();
        if (!SaveSceneTerrainAssets() || !m_scene->Save())
            return false;
        if (m_activeSceneTab >= 0 && m_activeSceneTab < static_cast<int>(m_sceneTabs.size()))
        {
            StoreActiveSceneTab();
            SceneTabState &tab = m_sceneTabs[static_cast<std::size_t>(m_activeSceneTab)];
            tab.savedState = tab.workingState;
        }
        return true;
    }

    bool Editor::ResolveSceneTabClose(bool _save)
    {
        const int closing = m_pendingSceneTabClose;
        if (m_mode != EditorMode::EDIT || closing < 0 ||
            closing >= static_cast<int>(m_sceneTabs.size()))
            return false;
        if (_save)
        {
            const int previous = m_activeSceneTab;
            bool saved = false;
            try
            {
                SwitchSceneTab(closing);
                saved = SaveActiveSceneTab();
            }
            catch (const std::exception& error)
            {
                Debug::Warning("Scene save failed: %s", error.what());
            }
            SwitchSceneTab(previous);
            if (!saved)
            {
                m_sceneTabCloseError = "Could not save the scene or its terrain assets. The tab is still open.";
                return false;
            }
        }
        CloseSceneTab(closing, true);
        m_pendingSceneTabClose = -1;
        m_sceneTabCloseError.clear();
        return true;
    }

    void Editor::DrawSceneTabCloseDialog()
    {
        constexpr const char* title = "Unsaved Scene Changes";
        if (m_pendingSceneTabClose >= 0 && !ImGui::IsPopupOpen(title))
            ImGui::OpenPopup(title);
        ImGui::SetNextWindowSize(ImVec2(460, 0), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            if (m_pendingSceneTabClose < 0 || m_pendingSceneTabClose >= static_cast<int>(m_sceneTabs.size()))
                ImGui::CloseCurrentPopup();
            else
            {
                const auto& path = m_sceneTabs[static_cast<std::size_t>(m_pendingSceneTabClose)].path;
                ImGui::TextWrapped("Save changes to '%s' before closing?", path.c_str());
                if (!m_sceneTabCloseError.empty())
                    ImGui::TextWrapped("%s", m_sceneTabCloseError.c_str());
                ImGui::Spacing();
                if (ImGui::Button("Save", ImVec2(100, 0)) && ResolveSceneTabClose(true))
                    ImGui::CloseCurrentPopup();
                ImGui::SameLine();
                if (ImGui::Button("Discard", ImVec2(100, 0)) && ResolveSceneTabClose(false))
                    ImGui::CloseCurrentPopup();
                ImGui::SameLine();
                if (ImGui::Button("Cancel", ImVec2(100, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape))
                {
                    m_pendingSceneTabClose = -1;
                    m_sceneTabCloseError.clear();
                    ImGui::CloseCurrentPopup();
                }
            }
            ImGui::EndPopup();
        }
    }

    void Editor::DrawSceneTabs()
    {
        if (m_sceneTabs.empty())
            return;

        int requestedSwitch = -1;
        int requestedClose = -1;
        if (ImGui::BeginTabBar(
                "##SceneAssetTabs",
                ImGuiTabBarFlags_Reorderable |
                ImGuiTabBarFlags_AutoSelectNewTabs |
                ImGuiTabBarFlags_FittingPolicyScroll))
        {
            for (int i = 0; i < static_cast<int>(m_sceneTabs.size()); ++i)
            {
                const SceneTabState &tab = m_sceneTabs[static_cast<std::size_t>(i)];
                std::string displayName = std::filesystem::path(tab.path).stem().string();
                if (displayName.empty())
                    displayName = "Scene";
                const std::string label = displayName + "###SceneTab" + tab.path;
                bool open = true;
                ImGuiTabItemFlags flags = IsSceneTabDirty(i) ? ImGuiTabItemFlags_UnsavedDocument : 0;
                if (m_sceneTabSelectionRequest == i)
                    flags |= ImGuiTabItemFlags_SetSelected;
                if (ImGui::BeginTabItem(label.c_str(), m_sceneTabs.size() > 1u ? &open : nullptr, flags))
                {
                    // SetSelected can make both the old and requested tabs report
                    // visible during the transition frame. Only interpret a visible
                    // tab as a user switch when no programmatic selection is pending,
                    // otherwise the old tab queues a switch back and the scenes
                    // oscillate every frame.
                    if (m_sceneTabSelectionRequest < 0 && i != m_activeSceneTab)
                        requestedSwitch = i;
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s", tab.path.c_str());
                    ImGui::EndTabItem();
                }
                if (!open)
                    requestedClose = i;
            }

            if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip))
                ImGui::OpenPopup("SceneTabHelp");
            if (ImGui::BeginPopup("SceneTabHelp"))
            {
                ImGui::TextUnformatted("Double-click a scene in Assets to open it as a tab.");
                ImGui::EndPopup();
            }
            ImGui::EndTabBar();
            // A hidden dock panel does not submit its tab bar. Keep the scene
            // selection pending until it can actually reach ImGui.
            m_sceneTabSelectionRequest = -1;
        }

        if (requestedClose >= 0)
            CloseSceneTab(requestedClose);
        else if (requestedSwitch >= 0 && m_pendingSceneTabClose < 0)
            SwitchSceneTab(requestedSwitch);
        DrawSceneTabCloseDialog();
    }

    int Editor::DrawSceneToolbar()
    {
        using namespace EditorUI;
        const bool compact = ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 45;
        const bool mesh = m_meshEditEntity != UUID(0);
        const bool scroll = mesh || ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 36;
        const float toolbarHeight = ImGui::GetFrameHeight() * (mesh ? 2 : 1) +
            (mesh ? ImGui::GetStyle().ItemSpacing.y : 0) + (scroll ? ImGui::GetStyle().ScrollbarSize : 0);
        ImGui::BeginChild(
            "##SceneViewportToolbar",
            ImVec2(0.0f, toolbarHeight),
            false,
            ImGuiWindowFlags_HorizontalScrollbar);

        DrawMeshEditToolbar();
        if (m_meshEditEntity != UUID(0))
        {
            ImGui::EndChild();
            return 0;
        }

        if (m_guizmoMode == GuizmoMode::LOCAL)
        {
            if (ImGui::Button("Local##ScenePanel"))
                m_guizmoMode = GuizmoMode::WORLD;
        }
        else
        {
            if (ImGui::Button("World##ScenePanel"))
                m_guizmoMode = GuizmoMode::LOCAL;
        }

        ImGui::SameLine();
        if (Tool(Icon::Vertex, "Vertex", "Vertex snap (hold V while moving)", compact, m_vertexSnappingEnabled))
            m_vertexSnappingEnabled = !m_vertexSnappingEnabled;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Hold V while translating for temporary vertex snapping.");

        ImGui::SameLine();
        if (Tool(Icon::Snap, "Grid Snap", "Snap transforms to increments. Right-click for settings.", compact, m_gridSnappingEnabled))
        {
            m_gridSnappingEnabled = !m_gridSnappingEnabled;
            Canis::GetEditorConfig().gridSnappingEnabled = m_gridSnappingEnabled;
            Canis::SaveEditorConfig();
        }
        if (ImGui::BeginPopupContextItem("GridSnapSettings"))
        {
            ImGui::SetNextItemWidth(120.0f);
            const bool moveChanged = ImGui::DragFloat("Move", &m_translationSnap, 0.01f, 0.01f, 100.0f, "%.2f");
            ImGui::SetNextItemWidth(120.0f);
            const bool rotateChanged = ImGui::DragFloat("Rotate", &m_rotationSnapDegrees, 1.0f, 1.0f, 180.0f, "%.0f deg");
            ImGui::SetNextItemWidth(120.0f);
            const bool scaleChanged = ImGui::DragFloat("Scale", &m_scaleSnap, 0.01f, 0.01f, 10.0f, "%.2f");
            if (moveChanged || rotateChanged || scaleChanged)
            {
                Canis::GetEditorConfig().translationSnap = std::max(0.01f, m_translationSnap);
                Canis::GetEditorConfig().rotationSnapDegrees = std::clamp(m_rotationSnapDegrees, 1.0f, 180.0f);
                Canis::GetEditorConfig().scaleSnap = std::max(0.01f, m_scaleSnap);
                Canis::SaveEditorConfig();
            }
            ImGui::EndPopup();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Right-click to edit move, rotation, and scale increments.");

        ImGui::SameLine();
        if (Tool(Icon::Grid, "Grid", "Show the ground grid", compact, m_showBlockoutGrid))
        {
            m_showBlockoutGrid = !m_showBlockoutGrid;
            Canis::GetEditorConfig().showBlockoutGrid = m_showBlockoutGrid;
            Canis::SaveEditorConfig();
        }

        ImGui::SameLine();
        if (Tool(Icon::Box, "+ Blockout", "Draw or create blockout geometry"))
            ImGui::OpenPopup("CreateBlockoutPopup");
        if (ImGui::BeginPopup("CreateBlockoutPopup"))
        {
            auto createBlockout = [&](HierarchyCreateType _type) -> void
            {
                const SceneHistoryState beforeState = CaptureSceneHistoryState();
                Entity *created = CreateHierarchyEntity(*this, *m_app, *m_scene, _type, nullptr);
                if (created != nullptr && created->HasComponent<Transform>())
                {
                    const float yaw = DEG2RAD * m_editorCamera3DYaw;
                    const float pitch = DEG2RAD * m_editorCamera3DPitch;
                    Vector3 forward(
                        std::cos(pitch) * std::cos(yaw),
                        std::sin(pitch),
                        std::cos(pitch) * std::sin(yaw));
                    forward = glm::length(forward) > 0.0001f ?
                        glm::normalize(forward) : Vector3(0.0f, 0.0f, -1.0f);
                    Vector3 position = m_editorCamera3DPosition + forward * 6.0f;
                    position.y = 0.0f;
                    if (m_gridSnappingEnabled)
                    {
                        const float snap = std::max(0.01f, m_translationSnap);
                        position.x = std::round(position.x / snap) * snap;
                        position.z = std::round(position.z / snap) * snap;
                    }
                    created->GetComponent<Transform>().position = position;
                    FocusEntity(created);
                    CommitSceneHistoryImmediateChange(beforeState);
                }
            };

            if (ImGui::BeginMenu("Draw In Viewport"))
            {
                if (ImGui::MenuItem("Box", nullptr, m_blockoutDrawType == BlockoutShapeType::BOX)) m_blockoutDrawType = BlockoutShapeType::BOX;
                if (ImGui::MenuItem("Plane", nullptr, m_blockoutDrawType == BlockoutShapeType::PLANE)) m_blockoutDrawType = BlockoutShapeType::PLANE;
                if (ImGui::MenuItem("Ramp", nullptr, m_blockoutDrawType == BlockoutShapeType::RAMP)) m_blockoutDrawType = BlockoutShapeType::RAMP;
                if (ImGui::MenuItem("Cylinder", nullptr, m_blockoutDrawType == BlockoutShapeType::CYLINDER)) m_blockoutDrawType = BlockoutShapeType::CYLINDER;
                if (ImGui::MenuItem("Stairs", nullptr, m_blockoutDrawType == BlockoutShapeType::STAIRS)) m_blockoutDrawType = BlockoutShapeType::STAIRS;
                ImGui::EndMenu();
            }
            if (m_blockoutDrawType >= 0 && ImGui::MenuItem("Exit Draw Mode", "Esc"))
                m_blockoutDrawType = -1;
            ImGui::Separator();
            ImGui::TextDisabled("Create At Camera");
            if (ImGui::MenuItem("Box")) createBlockout(HierarchyCreateType::BlockoutBox);
            if (ImGui::MenuItem("Plane")) createBlockout(HierarchyCreateType::BlockoutPlane);
            if (ImGui::MenuItem("Ramp")) createBlockout(HierarchyCreateType::BlockoutRamp);
            if (ImGui::MenuItem("Cylinder")) createBlockout(HierarchyCreateType::BlockoutCylinder);
            if (ImGui::MenuItem("Stairs")) createBlockout(HierarchyCreateType::BlockoutStairs);
            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::Button("Selection##ScenePanel"))
            ImGui::OpenPopup("SelectionToolsPopup");
        if (ImGui::BeginPopup("SelectionToolsPopup"))
        {
            const bool hasSelection = !GetSelectedEntities().empty();
            if (!hasSelection)
                ImGui::BeginDisabled();
            if (ImGui::MenuItem("Duplicate", "Ctrl+D"))
                (void)DuplicateSelectedEntities();
            if (ImGui::MenuItem("Drop To Floor", "End"))
                (void)DropSelectedEntitiesToFloor();
            if (!hasSelection)
                ImGui::EndDisabled();
            bool showColliders = m_scene->GetShowColliders();
            if (ImGui::MenuItem("Show Collision", nullptr, showColliders))
                m_scene->SetShowColliders(!showColliders);
            ImGui::EndPopup();
        }

        ImGui::SameLine();
        auto &views = m_scene->GetRegistry().ctx().emplace<SceneGrid>();
        const bool geometryModes = EditorGraphics::UsesWebGPU();
        const char *labels[] = {"3D", "2D", "Solid", "Normals", "Materials"};
        int mode = m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D ? 1 : 0;
        if (geometryModes && !mode && views.mode != SceneGrid::Mode::Authored)
            mode = views.mode == SceneGrid::Mode::Solid ? 2 : views.mode == SceneGrid::Mode::Normals ? 3 : 4;
        ImGui::SetNextItemWidth(mode == 4 ? 112.0f : mode > 1 ? 94.0f : 70.0f);
        const int firstMode = GraphicsBackend::webGPUOnly ? 1 : 0;
        mode -= firstMode;
        if (ImGui::Combo("##SceneCameraMode", &mode, labels + firstMode, (geometryModes ? 5 : 2) - firstMode))
        {
            mode += firstMode;
            m_sceneCameraMode = mode == 1 ? SceneCameraMode::SCENE_CAMERA_2D : SceneCameraMode::SCENE_CAMERA_3D;
            views.mode = mode == 2 ? SceneGrid::Mode::Solid :
                         mode == 3 ? SceneGrid::Mode::Normals :
                         (mode == 4 || mode == 1) ? SceneGrid::Mode::Materials : SceneGrid::Mode::Authored;
            MarkSceneCameraConfigDirty();
        }
        if (GraphicsBackend::webGPUOnly)
            ImGui::SetItemTooltip("Materials shows surface shaders. Solid shows tints. Normals shows face directions.");
        else if (geometryModes)
            ImGui::SetItemTooltip("Materials shows standard texture maps. Solid shows tints. Normals shows face directions.\n"
                                  "Materials also renders the playing Game camera. Choose 3D for the OpenGL reference.");

        if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D && m_mode == EditorMode::EDIT)
        {
            ImGui::SameLine();
            auto& preview = m_scene->GetRegistry().ctx().emplace<EnvironmentPreview>();
            ImGui::Checkbox(compact ? "Animate##environment" : "Animate environment", &preview.animate);
            ImGui::SetItemTooltip("Preview environmental shaders without running game scripts or physics.");
        }

        int zoomSteps = 0;
        if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D)
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(m_editorCamera2DScale <= EditorCamera2DMinScale);
            if (ImGui::Button("-##SceneZoomOut")) zoomSteps = -1;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Zoom out");
            ImGui::SameLine();
            ImGui::Text("%.0f%%", m_editorCamera2DScale * 100.0f);
            ImGui::SameLine();
            ImGui::BeginDisabled(m_editorCamera2DScale >= EditorCamera2DMaxScale);
            if (ImGui::Button("+##SceneZoomIn")) zoomSteps = 1;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Zoom in");
        }
        ImGui::EndChild();
        return zoomSteps;
    }

    static ImVec2 ScenePoint2D(const Matrix4& projection, Vector2 point, const ImVec4& viewport)
    {
        const Vector4 clip = projection * Vector4(point, 0, 1);
        return ImVec2(viewport.x + (.5f + .5f * clip.x) * viewport.z,
                      viewport.y + (.5f - .5f * clip.y) * viewport.w);
    }

    bool Editor::DrawTileMapBrush(bool hovered)
    {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_tileBrushTarget = UUID(0);
        if (m_mode != EditorMode::EDIT || m_sceneCameraMode != SceneCameraMode::SCENE_CAMERA_2D ||
            m_index < 0 || m_index >= int(m_scene->GetEntities().size())) return false;
        Entity* owner = m_scene->GetEntities()[m_index];
        auto* map = owner ? owner->TryGetComponent<TileMap2D>() : nullptr;
        if (!map || !map->paintInScene || owner->EditorLocked() || !map->active) return false;
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            map->paintInScene = false;
            m_tileBrushTarget = UUID(0);
            return true;
        }
        if (!hovered)
        {
            m_tileBrushColumn = -1;
            return true;
        }

        ScopedSceneCanvasLayout canvas(m_scene, m_window, true, m_gameTextureWidth, m_gameTextureHeight,
                                      m_editorCamera2DPosition, m_editorCamera2DScale);
        const Matrix4 model = owner->GetComponent<Transform>().GetModelMatrix();
        const Matrix4 clipFromLocal = m_scene->GetEditorCamera2DMatrix() * model;
        // The brush lies on the map's XY plane. Invert its projected 2D basis,
        // including the entity's translation, scale, rotation and parent placement.
        const glm::mat2 basis{Vector2(clipFromLocal[0]), Vector2(clipFromLocal[1])};
        if (std::abs(glm::determinant(basis)) < 1.e-10f) return true;
        const ImVec2 cursor = ImGui::GetMousePos();
        const Vector2 clipMouse(2.f * (cursor.x - m_gameViewportPosX) / m_gameViewportDrawWidth - 1.f,
                                1.f - 2.f * (cursor.y - m_gameViewportPosY) / m_gameViewportDrawHeight);
        const Vector2 local = glm::inverse(basis) * (clipMouse - Vector2(clipFromLocal[3]));
        const int column = int(std::floor(local.x / map->tileSize));
        const int row = int(std::floor(-local.y / map->tileSize));
        if (!map->Contains(column, row))
        {
            m_tileBrushColumn = -1;
            return true;
        }

        const ImVec4 viewport(m_gameViewportPosX, m_gameViewportPosY, m_gameViewportDrawWidth, m_gameViewportDrawHeight);
        auto screenCorner = [&](int x, int y)
        {
            return ScenePoint2D(clipFromLocal, Vector2(x, -y) * float(map->tileSize), viewport);
        };
        const bool erase = ImGui::GetIO().KeyShift;
        ImGui::GetWindowDrawList()->AddQuad(screenCorner(column, row), screenCorner(column + 1, row),
            screenCorner(column + 1, row + 1), screenCorner(column, row + 1),
            erase ? IM_COL32(255, 97, 80, 255) : IM_COL32(255, 218, 70, 255), 2);
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        {
            m_tileBrushTarget = owner->GetUUID();
            m_tileBrushColumn = -1;
        }
        if (m_tileBrushTarget == owner->GetUUID())
        {
            const int fromX = m_tileBrushColumn >= 0 ? m_tileBrushColumn : column;
            const int fromY = m_tileBrushColumn >= 0 ? m_tileBrushRow : row;
            const int steps = Max(std::abs(column - fromX), std::abs(row - fromY));
            const int first = m_tileBrushColumn < 0 || erase != m_tileBrushErase ? 0 : 1;
            const Vector2 from(fromX, fromY), to(column, row);
            bool changed = false;
            for (int i = first; i <= steps; ++i)
            {
                const Vector2 cell = Lerp(from, to, float(i) / Max(1, steps));
                const int x = int(std::round(cell.x)), y = int(std::round(cell.y));
                changed |= map->terrainBrush ? map->PaintTerrain(x, y, erase) : map->SetCell(x, y, erase ? 0 : map->brush);
            }
            if (changed) NotifySceneChanged();
            m_tileBrushColumn = column;
            m_tileBrushRow = row;
            m_tileBrushErase = erase;
        }
        return true;
    }

    void Editor::DrawSceneView()
    {
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        const bool visible = m_panelMaximizer.Begin("Scene", &m_showScenePanel);
        ImGui::PopStyleVar();
        if (!visible) {
            m_sceneViewClicked = m_sceneViewFocused = m_gameViewHovered = false;
            m_gameViewportDrawWidth = m_gameViewportDrawHeight = 0;
            ImGui::End();
            return;
        }
        m_sceneViewClicked = false;
        m_sceneViewFocused =
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

        DrawSceneTabs();
        float zoomSteps = static_cast<float>(DrawSceneToolbar());
        Vector2 zoomAnchor(0);

        ImVec2 avail = ImGui::GetContentRegionAvail();
        int nextWidth = static_cast<int>(avail.x);
        int nextHeight = static_cast<int>(avail.y);
        bool hovered = false;

        if (nextWidth > 0 && nextHeight > 0)
        {
            ImVec2 cursorScreen = ImGui::GetCursorScreenPos();
            ImGuiViewport *viewport = ImGui::GetWindowViewport();

            if (viewport)
                m_gameViewportId = viewport->ID;

            if (nextWidth != m_gameViewportWidth || nextHeight != m_gameViewportHeight)
            {
                m_gameViewportWidth = nextWidth;
                m_gameViewportHeight = nextHeight;
            }

            const auto *views = m_scene->GetRegistry().ctx().find<SceneGrid>();
            if (m_gameColorTexture != 0 || (views && views->sceneImage))
            {
                const auto nativeImage = views ? views->sceneImage : 0;
                PostProcessResult renderResult{};
                if (!nativeImage)
                {
                    renderResult = ApplyScenePostProcess(
                        m_scene,
                        m_gameFramebuffer,
                        m_gameColorTexture,
                        m_gameDepthRbo,
                        m_gameTextureWidth,
                        m_gameTextureHeight,
                        m_gameRenderProjection,
                        m_gameRenderView,
                        m_gameFirstPass,
                        &m_gameViewPostProcessTarget,true);
                    if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D)
                    {
                        ScopedSceneCanvasLayout canvasLayout(m_scene,m_window,true,m_gameTextureWidth,m_gameTextureHeight,
                            m_editorCamera2DPosition,m_editorCamera2DScale);
                        m_scene->CompositeScreenSpaceUI(renderResult.framebuffer,m_gameTextureWidth,m_gameTextureHeight);
                    }

#if CANIS_MCP
                    Mcp::ScenePresented(renderResult.framebuffer);
#endif
                }
                float targetW = static_cast<float>((m_gameTextureWidth > 0) ? m_gameTextureWidth : 1);
                float targetH = static_cast<float>((m_gameTextureHeight > 0) ? m_gameTextureHeight : 1);
                float targetAspect = targetW / targetH;
                float availAspect = (avail.y > 0.0f) ? (avail.x / avail.y) : targetAspect;

                ImVec2 drawSize = avail;
                if (availAspect > targetAspect) {
                    drawSize.x = avail.y * targetAspect; // letterbox left/right
                } else {
                    drawSize.y = avail.x / targetAspect; // letterbox top/bottom
                }

                ImVec2 cursor = ImGui::GetCursorPos();
                ImVec2 offset((avail.x - drawSize.x) * 0.5f, (avail.y - drawSize.y) * 0.5f);
                m_gameViewportPosX = cursorScreen.x + offset.x;
                m_gameViewportPosY = cursorScreen.y + offset.y;
                m_gameViewportDrawWidth = drawSize.x;
                m_gameViewportDrawHeight = drawSize.y;
                ImGui::SetCursorPos(ImVec2(cursor.x + offset.x, cursor.y + offset.y));

                if (nativeImage)
                    ImGui::Image(ImTextureID(nativeImage), drawSize);
                else
                    ImGui::Image(ImTextureID(renderResult.colorTexture), drawSize, ImVec2(0, 1), ImVec2(1, 0));
                hovered = ImGui::IsItemHovered();
                if (hovered && m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D && ImGui::GetIO().MouseWheel != 0)
                {
                    const ImVec2 mouse = ImGui::GetMousePos();
                    zoomSteps = ImGui::GetIO().MouseWheel;
                    zoomAnchor = Vector2(
                        ((mouse.x - m_gameViewportPosX) / drawSize.x - 0.5f) * targetW,
                        (0.5f - (mouse.y - m_gameViewportPosY) / drawSize.y) * targetH);
                }
                const bool tileBrush = DrawTileMapBrush(hovered);
                m_sceneViewClicked = !tileBrush && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);

                auto snapBlockoutPoint = [&](Vector3 _point) -> Vector3
                {
                    if (!m_gridSnappingEnabled)
                        return _point;
                    const float snap = std::max(0.01f, m_translationSnap);
                    _point.x = std::round(_point.x / snap) * snap;
                    _point.y = std::round(_point.y / snap) * snap;
                    _point.z = std::round(_point.z / snap) * snap;
                    return _point;
                };

                auto findPlacementPoint = [&](Vector3 &_point, bool _useSurface) -> bool
                {
                    Vector3 rayOrigin(0.0f);
                    Vector3 rayDirection(0.0f, -1.0f, 0.0f);
                    float rayLength = 0.0f;
                    if (!TryGetSceneViewMouseRay(rayOrigin, rayDirection, rayLength))
                        return false;

                    if (_useSurface)
                    {
                        RaycastHit hit = {};
                        if (m_scene->Raycast(rayOrigin, rayDirection, hit, rayLength))
                        {
                            _point = snapBlockoutPoint(hit.point);
                            return true;
                        }
                    }

                    const float planeY = m_blockoutDrawActive ? m_blockoutDrawStart.y : 0.0f;
                    if (std::abs(rayDirection.y) > 0.00001f)
                    {
                        const float distance = (planeY - rayOrigin.y) / rayDirection.y;
                        if (distance > 0.0f)
                        {
                            _point = snapBlockoutPoint(rayOrigin + rayDirection * distance);
                            return true;
                        }
                    }
                    _point = snapBlockoutPoint(rayOrigin + rayDirection * 6.0f);
                    return true;
                };

                if (m_meshEditEntity == UUID(0) && ImGui::BeginDragDropTarget())
                {
                    if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                    {
                        const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                        const SceneHistoryState beforeState = CaptureSceneHistoryState();
                        const bool replaceSelection = ImGui::GetIO().KeyShift && !GetSelectedEntities().empty();
                        std::vector<Entity*> spawned = {};

                        if (replaceSelection)
                        {
                            const std::vector<Entity*> selected = GetSelectedEntities();
                            for (Entity *target : selected)
                            {
                                if (target == nullptr || target->EditorLocked())
                                    continue;
                                Entity *replacement = nullptr;
                                if (!InstantiateSceneAssetIntoHierarchy(*m_scene, dropped, nullptr, -1, &m_hierarchyRootOrder, -1, replacement) || replacement == nullptr)
                                    continue;

                                if (target->HasComponent<Transform>() && replacement->HasComponent<Transform>())
                                {
                                    const Transform &source = target->GetComponent<Transform>();
                                    Transform &destination = replacement->GetComponent<Transform>();
                                    destination.position = source.position;
                                    destination.rotation = source.rotation;
                                    destination.scale = source.scale;
                                }
                                const UUID removedUUID = target->GetUUID();
                                m_scene->Destroy(*target);
                                m_hierarchyRootOrder.erase(
                                    std::remove(m_hierarchyRootOrder.begin(), m_hierarchyRootOrder.end(), removedUUID),
                                    m_hierarchyRootOrder.end());
                                spawned.push_back(replacement);
                            }
                        }
                        else
                        {
                            Entity *created = nullptr;
                            if (InstantiateSceneAssetIntoHierarchy(*m_scene, dropped, nullptr, -1, &m_hierarchyRootOrder, -1, created) && created != nullptr)
                            {
                                Vector3 point(0.0f);
                                if (created->HasComponent<Transform>() && findPlacementPoint(point, true))
                                    created->GetComponent<Transform>().position = point;
                                spawned.push_back(created);
                            }
                        }

                        if (!spawned.empty())
                        {
                            m_selectedEntityUUIDs.clear();
                            for (Entity *entity : spawned)
                                m_selectedEntityUUIDs.push_back(entity->GetUUID());
                            SelectEntity(spawned.back(), true, false);
                            CommitSceneHistoryImmediateChange(beforeState);
                            m_forceRefresh = true;
                        }
                    }
                    ImGui::EndDragDropTarget();
                }

                if (m_mode == EditorMode::EDIT && m_blockoutDrawType >= 0)
                {
                    m_sceneViewClicked = false;
                    Vector3 point = m_blockoutDrawStart;
                    if (!m_blockoutDrawActive && hovered &&
                        ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
                        !ImGuizmo::IsOver() && findPlacementPoint(point, true))
                    {
                        m_blockoutDrawBeforeState = CaptureSceneHistoryState();
                        m_blockoutDrawStart = point;
                        m_blockoutDrawStartMouseY = ImGui::GetMousePos().y;

                        HierarchyCreateType createType = HierarchyCreateType::BlockoutBox;
                        if (m_blockoutDrawType == BlockoutShapeType::PLANE) createType = HierarchyCreateType::BlockoutPlane;
                        else if (m_blockoutDrawType == BlockoutShapeType::RAMP) createType = HierarchyCreateType::BlockoutRamp;
                        else if (m_blockoutDrawType == BlockoutShapeType::CYLINDER) createType = HierarchyCreateType::BlockoutCylinder;
                        else if (m_blockoutDrawType == BlockoutShapeType::STAIRS) createType = HierarchyCreateType::BlockoutStairs;

                        Entity *created = CreateHierarchyEntity(*this, *m_app, *m_scene, createType, nullptr);
                        if (created != nullptr && created->HasComponent<BlockoutShape>() && created->HasComponent<Transform>())
                        {
                            BlockoutShape &shape = created->GetComponent<BlockoutShape>();
                            const float minimum = m_gridSnappingEnabled ? std::max(0.01f, m_translationSnap) : 0.1f;
                            shape.size.x = minimum;
                            shape.size.z = minimum;
                            shape.generateCollision = false;
                            shape.MarkDirty();
                            created->GetComponent<Transform>().position = point;
                            if (created->HasComponent<Material>())
                            {
                                created->GetComponent<Material>().materialId = AssetManager::LoadMaterial(
                                    "assets/defaults/materials/whitebox_preview.material");
                            }
                            RebuildBlockoutEntity(*created);
                            m_blockoutDrawEntity = created->GetUUID();
                            m_blockoutDrawActive = true;
                        }
                    }

                    if (m_blockoutDrawActive)
                    {
                        Entity *created = m_scene->GetEntityWithUUID(m_blockoutDrawEntity);
                        if (created != nullptr && created->HasComponent<BlockoutShape>() && created->HasComponent<Transform>())
                        {
                            if (findPlacementPoint(point, false))
                            {
                                BlockoutShape &shape = created->GetComponent<BlockoutShape>();
                                Transform &transform = created->GetComponent<Transform>();
                                const float minimum = m_gridSnappingEnabled ? std::max(0.01f, m_translationSnap) : 0.1f;
                                shape.size.x = std::max(minimum, std::abs(point.x - m_blockoutDrawStart.x));
                                shape.size.z = std::max(minimum, std::abs(point.z - m_blockoutDrawStart.z));
                                transform.position.x = (point.x + m_blockoutDrawStart.x) * 0.5f;
                                transform.position.z = (point.z + m_blockoutDrawStart.z) * 0.5f;
                                transform.position.y = m_blockoutDrawStart.y;

                                if (shape.type == BlockoutShapeType::PLANE)
                                    shape.size.y = 0.1f;
                                else if (ImGui::GetIO().KeyShift)
                                {
                                    const float height = (m_blockoutDrawStartMouseY - ImGui::GetMousePos().y) * minimum * 0.05f;
                                    shape.size.y = std::max(minimum, height);
                                }
                                shape.MarkDirty();
                                RebuildBlockoutEntity(*created);
                            }

                            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                            {
                                BlockoutShape &shape = created->GetComponent<BlockoutShape>();
                                shape.generateCollision = true;
                                shape.MarkDirty();
                                if (created->HasComponent<Material>())
                                {
                                    created->GetComponent<Material>().materialId = AssetManager::LoadMaterial(
                                        "assets/defaults/materials/whitebox_neutral.material");
                                }
                                RebuildBlockoutEntity(*created);
                                FocusEntity(created);
                                CommitSceneHistoryImmediateChange(m_blockoutDrawBeforeState);
                                m_blockoutDrawActive = false;
                                m_blockoutDrawEntity = UUID(0);
                                m_blockoutDrawBeforeState = {};
                            }
                        }
                        else
                        {
                            m_blockoutDrawActive = false;
                            m_blockoutDrawEntity = UUID(0);
                        }
                    }

                    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
                    {
                        if (m_blockoutDrawActive)
                            RestoreSceneHistoryState(m_blockoutDrawBeforeState);
                        else
                            m_blockoutDrawType = -1;
                        m_blockoutDrawActive = false;
                        m_blockoutDrawEntity = UUID(0);
                        m_blockoutDrawBeforeState = {};
                    }

                    ImGui::GetWindowDrawList()->AddText(
                        ImVec2(m_gameViewportPosX + 12.0f, m_gameViewportPosY + 12.0f),
                        IM_COL32(255, 220, 96, 255),
                        "Blockout Draw: drag footprint, hold Shift for height, Esc to exit");
                }

                if (m_meshEditEntity == UUID(0) && m_mode == EditorMode::EDIT && m_blockoutDrawType < 0 && !tileBrush && hovered &&
                    ImGui::GetIO().KeyShift && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGuizmo::IsOver())
                {
                    const ImVec2 mouse = ImGui::GetMousePos();
                    m_marqueeSelectStart = Vector2(mouse.x, mouse.y);
                    m_marqueeSelectActive = true;
                    m_sceneViewClicked = false;
                }

                if (m_marqueeSelectActive)
                {
                    m_sceneViewClicked = false;
                    const ImVec2 mouse = ImGui::GetMousePos();
                    const ImVec2 minimum(
                        std::min(m_marqueeSelectStart.x, mouse.x),
                        std::min(m_marqueeSelectStart.y, mouse.y));
                    const ImVec2 maximum(
                        std::max(m_marqueeSelectStart.x, mouse.x),
                        std::max(m_marqueeSelectStart.y, mouse.y));
                    ImDrawList *drawList = ImGui::GetWindowDrawList();
                    drawList->AddRectFilled(minimum, maximum, IM_COL32(80, 145, 255, 35));
                    drawList->AddRect(minimum, maximum, IM_COL32(100, 175, 255, 230), 0.0f, 0, 1.5f);

                    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
                    {
                        const Matrix4 viewProjection = m_scene->GetEditorCamera3DProjection() * m_scene->GetEditorCamera3DView();
                        std::vector<Entity*> inside = {};
                        for (Entity *entity : m_scene->GetEntities())
                        {
                            if (entity == nullptr || !entity->Active() || entity->EditorLocked() ||
                                !entity->HasComponent<Transform>() || !entity->HasComponent<Model>())
                                continue;
                            const Vector4 clip = viewProjection * Vector4(entity->GetComponent<Transform>().GetGlobalPosition(), 1.0f);
                            if (clip.w <= 0.00001f)
                                continue;
                            const Vector3 ndc = Vector3(clip) / clip.w;
                            const float screenX = m_gameViewportPosX + (ndc.x * 0.5f + 0.5f) * m_gameViewportDrawWidth;
                            const float screenY = m_gameViewportPosY + (0.5f - ndc.y * 0.5f) * m_gameViewportDrawHeight;
                            if (screenX >= minimum.x && screenX <= maximum.x && screenY >= minimum.y && screenY <= maximum.y)
                                inside.push_back(entity);
                        }

                        if (!ImGui::GetIO().KeyCtrl)
                            m_selectedEntityUUIDs.clear();
                        for (Entity *entity : inside)
                        {
                            if (!IsEntitySelected(entity))
                                m_selectedEntityUUIDs.push_back(entity->GetUUID());
                        }
                        if (!m_selectedEntityUUIDs.empty())
                        {
                            if (Entity *primary = m_scene->GetEntityWithUUID(m_selectedEntityUUIDs.back()))
                                SelectEntity(primary, true, false);
                        }
                        m_marqueeSelectActive = false;
                    }
                }

                const bool blockoutContextRequested =
                    m_meshEditEntity == UUID(0) && hovered &&
                    !ImGui::GetIO().WantTextInput &&
                    ImGui::IsKeyDown(ImGuiKey_B) &&
                    ImGui::IsMouseClicked(ImGuiMouseButton_Right);
                if (blockoutContextRequested)
                {
                    m_gameViewHovered = true;
                    Vector3 rayOrigin(0.0f);
                    Vector3 rayDirection(0.0f, -1.0f, 0.0f);
                    float rayLength = 0.0f;
                    if (TryGetSceneViewMouseRay(rayOrigin, rayDirection, rayLength))
                    {
                        RaycastHit hit = {};
                        if (m_scene->Raycast(rayOrigin, rayDirection, hit, rayLength))
                        {
                            m_blockoutPlacementPosition = hit.point;
                        }
                        else if (std::abs(rayDirection.y) > 0.00001f)
                        {
                            const float distance = -rayOrigin.y / rayDirection.y;
                            m_blockoutPlacementPosition = distance > 0.0f ?
                                rayOrigin + rayDirection * distance : rayOrigin + rayDirection * 6.0f;
                        }
                        else
                        {
                            m_blockoutPlacementPosition = rayOrigin + rayDirection * 6.0f;
                        }

                        m_playPlacementPosition = m_blockoutPlacementPosition;
                        if (m_gridSnappingEnabled)
                        {
                            const float snap = std::max(0.01f, m_translationSnap);
                            m_blockoutPlacementPosition.x = std::round(m_blockoutPlacementPosition.x / snap) * snap;
                            m_blockoutPlacementPosition.y = std::round(m_blockoutPlacementPosition.y / snap) * snap;
                            m_blockoutPlacementPosition.z = std::round(m_blockoutPlacementPosition.z / snap) * snap;
                        }
                    }

                    ImGui::OpenPopup("SceneBlockoutContext");
                }

                if (ImGui::BeginPopup("SceneBlockoutContext"))
                {
                    if (ImGui::BeginMenu("Place Blockout"))
                    {
                        auto placeBlockout = [&](HierarchyCreateType _type) -> void
                        {
                            const SceneHistoryState beforeState = CaptureSceneHistoryState();
                            Entity *created = CreateHierarchyEntity(*this, *m_app, *m_scene, _type, nullptr);
                            if (created != nullptr && created->HasComponent<Transform>())
                            {
                                created->GetComponent<Transform>().position = m_blockoutPlacementPosition;
                                FocusEntity(created);
                                CommitSceneHistoryImmediateChange(beforeState);
                            }
                        };
                        if (ImGui::MenuItem("Box")) placeBlockout(HierarchyCreateType::BlockoutBox);
                        if (ImGui::MenuItem("Plane")) placeBlockout(HierarchyCreateType::BlockoutPlane);
                        if (ImGui::MenuItem("Ramp")) placeBlockout(HierarchyCreateType::BlockoutRamp);
                        if (ImGui::MenuItem("Cylinder")) placeBlockout(HierarchyCreateType::BlockoutCylinder);
                        if (ImGui::MenuItem("Stairs")) placeBlockout(HierarchyCreateType::BlockoutStairs);
                        ImGui::EndMenu();
                    }
                    if (ImGui::MenuItem("Play From Here"))
                        StartPlayModeAt(&m_playPlacementPosition);
                    if (ImGui::MenuItem("Drop Selection To Floor", "End", false, !GetSelectedEntities().empty()))
                        (void)DropSelectedEntitiesToFloor();
                    if (ImGui::MenuItem("Duplicate Selection", "Ctrl+D", false, !GetSelectedEntities().empty()))
                        (void)DuplicateSelectedEntities();
                    bool showColliders = m_scene->GetShowColliders();
                    if (ImGui::MenuItem("Show Collision", nullptr, showColliders))
                        m_scene->SetShowColliders(!showColliders);
                    ImGui::EndPopup();
                }
                DrawMeshEditViewport(hovered);
                if (!tileBrush && m_meshEditEntity == UUID(0) && !m_blockoutDrawActive && m_blockoutDrawType < 0)
                    DrawSceneViewGizmo();
            }
            else
            {
                m_gameViewportPosX = 0.0f;
                m_gameViewportPosY = 0.0f;
                m_gameViewportDrawWidth = 0.0f;
                m_gameViewportDrawHeight = 0.0f;
                ImGui::Text("Game view unavailable.");
            }
        }
        else
        {
            m_gameViewportPosX = 0.0f;
            m_gameViewportPosY = 0.0f;
            m_gameViewportDrawWidth = 0.0f;
            m_gameViewportDrawHeight = 0.0f;
            m_gameViewportWidth = 0;
            m_gameViewportHeight = 0;
        }

        // The image and its tools use the camera that rendered this frame.
        if (ZoomEditorCamera2D(m_editorCamera2DPosition, m_editorCamera2DScale, zoomSteps, zoomAnchor))
            MarkSceneCameraConfigDirty();
        m_gameViewHovered = hovered;
        ImGui::End();
    }

    void Editor::DrawGameView()
    {
        Profiler::Scope timing("Editor game panel",Profiler::Category::Editor);
        if (m_focusGamePanelNextFrame)
        {
            ImGui::SetNextWindowFocus();
            m_focusGamePanelNextFrame = false;
        }

        // Arrow keys belong to the running game's menus, not ImGui navigation.
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        const bool visible = m_panelMaximizer.Begin("Game", &m_showGamePanel, ImGuiWindowFlags_NoNavInputs);
        ImGui::PopStyleVar();
        if (!visible) {
            m_playViewHovered = false;
            m_playViewportDrawWidth = m_playViewportDrawHeight = 0;
            m_scene->GetInputManager().ClearGameMouseViewport();
            ImGui::End();
            return;
        }

        // Clicking the game image can activate ImGui's window/item ID. That
        // gesture still belongs to gameplay; treating every active item as
        // editor capture produces a false focus-loss pause on the next frame.
        // InputManager separately excludes actual editor text entry.
        m_scene->GetInputManager().SetEditorGameFocused(
            m_mode == EditorMode::PLAY &&
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows));

        m_playViewportPosX = 0.0f;
        m_playViewportPosY = 0.0f;
        m_playViewportDrawWidth = 0.0f;
        m_playViewportDrawHeight = 0.0f;
        m_playViewHovered = false;

        if (auto* vr = m_app->GetVR())
        {
            ImGui::TextUnformatted(vr->IsSimulated() ? "VR Simulation" : "Headset view");
            if (m_mode == EditorMode::PAUSE)
            {
                ImGui::SameLine();
                ImGui::TextDisabled("Paused — head tracking continues");
            }
            ImGui::SetNextItemWidth(150.0f);
            ImGui::Combo("Preview##VREye", &m_vrPreviewEye, "Both eyes\0Left eye\0Right eye\0");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Choose the eye shown in the editor. The headset still renders both eyes.");

            const bool singleEye = m_vrPreviewEye != 0;
            const float eyeStart = m_vrPreviewEye == 2 ? 0.5f : 0.0f;
            const float eyeEnd = m_vrPreviewEye == 1 ? 0.5f : 1.0f;
            const float previewWidth = vr->MirrorWidth() * (singleEye ? 0.5f : 1.0f);
            const float aspect = previewWidth / std::max(1, vr->MirrorHeight());
            const ImVec2 available = ImGui::GetContentRegionAvail();
            const float width = std::max(1.0f, std::min(available.x, available.y * aspect));
            ImGui::Image(
                VR::GPU::mirror ? VR::GPU::mirror : GraphicsBackend::webGPUOnly ? GraphicsBackend::mirrorToken : (ImTextureID)(intptr_t)vr->MirrorTexture(),
                ImVec2(width, width / aspect),
                ImVec2(eyeStart, VR::GPU::mirror ? 0.f : 1.f),
                ImVec2(eyeEnd, VR::GPU::mirror ? 1.f : 0.f));
            m_scene->GetInputManager().ClearGameMouseViewport();
            ImGui::End();
            return;
        }

        if (ImGuiViewport *viewport = ImGui::GetWindowViewport())
        {
            if (viewport->PlatformHandle != nullptr)
            {
                SDL_Window *viewportWindow = static_cast<SDL_Window *>(viewport->PlatformHandle);
                if (viewportWindow != nullptr)
                    m_gameInputWindowID = SDL_GetWindowID(viewportWindow);
            }
        }

        ImVec2 avail = ImGui::GetContentRegionAvail();
        int nextWidth = static_cast<int>(avail.x);
        int nextHeight = static_cast<int>(avail.y);

        if (nextWidth != m_playViewportWidth || nextHeight != m_playViewportHeight)
        {
            m_playViewportWidth = std::max(0, nextWidth);
            m_playViewportHeight = std::max(0, nextHeight);
        }

        if (nextWidth > 0 && nextHeight > 0)
        {
            const auto *views = m_scene->GetRegistry().ctx().find<SceneGrid>();
            if (m_playColorTexture != 0 || (views && views->gameImage))
            {
                const auto nativeImage = views ? views->gameImage : 0;
                if (nativeImage) m_scene->CompositeScreenSpaceUI(m_playFramebuffer,m_playTextureWidth,m_playTextureHeight);
                PostProcessResult renderResult{};
                if (!nativeImage)
                {
                    renderResult = ApplyScenePostProcess(
                        m_scene,
                        m_playFramebuffer,
                        m_playColorTexture,
                        m_playDepthRbo,
                        m_playTextureWidth,
                        m_playTextureHeight,
                        m_playRenderProjection,
                        m_playRenderView,
                        m_playFirstPass,
                        &m_playViewPostProcessTarget);
                    m_scene->CompositeScreenSpaceUI(renderResult.framebuffer,m_playTextureWidth,m_playTextureHeight);
#if CANIS_MCP
                    Mcp::GamePresented(renderResult.framebuffer);
#endif
                }

                ImVec2 cursorScreen = ImGui::GetCursorScreenPos();
                float targetW = static_cast<float>((m_playTextureWidth > 0) ? m_playTextureWidth : 1);
                float targetH = static_cast<float>((m_playTextureHeight > 0) ? m_playTextureHeight : 1);
                float targetAspect = targetW / targetH;
                float availAspect = (avail.y > 0.0f) ? (avail.x / avail.y) : targetAspect;

                ImVec2 drawSize = avail;
                if (availAspect > targetAspect) {
                    drawSize.x = avail.y * targetAspect;
                } else {
                    drawSize.y = avail.x / targetAspect;
                }

                ImVec2 cursor = ImGui::GetCursorPos();
                ImVec2 offset((avail.x - drawSize.x) * 0.5f, (avail.y - drawSize.y) * 0.5f);
                m_playViewportPosX = cursorScreen.x + offset.x;
                m_playViewportPosY = cursorScreen.y + offset.y;
                m_playViewportDrawWidth = drawSize.x;
                m_playViewportDrawHeight = drawSize.y;
                ImGui::SetCursorPos(ImVec2(cursor.x + offset.x, cursor.y + offset.y));

                if (nativeImage)
                    ImGui::Image(ImTextureID(nativeImage), drawSize);
                else
                    ImGui::Image(ImTextureID(renderResult.colorTexture), drawSize, ImVec2(0, 1), ImVec2(1, 0));
                m_playViewHovered = ImGui::IsItemHovered();

                if (m_scene != nullptr)
                {
                    float logicalWidth = static_cast<float>((m_playTextureWidth > 0) ? m_playTextureWidth : m_playViewportWidth);
                    float logicalHeight = static_cast<float>((m_playTextureHeight > 0) ? m_playTextureHeight : m_playViewportHeight);
                    logicalWidth = std::max(1.0f, logicalWidth);
                    logicalHeight = std::max(1.0f, logicalHeight);

                    float localViewportPosX = m_playViewportPosX;
                    float localViewportPosY = m_playViewportPosY;
                    if (ImGuiViewport *view = ImGui::GetWindowViewport())
                    {
                        localViewportPosX -= view->Pos.x;
                        localViewportPosY -= view->Pos.y;
                    }

                    m_scene->GetInputManager().SetGameMouseViewport(
                        localViewportPosX,
                        localViewportPosY,
                        m_playViewportDrawWidth,
                        m_playViewportDrawHeight,
                        logicalWidth,
                        logicalHeight);

                    if (m_window != nullptr && m_window->IsMouseLocked())
                    {
                        SDL_Window* playWindow = SDL_GetWindowFromID(m_gameInputWindowID);
                        m_window->SetMouseLockRegion(
                            playWindow,
                            static_cast<int>(std::floor(localViewportPosX)),
                            static_cast<int>(std::floor(localViewportPosY)),
                            static_cast<int>(std::ceil(m_playViewportDrawWidth)),
                            static_cast<int>(std::ceil(m_playViewportDrawHeight)));
                    }
                }
            }
            else
            {
                if (m_scene != nullptr)
                    m_scene->GetInputManager().ClearGameMouseViewport();
                ImGui::Text("Game view unavailable.");
            }
        }
        else if (m_scene != nullptr)
        {
            m_scene->GetInputManager().ClearGameMouseViewport();
        }

        ImGui::End();
    }

    void Editor::PrepareSceneViewGizmo()
    {
        PrepareViewportGizmo(m_gameViewportPosX, m_gameViewportPosY,
                             m_gameViewportDrawWidth, m_gameViewportDrawHeight);
    }

    void Editor::DrawSceneViewGizmo()
    {
        ScopedSceneCanvasLayout canvasLayout(m_scene,m_window,m_sceneCameraMode==SceneCameraMode::SCENE_CAMERA_2D,
            m_gameViewportWidth,m_gameViewportHeight,m_editorCamera2DPosition,m_editorCamera2DScale);
        if (m_gameViewportWidth <= 0 || m_gameViewportHeight <= 0)
        {
            ResetVertexSnapDrag();
            return;
        }

        // Draw 2D guides over the actual panel rectangle. They stay sharp
        // at any zoom and never enter the Game view or the scene thumbnail.
        if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D && EditorGraphics::UsesWebGPU())
        {
            const ImVec4 viewport(m_gameViewportPosX, m_gameViewportPosY,
                                  m_gameViewportDrawWidth, m_gameViewportDrawHeight);
            const auto &camera = m_scene->GetEditorCamera2DMatrix();
            auto *draw = ImGui::GetWindowDrawList();
            draw->PushClipRect({viewport.x, viewport.y}, {viewport.x + viewport.z, viewport.y + viewport.w}, true);
            const auto cursor = ScenePoint2D(camera, m_selectionMouseWorld, viewport);
            const auto ink = IM_COL32(255, 196, 66, 240);
            draw->AddLine({cursor.x - 7, cursor.y}, {cursor.x + 7, cursor.y}, ink);
            draw->AddLine({cursor.x, cursor.y - 7}, {cursor.x, cursor.y + 7}, ink);
            const auto &entities = m_scene->GetEntities();
            if (m_index >= 0 && size_t(m_index) < entities.size() && entities[m_index])
            {
                auto &entity = *entities[m_index];
                if (auto *rect = entity.TryGetComponent<RectLayout>())
                {
                    const auto bounds = GetRenderBounds(entity, *rect);
                    const auto lo = bounds.min;
                    const auto hi = lo + bounds.size;
                    Vector2 corners[] = {lo, {hi.x, lo.y}, hi, {lo.x, hi.y}};
                    for (auto &corner : corners)
                    {
                        RotatePointAroundPivot(corner, bounds.rotationPivot, -rect->GetRotation());
                        draw->PathLineTo(ScenePoint2D(camera, corner, viewport));
                    }
                    draw->PathStroke(ink, ImDrawFlags_Closed, 1.5f);
                }
            }
            draw->PopClipRect();
        }

        if (m_index < 0 || m_index >= m_scene->GetEntities().size())
        {
            ResetVertexSnapDrag();
            return;
        }

        Entity *selected = m_scene->GetEntities()[m_index];
        if (!selected)
        {
            ResetVertexSnapDrag();
            return;
        }

        if (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D)
        {
            auto* box = selected->TryGetComponent<BoxCollider2D>();
            auto* transform = selected->TryGetComponent<Transform>();
            if (box && transform)
            {
                const auto bounds = GetWorldBounds(*transform, *box);
                const auto& camera = m_scene->GetEditorCamera2DMatrix();
                const ImVec4 viewport(m_gameViewportPosX, m_gameViewportPosY, m_gameViewportDrawWidth, m_gameViewportDrawHeight);
                const ImVec2 topLeft = ScenePoint2D(camera, {bounds.min.x, bounds.max.y}, viewport);
                const ImVec2 bottomRight = ScenePoint2D(camera, {bounds.max.x, bounds.min.y}, viewport);
                const auto color = !box->active ? IM_COL32(155, 155, 155, 220) :
                    box->isTrigger ? IM_COL32(255, 144, 64, 255) : IM_COL32(90, 224, 144, 255);
                auto* draw = ImGui::GetWindowDrawList();
                draw->PushClipRect(ImVec2(viewport.x, viewport.y), ImVec2(viewport.x + viewport.z, viewport.y + viewport.w), true);
                draw->AddRect(topLeft, bottomRight, color, 0, 0, 2);
                draw->PopClipRect();
            }
        }

        if (selected->EditorLocked())
        {
            ResetVertexSnapDrag();
            return;
        }

        PrepareSceneViewGizmo();

        static bool altDuplicateLatch = false;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
            altDuplicateLatch = false;
        if (!altDuplicateLatch && ImGui::GetIO().KeyAlt &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left) && ImGuizmo::IsOver())
        {
            altDuplicateLatch = DuplicateSelectedEntities();
            if (m_index >= 0 && m_index < static_cast<int>(m_scene->GetEntities().size()))
                selected = m_scene->GetEntities()[m_index];
        }

        if (Transform *transform3D = (m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D &&
            selected != nullptr && selected->HasComponent<Transform>() ? &selected->GetComponent<Transform>() : nullptr))
        {
            const bool useEditorSceneCamera =
                m_mode != EditorMode::HIDDEN &&
                m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_3D;

            if (!useEditorSceneCamera)
            {
                ResetVertexSnapDrag();
                return;
            }

            // Overrides are cleared before UI draw; keep using the last scene-camera matrices.
            Matrix4 projection = m_scene->GetEditorCamera3DProjection();
            Matrix4 view = m_scene->GetEditorCamera3DView();

            Matrix4 model = transform3D->GetModelMatrix();
            const Vector3 previousWorldPosition = transform3D->GetGlobalPosition();

            ImGuizmo::SetOrthographic(false);
            static ImGuizmo::OPERATION operation3D = ImGuizmo::TRANSLATE;
            if (!ImGui::GetIO().WantTextInput)
            {
                if (ImGui::IsKeyPressed(ImGuiKey_W))
                    operation3D = ImGuizmo::TRANSLATE;
                if (ImGui::IsKeyPressed(ImGuiKey_E))
                    operation3D = ImGuizmo::ROTATE;
                if (ImGui::IsKeyPressed(ImGuiKey_R))
                    operation3D = ImGuizmo::SCALE;
            }

            float snapValues[3] = {m_translationSnap, m_translationSnap, m_translationSnap};
            if (operation3D == ImGuizmo::ROTATE)
                snapValues[0] = snapValues[1] = snapValues[2] = m_rotationSnapDegrees;
            else if (operation3D == ImGuizmo::SCALE)
                snapValues[0] = snapValues[1] = snapValues[2] = m_scaleSnap;

            float blockoutBounds[6] = {};
            const float *localBounds = nullptr;
            if (operation3D == ImGuizmo::SCALE && selected->HasComponent<BlockoutShape>())
            {
                const BlockoutShape &shape = selected->GetComponent<BlockoutShape>();
                const Vector3 size = glm::max(glm::abs(shape.size), Vector3(0.01f));
                Vector3 minimum(-size.x * 0.5f, 0.0f, -size.z * 0.5f);
                Vector3 maximum(size.x * 0.5f, size.y, size.z * 0.5f);
                if (shape.type == BlockoutShapeType::BOX)
                {
                    minimum -= glm::max(shape.extrudeNegative, Vector3(0.0f));
                    maximum += glm::max(shape.extrudePositive, Vector3(0.0f));
                }
                blockoutBounds[0] = minimum.x;
                blockoutBounds[1] = minimum.y;
                blockoutBounds[2] = minimum.z;
                blockoutBounds[3] = maximum.x;
                blockoutBounds[4] = maximum.y;
                blockoutBounds[5] = maximum.z;
                if (shape.meshEdited)
                {
                    BlockoutMeshData mesh;
                    if (BuildBlockoutMesh(shape, mesh))
                    {
                        blockoutBounds[0] = mesh.boundsMin.x;
                        blockoutBounds[1] = mesh.boundsMin.y;
                        blockoutBounds[2] = mesh.boundsMin.z;
                        blockoutBounds[3] = mesh.boundsMax.x;
                        blockoutBounds[4] = mesh.boundsMax.y;
                        blockoutBounds[5] = mesh.boundsMax.z;
                    }
                }
                localBounds = blockoutBounds;
            }

            Matrix4 deltaModel(1.0f);
            ImGuizmo::Manipulate(
                glm::value_ptr(view),
                glm::value_ptr(projection),
                operation3D,
                (ImGuizmo::MODE)m_guizmoMode,
                glm::value_ptr(model),
                glm::value_ptr(deltaModel),
                m_gridSnappingEnabled ? snapValues : nullptr,
                localBounds,
                m_gridSnappingEnabled && localBounds != nullptr ? snapValues : nullptr);

            if (ImGuizmo::IsUsing())
            {
                float t[3], r[3], s[3];
                ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(model), t, r, s);

                Vector3 worldPosition(t[0], t[1], t[2]);
                const Vector3 worldRotation(DEG2RAD * r[0], DEG2RAD * r[1], DEG2RAD * r[2]);
                const Vector3 worldScale(s[0], s[1], s[2]);
                const bool vertexSnapActive =
                    operation3D == ImGuizmo::TRANSLATE &&
                    (m_vertexSnappingEnabled || ImGui::IsKeyDown(ImGuiKey_V));

                if (vertexSnapActive)
                {
                    const Matrix4 snapModel = ComposeTransformMatrix(worldPosition, worldRotation, worldScale);
                    (void)TryApplyVertexSnap(selected, snapModel, worldPosition, worldPosition - previousWorldPosition);
                }
                else
                {
                    ResetVertexSnapDrag();
                }

                // Convert the manipulated world matrix back through both the
                // ordinary parent and any runtime local-space prefix (for
                // example an animated bone pose). The Transform fields remain
                // the editable local offset, so the normal gizmo works for a
                // bone-attached entity just like it does for any other child.
                Matrix4 localSpace(1.0f);
                if (transform3D->parent != nullptr &&
                    transform3D->parent->HasComponent<Transform>())
                {
                    localSpace = transform3D->parent
                        ->GetComponent<Transform>()
                        .GetModelMatrix();
                }
                if (transform3D->useLocalMatrixPrefix)
                    localSpace *= transform3D->localMatrixPrefix;
                if (auto* layout = selected->TryGetComponent<RectLayout>())
                    localSpace *= layout->GetPlacementMatrix();

                const Matrix4 manipulatedWorld = ComposeTransformMatrix(
                    worldPosition,
                    worldRotation,
                    worldScale);
                const Matrix4 localModel = glm::inverse(localSpace) * manipulatedWorld;
                float localTranslation[3], localRotation[3], localScale[3];
                ImGuizmo::DecomposeMatrixToComponents(
                    glm::value_ptr(localModel),
                    localTranslation,
                    localRotation,
                    localScale);

                transform3D->position = Vector3(
                    localTranslation[0],
                    localTranslation[1],
                    localTranslation[2]);
                transform3D->rotation = glm::normalize(Quaternion(Vector3(
                    DEG2RAD * localRotation[0],
                    DEG2RAD * localRotation[1],
                    DEG2RAD * localRotation[2])));
                transform3D->scale = Vector3(
                    localScale[0],
                    localScale[1],
                    localScale[2]);

                for (Entity *other : GetSelectedEntities())
                {
                    if (other == nullptr || other == selected || other->EditorLocked() || !other->HasComponent<Transform>())
                        continue;

                    Transform &otherTransform = other->GetComponent<Transform>();
                    Matrix4 otherLocalSpace(1.0f);
                    if (otherTransform.parent != nullptr && otherTransform.parent->HasComponent<Transform>())
                        otherLocalSpace = otherTransform.parent->GetComponent<Transform>().GetModelMatrix();
                    if (otherTransform.useLocalMatrixPrefix)
                        otherLocalSpace *= otherTransform.localMatrixPrefix;
                    if (auto* layout = other->TryGetComponent<RectLayout>())
                        otherLocalSpace *= layout->GetPlacementMatrix();

                    const Matrix4 otherWorld = deltaModel * otherTransform.GetModelMatrix();
                    const Matrix4 otherLocal = glm::inverse(otherLocalSpace) * otherWorld;
                    float otherTranslation[3], otherRotation[3], otherScale[3];
                    ImGuizmo::DecomposeMatrixToComponents(
                        glm::value_ptr(otherLocal),
                        otherTranslation,
                        otherRotation,
                        otherScale);
                    otherTransform.position = Vector3(
                        otherTranslation[0],
                        otherTranslation[1],
                        otherTranslation[2]);
                    otherTransform.rotation = glm::normalize(Quaternion(Vector3(
                        DEG2RAD * otherRotation[0],
                        DEG2RAD * otherRotation[1],
                        DEG2RAD * otherRotation[2])));
                    otherTransform.scale = Vector3(
                        otherScale[0],
                        otherScale[1],
                        otherScale[2]);
                }
            }
            else
            {
                ResetVertexSnapDrag();
            }

            return;
        }

        ResetVertexSnapDrag();

        RectLayout *rtc = (selected != nullptr && selected->HasComponent<RectLayout>() ? &selected->GetComponent<RectLayout>() : nullptr);
        if (!rtc)
            return;

        const bool useEditorSceneCamera2D =
            m_mode != EditorMode::HIDDEN &&
            m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D;

        if (!useEditorSceneCamera2D)
            return;

        const float renderWidth = std::max(1.0f, (m_gameTextureWidth > 0)
            ? static_cast<float>(m_gameTextureWidth)
            : static_cast<float>((m_gameViewportWidth > 0) ? m_gameViewportWidth : m_window->GetWindowWidth()));
        const float renderHeight = std::max(1.0f, (m_gameTextureHeight > 0)
            ? static_cast<float>(m_gameTextureHeight)
            : static_cast<float>((m_gameViewportHeight > 0) ? m_gameViewportHeight : m_window->GetWindowHeight()));

        Matrix4 projection = glm::ortho(0.0f, renderWidth, 0.0f, renderHeight, 0.0f, 100.0f);

        Vector2 pos = rtc->GetPosition();
        Vector2 globalScale = rtc->GetScale();

        Matrix4 model = Matrix4(1.0f);
        model = glm::translate(model, Vector3(pos.x, pos.y, 0.0f));
        model = glm::rotate(model, rtc->GetRotation(), Vector3(0.0f, 0.0f, 1.0f));
        model = glm::scale(model, Vector3(rtc->GetLogicalSize().x * globalScale.x, rtc->GetLogicalSize().y * globalScale.y, 1.0f));

        Matrix4 view = Matrix4(1.0f);
        view = glm::translate(view, Vector3(-m_editorCamera2DPosition.x + renderWidth * 0.5f,
                                            -m_editorCamera2DPosition.y + renderHeight * 0.5f, 0.0f));
        // Keep camera's 2D behavior, but avoid zero Z scale for gizmo rendering.
        view = glm::scale(view, Vector3(m_editorCamera2DScale, m_editorCamera2DScale, 1.0f));

        ImGuizmo::SetOrthographic(true);

        static ImGuizmo::OPERATION operation = ImGuizmo::TRANSLATE;
        if (!ImGui::GetIO().WantTextInput)
        {
            if (ImGui::IsKeyPressed(ImGuiKey_W))
                operation = ImGuizmo::TRANSLATE;
            if (ImGui::IsKeyPressed(ImGuiKey_E))
                operation = ImGuizmo::ROTATE;
            if (ImGui::IsKeyPressed(ImGuiKey_R))
                operation = ImGuizmo::SCALE;
        }

        ImGuizmo::Manipulate(
            glm::value_ptr(view),
            glm::value_ptr(projection),
            operation,
            (ImGuizmo::MODE)m_guizmoMode,
            glm::value_ptr(model));

        if (ImGuizmo::IsUsing())
        {
            float t[3], r[3], s[3];
            ImGuizmo::DecomposeMatrixToComponents(glm::value_ptr(model), t, r, s);

            Vector2 newPos(t[0], t[1]);
            rtc->SetPosition(newPos);

            float parentAngle = 0;
            if (auto parent = rtc->GetParent(); parent && parent.HasComponent<RectLayout>())
                parentAngle = parent.GetComponent<RectLayout>().GetRotation();
            rtc->SetLocalRotation(DEG2RAD * r[2] - parentAngle);
            const auto logicalSize = rtc->GetLogicalSize();
            auto scale = rtc->GetScale();
            if (logicalSize.x != 0) scale.x = s[0] / logicalSize.x;
            if (logicalSize.y != 0) scale.y = s[1] / logicalSize.y;
            rtc->SetScale(scale);
        }
    }

    void Editor::EnsureGameRenderTarget(int _width, int _height)
    {
        if (_width <= 0 || _height <= 0)
            return;

        if (GraphicsBackend::webGPUOnly)
        {
            m_gameTextureWidth = _width;
            m_gameTextureHeight = _height;
            return;
        }
        if (m_gameFramebuffer != 0 &&
            _width == m_gameTextureWidth &&
            _height == m_gameTextureHeight)
        {
            return;
        }

        DestroyGameRenderTarget();

        glGenFramebuffers(1, &m_gameFramebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, m_gameFramebuffer);

        glGenTextures(1, &m_gameColorTexture);
        glBindTexture(GL_TEXTURE_2D, m_gameColorTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, _width, _height, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_gameColorTexture, 0);

        glGenTextures(1, &m_gameDepthRbo);
        glBindTexture(GL_TEXTURE_2D, m_gameDepthRbo);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, _width, _height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_gameDepthRbo, 0);

        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            Debug::Log("Game framebuffer incomplete.");
        }

        glBindFramebuffer(GL_FRAMEBUFFER, 0);

        m_gameTextureWidth = _width;
        m_gameTextureHeight = _height;
    }

    void Editor::EnsureGamePickingRenderTarget(int _width, int _height)
    {
        if (_width <= 0 || _height <= 0)
            return;

        if (m_gamePickingFramebuffer != 0 &&
            _width == m_gamePickingTextureWidth &&
            _height == m_gamePickingTextureHeight)
        {
            return;
        }

        DestroyGamePickingRenderTarget();

        glGenFramebuffers(1, &m_gamePickingFramebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, m_gamePickingFramebuffer);

        glGenTextures(1, &m_gamePickingColorTexture);
        glBindTexture(GL_TEXTURE_2D, m_gamePickingColorTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, _width, _height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_gamePickingColorTexture, 0);

        glGenRenderbuffers(1, &m_gamePickingDepthRbo);
        glBindRenderbuffer(GL_RENDERBUFFER, m_gamePickingDepthRbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, _width, _height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_gamePickingDepthRbo);

        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
            Debug::Log("Game picking framebuffer incomplete.");

        glBindFramebuffer(GL_FRAMEBUFFER, 0);

        m_gamePickingTextureWidth = _width;
        m_gamePickingTextureHeight = _height;
    }

    void Editor::EnsurePlayRenderTarget(int _width, int _height)
    {
        if (_width <= 0 || _height <= 0)
            return;

        if (GraphicsBackend::webGPUOnly)
        {
            m_playTextureWidth = _width;
            m_playTextureHeight = _height;
            return;
        }
        if (m_playFramebuffer != 0 &&
            _width == m_playTextureWidth &&
            _height == m_playTextureHeight)
        {
            return;
        }

        DestroyPlayRenderTarget();

        glGenFramebuffers(1, &m_playFramebuffer);
        glBindFramebuffer(GL_FRAMEBUFFER, m_playFramebuffer);

        glGenTextures(1, &m_playColorTexture);
        glBindTexture(GL_TEXTURE_2D, m_playColorTexture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, _width, _height, 0, GL_RGBA, GL_FLOAT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_playColorTexture, 0);

        glGenTextures(1, &m_playDepthRbo);
        glBindTexture(GL_TEXTURE_2D, m_playDepthRbo);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, _width, _height, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_playDepthRbo, 0);

        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            Debug::Log("Play framebuffer incomplete.");
        }

        glBindFramebuffer(GL_FRAMEBUFFER, 0);

        m_playTextureWidth = _width;
        m_playTextureHeight = _height;
    }

    void Editor::DestroyGameRenderTarget()
    {
        if (m_gameDepthRbo != 0)
        {
            glDeleteTextures(1, &m_gameDepthRbo);
            m_gameDepthRbo = 0;
        }

        if (m_gameColorTexture != 0)
        {
            glDeleteTextures(1, &m_gameColorTexture);
            m_gameColorTexture = 0;
        }

        if (m_gameFramebuffer != 0)
        {
            glDeleteFramebuffers(1, &m_gameFramebuffer);
            m_gameFramebuffer = 0;
        }

        m_gameTextureWidth = 0;
        m_gameTextureHeight = 0;
    }

    void Editor::DestroyGamePickingRenderTarget()
    {
        if (m_gamePickingDepthRbo != 0)
        {
            glDeleteRenderbuffers(1, &m_gamePickingDepthRbo);
            m_gamePickingDepthRbo = 0;
        }

        if (m_gamePickingColorTexture != 0)
        {
            glDeleteTextures(1, &m_gamePickingColorTexture);
            m_gamePickingColorTexture = 0;
        }

        if (m_gamePickingFramebuffer != 0)
        {
            glDeleteFramebuffers(1, &m_gamePickingFramebuffer);
            m_gamePickingFramebuffer = 0;
        }

        m_gamePickingTextureWidth = 0;
        m_gamePickingTextureHeight = 0;
    }

    void Editor::DestroyPlayRenderTarget()
    {
        if (m_playDepthRbo != 0)
        {
            glDeleteTextures(1, &m_playDepthRbo);
            m_playDepthRbo = 0;
        }

        if (m_playColorTexture != 0)
        {
            glDeleteTextures(1, &m_playColorTexture);
            m_playColorTexture = 0;
        }

        if (m_playFramebuffer != 0)
        {
            glDeleteFramebuffers(1, &m_playFramebuffer);
            m_playFramebuffer = 0;
        }

        m_playTextureWidth = 0;
        m_playTextureHeight = 0;
    }

    static std::vector<Canis::Entity>* GetHierarchyChildren(Canis::Entity *_entity);
    static Canis::Entity* GetHierarchyParent(Canis::Entity *_entity);
    static bool SetHierarchyParentAtIndexKeepingLocal(Canis::Entity *_child, Canis::Entity *_parent, std::size_t _index);
    static bool SetHierarchyParentKeepingLocal(Canis::Entity *_child, Canis::Entity *_parent);
    static Canis::Entity* InstantiatePrefabHierarchyRoot(Canis::Scene &_scene, const SceneAssetHandle &_prefabHandle, const std::string &_displayName);
    static bool InsertRootEntityOrder(std::vector<Canis::UUID> &_rootOrder, Canis::Entity *_entity, int _targetRootPos);

    void Editor::RequestHierarchyReveal(Canis::Entity *_entity)
    {
        m_hierarchyRevealTargetUUID = UUID(0);
        m_hierarchyRevealPath.clear();

        if (_entity == nullptr)
            return;

        m_hierarchyRevealTargetUUID = _entity->GetUUID();

        for (Canis::Entity *current = GetHierarchyParent(_entity); current != nullptr; current = GetHierarchyParent(current))
            m_hierarchyRevealPath.push_back(current->GetUUID());
    }

    void Editor::RevealAsset(const std::string& _path)
    {
        namespace fs = std::filesystem;
        if (_path.empty()) return;
        std::error_code ec;
        fs::path path = fs::path(_path).lexically_normal();
        if (!fs::is_regular_file(path, ec))
        {
            // A shader program can reference the common basename of its stages.
            if (!path.extension().empty()) return;
            for (const char* extension : {".vs", ".fs"})
                if (fs::is_regular_file(path.string() + extension, ec))
                {
                    path += extension;
                    break;
                }
            if (!fs::is_regular_file(path, ec)) return;
        }
        const fs::path relative = fs::relative(path, "assets", ec);
        if (ec || relative.empty() || *relative.begin() == "..") return;
        path = (fs::path("assets") / relative).lexically_normal();
        SelectAsset(path.generic_string(), false, false);
        m_assetSearch.clear();
        m_assetRevealTargetPath = m_selectedAssetPath;
        m_assetRevealFolders.clear();
        for (auto parent = path.parent_path(); parent != "assets" && !parent.empty(); parent = parent.parent_path())
            m_assetRevealFolders.push_back(parent.generic_string());
        m_showAssetsPanel = m_focusAssetsPanel = true;
    }

    void Editor::NavigateAssetReference(const std::string& _path)
    {
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) &&
            ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            SceneHistoryIgnoreScope navigation;
            RevealAsset(_path);
        }
    }

    void Editor::FocusEntity(Canis::Entity *_entity)
    {
        m_selectedEntityUUIDs.clear();
        for (int i = 0; i < m_scene->GetEntities().size(); i++)
        {
            if (m_scene->GetEntities()[i] == _entity)
            {
                m_index = i;
                m_selectedEntityUUIDs.push_back(_entity->GetUUID());
                m_selectedAssetPath.clear();
                RequestHierarchyReveal(_entity);
                m_showHierarchyPanel = true;
                return;
            }
        }
        m_index = -1;
    }

    void Editor::SelectEntity(Canis::Entity *_entity, bool _additive, bool _toggle)
    {
        if (_entity == nullptr)
            return;

        if (!_additive)
        {
            FocusEntity(_entity);
            return;
        }

        auto selected = std::find(
            m_selectedEntityUUIDs.begin(),
            m_selectedEntityUUIDs.end(),
            _entity->GetUUID());
        if (selected != m_selectedEntityUUIDs.end())
        {
            if (_toggle)
                m_selectedEntityUUIDs.erase(selected);
        }
        else
        {
            m_selectedEntityUUIDs.push_back(_entity->GetUUID());
        }

        std::vector<Entity*> &entities = m_scene->GetEntities();
        if (m_selectedEntityUUIDs.empty())
        {
            m_index = -1;
            return;
        }

        const UUID primary = m_selectedEntityUUIDs.back();
        for (int i = 0; i < static_cast<int>(entities.size()); ++i)
        {
            if (entities[i] != nullptr && entities[i]->GetUUID() == primary)
            {
                m_index = i;
                m_selectedAssetPath.clear();
                RequestHierarchyReveal(entities[i]);
                break;
            }
        }
    }

    bool Editor::IsEntitySelected(const Canis::Entity *_entity) const
    {
        return _entity != nullptr && std::find(
            m_selectedEntityUUIDs.begin(),
            m_selectedEntityUUIDs.end(),
            _entity->GetUUID()) != m_selectedEntityUUIDs.end();
    }

    std::vector<Canis::Entity*> Editor::GetSelectedEntities() const
    {
        std::vector<Entity*> result = {};
        if (m_scene == nullptr)
            return result;

        for (const UUID uuid : m_selectedEntityUUIDs)
        {
            if (Entity *entity = m_scene->GetEntityWithUUID(uuid))
                result.push_back(entity);
        }

        if (result.empty())
        {
            const std::vector<Entity*> &entities = m_scene->GetEntities();
            if (m_index >= 0 && m_index < static_cast<int>(entities.size()) && entities[m_index] != nullptr)
                result.push_back(entities[m_index]);
        }
        return result;
    }

    bool Editor::DropSelectedEntitiesToFloor()
    {
        const std::vector<Entity*> selected = GetSelectedEntities();
        if (!CanTrackSceneHistory() || selected.empty())
            return false;

        std::unordered_set<Entity*> selectedSet(selected.begin(), selected.end());
        const SceneHistoryState beforeState = CaptureSceneHistoryState();
        bool changed = false;
        for (Entity *entity : selected)
        {
            if (entity == nullptr || entity->EditorLocked() || !entity->HasComponent<Transform>())
                continue;

            Transform &transform = entity->GetComponent<Transform>();
            const Vector3 worldPosition = transform.GetGlobalPosition();
            const Vector3 rayOrigin(worldPosition.x, worldPosition.y + 1000.0f, worldPosition.z);
            float floorY = 0.0f;
            for (const RaycastHit &hit : m_scene->RaycastAll(rayOrigin, Vector3(0.0f, -1.0f, 0.0f), 2000.0f))
            {
                if (hit.entity != nullptr && !selectedSet.contains(hit.entity))
                {
                    floorY = hit.point.y;
                    break;
                }
            }

            const float deltaY = floorY - worldPosition.y;
            if (std::abs(deltaY) > 0.00001f)
            {
                transform.position.y += deltaY;
                changed = true;
            }
        }

        if (changed)
            CommitSceneHistoryImmediateChange(beforeState);
        return changed;
    }

    bool Editor::BakeBlockoutEntity(Canis::Entity *_entity)
    {
        if (!CanTrackSceneHistory() || _entity == nullptr ||
            !_entity->HasComponent<BlockoutShape>() || !_entity->HasComponent<Transform>())
            return false;

        std::string stem = {};
        for (const char character : _entity->GetName())
        {
            const unsigned char value = static_cast<unsigned char>(character);
            if (std::isalnum(value))
                stem.push_back(static_cast<char>(std::tolower(value)));
            else if (!stem.empty() && stem.back() != '_')
                stem.push_back('_');
        }
        while (!stem.empty() && stem.back() == '_')
            stem.pop_back();
        if (stem.empty())
            stem = "blockout";

        const std::filesystem::path outputPath = std::filesystem::path("assets") /
            "generated" / "blockouts" /
            (stem + "_" + std::to_string(static_cast<uint64_t>(_entity->GetUUID())) + ".obj");
        std::string error = {};
        if (!ExportBlockoutObj(_entity->GetComponent<BlockoutShape>(), outputPath, &error))
        {
            Debug::Warning("Could not bake blockout '%s': %s", _entity->GetName().c_str(), error.c_str());
            return false;
        }

        const int modelId = AssetManager::LoadModel(outputPath.generic_string());
        if (modelId < 0)
        {
            Debug::Warning("Could not load baked blockout model '%s'.", outputPath.generic_string().c_str());
            return false;
        }

        const SceneHistoryState beforeState = CaptureSceneHistoryState();
        _entity->RemoveComponent<BlockoutShape>();
        Model &model = _entity->AddOrReplaceComponent<Model>();
        model.modelId = modelId;
        model.staticModel = true;
        if (_entity->HasComponent<MeshCollider>())
        {
            MeshCollider &collider = _entity->GetComponent<MeshCollider>();
            collider.useAttachedModel = true;
            collider.modelId = -1;
            collider.modelPath.clear();
        }
        m_assetPaths = FindFilesInFolder("assets", "");
        CommitSceneHistoryImmediateChange(beforeState);
        Debug::Log("Baked blockout '%s' to '%s'.", _entity->GetName().c_str(), outputPath.generic_string().c_str());
        return true;
    }

    void Editor::StartPlayModeAt(const Canis::Vector3 *_position)
    {

#if !CANIS_CSHARP
        if(m_scene && Scripting::HasManagedScripts(*m_scene)) {
            m_playStatus="This scene requires CANIS_ENABLE_CSHARP=ON.";return;
        }
#endif
        ExitMeshEdit();
        if (m_scene == nullptr || m_window == nullptr || m_mode != EditorMode::EDIT)
            return;
#if CANIS_CSHARP
        if (m_csharp)
        {
            // A save followed immediately by Play must not bypass the polling interval.
            // A pending Play already requested and awaited this snapshot.
            // Refreshing again here would endlessly restart an asynchronous scan.
            if (!m_playPending) m_csharp->RefreshSources();
            m_csharp->Tick(false, false, 0, false);
            if (!m_csharp->ReadyToPlay())
            {
                if (m_csharp->HasBuildError() && !m_csharp->Busy())
                {
                    m_playStatus = "C# build failed";
                    return;
                }
                m_playPending = true;
                m_pendingPlayEpoch = m_scene->ScriptingEpoch();
                m_pendingPlayHasPosition = _position != nullptr;
                if (_position) m_pendingPlayPosition = *_position;
                m_playStatus = "Compiling C#...";
                if (!m_csharp->Busy() && !m_csharp->ReloadOnSave()) m_csharp->RequestBuild();
                return;
            }
        }
#endif
        m_playPending = false;
        m_playStatus.clear();

        m_vrPlayError.clear();
        if (m_playTarget != 0 && !m_app->StartEditorVR(m_playTarget == 2, m_vrPlayError, m_vrFoveation))
        {
            if (m_playTarget == 2)
            {
                Debug::Error("VR simulation Play: %s", m_vrPlayError.c_str());
                return;
            }
            Debug::Warning("Headset unavailable; starting desktop Play: %s", m_vrPlayError.c_str());
        }

        RestoreAnimationPreviewState();
        FlushSceneHistoryPendingChange();
        m_window->SetSync(m_app->GetVR() ? Window::IMMEDIATE : static_cast<Window::Sync>(Canis::GetProjectConfig().syncMode));
        Time::SetTargetFPS(!m_app->GetVR() && Canis::GetProjectConfig().useFrameLimit
            ? Canis::GetProjectConfig().frameLimit + 0.0f
            : 100000.0f);
        g_lastPlaySceneNode = m_scene->EncodeScene();
        g_lastPlayScenePath = m_scene->m_path;

        if (_position != nullptr)
        {
            Entity *player = m_scene->GetEntityWithTag("Player");
            if (player == nullptr)
                player = m_scene->GetEntityWithTag("player");
            if (player != nullptr && player->HasComponent<Transform>())
            {
                Transform &transform = player->GetComponent<Transform>();
                Vector3 position = *_position;
                position.y += EditorSpawnGroundOffset(transform.GetGlobalScale(), transform.GetGlobalRotation(),
                    player->HasComponent<BoxCollider>() ? &player->GetComponent<BoxCollider>() : nullptr,
                    player->HasComponent<SphereCollider>() ? &player->GetComponent<SphereCollider>() : nullptr,
                    player->HasComponent<CapsuleCollider>() ? &player->GetComponent<CapsuleCollider>() : nullptr);
                if (transform.parent == nullptr)
                    transform.position = position;
                else
                    transform.position = Vector3(glm::inverse(transform.parent->GetComponent<Transform>().GetModelMatrix()) * Vector4(position, 1.0f));
            }
            else
            {
                Debug::Warning("Play From Here needs an entity tagged 'Player'. Starting without relocation.");
            }
        }

        m_scene->ActivateCombinedModelsForPlay();
        m_showGamePanel = true;
        m_focusGamePanelNextFrame = true;
        m_mode = EditorMode::PLAY;
    }

    void Editor::NotifyAnimationPropertyEdited(
        Canis::Entity &_entity,
        const std::string &_componentName,
        const std::string &_propertyName,
        AnimationValueType _type,
        AnimationInterpolation _interpolation,
        const AnimationValue &_value)
    {
        if (!m_animationRecordEnabled || m_scene == nullptr || m_app == nullptr)
            return;

        if (_componentName.empty() || _propertyName.empty() || _type == AnimationValueType::NONE)
            return;

        if (m_animationClipStatePath.empty())
            m_animationClipStatePath = ResolveRememberedAnimationClipPath();

        if (m_animationClipStatePath.empty())
            return;

        AnimationClipAsset *clip = AssetManager::GetAnimationClip(m_animationClipStatePath);
        if (clip == nullptr)
            return;

        Entity *root = (m_animationTargetUUID != UUID(0)) ? m_scene->GetEntityWithUUID(m_animationTargetUUID) : nullptr;
        if (root == nullptr)
        {
            if (m_index >= 0 && m_index < static_cast<int>(m_scene->GetEntities().size()))
                root = m_scene->GetEntities()[m_index];

            if (root != nullptr)
                m_animationTargetUUID = root->GetUUID();
        }

        if (root == nullptr)
            return;

        std::string relativePath = {};
        if (root != &_entity && !BuildAnimationRelativePath(*root, _entity, relativePath))
            return;

        AnimationTrack *track = FindOrCreateAnimationTrack(
            *clip,
            relativePath,
            _componentName,
            _propertyName,
            _type,
            _interpolation);
        if (track == nullptr)
            return;

        const float keyTime = std::max(m_animationTime, 0.0f);
        bool updatedExisting = false;
        for (AnimationKeyframe &key : track->keys)
        {
            if (std::fabs(key.time - keyTime) <= kAnimationEditorKeyTimeEpsilon)
            {
                key.value = _value;
                updatedExisting = true;
                break;
            }
        }

        if (!updatedExisting)
            track->keys.push_back(AnimationKeyframe{ keyTime, _value });

        SortAnimationTrackKeys(*track);
        RefreshAnimationClipLength(*clip);
        (void)clip->Save();
        RememberLastAnimationClipAssetPath(m_animationClipStatePath);
    }

    void Editor::RebuildPrefabInstance(Canis::Entity *_entity)
    {
        if (_entity == nullptr || !_entity->HasComponent<PrefabInstance>())
            return;

        if (std::find(m_queuedPrefabInstanceRebuilds.begin(), m_queuedPrefabInstanceRebuilds.end(), _entity->GetUUID()) ==
            m_queuedPrefabInstanceRebuilds.end())
        {
            m_queuedPrefabInstanceRebuilds.push_back(_entity->GetUUID());
        }
    }

    void Editor::RebuildAllPrefabInstances()
    {
        m_rebuildAllPrefabInstancesRequested = true;
    }

    void Editor::ApplyPrefabInstanceOverrides(Canis::Entity *_entity)
    {
        if (m_scene == nullptr || _entity == nullptr || !_entity->HasComponent<PrefabInstance>())
            return;

        PrefabInstance &prefabInstance = _entity->GetComponent<PrefabInstance>();
        const std::string prefabPath = AssetManager::ResolvePath(prefabInstance.prefab);
        if (prefabPath.empty())
            return;

        MetaFileAsset *meta = AssetManager::GetMetaFile(prefabPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::SCENE)
            return;

        std::vector<Canis::Entity*> exportRoots = {};
        if (prefabInstance.firstEntity != nullptr && prefabInstance.firstEntity != _entity)
        {
            if (std::vector<Canis::Entity>*children = GetHierarchyChildren(_entity))
            {
                for (Canis::Entity *child : *children)
                {
                    if (child != nullptr)
                        exportRoots.push_back(child);
                }
            }
        }

        if (exportRoots.empty())
            exportRoots.push_back(_entity);

        if (!ExportHierarchyRootsToPrefabAsset(*m_scene, exportRoots, prefabPath))
            return;

        prefabInstance.prefab = MakeSceneAssetHandleFromPath(prefabPath);
        AssignPrefabHandle(_entity, prefabInstance.prefab);
        NotifySceneChanged();
        m_selectedAssetPath = prefabPath;
        m_forceRefresh = true;
    }

    Canis::Entity* Editor::RebuildPrefabInstanceNow(Canis::Entity *_entity, bool _focusSelection)
    {
        if (m_scene == nullptr || _entity == nullptr || !_entity->HasComponent<PrefabInstance>())
            return nullptr;

        PrefabInstance &prefabInstance = _entity->GetComponent<PrefabInstance>();
        if (prefabInstance.prefab.Empty())
            return nullptr;

        struct SavedTransformState
        {
            bool valid = false;
            Vector3 position = Vector3(0.0f);
            Quaternion rotation = Quaternion(Vector3(0.0f));
            Vector3 scale = Vector3(1.0f);
        };

        struct SavedRectLayoutState
        {
            bool valid = false;
            Vector2 size = Vector2(0.0f);
            Vector2 anchorMin = Vector2(0.5f);
            Vector2 anchorMax = Vector2(0.5f);
            Vector2 pivot = Vector2(0.5f);
            Vector2 originOffset = Vector2(0.0f);
            Vector2 rotationOriginOffset = Vector2(0.0f);
        };

        auto saveTransformState = [](Canis::Entity *_target) -> SavedTransformState
        {
            SavedTransformState state = {};
            if (_target == nullptr || !_target->HasComponent<Transform>())
                return state;

            const Transform &transform = _target->GetComponent<Transform>();
            state.valid = true;
            state.position = transform.position;
            state.rotation = transform.rotation;
            state.scale = transform.scale;
            return state;
        };

        auto saveRectLayoutState = [](Canis::Entity *_target) -> SavedRectLayoutState
        {
            SavedRectLayoutState state = {};
            if (_target == nullptr || !_target->HasComponent<RectLayout>())
                return state;

            const RectLayout &transform = _target->GetComponent<RectLayout>();
            state.valid = true;
            state.size = transform.size;
            state.anchorMin = transform.anchorMin;
            state.anchorMax = transform.anchorMax;
            state.pivot = transform.pivot;
            state.originOffset = transform.originOffset;
            state.rotationOriginOffset = transform.rotationOriginOffset;
            return state;
        };

        auto applyTransformState = [](Canis::Entity *_target, const SavedTransformState &_state) -> void
        {
            if (_target == nullptr || !_state.valid || !_target->HasComponent<Transform>())
                return;

            Transform &transform = _target->GetComponent<Transform>();
            transform.position = _state.position;
            transform.rotation = _state.rotation;
            transform.scale = _state.scale;
        };

        auto applyRectLayoutState = [](Canis::Entity *_target, const SavedRectLayoutState &_state) -> void
        {
            if (_target == nullptr || !_state.valid || !_target->HasComponent<RectLayout>())
                return;

            RectLayout &transform = _target->GetComponent<RectLayout>();
            transform.size = _state.size;
            transform.anchorMin = _state.anchorMin;
            transform.anchorMax = _state.anchorMax;
            transform.pivot = _state.pivot;
            transform.originOffset = _state.originOffset;
            transform.rotationOriginOffset = _state.rotationOriginOffset;
        };

        Canis::Entity *parent = GetHierarchyParent(_entity);
        int childIndex = -1;
        if (parent != nullptr)
        {
            if (std::vector<Canis::Entity>*siblings = GetHierarchyChildren(parent))
            {
                auto it = std::find(siblings->begin(), siblings->end(), _entity);
                if (it != siblings->end())
                    childIndex = static_cast<int>(std::distance(siblings->begin(), it));
            }
        }

        int rootIndex = -1;
        if (parent == nullptr)
        {
            auto it = std::find(m_hierarchyRootOrder.begin(), m_hierarchyRootOrder.end(), _entity->GetUUID());
            if (it != m_hierarchyRootOrder.end())
                rootIndex = static_cast<int>(std::distance(m_hierarchyRootOrder.begin(), it));
            else
                rootIndex = static_cast<int>(m_hierarchyRootOrder.size());
        }

        const std::string instanceName = _entity->GetName();
        const TagId instanceTag = _entity->GetTag();
        const bool instanceActive = _entity->Active();
        const SavedTransformState rootTransformState = saveTransformState(_entity);
        const SavedRectLayoutState rootRectState = saveRectLayoutState(_entity);
        const SavedTransformState firstTransformState = saveTransformState(prefabInstance.firstEntity);
        const SavedRectLayoutState firstRectState = saveRectLayoutState(prefabInstance.firstEntity);
        const SceneAssetHandle prefabHandle = prefabInstance.prefab;

        std::vector<Canis::UUID> updatedRootOrder = m_hierarchyRootOrder;
        if (parent == nullptr)
        {
            if (auto it = std::find(updatedRootOrder.begin(), updatedRootOrder.end(), _entity->GetUUID()); it != updatedRootOrder.end())
                updatedRootOrder.erase(it);
        }

        m_scene->Destroy(*_entity);
        NotifySceneChanged();

        Canis::Entity *newTopLevel = InstantiatePrefabHierarchyRoot(*m_scene, prefabHandle, instanceName);
        if (newTopLevel == nullptr)
            return nullptr;

        newTopLevel->GetName() = instanceName;
        newTopLevel->GetTag() = instanceTag;
        newTopLevel->Active() = instanceActive;

        if (parent != nullptr)
        {
            const bool parented =
                (childIndex >= 0)
                    ? SetHierarchyParentAtIndexKeepingLocal(newTopLevel, parent, static_cast<std::size_t>(childIndex))
                    : SetHierarchyParentKeepingLocal(newTopLevel, parent);

            if (!parented)
            {
                m_scene->Destroy(*newTopLevel);
                return nullptr;
            }
        }
        else
        {
            InsertRootEntityOrder(updatedRootOrder, newTopLevel, rootIndex);
            m_hierarchyRootOrder = updatedRootOrder;
        }

        applyTransformState(newTopLevel, rootTransformState);
        applyRectLayoutState(newTopLevel, rootRectState);

        if (newTopLevel->HasComponent<PrefabInstance>())
        {
            PrefabInstance &newPrefabInstance = newTopLevel->GetComponent<PrefabInstance>();
            applyTransformState(newPrefabInstance.firstEntity, firstTransformState);
            applyRectLayoutState(newPrefabInstance.firstEntity, firstRectState);
        }

        if (_focusSelection)
        {
            FocusEntity(newTopLevel);
            m_selectedAssetPath.clear();
        }
        m_forceRefresh = true;
        return newTopLevel;
    }

    void Editor::ProcessQueuedPrefabRebuilds()
    {
        if (m_scene == nullptr)
            return;

        if (!m_rebuildAllPrefabInstancesRequested && m_queuedPrefabInstanceRebuilds.empty())
            return;

        const bool rebuildAll = m_rebuildAllPrefabInstancesRequested;
        std::vector<Canis::UUID> targets = {};
        targets.reserve(m_queuedPrefabInstanceRebuilds.size() + m_scene->GetEntities().size());

        if (rebuildAll)
        {
            for (Canis::Entity *entity : m_scene->GetEntities())
            {
                if (entity == nullptr || !entity->HasComponent<PrefabInstance>())
                    continue;

                // Rebuild only the outermost instances in the first pass. A
                // parent rebuild destroys and recreates its expanded children,
                // so rebuilding nested instances first would immediately lose
                // those changes.
                bool hasPrefabAncestor = false;
                for (Canis::Entity *parent = GetHierarchyParent(entity);
                     parent != nullptr;
                     parent = GetHierarchyParent(parent))
                {
                    if (parent->HasComponent<PrefabInstance>())
                    {
                        hasPrefabAncestor = true;
                        break;
                    }
                }
                if (!hasPrefabAncestor)
                    targets.push_back(entity->GetUUID());
            }
        }

        targets.insert(targets.end(), m_queuedPrefabInstanceRebuilds.begin(), m_queuedPrefabInstanceRebuilds.end());

        m_queuedPrefabInstanceRebuilds.clear();
        m_rebuildAllPrefabInstancesRequested = false;

        Canis::UUID selectedUuid = Canis::UUID(0);
        if (m_index >= 0 && m_index < static_cast<int>(m_scene->GetEntities().size()) && m_scene->GetEntities()[m_index] != nullptr)
            selectedUuid = m_scene->GetEntities()[m_index]->GetUUID();

        std::unordered_set<Canis::UUID> seen = {};
        const bool multipleTargets = targets.size() > 1;

        for (Canis::UUID uuid : targets)
        {
            if (!seen.insert(uuid).second)
                continue;

            Canis::Entity *entity = m_scene->GetEntityWithUUID(uuid);
            if (entity == nullptr || !entity->HasComponent<PrefabInstance>())
                continue;

            const bool focusSelection = !multipleTargets || uuid == selectedUuid;
            Canis::Entity *rebuilt = RebuildPrefabInstanceNow(entity, focusSelection);
            if (rebuilt != nullptr && uuid == selectedUuid)
                selectedUuid = rebuilt->GetUUID();

            if (rebuildAll && rebuilt != nullptr)
            {
                // The rebuilt parent may contain nested prefab instances with
                // fresh UUIDs. Re-discover them from the new hierarchy and
                // rebuild parent-to-child so a single action fully propagates
                // edits to nested UI prefabs such as gameplay HUD cards.
                std::function<void(Canis::Entity*)> rebuildNested;
                rebuildNested = [&](Canis::Entity *parent)
                {
                    std::vector<Canis::UUID> nestedRoots = {};
                    std::function<void(Canis::Entity*)> collectNested;
                    collectNested = [&](Canis::Entity *candidate)
                    {
                        if (candidate == nullptr)
                            return;
                        if (candidate->HasComponent<PrefabInstance>())
                        {
                            nestedRoots.push_back(candidate->GetUUID());
                            return;
                        }
                        if (std::vector<Canis::Entity>*children = GetHierarchyChildren(candidate))
                        {
                            for (Canis::Entity *child : *children)
                                collectNested(child);
                        }
                    };

                    if (std::vector<Canis::Entity>*children = GetHierarchyChildren(parent))
                    {
                        for (Canis::Entity *child : *children)
                            collectNested(child);
                    }

                    for (Canis::UUID nestedUuid : nestedRoots)
                    {
                        Canis::Entity *nested = m_scene->GetEntityWithUUID(nestedUuid);
                        if (nested == nullptr || !nested->HasComponent<PrefabInstance>())
                            continue;
                        Canis::Entity *nestedRebuilt = RebuildPrefabInstanceNow(nested, false);
                        if (nestedRebuilt != nullptr)
                            rebuildNested(nestedRebuilt);
                    }
                };
                rebuildNested(rebuilt);
            }
        }
    }

    void Editor::FrameEntityInScene(Canis::Entity *_entity)
    {
        if (!m_scene) return;
        Vector3 minimum(0), maximum(0);
        bool found = false, hasModels = false;
        auto include = [&](Vector3 lo, Vector3 hi) {
            if (!found) { minimum = lo; maximum = hi; found = true; }
            else { minimum = glm::min(minimum, lo); maximum = glm::max(maximum, hi); }
        };
        for (auto* candidate : m_scene->GetEntities()) {
            if (!candidate || !candidate->HasComponent<Transform>()) continue;
            auto& spatial = candidate->GetComponent<Transform>();
            if (_entity && candidate != _entity) {
                auto parent = spatial.parent;
                while (parent && parent != _entity && parent.HasComponent<Transform>()) parent = parent.GetComponent<Transform>().parent;
                if (parent != _entity) continue;
            }
            Vector3 lo, hi;
            if (BuildEntityModelWorldBounds(candidate, spatial.GetModelMatrix(), lo, hi)) {
                include(lo, hi); hasModels = true;
            }
        }
        if (!hasModels) {
            for (auto* candidate : m_scene->GetEntities()) {
                if (!candidate || !candidate->HasComponent<RectLayout>()) continue;
                auto& layout = candidate->GetComponent<RectLayout>();
                if (_entity && candidate != _entity && !layout.IsChildOf(_entity)) continue;
                const auto lo = layout.GetRectMin(), size = layout.GetResolvedSize();
                if (size.x > 0 && size.y > 0) include(Vector3(lo, 0), Vector3(lo + size, 0));
            }
            if (found) {
                m_sceneCameraMode = SceneCameraMode::SCENE_CAMERA_2D;
                const auto size = Max(Vector2(maximum - minimum), Vector2(1));
                const float width = float(m_gameViewportWidth > 0 ? m_gameViewportWidth : 640);
                const float height = float(m_gameViewportHeight > 0 ? m_gameViewportHeight : 480);
                m_editorCamera2DScale = Clamp(.85f * Min(width / size.x, height / size.y),
                                              EditorCamera2DMinScale, EditorCamera2DMaxScale);
                m_editorCamera2DPosition = Vector2((minimum + maximum) * .5f) * m_editorCamera2DScale;
                MarkSceneCameraConfigDirty();
                return;
            }
        }
        if (!found) {
            if (!_entity || !_entity->HasComponent<Transform>()) return;
            const auto position = _entity->GetComponent<Transform>().GetGlobalPosition();
            include(position - Vector3(.25f), position + Vector3(.25f));
        }
        const Vector3 target = (minimum + maximum) * .5f;
        const float radius = std::max(glm::length(maximum - minimum) * .5f, .025f);

        const float yaw = DEG2RAD * m_editorCamera3DYaw;
        const float pitch = DEG2RAD * m_editorCamera3DPitch;

        Vector3 forward = Vector3(
            std::cos(pitch) * std::cos(yaw),
            std::sin(pitch),
            std::cos(pitch) * std::sin(yaw));

        if (glm::length(forward) <= 0.0001f)
            forward = Vector3(0.0f, 0.0f, -1.0f);
        else
            forward = glm::normalize(forward);

        const float halfFovRadians = DEG2RAD * m_editorCamera3DFovDegrees * 0.5f;
        const float fovTangent = std::max(std::tan(halfFovRadians), 0.15f);
        const float aspect = float((m_gameViewportWidth > 0 ? m_gameViewportWidth : 640)) / (m_gameViewportHeight > 0 ? m_gameViewportHeight : 480);
        const float limitingHalfFov = std::min(halfFovRadians, std::atan(fovTangent * aspect));
        const float distance = std::clamp(radius * 1.15f / std::sin(limitingHalfFov), .1f, 1500.0f);

        m_sceneCameraMode = SceneCameraMode::SCENE_CAMERA_3D;
        m_editorCamera3DPosition = target - forward * distance;
        MarkSceneCameraConfigDirty();
    }

    void Editor::InputEntity(const std::string& name, Entity*& variable) { InputEntity(name, nullptr, variable); }
    void Editor::InputEntity(const std::string& name, const char* suffix, Entity*& variable) {
        Entity safe;
        if (m_scene) for (auto* candidate : m_scene->GetEntities()) {
            if (candidate && candidate == variable) { safe = *candidate; break; }
        }
        InputEntity(name, suffix, safe);
        variable = safe.TryGet();
    }

    void Editor::InputEntity(const std::string &_name, Entity &_variable)
    {
        InputEntity(_name, nullptr, _variable);
    }

    void Editor::InputEntity(const std::string &_name, const char *_idSuffix, Entity &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string label;
        Canis::Entity *entity = _variable.TryGet();
        if (entity)
            label = "[entity] " + entity->GetName();
        else
            label = _variable.GetUUID() == UUID(0) ? "[ none ]" : "[ missing entity " + std::to_string(static_cast<uint64_t>(_variable.GetUUID())) + " ]";

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(), 0));

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG"))
            {
                const Canis::UUID dropped = *static_cast<const Canis::UUID *>(payload->Data);
                Canis::Entity *e = m_scene->GetEntityWithUUID(dropped);

                if (e)
                    *&_variable = e;
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            if (entity)
            {
                SceneHistoryIgnoreScope navigation;
                FocusEntity(entity);
            }
        }

        if (ImGui::BeginPopupContextItem("ctx"))
        {
            if (ImGui::MenuItem("Clear"))
                *&_variable = nullptr;

            {
                SceneHistoryIgnoreScope navigation;
                if (ImGui::MenuItem("Select in Hierarchy", nullptr, false, entity != nullptr))
                    FocusEntity(entity);
            }

            ImGui::EndPopup();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputAnimationClip(const std::string& _name, Canis::AnimationClip2DID &_variable)
    {
        InputAnimationClip(_name, nullptr, _variable);
    }

    void Editor::InputAnimationClipAsset(const std::string &_name, Canis::AnimationClipAssetHandle &_variable)
    {
        InputAnimationClipAsset(_name, nullptr, _variable);
    }

    void Editor::InputAnimatorControllerAsset(const std::string &_name, Canis::AnimatorControllerAssetHandle &_variable)
    {
        InputAnimatorControllerAsset(_name, nullptr, _variable);
    }

    void Editor::InputAudioAsset(const std::string &_name, Canis::AudioAssetHandle &_variable)
    {
        InputAudioAsset(_name, nullptr, _variable);
    }

    void Editor::InputAudioAsset(const std::string &_name, const char *_idSuffix, Canis::AudioAssetHandle &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = _variable.path;
        if (_variable.uuid != UUID(0))
        {
            const std::string pathFromUUID = AssetManager::GetPath(_variable.uuid);
            if (pathFromUUID != "Path was not found in AssetLibrary")
                resolvedPath = pathFromUUID;
        }

        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);

                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::AUDIO)
                    {
                        _variable.uuid = meta->uuid;
                        _variable.path = path;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("audio_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_audio_asset"))
        {
            _variable.uuid = UUID(0);
            _variable.path.clear();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputAnimationClip(const std::string& _name, const char *_idSuffix, Canis::AnimationClip2DID &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        const char* empty = "[ empty ]";

        if (auto *meta = AssetManager::GetMetaFile(AssetManager::GetPath(_variable)))
            ImGui::Button(meta->name.c_str(), ImVec2(EditorUI::ControlWidth(), 0));
        else
            ImGui::Button(empty, ImVec2(EditorUI::ControlWidth(), 0));
        NavigateAssetReference(_variable >= 0 ? AssetManager::GetPath(_variable) : std::string{});

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData*>(payload->Data);
                std::string path = AssetManager::GetPath(dropped.uuid);
                SpriteAnimationAsset* asset = AssetManager::GetSpriteAnimation(path);

                if (asset)
                {
                    _variable = AssetManager::GetID(path);
                }
            }
            ImGui::EndDragDropTarget();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputAnimationClipAsset(const std::string &_name, const char *_idSuffix, Canis::AnimationClipAssetHandle &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = AssetManager::ResolvePath(_variable);
        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::ANIMATIONCLIP)
                    {
                        _variable.uuid = meta->uuid;
                        _variable.path = path;
                        RememberLastAnimationClipAssetPath(path);
                        m_animationClipStatePath = path;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("animation_clip_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
            }

            if (!resolvedPath.empty() && ImGui::MenuItem("Open In Animation"))
            {
                m_animationClipStatePath = resolvedPath;
                RememberLastAnimationClipAssetPath(resolvedPath);
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_animation_clip_asset"))
        {
            _variable.uuid = UUID(0);
            _variable.path.clear();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputAnimatorControllerAsset(const std::string &_name, const char *_idSuffix, Canis::AnimatorControllerAssetHandle &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = AssetManager::ResolvePath(_variable);
        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::ANIMATORCONTROLLER)
                    {
                        _variable.uuid = meta->uuid;
                        _variable.path = path;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("animator_controller_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_animator_controller_asset"))
        {
            _variable.uuid = UUID(0);
            _variable.path.clear();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputSceneAsset(const std::string &_name, Canis::SceneAssetHandle &_variable)
    {
        InputSceneAsset(_name, nullptr, _variable);
    }

    void Editor::InputSceneAsset(const std::string &_name, const char *_idSuffix, Canis::SceneAssetHandle &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = _variable.path;
        if (_variable.uuid != UUID(0))
        {
            const std::string pathFromUUID = AssetManager::GetPath(_variable.uuid);
            if (pathFromUUID != "Path was not found in AssetLibrary")
                resolvedPath = pathFromUUID;
        }

        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);

                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::SCENE)
                    {
                        _variable.uuid = meta->uuid;
                        _variable.path = path;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("scene_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_scene_asset"))
        {
            _variable.uuid = UUID(0);
            _variable.path.clear();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputTextureAsset(const std::string &_name, const char *_idSuffix, Canis::TextureAssetHandle &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = _variable.path;
        if (_variable.uuid != UUID(0))
        {
            const std::string pathFromUUID = AssetManager::GetPath(_variable.uuid);
            if (pathFromUUID != "Path was not found in AssetLibrary")
                resolvedPath = pathFromUUID;
        }

        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);

                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::TEXTURE)
                    {
                        _variable.uuid = meta->uuid;
                        _variable.path = path;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("texture_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_texture_asset"))
        {
            _variable.uuid = UUID(0);
            _variable.path.clear();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputMaterialAsset(const std::string &_name, const char *_idSuffix, Canis::MaterialAssetHandle &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = _variable.path;
        if (_variable.uuid != UUID(0))
        {
            const std::string pathFromUUID = AssetManager::GetPath(_variable.uuid);
            if (pathFromUUID != "Path was not found in AssetLibrary")
                resolvedPath = pathFromUUID;
        }

        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);

                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::MATERIAL)
                    {
                        _variable.uuid = meta->uuid;
                        _variable.path = path;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("material_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_material_asset"))
        {
            _variable.uuid = UUID(0);
            _variable.path.clear();
        }

        PopInspectorFieldID(_idSuffix);
    }

    void Editor::InputModelAsset(const std::string &_name, const char *_idSuffix, Canis::ModelAssetHandle &_variable)
    {
        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = _variable.path;
        if (_variable.uuid != UUID(0))
        {
            const std::string pathFromUUID = AssetManager::GetPath(_variable.uuid);
            if (pathFromUUID != "Path was not found in AssetLibrary")
                resolvedPath = pathFromUUID;
        }

        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);

                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::MODEL)
                    {
                        _variable.uuid = meta->uuid;
                        _variable.path = path;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("model_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_model_asset"))
        {
            _variable.uuid = UUID(0);
            _variable.path.clear();
        }

        PopInspectorFieldID(_idSuffix);
    }

    bool Editor::InputTerrainAsset(const std::string &_name, Canis::TerrainAssetHandle &_variable)
    {
        return InputTerrainAsset(_name, nullptr, _variable);
    }

    bool Editor::InputTerrainAsset(const std::string &_name, const char *_idSuffix, Canis::TerrainAssetHandle &_variable)
    {
        bool changed = false;

        PushInspectorFieldID(_name.c_str(), _idSuffix);
        EditorUI::PropertyLabel(_name.c_str());

        std::string resolvedPath = AssetManager::ResolvePath(_variable);
        if (!resolvedPath.empty())
            _variable.path = resolvedPath;

        std::string label = "[ none ]";
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
                label = meta->name;
            else
                label = resolvedPath;
        }

        ImGui::Button(label.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
        NavigateAssetReference(resolvedPath);

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                std::string path = AssetManager::GetPath(dropped.uuid);
                if (path == "Path was not found in AssetLibrary" && dropped.path[0] != '\0')
                    path = dropped.path;

                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::TERRAIN)
                    {
                        TerrainAssetHandle next = {};
                        next.uuid = meta->uuid;
                        next.path = meta->path;

                        if (next.uuid != _variable.uuid || next.path != _variable.path)
                        {
                            _variable = next;
                            changed = true;
                        }
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("terrain_asset_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                if (!_variable.Empty())
                {
                    _variable.uuid = UUID(0);
                    _variable.path.clear();
                    changed = true;
                }
            }

            ImGui::EndPopup();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("X##clear_terrain_asset"))
        {
            if (!_variable.Empty())
            {
                _variable.uuid = UUID(0);
                _variable.path.clear();
                changed = true;
            }
        }

        PopInspectorFieldID(_idSuffix);

        return changed;
    }

    bool Editor::IsDescendantOf(Canis::Entity *_parent, Canis::Entity *_potentialChild)
    {
        if (!_parent || !_potentialChild)
            return false;

        auto* spatial = _parent->TryGetComponent<Transform>();
        auto* children = spatial ? &spatial->children : nullptr;

        if (children == nullptr)
            return false;

        for (Entity* child : *children)
        {
            if (!child)
                continue;
            if (child == _potentialChild)
                return true;
            if (IsDescendantOf(child, _potentialChild))
                return true;
        }

        return false;
    }

    static std::vector<Canis::Entity>* GetHierarchyChildren(Canis::Entity* entity)
    {
        auto* spatial = entity ? entity->TryGetComponent<Transform>() : nullptr;
        return spatial ? &spatial->children : nullptr;
    }
    static Canis::Entity* GetHierarchyParent(Canis::Entity* entity)
    {
        auto* spatial = entity ? entity->TryGetComponent<Transform>() : nullptr;
        return spatial ? spatial->parent.TryGet() : nullptr;
    }
    static bool SetHierarchyParent(Canis::Entity* child, Canis::Entity* parent)
    {
        auto* spatial = child ? child->TryGetComponent<Transform>() : nullptr;
        if (!spatial || (parent && !parent->HasComponent<Transform>())) return false;
        spatial->SetParent(parent);
        return true;
    }
    static bool SetHierarchyParentAtIndex(Canis::Entity* child, Canis::Entity* parent, std::size_t index)
    {
        auto* spatial = child ? child->TryGetComponent<Transform>() : nullptr;
        if (!spatial || (parent && !parent->HasComponent<Transform>())) return false;
        spatial->SetParentAtIndex(parent, index);
        return true;
    }
    static bool UnparentHierarchyEntity(Canis::Entity* entity) { return SetHierarchyParent(entity, nullptr); }

    static void GetHierarchyChildrenRecursive(Canis::Entity* _entity, std::vector<Canis::Entity*> &_entities)
    {
        std::vector<Canis::Entity>* children = GetHierarchyChildren(_entity);
        if (children == nullptr)
            return;

        for (std::size_t i = 0; i < children->size(); ++i)
        {
            Canis::Entity* e = (*children)[i];
            if (!e)
                continue;

            _entities.push_back(e);

            GetHierarchyChildrenRecursive(e, _entities);
        }
    }

    bool Editor::DuplicateSelectedEntities()
    {
        if (!CanTrackSceneHistory())
            return false;

        const std::vector<Entity*> selected = GetSelectedEntities();
        if (selected.empty())
            return false;

        std::unordered_set<Entity*> selectedSet(selected.begin(), selected.end());
        std::vector<Entity*> roots = {};
        for (Entity *entity : selected)
        {
            bool ancestorSelected = false;
            for (Entity *parent = GetHierarchyParent(entity); parent != nullptr; parent = GetHierarchyParent(parent))
            {
                if (selectedSet.contains(parent))
                {
                    ancestorSelected = true;
                    break;
                }
            }
            if (!ancestorSelected)
                roots.push_back(entity);
        }

        const SceneHistoryState beforeState = CaptureSceneHistoryState();
        std::vector<Entity*> duplicatedRoots = {};
        for (Entity *root : roots)
        {
            YAML::Node nodes(YAML::NodeType::Sequence);
            std::vector<Entity*> hierarchy = {root};
            GetHierarchyChildrenRecursive(root, hierarchy);
            for (Entity *entity : hierarchy)
                nodes.push_back(m_scene->EncodeEntity(*entity));

            std::vector<Entity*> duplicated = m_scene->LoadEntityNodes(nodes, false);
            if (duplicated.empty() || duplicated.front() == nullptr)
                continue;

            Entity *newRoot = duplicated.front();
            newRoot->GetName() = MakeUniqueEntityName(*m_scene, root->GetName());
            if (newRoot->HasComponent<Transform>())
            {
                Transform &transform = newRoot->GetComponent<Transform>();
                transform.position.x += m_gridSnappingEnabled ? std::max(0.01f, m_translationSnap) : 0.25f;
            }
            duplicatedRoots.push_back(newRoot);
        }

        if (duplicatedRoots.empty())
            return false;

        m_selectedEntityUUIDs.clear();
        for (Entity *entity : duplicatedRoots)
            m_selectedEntityUUIDs.push_back(entity->GetUUID());
        SelectEntity(duplicatedRoots.back(), true, false);
        CommitSceneHistoryImmediateChange(beforeState);
        m_forceRefresh = true;
        return true;
    }

    enum class HierarchyEntityKind
    {
        None,
        Rect,
        Transform,
        Mixed
    };

    static std::string ResolveAssetDragPath(const AssetDragData &_dropped)
    {
        std::string path = AssetManager::GetPath(_dropped.uuid);
        if (path.rfind("Path was not found", 0) == 0)
            path = _dropped.path;

        return path;
    }

    static Canis::Entity* FindHierarchyEntityByUUID(const std::vector<Canis::Entity*> &_entities, Canis::UUID _uuid)
    {
        for (Canis::Entity* entity : _entities)
        {
            if (entity != nullptr && entity->GetUUID() == _uuid)
                return entity;
        }

        return nullptr;
    }

    static HierarchyEntityKind GetHierarchyEntityKind(Canis::Entity *_entity)
    {
        if (_entity == nullptr)
            return HierarchyEntityKind::None;



        if (_entity->HasComponent<RectLayout>())
            return HierarchyEntityKind::Rect;

        if (_entity->HasComponent<Transform>())
            return HierarchyEntityKind::Transform;

        return HierarchyEntityKind::None;
    }

    static HierarchyEntityKind GetHierarchyEntityKind(const std::vector<Canis::Entity*> &_entities)
    {
        HierarchyEntityKind kind = HierarchyEntityKind::None;

        for (Canis::Entity* entity : _entities)
        {
            const HierarchyEntityKind entityKind = GetHierarchyEntityKind(entity);
            if (entityKind == HierarchyEntityKind::None)
                return HierarchyEntityKind::None;

            if (kind == HierarchyEntityKind::None)
            {
                kind = entityKind;
                continue;
            }

            if (kind != entityKind)
                return HierarchyEntityKind::Mixed;
        }

        return kind;
    }

    static bool SetHierarchyParentAtIndexKeepingLocal(Canis::Entity *_child, Canis::Entity *_parent, std::size_t _index)
    {
        if (_child == nullptr)
            return false;



        if (Canis::Transform* childTransform = (_child->HasComponent<Transform>() ? &_child->GetComponent<Transform>() : nullptr))
        {
            if (_parent != nullptr && !_parent->HasComponent<Transform>())
                return false;

            const Vector3 localPosition = childTransform->position;
            const Quaternion localRotation = childTransform->rotation;
            const Vector3 localScale = childTransform->scale;
            childTransform->SetParentAtIndex(_parent, _index);
            childTransform->position = localPosition;
            childTransform->rotation = localRotation;
            childTransform->scale = localScale;
            return true;
        }

        return false;
    }

    static bool SetHierarchyParentKeepingLocal(Canis::Entity *_child, Canis::Entity *_parent)
    {
        if (_parent == nullptr)
            return SetHierarchyParent(_child, nullptr);

        if (std::vector<Canis::Entity>* children = GetHierarchyChildren(_parent))
            return SetHierarchyParentAtIndexKeepingLocal(_child, _parent, children->size());

        return false;
    }

    static Canis::Entity* CreatePrefabWrapperEntity(Canis::Scene &_scene, const std::string &_displayName, HierarchyEntityKind _kind)
    {
        if (_kind != HierarchyEntityKind::Rect && _kind != HierarchyEntityKind::Transform)
            return nullptr;

        Canis::Entity* wrapper = _scene.CreateEntity(MakeUniqueEntityName(_scene, _displayName));
        if (wrapper == nullptr)
            return nullptr;

        if (_kind == HierarchyEntityKind::Rect)
            wrapper->AddComponent<RectLayout>();
        else
            wrapper->AddComponent<Transform>();

        return wrapper;
    }

    static void TryAssignPrefabHandle(Canis::Entity *_entity, const SceneAssetHandle &_prefabHandle)
    {
        if (_entity == nullptr || !_entity->HasComponent<NetworkIdentity>())
            return;

        NetworkIdentity &identity = _entity->GetComponent<NetworkIdentity>();
        if (identity.prefab.Empty())
            identity.prefab = _prefabHandle;
    }

    static void AssignPrefabInstanceMetadata(Canis::Entity *_entity, const SceneAssetHandle &_prefabHandle, Canis::Entity *_firstEntity)
    {
        if (_entity == nullptr)
            return;

        PrefabInstance &prefabInstance = *_entity->AddComponent<PrefabInstance>();
        prefabInstance.prefab = _prefabHandle;
        prefabInstance.firstEntity = (_firstEntity != nullptr) ? _firstEntity : _entity;
    }

    static Canis::Entity* InstantiatePrefabHierarchyRoot(Canis::Scene &_scene, const SceneAssetHandle &_prefabHandle, const std::string &_displayName)
    {
        std::vector<Canis::Entity*> roots = _scene.Instantiate(_prefabHandle);
        if (roots.empty())
            return nullptr;

        const std::string uniqueDisplayName = MakeUniqueEntityName(_scene, _displayName);
        if (roots.size() == 1)
        {
            Canis::Entity* root = roots.front();
            if (root != nullptr)
            {
                root->GetName() = uniqueDisplayName;
                AssignPrefabInstanceMetadata(root, _prefabHandle, root);
                TryAssignPrefabHandle(root, _prefabHandle);
            }

            return root;
        }

        const HierarchyEntityKind kind = GetHierarchyEntityKind(roots);
        if (kind != HierarchyEntityKind::Rect && kind != HierarchyEntityKind::Transform)
        {
            Debug::Warning(
                "Editor could not create a single hierarchy item for prefab '%s' because its roots do not share a supported hierarchy type.",
                _prefabHandle.path.c_str());

            for (Canis::Entity* root : roots)
            {
                if (root != nullptr)
                    _scene.Destroy(*root);
            }

            return nullptr;
        }

        Canis::Entity* wrapper = CreatePrefabWrapperEntity(_scene, uniqueDisplayName, kind);
        if (wrapper == nullptr)
        {
            for (Canis::Entity* root : roots)
            {
                if (root != nullptr)
                    _scene.Destroy(*root);
            }

            return nullptr;
        }

        for (std::size_t i = 0; i < roots.size(); ++i)
        {
            if (!SetHierarchyParentAtIndexKeepingLocal(roots[i], wrapper, i))
            {
                _scene.Destroy(*wrapper);

                for (Canis::Entity* root : roots)
                {
                    if (root != nullptr && _scene.GetEntityIndex(*root) >= 0)
                        _scene.Destroy(*root);
                }

                return nullptr;
            }
        }

        AssignPrefabInstanceMetadata(wrapper, _prefabHandle, roots.front());
        TryAssignPrefabHandle(wrapper, _prefabHandle);
        return wrapper;
    }

    static bool InsertRootEntityOrder(std::vector<Canis::UUID> &_rootOrder, Canis::Entity *_entity, int _targetRootPos)
    {
        if (_entity == nullptr)
            return false;

        if (auto it = std::find(_rootOrder.begin(), _rootOrder.end(), _entity->GetUUID()); it != _rootOrder.end())
            _rootOrder.erase(it);

        _targetRootPos = std::clamp(_targetRootPos, 0, static_cast<int>(_rootOrder.size()));
        _rootOrder.insert(_rootOrder.begin() + _targetRootPos, _entity->GetUUID());
        return true;
    }

    static std::string SanitizePrefabAssetStem(const std::string &_name)
    {
        std::string sanitized = {};
        sanitized.reserve(_name.size());

        bool lastWasUnderscore = false;
        for (const char c : _name)
        {
            const unsigned char uc = static_cast<unsigned char>(c);
            if (std::isalnum(uc))
            {
                sanitized.push_back(static_cast<char>(std::tolower(uc)));
                lastWasUnderscore = false;
            }
            else if (!lastWasUnderscore)
            {
                sanitized.push_back('_');
                lastWasUnderscore = true;
            }
        }

        while (!sanitized.empty() && sanitized.front() == '_')
            sanitized.erase(sanitized.begin());
        while (!sanitized.empty() && sanitized.back() == '_')
            sanitized.pop_back();

        if (sanitized.empty())
            sanitized = "new_prefab";

        return sanitized;
    }

    static std::filesystem::path BuildUniquePrefabScenePath(const std::filesystem::path &_targetDirectory, const std::string &_entityName)
    {
        namespace fs = std::filesystem;

        const std::string stem = SanitizePrefabAssetStem(_entityName);
        fs::path candidate = _targetDirectory / (stem + ".scene");
        int index = 1;
        while (fs::exists(candidate) || fs::exists(candidate.string() + ".meta"))
        {
            candidate = _targetDirectory / (stem + "_" + std::to_string(index) + ".scene");
            ++index;
        }

        return candidate;
    }

    static void PrepareExportedPrefabRootNode(YAML::Node &_rootNode)
    {
        if (!_rootNode || !_rootNode.IsMap())
            return;

        _rootNode.remove(PrefabInstance::ScriptName);

        if (YAML::Node transformNode = _rootNode[Transform::ScriptName])
            transformNode["parent"] = static_cast<uint64_t>(0);

        if (YAML::Node networkIdentityNode = _rootNode[NetworkIdentity::ScriptName])
            networkIdentityNode.remove("prefab");
    }

    static bool ExportHierarchyEntityToPrefabAsset(
        Canis::Scene &_scene,
        Canis::Entity &_rootEntity,
        const std::filesystem::path &_targetDirectory,
        std::string &_outPrefabPath)
    {
        namespace fs = std::filesystem;

        _outPrefabPath.clear();
        if (!fs::exists(_targetDirectory) || !fs::is_directory(_targetDirectory))
            return false;

        std::vector<Canis::Entity*> entities = { &_rootEntity };
        GetHierarchyChildrenRecursive(&_rootEntity, entities);

        YAML::Node entitiesNode(YAML::NodeType::Sequence);
        for (Canis::Entity *entity : entities)
        {
            if (entity == nullptr)
                continue;

            entitiesNode.push_back(_scene.EncodeEntity(*entity));
        }

        if (!entitiesNode.IsSequence() || entitiesNode.size() == 0)
            return false;

        YAML::Node rootNode = entitiesNode[0];
        PrepareExportedPrefabRootNode(rootNode);

        YAML::Node prefabSceneRoot(YAML::NodeType::Map);
        prefabSceneRoot["Environment"] = YAML::Node(YAML::NodeType::Map);
        prefabSceneRoot["Entities"] = entitiesNode;

        const fs::path prefabPath = BuildUniquePrefabScenePath(_targetDirectory, _rootEntity.GetName());
        YAML::Emitter out;
        out << prefabSceneRoot;

        std::ofstream file(prefabPath);
        if (!file.is_open())
            return false;

        file << out.c_str();
        file.close();
        if (!file.good())
            return false;

        _outPrefabPath = prefabPath.generic_string();
        return AssetManager::GetMetaFile(_outPrefabPath) != nullptr;
    }

    static bool ExportHierarchyRootsToPrefabAsset(
        Canis::Scene &_scene,
        const std::vector<Canis::Entity*> &_roots,
        const std::string &_prefabPath)
    {
        if (_roots.empty() || _prefabPath.empty())
            return false;

        YAML::Node entitiesNode(YAML::NodeType::Sequence);
        std::vector<std::size_t> rootNodeIndices = {};
        std::unordered_set<uint64_t> seenEntityIds = {};

        for (Canis::Entity *root : _roots)
        {
            if (root == nullptr)
                continue;

            std::vector<Canis::Entity*> entities = { root };
            GetHierarchyChildrenRecursive(root, entities);

            rootNodeIndices.push_back(entitiesNode.size());
            for (Canis::Entity *entity : entities)
            {
                if (entity == nullptr)
                    continue;

                const Canis::UUID liveUUID = _scene.GetLiveEntityUUID(entity);
                if ((uint64_t)liveUUID == 0 || !seenEntityIds.insert((uint64_t)liveUUID).second)
                    continue;

                entitiesNode.push_back(_scene.EncodeEntity(*entity));
            }
        }

        if (!entitiesNode.IsSequence() || entitiesNode.size() == 0)
            return false;

        for (const std::size_t rootNodeIndex : rootNodeIndices)
        {
            if (rootNodeIndex < entitiesNode.size())
            {
                YAML::Node rootNode = entitiesNode[rootNodeIndex];
                PrepareExportedPrefabRootNode(rootNode);
            }
        }

        YAML::Node prefabSceneRoot(YAML::NodeType::Map);
        prefabSceneRoot["Environment"] = YAML::Node(YAML::NodeType::Map);
        prefabSceneRoot["Entities"] = entitiesNode;

        YAML::Emitter out;
        out << prefabSceneRoot;

        std::ofstream file(_prefabPath);
        if (!file.is_open())
            return false;

        file << out.c_str();
        file.close();
        if (!file.good())
            return false;

        return AssetManager::GetMetaFile(_prefabPath) != nullptr;
    }

    static void AssignPrefabHandle(Canis::Entity *_entity, const SceneAssetHandle &_prefabHandle)
    {
        if (_entity == nullptr || !_entity->HasComponent<NetworkIdentity>())
            return;

        NetworkIdentity &identity = _entity->GetComponent<NetworkIdentity>();
        identity.prefab = _prefabHandle;
    }

    static std::string GetModelNodeDisplayName(const ModelAsset &_modelAsset, i32 _nodeIndex)
    {
        std::string nodeName = _modelAsset.GetNodeName(_nodeIndex);
        if (nodeName.empty())
            nodeName = "Node " + std::to_string(_nodeIndex);

        return nodeName;
    }

    static void ApplyModelNodeLocalTransform(Canis::Entity &_entity, const ModelAsset::Node3D &_node)
    {
        Transform &transform = _entity.GetComponent<Transform>();
        transform.position = _node.translation;
        transform.scale = _node.scale;
        transform.rotation = glm::normalize(Quaternion(_node.rotation.w, _node.rotation.x, _node.rotation.y, _node.rotation.z));

        if (_node.hasMatrix)
        {
            Vector3 skew = Vector3(0.0f);
            Vector4 perspective = Vector4(0.0f);
            glm::quat orientation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            Vector3 translation = Vector3(0.0f);
            Vector3 scale = Vector3(1.0f);

            if (glm::decompose(_node.localMatrix, scale, orientation, translation, skew, perspective))
            {
                orientation = glm::normalize(orientation);
                transform.position = translation;
                transform.scale = scale;
                transform.rotation = orientation;
            }
        }
    }

    static void ConfigureModelNodeRenderer(Canis::Entity &_entity, i32 _modelId, i32 _nodeIndex)
    {
        Model &model = _entity.AddOrReplaceComponent<Model>();
        model.modelId = _modelId;
        model.nodeIndex = _nodeIndex;
        model.applyNodeTransform = false;
        model.color = Color(1.0f);

        Material &material = _entity.AddOrReplaceComponent<Material>();
        material.materialId = AssetManager::LoadMaterial("assets/defaults/materials/default.material");
    }

    static Canis::Entity* InstantiateModelNodeHierarchyRecursive(
        Canis::Scene &_scene,
        const ModelAsset &_modelAsset,
        i32 _modelId,
        i32 _nodeIndex,
        const std::string &_entityName)
    {
        const ModelAsset::Node3D *node = _modelAsset.GetNode(_nodeIndex);
        if (node == nullptr)
            return nullptr;

        Canis::Entity *entity = _scene.CreateEntity(_entityName);
        if (entity == nullptr)
            return nullptr;

        entity->AddComponent<Transform>();
        ApplyModelNodeLocalTransform(*entity, *node);

        if (_modelAsset.NodeHasPrimitives(_nodeIndex))
            ConfigureModelNodeRenderer(*entity, _modelId, _nodeIndex);

        for (std::size_t childIndex = 0; childIndex < node->children.size(); ++childIndex)
        {
            const i32 modelChildIndex = node->children[childIndex];
            Canis::Entity *childEntity = InstantiateModelNodeHierarchyRecursive(
                _scene,
                _modelAsset,
                _modelId,
                modelChildIndex,
                GetModelNodeDisplayName(_modelAsset, modelChildIndex));
            if (childEntity == nullptr)
                continue;

            if (!SetHierarchyParentAtIndexKeepingLocal(childEntity, entity, childIndex))
                _scene.Destroy(*childEntity);
        }

        return entity;
    }

    static Canis::Entity* InstantiateModelAssetHierarchyRoot(
        Canis::Scene &_scene,
        const std::string &_displayName,
        i32 _modelId,
        ModelAsset &_modelAsset)
    {
        const std::string uniqueDisplayName = MakeUniqueEntityName(_scene, _displayName);
        const std::vector<i32> &sceneRoots = _modelAsset.GetSceneRoots();

        if (sceneRoots.empty() || _modelAsset.GetNodeCount() <= 0)
        {
            Canis::Entity *entity = _scene.CreateEntity(uniqueDisplayName);
            if (entity == nullptr)
                return nullptr;

            entity->AddComponent<Transform>();
            ConfigureModelNodeRenderer(*entity, _modelId, -1);
            return entity;
        }

        if (sceneRoots.size() == 1)
            return InstantiateModelNodeHierarchyRecursive(_scene, _modelAsset, _modelId, sceneRoots.front(), uniqueDisplayName);

        Canis::Entity *wrapper = _scene.CreateEntity(uniqueDisplayName);
        if (wrapper == nullptr)
            return nullptr;

        wrapper->AddComponent<Transform>();
        for (std::size_t rootIndex = 0; rootIndex < sceneRoots.size(); ++rootIndex)
        {
            const i32 modelRootIndex = sceneRoots[rootIndex];
            Canis::Entity *rootEntity = InstantiateModelNodeHierarchyRecursive(
                _scene,
                _modelAsset,
                _modelId,
                modelRootIndex,
                GetModelNodeDisplayName(_modelAsset, modelRootIndex));
            if (rootEntity == nullptr)
                continue;

            if (!SetHierarchyParentAtIndexKeepingLocal(rootEntity, wrapper, rootIndex))
                _scene.Destroy(*rootEntity);
        }

        return wrapper;
    }

    static bool InstantiateSceneAssetIntoHierarchy(
        Canis::Scene &_scene,
        const AssetDragData &_dropped,
        Canis::Entity *_parent,
        int _childIndex,
        std::vector<Canis::UUID> *_rootOrder,
        int _targetRootPos,
        Canis::Entity* &_outTopLevel)
    {
        _outTopLevel = nullptr;

        const std::string droppedPath = ResolveAssetDragPath(_dropped);
        if (droppedPath.empty())
            return false;

        MetaFileAsset *meta = AssetManager::GetMetaFile(droppedPath);
        if (meta == nullptr)
            return false;

        const std::string displayName = meta->name.empty() ? GetFileName(droppedPath) : meta->name;
        Canis::Entity* topLevel = nullptr;

        if (meta->type == MetaFileAsset::FileType::SCENE)
        {
            const SceneAssetHandle prefabHandle = MakeSceneAssetHandleFromPath(droppedPath);
            topLevel = InstantiatePrefabHierarchyRoot(_scene, prefabHandle, displayName);
        }
        else if (meta->type == MetaFileAsset::FileType::MODEL)
        {
            const i32 modelId = AssetManager::LoadModel(droppedPath);
            ModelAsset *modelAsset = AssetManager::GetModel(modelId);
            if (modelAsset == nullptr)
                return false;

            topLevel = InstantiateModelAssetHierarchyRoot(_scene, displayName, modelId, *modelAsset);
        }
        else if (meta->type == MetaFileAsset::FileType::TERRAIN)
        {
            topLevel = _scene.CreateEntity(displayName);
            if (topLevel == nullptr)
                return false;

            topLevel->AddComponent<Transform>();
            Terrain &terrain = *topLevel->AddComponent<Terrain>();
            terrain.terrain = MakeTerrainAssetHandleFromPath(droppedPath);
            Rigidbody &rigidbody = topLevel->AddOrReplaceComponent<Rigidbody>();
            rigidbody.motionType = RigidbodyMotionType::STATIC;
            rigidbody.useGravity = false;
            RebuildTerrainEntity(*topLevel);
        }
        else
        {
            return false;
        }

        if (topLevel == nullptr)
            return false;

        if (_parent != nullptr)
        {
            const bool parented = (_childIndex >= 0)
                ? SetHierarchyParentAtIndexKeepingLocal(topLevel, _parent, static_cast<std::size_t>(_childIndex))
                : SetHierarchyParentKeepingLocal(topLevel, _parent);

            if (!parented)
            {
                Debug::Warning(
                    "Editor could not parent asset '%s' under '%s' because the hierarchy types do not match.",
                    droppedPath.c_str(),
                    _parent->GetName().c_str());
                _scene.Destroy(*topLevel);
                return false;
            }
        }
        else if (_rootOrder != nullptr)
        {
            InsertRootEntityOrder(*_rootOrder, topLevel, _targetRootPos);
        }

        _outTopLevel = topLevel;
        return true;
    }

    void Editor::DrawHierarchyNode(Canis::Entity *_entity, std::vector<Canis::Entity *> &_entities, bool &_refresh)
    {
        if (!_entity)
            return;

        ScopedEditorFont treeFont(EditorUI::BodySize);
        std::vector<Canis::Entity>*children = GetHierarchyChildren(_entity);

        bool isSelected = IsEntitySelected(_entity) ||
            (m_selectedEntityUUIDs.empty() && m_index >= 0 && m_index < (int)_entities.size() && _entities[m_index] == _entity);

        bool hasChildren = (children != nullptr && !children->empty());

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick;
        if (!hasChildren)
            flags |= ImGuiTreeNodeFlags_Leaf;
        if (isSelected)
            flags |= ImGuiTreeNodeFlags_Selected;

        if (hasChildren &&
            std::find(m_hierarchyRevealPath.begin(), m_hierarchyRevealPath.end(), _entity->GetUUID()) != m_hierarchyRevealPath.end())
        {
            ImGui::SetNextItemOpen(true, ImGuiCond_Always);
        }

        std::string label = (_entity->EditorLocked() ? "[L] " : "") + _entity->GetName() + "##" + std::to_string(_entity->GetUUID());
        bool nodeOpen = ImGui::TreeNodeEx(label.c_str(), flags);

        if (m_hierarchyRevealTargetUUID == _entity->GetUUID())
        {
            ImGui::SetScrollHereY(0.5f);
            m_hierarchyRevealTargetUUID = UUID(0);
            m_hierarchyRevealPath.clear();
        }

        // select on click
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            const bool additive = ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyShift;
            SelectEntity(_entity, additive, ImGui::GetIO().KeyCtrl);
            _refresh = true;
        }

        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        {
            FocusEntity(_entity);
            FrameEntityInScene(_entity);
            _refresh = true;
        }

        // drag source
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
        {
            Canis::UUID uuid = _entity->GetUUID();
            ImGui::SetDragDropPayload("ENTITY_DRAG", &uuid, sizeof(Canis::UUID));
            ImGui::Text("Entity: %s", _entity->GetName().c_str());
            ImGui::TextUnformatted("Drop onto an Assets folder to create a prefab (including children).");
            ImGui::EndDragDropSource();
        }

        // drop ON node = parent and append at end
        if (ImGui::BeginDragDropTarget())
        {
            SceneHistoryEditScope sceneDrop(m_sceneHistoryEditWasActive);
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG"))
            {
                Canis::UUID droppedUUID = *static_cast<const Canis::UUID *>(payload->Data);
                Canis::Entity *droppedEntity = FindHierarchyEntityByUUID(_entities, droppedUUID);

                if (droppedEntity && droppedEntity != _entity)
                {
                    if (!IsDescendantOf(droppedEntity, _entity) &&
                        SetHierarchyParent(droppedEntity, _entity))
                    {
                        _refresh = true;
                    }
                }
            }

            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                Canis::Entity* spawnedEntity = nullptr;
                if (InstantiateSceneAssetIntoHierarchy(*m_scene, dropped, _entity, -1, nullptr, -1, spawnedEntity))
                {
                    FocusEntity(spawnedEntity);
                    m_selectedAssetPath.clear();
                    _refresh = true;
                }
            }
            ImGui::EndDragDropTarget();
        }

        // context menu
        bool removeRequested = false;
        if (ImGui::BeginPopupContextItem())
        {
            int idx = -1;
            for (int i = 0; i < (int)_entities.size(); ++i)
            {
                if (_entities[i] == _entity)
                {
                    idx = i;
                    break;
                }
            }

            if (DrawHierarchyCreateMenu(*this, *m_app, *m_scene, _entity, _refresh))
                NotifySceneChanged();

            if (idx >= 0 && ImGui::MenuItem("Duplicate"))
            {
                Debug::Log("Duplicate");
                Canis::Entity *selected = _entities[idx];

                std::vector<Canis::Entity*> entities;
                entities.push_back(selected);

                // get all entities to duplicate
                GetHierarchyChildrenRecursive(selected, entities);

                // encode entities into sequence of nodes
                YAML::Node nodes;
                for (Canis::Entity* e : entities)
                {
                    nodes.push_back(m_scene->EncodeEntity(*e));
                }

                // option to tell it to generate new UUIDS
                m_scene->LoadEntityNodes(nodes, false);
                NotifySceneChanged();
            }

            if (idx >= 0 && ImGui::MenuItem("Remove"))
            {
                removeRequested = RemoveSceneEntity(_entity);
                _refresh = removeRequested;
            }

            if (!removeRequested)
            {
                for (auto &item : m_app->GetInspectorItemRegistry())
                {
                    if (ImGui::MenuItem((item.name + "##").c_str()))
                    {
                        item.Func(*m_app, *this, *_entity, m_app->GetScriptRegistry());
                        NotifySceneChanged();
                    }
                }
            }

            ImGui::EndPopup();
        }

        if (removeRequested)
        {
            if (nodeOpen)
                ImGui::TreePop();
            return;
        }

        // children + single per-gap drop slots
        if (nodeOpen)
        {
            if (children != nullptr)
            {
                for (std::size_t ci = 0; ci < children->size(); ++ci)
                {
                    Canis::Entity *child = (*children)[ci];
                    if (!child)
                        continue;

                    // drop BEFORE this child -> specific index
                    ImGui::PushID((void *)((uintptr_t)child ^ 0xBEEF));
                    {
                        ImVec2 slotSize(std::max(ImGui::GetContentRegionAvail().x, 1.0f), 1.0f);
                        ImGui::InvisibleButton("##drop_before", slotSize);

                        if (ImGui::BeginDragDropTarget())
                        {
                            SceneHistoryEditScope sceneDrop(m_sceneHistoryEditWasActive);
                            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG"))
                            {
                                Canis::UUID droppedUUID = *static_cast<const Canis::UUID *>(payload->Data);
                                Canis::Entity *droppedEntity = FindHierarchyEntityByUUID(_entities, droppedUUID);

                                if (droppedEntity && droppedEntity != _entity)
                                {
                                    if (!IsDescendantOf(droppedEntity, _entity) &&
                                        SetHierarchyParentAtIndex(droppedEntity, _entity, ci))
                                    {
                                        _refresh = true;
                                    }
                                }
                            }

                            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                            {
                                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                                Canis::Entity* spawnedEntity = nullptr;
                                if (InstantiateSceneAssetIntoHierarchy(*m_scene, dropped, _entity, static_cast<int>(ci), nullptr, -1, spawnedEntity))
                                {
                                    FocusEntity(spawnedEntity);
                                    m_selectedAssetPath.clear();
                                    _refresh = true;
                                }
                            }
                            ImGui::EndDragDropTarget();
                        }
                    }
                    ImGui::PopID();

                    // actual child row
                    DrawHierarchyNode(child, _entities, _refresh);
                    if (_refresh)
                        break;
                }
            }

            ImGui::TreePop();
        }
    }

    bool Editor::DrawHierarchyPanel()
    {
        Profiler::Scope timing("Editor hierarchy", Profiler::Category::Editor);
        if (!m_panelMaximizer.Begin("Hierarchy###Hierarchy", &m_showHierarchyPanel))
        {
            ImGui::End();
            return false;
        }
        bool refresh = false;

        std::vector<Canis::Entity *> &entities = m_scene->GetEntities();

        if (m_scene != nullptr && !m_scene->m_path.empty())
        {
            ScopedEditorFont detailFont(EditorUI::DetailSize);
            const std::string sceneName = Canis::GetFileName(m_scene->m_path);
            ImGui::TextDisabled("Scene: %s", sceneName.c_str());
            ImGui::Separator();
        }

        // Rebuild per frame so creation, deletion and reparenting need no cache invalidation.
        std::unordered_map<Canis::UUID, Canis::Entity*> entitiesByUUID;
        entitiesByUUID.reserve(entities.size());
        for (Canis::Entity* entity : entities)
            if (entity != nullptr)
                entitiesByUUID.emplace(entity->GetUUID(), entity);

        auto findEntityByUUID = [&](Canis::UUID _uuid) -> Canis::Entity*
        {
            const auto found = entitiesByUUID.find(_uuid);
            return found != entitiesByUUID.end() ? found->second : nullptr;
        };

        // Build root list in stable editor-controlled order.
        std::vector<Canis::Entity*> rootsBySceneOrder = {};
        rootsBySceneOrder.reserve(entities.size());

        for (int i = 0; i < (int)entities.size(); ++i)
        {
            Canis::Entity *entity = entities[i];
            if (!entity)
                continue;

            if (GetHierarchyParent(entity) != nullptr)
                continue;

            rootsBySceneOrder.push_back(entity);
        }

        std::vector<Canis::UUID> rootOrderThisFrame = {};
        rootOrderThisFrame.reserve(rootsBySceneOrder.size());
        std::unordered_set<Canis::UUID> orderedRoots;
        orderedRoots.reserve(rootsBySceneOrder.size());

        // Keep roots from previously saved order if they still exist and are roots.
        for (Canis::UUID orderedUUID : m_hierarchyRootOrder)
        {
            Canis::Entity* entity = findEntityByUUID(orderedUUID);
            if (entity == nullptr || GetHierarchyParent(entity) != nullptr)
                continue;

            if (orderedRoots.insert(entity->GetUUID()).second)
                rootOrderThisFrame.push_back(entity->GetUUID());
        }

        // Append new roots not yet tracked.
        for (Canis::Entity* entity : rootsBySceneOrder)
        {
            if (orderedRoots.insert(entity->GetUUID()).second)
                rootOrderThisFrame.push_back(entity->GetUUID());
        }

        m_hierarchyRootOrder = rootOrderThisFrame;

        std::vector<Canis::Entity *> rootEntities = {};
        rootEntities.reserve(rootOrderThisFrame.size());
        for (Canis::UUID rootUUID : rootOrderThisFrame)
        {
            if (Canis::Entity* entity = findEntityByUUID(rootUUID))
            {
                if (GetHierarchyParent(entity) == nullptr)
                    rootEntities.push_back(entity);
            }
        }

        auto moveRootToPos = [&](Canis::Entity *droppedEntity, int targetRootPos)
        {
            if (!droppedEntity)
                return;

            bool changed = false;

            if (GetHierarchyParent(droppedEntity) != nullptr)
            {
                if (UnparentHierarchyEntity(droppedEntity))
                    changed = true;
            }

            std::vector<Canis::UUID> updatedOrder = rootOrderThisFrame;

            if (auto it = std::find(updatedOrder.begin(), updatedOrder.end(), droppedEntity->GetUUID()); it != updatedOrder.end())
                updatedOrder.erase(it);

            targetRootPos = std::clamp(targetRootPos, 0, static_cast<int>(updatedOrder.size()));
            updatedOrder.insert(updatedOrder.begin() + targetRootPos, droppedEntity->GetUUID());

            if (updatedOrder != rootOrderThisFrame)
            {
                rootOrderThisFrame = updatedOrder;
                m_hierarchyRootOrder = rootOrderThisFrame;
                refresh = true;
                changed = true;
            }

            if (changed)
                refresh = true;
        };

        // ---------- TOP ROOT DROP SLOT (move to front) ----------
        {
            ImVec2 slotSize(std::max(ImGui::GetContentRegionAvail().x, 1.0f), 1.0f);
            ImGui::InvisibleButton("##root_drop_before_first", slotSize);

            if (ImGui::BeginDragDropTarget())
            {
                SceneHistoryEditScope sceneDrop(m_sceneHistoryEditWasActive);
                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG"))
                {
                    Canis::UUID droppedUUID = *static_cast<const Canis::UUID *>(payload->Data);
                    Canis::Entity *droppedEntity = FindHierarchyEntityByUUID(entities, droppedUUID);
                    moveRootToPos(droppedEntity, 0); // move to first root
                }

                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                    Canis::Entity* spawnedEntity = nullptr;
                    if (InstantiateSceneAssetIntoHierarchy(*m_scene, dropped, nullptr, -1, &rootOrderThisFrame, 0, spawnedEntity))
                    {
                        m_hierarchyRootOrder = rootOrderThisFrame;
                        FocusEntity(spawnedEntity);
                        m_selectedAssetPath.clear();
                        refresh = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }
        }

        // ---------- ROOT ENTITIES + BETWEEN-SLOTS ----------
        for (int ri = 0; ri < (int)rootEntities.size(); ++ri)
        {
            Canis::Entity *entity = rootEntities[ri];
            if (!entity)
                continue;

            DrawHierarchyNode(entity, entities, refresh);
            if (refresh)
                break;

            // drop slot AFTER this root -> position ri+1
            ImGui::PushID((void *)((uintptr_t)entity ^ 0xABCDEF));
            ImVec2 slotSize(std::max(ImGui::GetContentRegionAvail().x, 1.0f), 1.0f);
            ImGui::InvisibleButton("##root_drop_after", slotSize);

            if (ImGui::BeginDragDropTarget())
            {
                SceneHistoryEditScope sceneDrop(m_sceneHistoryEditWasActive);
                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG"))
                {
                    Canis::UUID droppedUUID = *static_cast<const Canis::UUID *>(payload->Data);
                    Canis::Entity *droppedEntity = FindHierarchyEntityByUUID(entities, droppedUUID);
                    moveRootToPos(droppedEntity, ri + 1);
                }

                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                    Canis::Entity* spawnedEntity = nullptr;
                    if (InstantiateSceneAssetIntoHierarchy(*m_scene, dropped, nullptr, -1, &rootOrderThisFrame, ri + 1, spawnedEntity))
                    {
                        m_hierarchyRootOrder = rootOrderThisFrame;
                        FocusEntity(spawnedEntity);
                        m_selectedAssetPath.clear();
                        refresh = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }
            ImGui::PopID();
        }

        // --------- ROOT DROP ZONE (unparent children) ----------
        ImVec2 avail = ImGui::GetContentRegionAvail();
        if (avail.y < 24.0f)
            avail.y = 24.0f;

        avail.x = std::max(avail.x, 1.0f);
        avail.y = std::max(avail.y, 1.0f);
        ImGui::InvisibleButton("##hierarchy_root_drop_zone", avail);

        if (ImGui::BeginDragDropTarget())
        {
            SceneHistoryEditScope sceneDrop(m_sceneHistoryEditWasActive);
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ENTITY_DRAG"))
            {
                Canis::UUID droppedUUID = *static_cast<const Canis::UUID *>(payload->Data);
                Canis::Entity *droppedEntity = FindHierarchyEntityByUUID(entities, droppedUUID);

                if (droppedEntity)
                {
                    moveRootToPos(droppedEntity, static_cast<int>(rootOrderThisFrame.size()));
                }
            }

            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                Canis::Entity* spawnedEntity = nullptr;
                if (InstantiateSceneAssetIntoHierarchy(
                        *m_scene,
                        dropped,
                        nullptr,
                        -1,
                        &rootOrderThisFrame,
                        static_cast<int>(rootOrderThisFrame.size()),
                        spawnedEntity))
                {
                    m_hierarchyRootOrder = rootOrderThisFrame;
                    FocusEntity(spawnedEntity);
                    m_selectedAssetPath.clear();
                    refresh = true;
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("hierarchy_root_context"))
        {
            if (DrawHierarchyCreateMenu(*this, *m_app, *m_scene, nullptr, refresh))
                NotifySceneChanged();
            ImGui::EndPopup();
        }
        // -----------------------------------------------------

        ImGui::End();
        return refresh;
    }

    void Editor::DrawInspectorPanel(bool _refresh)
    {
        Profiler::Scope timing("Editor inspector", Profiler::Category::Editor);
        if (!m_panelMaximizer.Begin("Inspector", &m_showInspectorPanel))
        {
            ImGui::End();
            return;
        }

        ScopedEditorFont propertyFont(EditorUI::BodySize);

        SyncAssetSelection();
        if (!m_selectedAssetPath.empty())
        {
            if (m_selectedAssetPaths.size() > 1)
            {
                if (!DrawTextureAssetInspector(m_selectedAssetPaths))
                {
                    ImGui::Text("%zu assets selected", m_selectedAssetPaths.size());
                    ImGui::TextWrapped("Select textures together to edit their shared import settings.");
                }
                propertyFont.Reset();
                ImGui::End();
                return;
            }
            if (DrawTextureAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawModelAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawMaterialAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawSkyboxAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawPostProcessAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawAnimationClipAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawAnimatorControllerAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawShaderGraphAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }

            if (DrawTerrainAssetInspector(m_selectedAssetPath))
            {
                propertyFont.Reset();
                ImGui::End();
                return;
            }
        }

        std::vector<Entity *> &entities = m_scene->GetEntities();

        if (entities.empty())
        {
            m_index = -1;
            propertyFont.Reset();
            ImGui::End();
            return;
        }

        if (m_index < 0 || m_index >= (int)entities.size())
            m_index = 0;

        if (entities[m_index] == nullptr)
        {
            m_index = -1;
            for (int i = 0; i < (int)entities.size(); ++i)
            {
                if (entities[i] != nullptr)
                {
                    m_index = i;
                    break;
                }
            }
        }

        if (m_index >= 0 && entities[m_index] != nullptr)
        {
            Entity &entity = *entities[m_index];

            {
                ScopedEditorFont headingFont(20.0f);
                ImGui::TextUnformatted(entity.GetName().c_str());
            }
            ImGui::Separator();

            {
                SceneHistoryEditScope sceneProperties(m_sceneHistoryEditWasActive);
                EditorUI::PropertyLabel("active");
                ImGui::Checkbox("##entity_active", &entity.Active());
                ImGui::SameLine();
                ImGui::Checkbox("Locked", &entity.EditorLocked());
                EditorUI::PropertyLabel("name");
                ImGui::InputText("##name", &entity.GetName());
                EditorUI::PropertyLabel("tag");
                const auto& projectTags = Canis::GetProjectConfig().tags;
                const std::string& tagName = entity.GetTagName();
                if (ImGui::BeginCombo("##tag", entity.GetTag() == NoTag ? "None" : tagName.c_str()))
                {
                    if (ImGui::Selectable("None", entity.GetTag() == NoTag))
                        entity.GetTag() = NoTag;
                    for (const std::string& tag : projectTags)
                        if (ImGui::Selectable(tag.c_str(), entity.HasTag(tag)))
                            entity.SetTag(tag);
                    if (entity.GetTag() != NoTag &&
                        std::find(projectTags.begin(), projectTags.end(), entity.GetTagName()) == projectTags.end())
                        ImGui::TextDisabled("Current tag is not in Project Settings.");
                    ImGui::EndCombo();
                }
            }

            auto drawComponent = [&](ScriptConf& conf)
            {
                if (conf.Has(entity))
                {
                    bool open = EditorSectionHeader(conf.name.c_str());

                    if (ImGui::BeginPopupContextItem(std::string("Menu##" + conf.name).c_str()))
                    {
                        if (conf.kind == RegistryEntryKind::Script)
                        {
                            if (ImGui::MenuItem(std::string("Open##" + conf.name).c_str()))
                            {
                                const auto root = FindGameCodeRoot();
                                if (!root.empty())
                                {
                                    const auto header = GetScriptHeaderPathFromName(root / "game/include", conf.name);
                                    OpenScriptDocument(header);
                                    const auto source = GetPairedScriptPath(root / "game/include", root / "game/src", header);
                                    if (!source.empty()) OpenScriptDocument(source);
                                }
                            }
                        }

                        DrawComponentValueMenu(entity, conf);
                        if (ImGui::MenuItem(std::string("Remove##" + conf.name).c_str()))
                        {
                            conf.Remove(entity);
                            NotifySceneChanged();
                            open = false;
                        }

                        ImGui::EndPopup();
                    }

                    if (open)
                    {
                        SceneHistoryEditScope sceneProperties(m_sceneHistoryEditWasActive);
                        if (conf.DrawInspector)
                            conf.DrawInspector(*this, entity, conf);
                        else
                            ImGui::TextDisabled("No inspector available.");
                    }
                }
            };

            // Inspector presentation is independent of registration/serialization order.
            if (auto* spatial = m_app->GetScriptConf(Transform::ScriptName))
                drawComponent(*spatial);
            for (ScriptConf& conf : m_app->GetScriptRegistry())
                if (conf.name != Transform::ScriptName)
                    drawComponent(conf);


            Scripting::DrawManagedInspector(*this, entity);
            DrawAddComponentDropDown(_refresh);
        }

        propertyFont.Reset();
        ImGui::End();
    }

    bool Editor::DrawModelAssetInspector(const std::string &_modelPath)
    {
        MetaFileAsset *meta = AssetManager::GetMetaFile(_modelPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::MODEL)
            return false;

        const std::string modelPath = meta->path.empty() ? _modelPath : meta->path;

        DrawEditorAssetHeading(meta->name, modelPath);
        ImGui::Separator();

        ModelAsset* model =
            AssetManager::GetModel(AssetManager::LoadModel(modelPath));
        const int animationCount =
            model != nullptr ? model->GetAnimationCount() : 0;
        ImGui::Text("Animations: %d", animationCount);
        if (animationCount > 0)
        {
            if (ImGui::Button(
                    "Create Animator Controller",
                    ImVec2(240.0f, 0.0f)))
            {
                namespace fs = std::filesystem;
                const fs::path modelFsPath = fs::path(modelPath);
                fs::path controllerPath =
                    modelFsPath.parent_path() /
                    (modelFsPath.stem().string() + ".animator");
                int suffix = 1;
                while (fs::exists(controllerPath))
                {
                    controllerPath =
                        modelFsPath.parent_path() /
                        (modelFsPath.stem().string() + "_" +
                         std::to_string(suffix) + ".animator");
                    ++suffix;
                }

                AnimatorControllerAsset controller = {};
                AnimatorState state = {};
                state.name = model->GetAnimationName(0);
                if (state.name.empty())
                    state.name = modelFsPath.stem().string();
                state.modelPath = modelPath;
                state.modelAnimationIndex = 0;
                state.editorPosition = GetDefaultAnimatorStatePosition(0);
                controller.entryState = state.name;
                controller.states.push_back(state);
                if (controller.Save(controllerPath.generic_string()))
                {
                    (void)AssetManager::GetMetaFile(
                        controllerPath.generic_string());
                    m_selectedAssetPath = controllerPath.generic_string();
                    m_animatorStatePath = controllerPath.generic_string();
                }
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Creates a ready-to-edit state machine using this model's first animation.");
        }
        else
        {
            ImGui::TextDisabled(
                "This model has no embedded animations to use as animator motion.");
        }

        const bool canExportMaterials = IsGltfModelAssetPath(modelPath);
        if (!canExportMaterials)
            ImGui::BeginDisabled();

        if (ImGui::Button("Export Materials/Textures...", ImVec2(240.0f, 0.0f)))
            RequestModelMaterialExport(modelPath);

        if (!canExportMaterials)
        {
            ImGui::EndDisabled();
            ImGui::TextDisabled("Material export currently supports .glb and .gltf models.");
        }

        return true;
    }

    bool Editor::DrawMaterialAssetInspector(const std::string &_materialPath)
    {
        MetaFileAsset *meta = AssetManager::GetMetaFile(_materialPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::MATERIAL)
            return false;

        const std::string materialPath = meta->path.empty() ? _materialPath : meta->path;

        DrawEditorAssetHeading(meta->name, materialPath);
        ImGui::Separator();

        if (!FileExists(materialPath.c_str()))
            return false;

        YAML::Node root;
        try
        {
            root = YAML::LoadFile(materialPath);
        }
        catch (const YAML::Exception &exception)
        {
            Debug::Warning("Failed to load material '%s': %s", materialPath.c_str(), exception.what());
            return false;
        }

        ShaderGraphDocument graphDefaults;
        root = ResolveGraphInspector(root, graphDefaults);
        std::unordered_map<std::string, const ShaderGraphProperty *> graphParameters;
        for (const auto &p : graphDefaults.properties) graphParameters.emplace(GetShaderGraphPropertyUniformName(p), &p);

        if (EditorSectionHeader("Studio preview", ImGuiTreeNodeFlags_DefaultOpen))
        {
            unsigned int previewTexture = 0;
#ifdef CANIS_WEBGPU_PREVIEW
            const auto studio = EditorGraphics::UsesWebGPU() ? Studio::asset(Studio::Inspector, materialPath, false) : 0;
            if (studio)
            {
                const float size = std::clamp(ImGui::GetContentRegionAvail().x, 1.f, 256.f);
                ImGui::Image(ImTextureID(studio), ImVec2(size, size));
            }
            else
#endif
            if (GetMaterialPreviewTexture(materialPath, previewTexture) && previewTexture != 0)
            {
                const float size = std::max(1.0f, std::min(256.0f, ImGui::GetContentRegionAvail().x));
                ImGui::Image((ImTextureID)(intptr_t)previewTexture, ImVec2(size, size),
                    ImVec2(0, 1), ImVec2(1, 0));
            }
            else
            {
                ImGui::TextDisabled("Preview unavailable.");
            }
            ImGui::TextWrapped("Material under studio lighting. Scene lighting and weather are shown in the Scene and Game views.");
        }
        ImGui::Separator();

        bool dirty = false;
        auto setMaterialNumberFieldWidth = []() -> void
        {
            EditorUI::PropertyWidth(EditorUI::TrailingButtonWidth("X"));
        };

        auto drawAssetField = [&](const char *_label, const char *_key, bool _shaderField) -> void
        {
            const std::string refPath = ResolveAssetRefPath(root[_key]);
            std::string display = "None";
            std::string shaderBase;
            bool hasVertex = false, hasFragment = false;
            if (!refPath.empty())
            {
                std::string metadataPath = refPath;
                if (_shaderField && std::filesystem::path(refPath).extension() != ".shadergraph")
                {
                    shaderBase = NormalizeShaderAssetPath(refPath);
                    hasVertex = FileExists((shaderBase + ".vs").c_str());
                    hasFragment = FileExists((shaderBase + ".fs").c_str());
                    if (hasVertex)
                        metadataPath = shaderBase + ".vs";
                    else if (hasFragment)
                        metadataPath = shaderBase + ".fs";
                }
                display = std::filesystem::path(shaderBase.empty() ? refPath : shaderBase).filename().string();
                if (display.empty())
                    display = refPath;
                // Shader program basenames are valid references, but are not
                // files and cannot have meaningful file metadata of their own.
                if (FileExists(metadataPath.c_str()))
                {
                    if (MetaFileAsset *assetMeta = AssetManager::GetMetaFile(metadataPath);
                        assetMeta && !assetMeta->name.empty())
                        display = assetMeta->name;
                }
                if (!shaderBase.empty())
                {
                    if (hasVertex && hasFragment)
                        display += " (.vs + .fs)";
                    else if (hasVertex)
                        display += " (missing .fs)";
                    else if (hasFragment)
                        display += " (missing .vs)";
                    else
                        display += " (missing shader)";
                }
            }

            ImGui::PushID(_key);

            EditorUI::PropertyLabel(_label);
            const std::string buttonLabel = display + "##asset_ref";
            ImGui::Button(buttonLabel.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
            NavigateAssetReference(refPath);
            if (ImGui::IsItemHovered() && !refPath.empty())
            {
                ImGui::BeginTooltip();
                ImGui::TextUnformatted(refPath.c_str());
                if (!shaderBase.empty())
                {
                    ImGui::Text("Vertex: %s.vs%s", shaderBase.c_str(), hasVertex ? "" : " (missing)");
                    ImGui::Text("Fragment: %s.fs%s", shaderBase.c_str(), hasFragment ? "" : " (missing)");
                    if (FileExists((shaderBase + ".wgsl").c_str()))
                        ImGui::Text("WebGPU: %s.wgsl", shaderBase.c_str());
                    else
                        ImGui::TextUnformatted("WebGPU uses standard shading");
                }
                ImGui::EndTooltip();
            }

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                    std::string path = dropped.path;
                    if (path.empty())
                        path = AssetManager::GetPath(dropped.uuid);

                    bool valid = false;
                    bool shaderPair = false;
                    if (_shaderField)
                    {
                        const std::string base = NormalizeShaderAssetPath(path);
                        shaderPair = FileExists((base + ".vs").c_str()) && FileExists((base + ".fs").c_str());
                        valid = shaderPair;
                        if (!valid && FileExists(path.c_str()))
                        {
                            if (MetaFileAsset *droppedMeta = AssetManager::GetMetaFile(path))
                                valid = droppedMeta->type == MetaFileAsset::FileType::SHADERGRAPH;
                        }
                        if (shaderPair)
                        {
                            // A program references both stage files; retaining
                            // the basename avoids a UUID bound to only one stage.
                            path = base;
                        }
                    }
                    else
                    {
                        TextureAsset *texture = AssetManager::GetTexture(path);
                        valid = texture != nullptr;
                    }

                    if (valid)
                    {
                        if (shaderPair)
                        {
                            YAML::Node reference(YAML::NodeType::Map);
                            reference["path"] = path;
                            root[_key] = reference;
                        }
                        else
                            SetAssetRefUUID(root, _key, path);
                        dirty = true;
                    }
                }
                ImGui::EndDragDropTarget();
            }

            // Right-click on field to clear assigned asset reference.
            if (ImGui::BeginPopupContextItem("asset_ref_ctx"))
            {
                if (ImGui::MenuItem("Clear"))
                {
                    root.remove(_key);
                    dirty = true;
                }
                ImGui::EndPopup();
            }

            // Explicit clear button.
            ImGui::SameLine();
            if (ImGui::SmallButton("X##clear_asset_ref"))
            {
                root.remove(_key);
                dirty = true;
            }

            ImGui::PopID();
        };

        drawAssetField("shader", "shader", true);
        drawAssetField("albedo", "albedo", false);
        drawAssetField("normal", "normal", false);
        drawAssetField("specular", "specular", false);
        drawAssetField("roughness", "roughness", false);
        drawAssetField("metallic", "metallic", false);
        drawAssetField("emission", "emission", false);
        ImGui::TextWrapped("Unassigned textures can come from the model. The studio preview shows this material's own assignments.");

        Color color = root["color"].as<Color>(Color(1.0f));
        EditorUI::PropertyLabel("color");
        if (ImGui::ColorEdit4("##color", &color.r))
        {
            root["color"] = color;
            dirty = true;
        }

        Color emissionColor = root["emissionColor"].as<Color>(Color(1.0f));
        EditorUI::PropertyLabel("emissionColor");
        if (ImGui::ColorEdit4(
                "##emissionColor",
                &emissionColor.r,
                ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
        {
            root["emissionColor"] = emissionColor;
            dirty = true;
        }

        float emissionIntensity = root["emissionIntensity"].as<float>(0.0f);
        EditorUI::PropertyLabel("emissionIntensity");
        if (ImGui::DragFloat("##emissionIntensity", &emissionIntensity, 0.05f, 0.0f, 50.0f))
        {
            root["emissionIntensity"] = std::max(0.0f, emissionIntensity);
            dirty = true;
        }

        float specularValue = root["specularValue"].as<float>(0.5f);
        EditorUI::PropertyLabel("specularValue");
        if (ImGui::DragFloat("##specularValue", &specularValue, 0.01f, 0.0f, 1.0f))
        {
            root["specularValue"] = specularValue;
            dirty = true;
        }

        float roughnessValue = root["roughnessValue"].as<float>(0.5f);
        EditorUI::PropertyLabel("roughnessValue");
        if (ImGui::DragFloat("##roughnessValue", &roughnessValue, 0.01f, 0.0f, 1.0f))
        {
            root["roughnessValue"] = roughnessValue;
            dirty = true;
        }
        int roughnessChannel = std::clamp(root["roughnessChannel"].as<int>(0), 0, 3);
        const char* roughnessChannels[] = {"R (red)", "G (green)", "B (blue)", "A (alpha)"};
        EditorUI::PropertyLabel("Roughness channel");
        if (ImGui::Combo("##Roughness channel", &roughnessChannel, roughnessChannels, IM_ARRAYSIZE(roughnessChannels)))
        {
            root["roughnessChannel"] = roughnessChannel;
            dirty = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Choose the channel containing roughness. Separate maps usually use R; glTF metallic-roughness maps use G.");

        float normalScale = root["normalScale"].as<float>(1.0f);
        normalScale = std::isfinite(normalScale) ? std::clamp(normalScale, 0.0f, 4.0f) : 1.0f;
        EditorUI::PropertyLabel("Normal strength");
        if (ImGui::DragFloat("##Normal strength##normalScale", &normalScale, 0.01f, 0.0f, 4.0f))
        {
            root["normalScale"] = normalScale;
            dirty = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("0 flattens normal detail; 1 uses the normal map's full strength. An unassigned map uses the model's normal texture when available.");

        float metallicValue = root["metallicValue"].as<float>(0.0f);
        EditorUI::PropertyLabel("metallicValue");
        if (ImGui::DragFloat("##metallicValue", &metallicValue, 0.01f, 0.0f, 1.0f))
        {
            root["metallicValue"] = metallicValue;
            dirty = true;
        }

        int transparentPriority = root["transparentPriority"].as<int>(0);
        EditorUI::PropertyLabel("transparentPriority");
        if (ImGui::InputInt("##transparentPriority", &transparentPriority)) {
            root["transparentPriority"] = transparentPriority;
            dirty = true;
        }
        bool transparentDepthWrite = root["transparentDepthWrite"].as<bool>(false);
        EditorUI::PropertyLabel("transparentDepthWrite");
        if (ImGui::Checkbox("##transparentDepthWrite", &transparentDepthWrite)) {
            root["transparentDepthWrite"] = transparentDepthWrite;
            dirty = true;
        }
        bool backFaceCulling = root["backFaceCulling"].as<bool>(false);
        EditorUI::PropertyLabel("backFaceCulling");
        if (ImGui::Checkbox("##backFaceCulling", &backFaceCulling))
        {
            root["backFaceCulling"] = backFaceCulling;
            dirty = true;
        }

        bool frontFaceCulling = root["frontFaceCulling"].as<bool>(false);
        EditorUI::PropertyLabel("frontFaceCulling");
        if (ImGui::Checkbox("##frontFaceCulling", &frontFaceCulling))
        {
            root["frontFaceCulling"] = frontFaceCulling;
            dirty = true;
        }

        MaterialFields customUniforms = {};
        ReadMaterialUniformsFromNode(root, customUniforms);
        bool uniformsDirty = false;

        ImGui::Separator();
        ImGui::Text("custom uniforms");

        static std::string newUniformName = "";
        static int newUniformTypeIndex = 1;
        const char *uniformTypeOptions[] = {"int", "float", "Vector2", "Vector3", "Vector4", "Color", "Texture"};

        auto trimUniformName = [](const std::string &_value) -> std::string
        {
            const size_t first = _value.find_first_not_of(" \t\n\r");
            if (first == std::string::npos)
                return "";
            const size_t last = _value.find_last_not_of(" \t\n\r");
            return _value.substr(first, last - first + 1);
        };

        auto getTextureDisplayName = [](i32 _textureId) -> std::string
        {
            if (_textureId < 0)
                return "None";

            const std::string texturePath = AssetManager::GetPath(_textureId);
            if (texturePath.rfind("Path was not found", 0) == 0)
                return "[ missing ]";

            if (MetaFileAsset *textureMeta = AssetManager::GetMetaFile(texturePath))
                return textureMeta->name;

            return texturePath;
        };

        EditorUI::PropertyLabel("uniform name");
        ImGui::InputTextWithHint("##new_uniform_name", "uniform name", &newUniformName);
        EditorUI::PropertyLabel("uniform type");
        ImGui::Combo("##new_uniform_type", &newUniformTypeIndex, uniformTypeOptions, IM_ARRAYSIZE(uniformTypeOptions));
        if (ImGui::Button("Add Uniform"))
        {
            const std::string uniformName = trimUniformName(newUniformName);
            if (!uniformName.empty())
            {
                switch (newUniformTypeIndex)
                {
                    case 0: customUniforms.SetInt(uniformName, 0); break;
                    case 1: customUniforms.SetFloat(uniformName, 0.0f); break;
                    case 2: customUniforms.SetVec2(uniformName, Vector2(0.0f)); break;
                    case 3: customUniforms.SetVec3(uniformName, Vector3(0.0f)); break;
                    case 4: customUniforms.SetVec4(uniformName, Vector4(0.0f)); break;
                    case 5: customUniforms.SetColor(uniformName, Color(1.0f)); break;
                    case 6: customUniforms.SetTexture(uniformName, -1); break;
                    default: break;
                }

                uniformsDirty = true;
                newUniformName.clear();
            }
        }

        const auto intUniforms = customUniforms.GetIntUniforms();
        for (const MaterialFields::IntUniformData &uniform : intUniforms)
        {
            int value = uniform.value;
            bool removeUniform = false;

            ImGui::PushID(("int_" + uniform.name).c_str());
            EditorUI::PropertyLabel(uniform.name.c_str());
            setMaterialNumberFieldWidth();
            if (ImGui::DragInt("##value", &value, 1.0f))
            {
                customUniforms.SetInt(uniform.name, value);
                uniformsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("X"))
                removeUniform = true;
            ImGui::PopID();

            if (removeUniform)
            {
                customUniforms.RemoveInt(uniform.name);
                uniformsDirty = true;
            }
        }

        const auto floatUniforms = customUniforms.GetFloatUniforms();
        for (const MaterialFields::FloatUniformData &uniform : floatUniforms)
        {
            float value = uniform.value;
            const auto parameter = graphParameters.find(uniform.name);
            const auto *prop = parameter == graphParameters.end() ? nullptr : parameter->second;
            if (prop && !prop->exposed) continue;
            bool removeUniform = false;

            ImGui::PushID(("float_" + uniform.name).c_str());
            EditorUI::PropertyLabel(prop ? prop->name.c_str() : uniform.name.c_str());
            if (prop && !prop->tooltip.empty()) ImGui::SetItemTooltip("%s", prop->tooltip.c_str());
            setMaterialNumberFieldWidth();
            if (prop && prop->ranged ? ImGui::SliderFloat("##value", &value, prop->minimum, prop->maximum,
                                                         "%.3f", ImGuiSliderFlags_AlwaysClamp)
                                     : ImGui::DragFloat("##value", &value, 0.01f))
            {
                customUniforms.SetFloat(uniform.name, value);
                uniformsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(prop ? "Reset" : "X"))
                removeUniform = true;
            ImGui::PopID();

            if (removeUniform)
            {
                customUniforms.RemoveFloat(uniform.name);
                uniformsDirty = true;
            }
        }

        const auto vec2Uniforms = customUniforms.GetVec2Uniforms();
        for (const MaterialFields::Vec2UniformData &uniform : vec2Uniforms)
        {
            Vector2 value = uniform.value;
            const auto parameter = graphParameters.find(uniform.name);
            const auto *prop = parameter == graphParameters.end() ? nullptr : parameter->second;
            if (prop && !prop->exposed) continue;
            bool removeUniform = false;

            ImGui::PushID(("vec2_" + uniform.name).c_str());
            EditorUI::PropertyLabel(prop ? prop->name.c_str() : uniform.name.c_str());
            if (prop && !prop->tooltip.empty()) ImGui::SetItemTooltip("%s", prop->tooltip.c_str());
            setMaterialNumberFieldWidth();
            if (ImGui::DragFloat2("##value", &value.x, 0.01f))
            {
                customUniforms.SetVec2(uniform.name, value);
                uniformsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(prop ? "Reset" : "X"))
                removeUniform = true;
            ImGui::PopID();

            if (removeUniform)
            {
                customUniforms.RemoveVec2(uniform.name);
                uniformsDirty = true;
            }
        }

        const auto vec3Uniforms = customUniforms.GetVec3Uniforms();
        for (const MaterialFields::Vec3UniformData &uniform : vec3Uniforms)
        {
            Vector3 value = uniform.value;
            const auto parameter = graphParameters.find(uniform.name);
            const auto *prop = parameter == graphParameters.end() ? nullptr : parameter->second;
            if (prop && !prop->exposed) continue;
            bool removeUniform = false;

            ImGui::PushID(("vec3_" + uniform.name).c_str());
            EditorUI::PropertyLabel(prop ? prop->name.c_str() : uniform.name.c_str());
            if (prop && !prop->tooltip.empty()) ImGui::SetItemTooltip("%s", prop->tooltip.c_str());
            setMaterialNumberFieldWidth();
            if (ImGui::DragFloat3("##value", &value.x, 0.01f))
            {
                customUniforms.SetVec3(uniform.name, value);
                uniformsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(prop ? "Reset" : "X"))
                removeUniform = true;
            ImGui::PopID();

            if (removeUniform)
            {
                customUniforms.RemoveVec3(uniform.name);
                uniformsDirty = true;
            }
        }

        const auto vec4Uniforms = customUniforms.GetVec4Uniforms();
        for (const MaterialFields::Vec4UniformData &uniform : vec4Uniforms)
        {
            Vector4 value = uniform.value;
            const auto parameter = graphParameters.find(uniform.name);
            const auto *prop = parameter == graphParameters.end() ? nullptr : parameter->second;
            if (prop && !prop->exposed) continue;
            bool removeUniform = false;

            ImGui::PushID(("vec4_" + uniform.name).c_str());
            EditorUI::PropertyLabel(prop ? prop->name.c_str() : uniform.name.c_str());
            if (prop && !prop->tooltip.empty()) ImGui::SetItemTooltip("%s", prop->tooltip.c_str());
            setMaterialNumberFieldWidth();
            if (ImGui::DragFloat4("##value", &value.x, 0.01f))
            {
                customUniforms.SetVec4(uniform.name, value);
                uniformsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(prop ? "Reset" : "X"))
                removeUniform = true;
            ImGui::PopID();

            if (removeUniform)
            {
                customUniforms.RemoveVec4(uniform.name);
                uniformsDirty = true;
            }
        }

        const auto colorUniforms = customUniforms.GetColorUniforms();
        for (const MaterialFields::ColorUniformData &uniform : colorUniforms)
        {
            Color value = uniform.value;
            const auto parameter = graphParameters.find(uniform.name);
            const auto *prop = parameter == graphParameters.end() ? nullptr : parameter->second;
            if (prop && !prop->exposed) continue;
            bool removeUniform = false;

            ImGui::PushID(("color_" + uniform.name).c_str());
            EditorUI::PropertyLabel(prop ? prop->name.c_str() : uniform.name.c_str());
            if (prop && !prop->tooltip.empty()) ImGui::SetItemTooltip("%s", prop->tooltip.c_str());
            setMaterialNumberFieldWidth();
            if (ImGui::ColorEdit4("##value", &value.r, prop && prop->hdr ? ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float : 0))
            {
                customUniforms.SetColor(uniform.name, value);
                uniformsDirty = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(prop ? "Reset" : "X"))
                removeUniform = true;
            ImGui::PopID();

            if (removeUniform)
            {
                customUniforms.RemoveColor(uniform.name);
                uniformsDirty = true;
            }
        }

        const auto textureUniforms = customUniforms.GetTextureUniforms();
        for (const MaterialFields::TextureUniformData &uniform : textureUniforms)
        {
            i32 textureId = uniform.textureId;
            const auto parameter = graphParameters.find(uniform.name);
            const auto *prop = parameter == graphParameters.end() ? nullptr : parameter->second;
            if (prop && !prop->exposed) continue;
            bool removeUniform = false;

            ImGui::PushID(("texture_" + uniform.name).c_str());

            EditorUI::PropertyLabel(prop ? prop->name.c_str() : uniform.name.c_str());
            if (prop && !prop->tooltip.empty()) ImGui::SetItemTooltip("%s", prop->tooltip.c_str());
            const std::string buttonLabel = getTextureDisplayName(textureId) + "##texture_value";
            ImGui::Button(buttonLabel.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("X")), 0));
            NavigateAssetReference(textureId >= 0 ? AssetManager::GetPath(textureId) : std::string{});

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                    std::string droppedPath = AssetManager::GetPath(dropped.uuid);
                    if (droppedPath.rfind("Path was not found", 0) == 0)
                        droppedPath = std::string(dropped.path);

                    if (MetaFileAsset *droppedMeta = AssetManager::GetMetaFile(droppedPath))
                    {
                        if (droppedMeta->type == MetaFileAsset::FileType::TEXTURE)
                            textureId = AssetManager::LoadTexture(droppedPath);
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (ImGui::BeginPopupContextItem("texture_uniform_ctx"))
            {
                if (ImGui::MenuItem("Clear"))
                    textureId = -1;
                ImGui::EndPopup();
            }

            ImGui::SameLine();
            if (ImGui::SmallButton(prop ? "Reset" : "X"))
                removeUniform = true;
            ImGui::PopID();

            if (textureId != uniform.textureId)
            {
                customUniforms.SetTexture(uniform.name, textureId);
                uniformsDirty = true;
            }

            if (removeUniform)
            {
                customUniforms.RemoveTexture(uniform.name);
                uniformsDirty = true;
            }
        }

        if (uniformsDirty)
        {
            WriteMaterialUniformsToNode(root, customUniforms);
            dirty = true;
        }

        if (dirty)
        {
            std::ofstream fout(materialPath);
            fout << root;
            fout.close();

            int id = AssetManager::GetID(materialPath);
            if (id >= 0)
                ApplyMaterialNodeToAsset(root, AssetManager::GetMaterial(id));
        }

        return true;
    }

    bool Editor::DrawSkyboxAssetInspector(const std::string &_skyboxPath)
    {
        MetaFileAsset *meta = AssetManager::GetMetaFile(_skyboxPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::SKYBOX)
            return false;

        DrawEditorAssetHeading(meta->name, meta->path);

        YAML::Node root;
        if (FileExists(_skyboxPath.c_str()))
            root = YAML::LoadFile(_skyboxPath);
        if (!root || !root.IsMap())
            root = YAML::Node(YAML::NodeType::Map);

        bool changed = false;

        auto drawFaceAssetField = [&](const char *_label, const char *_key) -> void
        {
            std::string refPath = ResolveAssetRefPath(root[_key]);
            std::string buttonLabel = "[ none ]";
            if (!refPath.empty())
            {
                if (MetaFileAsset *assetMeta = AssetManager::GetMetaFile(refPath))
                    buttonLabel = assetMeta->name;
                else
                    buttonLabel = refPath;
            }

            EditorUI::PropertyLabel(_label);

            ImGui::PushID(_key);
            ImGui::Button(buttonLabel.c_str(), ImVec2(EditorUI::ControlWidth(), 0));
            NavigateAssetReference(refPath);

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                    std::string path = AssetManager::GetPath(dropped.uuid);
                    if (MetaFileAsset *droppedMeta = AssetManager::GetMetaFile(path))
                    {
                        if (droppedMeta->type == MetaFileAsset::FileType::TEXTURE)
                        {
                            SetAssetRefUUID(root, _key, path);
                            changed = true;
                        }
                    }
                }
                ImGui::EndDragDropTarget();
            }

            if (ImGui::BeginPopupContextItem("skybox_asset_ref_ctx"))
            {
                if (ImGui::MenuItem("Clear"))
                {
                    root.remove(_key);
                    changed = true;
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        };

        drawFaceAssetField("right (+X)", "right");
        drawFaceAssetField("left (-X)", "left");
        drawFaceAssetField("top (+Y)", "top");
        drawFaceAssetField("bottom (-Y)", "bottom");
        drawFaceAssetField("front (+Z)", "front");
        drawFaceAssetField("back (-Z)", "back");

        if (changed)
        {
            std::ofstream fout(_skyboxPath);
            fout << root;
            fout.close();

            AssetManager::Free<SkyboxAsset>(_skyboxPath);
            AssetManager::LoadSkybox(_skyboxPath);
        }

        return true;
    }

    bool Editor::DrawPostProcessAssetInspector(const std::string &_postProcessPath)
    {
        MetaFileAsset *meta = AssetManager::GetMetaFile(_postProcessPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::POSTPROCESS)
            return false;

        DrawEditorAssetHeading(meta->name, meta->path);
        ImGui::Separator();

        YAML::Node root;
        if (FileExists(_postProcessPath.c_str()))
            root = YAML::LoadFile(_postProcessPath);
        if (!root || !root.IsMap())
            root = YAML::Node(YAML::NodeType::Map);

        YAML::Node passes = root["passes"];
        if (!passes || !passes.IsSequence())
            passes = YAML::Node(YAML::NodeType::Sequence);

        bool dirty = false;

        auto getShaderLabel = [&](const YAML::Node &_shaderNode) -> std::string
        {
            std::string shaderPath = ResolveAssetRefPath(_shaderNode);
            if (shaderPath.empty())
                return "[ none ]";

            if (MetaFileAsset *shaderMeta = AssetManager::GetMetaFile(shaderPath))
                return shaderMeta->name;

            return shaderPath;
        };

        auto assignShaderDrop = [&](YAML::Node &_passNode) -> void
        {
            if (!ImGui::BeginDragDropTarget())
                return;

            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                std::string path = std::string(dropped.path);
                if (path.empty() || !FileExists(path.c_str()))
                    path = AssetManager::GetPath(dropped.uuid);

                bool valid = false;
                if (MetaFileAsset *droppedMeta = AssetManager::GetMetaFile(path))
                {
                    valid = droppedMeta->type == MetaFileAsset::FileType::VERTEX ||
                            droppedMeta->type == MetaFileAsset::FileType::FRAGMENT;
                }

                if (valid)
                {
                    SetAssetRefUUID(_passNode, "shader", path);
                    dirty = true;
                }
            }

            ImGui::EndDragDropTarget();
        };

        for (int i = 0; i < static_cast<int>(passes.size()); ++i)
        {
            YAML::Node passNode = passes[i];
            if (!passNode || !passNode.IsMap())
            {
                YAML::Node newPass(YAML::NodeType::Map);
                passes[i].reset(newPass);
                passNode = passes[i];
            }

            if (!passNode["name"])
                passNode["name"] = "Pass " + std::to_string(i + 1);
            if (!passNode["enabled"])
                passNode["enabled"] = true;

            ImGui::PushID(i);
            ImGui::Separator();

            std::string passName = passNode["name"].as<std::string>("Pass " + std::to_string(i + 1));
            if (ImGui::InputText("name", &passName))
            {
                passNode["name"] = passName;
                dirty = true;
            }

            bool enabled = passNode["enabled"].as<bool>(true);
            if (ImGui::Checkbox("enabled", &enabled))
            {
                passNode["enabled"] = enabled;
                dirty = true;
            }

            std::string shaderLabel = getShaderLabel(passNode["shader"]);
            EditorUI::PropertyLabel("shader");
            const std::string shaderPopupName = "postprocess_shader_picker##" + std::to_string(i);
            ImGui::Button(shaderLabel.c_str(), ImVec2(EditorUI::ControlWidth(EditorUI::TrailingButtonWidth("Choose")), 0));
            NavigateAssetReference(ResolveAssetRefPath(passNode["shader"]));
            assignShaderDrop(passNode);
            ImGui::SameLine();
            if (ImGui::SmallButton("Choose"))
            {
                ImGui::OpenPopup(shaderPopupName.c_str());
            }

            if (ImGui::BeginPopup(shaderPopupName.c_str()))
            {
                ImGui::TextUnformatted("Assign shader");
                ImGui::Separator();

                std::vector<std::string> shaderPaths = FindFilesInFolder("assets", "");
                bool hasShaderAssets = false;
                for (const std::string &path : shaderPaths)
                {
                    MetaFileAsset *shaderMeta = AssetManager::GetMetaFile(path);
                    if (shaderMeta == nullptr)
                        continue;

                    if (shaderMeta->type != MetaFileAsset::FileType::VERTEX &&
                        shaderMeta->type != MetaFileAsset::FileType::FRAGMENT)
                    {
                        continue;
                    }

                    hasShaderAssets = true;
                    const std::string label = shaderMeta->name + "##" + path;
                    if (ImGui::Selectable(label.c_str()))
                    {
                        SetAssetRefUUID(passNode, "shader", path);
                        dirty = true;
                        ImGui::CloseCurrentPopup();
                    }
                }

                if (!hasShaderAssets)
                    ImGui::TextUnformatted("No shader assets found.");

                if (ImGui::MenuItem("Clear Shader"))
                {
                    passNode.remove("shader");
                    dirty = true;
                    ImGui::CloseCurrentPopup();
                }

                ImGui::EndPopup();
            }
            const std::string shaderPath = ToLowerCopy(NormalizeShaderAssetPath(ResolveAssetRefPath(passNode["shader"])));
            const bool showBloomControls = shaderPath.find("bloom") != std::string::npos;
            const bool showColorControls = shaderPath.find("color_correction") != std::string::npos;
            const bool showDistanceFogControls = shaderPath.find("distance_fog") != std::string::npos;
            const bool showSsaoControls = shaderPath.find("ssao") != std::string::npos;

            auto drawPassFloat = [&](const char *_label, const char *_key, float _defaultValue, float _speed, float _min, float _max, const char *_format, bool _slider = false) -> void
            {
                YAML::Node settingsNode = passNode["settings"];
                const float currentValue = (settingsNode && settingsNode.IsMap())
                    ? settingsNode[_key].as<float>(_defaultValue)
                    : _defaultValue;

                float value = currentValue;
                const bool changed = _slider
                    ? ImGui::SliderFloat(_label, &value, _min, _max, _format)
                    : ImGui::DragFloat(_label, &value, _speed, _min, _max, _format);
                if (changed)
                {
                    if (!passNode["settings"] || !passNode["settings"].IsMap())
                        passNode["settings"] = YAML::Node(YAML::NodeType::Map);

                    passNode["settings"][_key] = value;
                    dirty = true;
                }
            };

            if (showBloomControls)
            {
                drawPassFloat("threshold", "bloomThreshold", 0.5f, 0.01f, 0.0f, 8.0f, "%.2f");
                drawPassFloat("intensity", "bloomIntensity", 0.85f, 0.01f, 0.0f, 8.0f, "%.2f");
                drawPassFloat("radius (720p pixels)", "bloomRadius", 24.0f, 0.25f, 1.0f, 64.0f, "%.1f");
            }

            if (showColorControls)
            {
                drawPassFloat("exposure", "exposure", 1.0f, 0.01f, 0.0f, 8.0f, "%.2f", true);
                drawPassFloat("contrast", "contrast", 1.05f, 0.01f, 0.0f, 4.0f, "%.2f", true);
                drawPassFloat("saturation", "saturation", 1.0f, 0.01f, 0.0f, 4.0f, "%.2f", true);
            }

            if (showDistanceFogControls)
            {
                ImGui::TextUnformatted("Low fog (world metres)");
                drawPassFloat("clear distance", "fogClearDistance", 72.0f, 1.0f, 0.0f, 1000.0f, "%.1f m");
                drawPassFloat("density", "fogDensity", 0.009f, 0.0002f, 0.0f, 0.2f, "%.4f");
                drawPassFloat("layer height", "fogHeight", 12.0f, 0.5f, -100.0f, 200.0f, "%.1f m");
                drawPassFloat("height falloff", "fogHeightFalloff", 0.16f, 0.005f, 0.001f, 2.0f, "%.3f");
                drawPassFloat("maximum opacity", "fogMaxOpacity", 0.8f, 0.01f, 0.0f, 1.0f, "%.2f");
                Vector3 tint = passNode["settings"]["fogColor"].as<Vector3>(Vector3(0.26f,0.34f,0.38f));
                if (ImGui::ColorEdit3("fog colour", &tint.x))
                {
                    passNode["settings"]["fogColor"] = tint;
                    dirty = true;
                }
                ImGui::TextUnformatted("Distance blur");
                drawPassFloat("blur starts", "blurStartDistance", 72.0f, 1.0f, 0.0f, 1000.0f, "%.1f m");
                drawPassFloat("full blur distance", "blurEndDistance", 240.0f, 1.0f, 1.0f, 1500.0f, "%.1f m");
                drawPassFloat("blur radius (720p pixels)", "distanceBlurRadius", 4.0f, 0.1f, 0.0f, 32.0f, "%.1f");
                drawPassFloat("blur strength", "distanceBlurStrength", 1.0f, 0.01f, 0.0f, 1.0f, "%.2f");
            }

            if (showSsaoControls)
            {
                drawPassFloat("radius", "ssaoRadius", 0.85f, 0.01f, 0.0f, 8.0f, "%.2f");
                drawPassFloat("bias", "ssaoBias", 0.025f, 0.001f, 0.0f, 1.0f, "%.4f");
                drawPassFloat("strength", "ssaoStrength", 1.25f, 0.01f, 0.0f, 8.0f, "%.2f");
                drawPassFloat("distance (m)", "ssaoDistance", 0.0f, 0.01f, 0.0f, 4.0f, "%.2f");
            }

            if (ImGui::BeginPopupContextItem("postprocess_pass_ctx"))
            {
                if (ImGui::MenuItem("Clear Shader"))
                {
                    passNode.remove("shader");
                    dirty = true;
                }
                if (ImGui::MenuItem("Remove Pass"))
                {
                    passes.remove(i);
                    dirty = true;
                    ImGui::EndPopup();
                    ImGui::PopID();
                    break;
                }
                ImGui::EndPopup();
            }

            ImGui::PopID();
        }

        ImGui::Separator();
        if (ImGui::Button("Add Pass", ImVec2(-1.0f, 0.0f)))
        {
            YAML::Node pass(YAML::NodeType::Map);
            pass["name"] = "New Pass";
            pass["enabled"] = true;
            passes.push_back(pass);
            dirty = true;
        }

        if (dirty)
        {
            root["passes"] = passes;

            std::ofstream fout(_postProcessPath);
            fout << root;
            fout.close();

            AssetManager::Free<PostProcessAsset>(_postProcessPath);
            AssetManager::LoadPostProcess(_postProcessPath);
        }

        return true;
    }

    bool Editor::DrawAnimationClipAssetInspector(const std::string &_animationClipPath)
    {
        MetaFileAsset *meta = AssetManager::GetMetaFile(_animationClipPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::ANIMATIONCLIP)
            return false;

        const std::string clipPath = meta->path.empty() ? _animationClipPath : meta->path;
        AnimationClipAsset *clip = AssetManager::GetAnimationClip(clipPath);
        if (clip == nullptr)
            return false;

        m_animationClipStatePath = clipPath;
        RememberLastAnimationClipAssetPath(clipPath);

        DrawEditorAssetHeading(meta->name, clipPath);
        ImGui::Separator();
        ImGui::Text("Length: %.3fs", clip->length);
        ImGui::Text("Tracks: %d", static_cast<int>(clip->tracks.size()));
        ImGui::Text("Events: %d", static_cast<int>(clip->events.size()));

        if (ImGui::Button("Open In Animation Window"))
        {
            m_animationClipStatePath = clipPath;
            RememberLastAnimationClipAssetPath(clipPath);
        }

        ImGui::SameLine();
        if (ImGui::Button("Create Animator Controller"))
        {
            namespace fs = std::filesystem;

            const fs::path clipFsPath = fs::path(clipPath);
            const fs::path controllerPath = clipFsPath.parent_path() / (clipFsPath.stem().string() + ".animator");

            AnimatorControllerAsset controller = {};
            controller.entryState = "Default";
            AnimatorState state = {};
            state.name = "Default";
            state.clip = MakeAnimationClipAssetHandleFromPath(clipPath);
            controller.states.push_back(state);
            if (controller.Save(controllerPath.generic_string()))
            {
                (void)AssetManager::GetMetaFile(controllerPath.generic_string());
                m_selectedAssetPath = controllerPath.generic_string();
            }
        }

        return true;
    }

    bool Editor::DrawAnimatorControllerAssetInspector(const std::string &_animatorControllerPath)
    {
        MetaFileAsset *meta = AssetManager::GetMetaFile(_animatorControllerPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::ANIMATORCONTROLLER)
            return false;

        const std::string controllerPath = meta->path.empty() ? _animatorControllerPath : meta->path;
        AnimatorControllerAsset *controller = AssetManager::GetAnimatorController(controllerPath);
        if (controller == nullptr)
            return false;

        auto &view = g_animatorGraphViewStates[controllerPath];
        if (m_animatorStatePath == controllerPath && m_showAnimatorPanel && view.shown >= ImGui::GetFrameCount()-1)
        {
            if (ImGui::Selectable("Selection", !view.overview, 0, ImVec2(95,0))) view.overview=false;
            ImGui::SameLine();
            if (ImGui::Selectable("Controller", view.overview, 0, ImVec2(105,0))) view.overview=true;
            if (!view.overview)
            {
                if (DrawAnimatorDetails(controller,false)) controller->Save();
                return true;
            }
        }
        else
        {
            DrawEditorAssetHeading(meta->name, controllerPath);
            if (ImGui::Button("Open Animator"))
            {
                m_showAnimatorPanel=true;
                m_animatorStatePath=controllerPath;
                ImGui::SetWindowFocus("Animator");
            }
        }
        bool dirty = false;
        dirty = EnsureAnimatorStateLayout(*controller) || dirty;

        char entryStateBuffer[128] = {};
        std::snprintf(entryStateBuffer, sizeof(entryStateBuffer), "%s", controller->entryState.c_str());
        if (ImGui::InputText(AnimationPropertyLabel("entryState").c_str(), entryStateBuffer, sizeof(entryStateBuffer)))
        {
            controller->entryState = entryStateBuffer;
            dirty = true;
        }

        if (EditorSectionHeader("Parameters", ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (std::size_t parameterIndex = 0; parameterIndex < controller->parameters.size(); ++parameterIndex)
            {
                AnimatorParameterDefinition &parameter = controller->parameters[parameterIndex];
                ImGui::PushID(static_cast<int>(parameterIndex));
                if (ImGui::TreeNode(parameter.name.empty() ? "Parameter" : parameter.name.c_str()))
                {
                    char nameBuffer[128] = {};
                    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", parameter.name.c_str());
                    if (ImGui::InputText(AnimationPropertyLabel("name").c_str(), nameBuffer, sizeof(nameBuffer)))
                    {
                        const std::string previousName = parameter.name;
                        parameter.name = nameBuffer;
                        RenameAnimatorParameterReferences(*controller, previousName, parameter.name);
                        dirty = true;
                    }

                    int typeIndex = static_cast<int>(parameter.type);
                    const char *typeLabels[] = {"Float", "Int", "Bool", "Trigger"};
                    if (ImGui::Combo(AnimationPropertyLabel("type").c_str(), &typeIndex, typeLabels, IM_ARRAYSIZE(typeLabels)))
                    {
                        parameter.type = static_cast<AnimatorParameterType>(std::clamp(typeIndex, 0, 3));
                        parameter.defaultValue = MakeDefaultAnimatorParameterValue(parameter.type);
                        ResetAnimatorParameterReferenceValues(*controller, parameter.name, parameter.type);
                        dirty = true;
                    }

                    if (parameter.type != AnimatorParameterType::TRIGGER)
                        dirty = DrawAnimationValueEditor("defaultValue", parameter.defaultValue) || dirty;

                    if (ImGui::SmallButton("Delete Parameter"))
                    {
                        RemoveAnimatorParameterReferences(*controller, parameter.name);
                        controller->parameters.erase(controller->parameters.begin() + static_cast<long>(parameterIndex));
                        dirty = true;
                        ImGui::TreePop();
                        ImGui::PopID();
                        break;
                    }

                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            if (ImGui::Button("Add Parameter"))
            {
                AnimatorParameterDefinition parameter = {};
                parameter.name = "Parameter";
                parameter.type = AnimatorParameterType::FLOAT;
                parameter.defaultValue = AnimationValue::Float(0.0f);
                controller->parameters.push_back(parameter);
                dirty = true;
            }
        }

        if (EditorSectionHeader("Animation Layers", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextDisabled("Masks include each named bone and all descendants.");
            for (std::size_t layerIndex = 0; layerIndex < controller->layers.size(); ++layerIndex)
            {
                AnimatorLayer& layer = controller->layers[layerIndex];
                ImGui::PushID(static_cast<int>(layerIndex));
                if (ImGui::TreeNode(layer.name.empty() ? "Layer" : layer.name.c_str()))
                {
                    dirty = ImGui::InputText(AnimationPropertyLabel("name").c_str(), &layer.name) || dirty;
                    const char* modes[] = {"Override", "Additive"};
                    int mode = static_cast<int>(layer.blendMode);
                    if (ImGui::Combo(AnimationPropertyLabel("blend mode").c_str(), &mode, modes, IM_ARRAYSIZE(modes)))
                    {
                        layer.blendMode = static_cast<AnimatorLayerBlendMode>(std::clamp(mode, 0, 1));
                        dirty = true;
                    }
                    dirty = ImGui::SliderFloat(AnimationPropertyLabel("weight").c_str(), &layer.weight, 0.0f, 1.0f) || dirty;
                    dirty = ImGui::InputText(AnimationPropertyLabel("weight parameter").c_str(), &layer.weightParameter) || dirty;
                    dirty = ImGui::InputText(AnimationPropertyLabel("entry state").c_str(), &layer.entryState) || dirty;

                    if (ImGui::TreeNode("Mask Roots"))
                    {
                        for (std::size_t maskIndex = 0; maskIndex < layer.maskRoots.size(); ++maskIndex)
                        {
                            ImGui::PushID(static_cast<int>(maskIndex));
                            ImGui::SetNextItemWidth(-36.0f);
                            dirty = ImGui::InputText("##bone", &layer.maskRoots[maskIndex]) || dirty;
                            ImGui::SameLine();
                            if (ImGui::SmallButton("X"))
                            {
                                layer.maskRoots.erase(layer.maskRoots.begin() + static_cast<std::ptrdiff_t>(maskIndex));
                                dirty = true;
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                        if (ImGui::SmallButton("Add Mask Root"))
                        {
                            layer.maskRoots.emplace_back("Bone");
                            dirty = true;
                        }
                        ModelAsset* maskModel = nullptr;
                        if (!layer.states.empty() && !layer.states.front().modelPath.empty())
                            maskModel = AssetManager::GetModel(AssetManager::LoadModel(layer.states.front().modelPath));
                        if (maskModel != nullptr && ImGui::BeginCombo(AnimationPropertyLabel("Pick From Skeleton").c_str(), "[ select bone ]"))
                        {
                            for (i32 nodeIndex = 0; nodeIndex < maskModel->GetNodeCount(); ++nodeIndex)
                            {
                                const std::string boneName = maskModel->GetNodeName(nodeIndex);
                                if (boneName.empty()) continue;
                                const bool selected = std::find(layer.maskRoots.begin(), layer.maskRoots.end(), boneName) != layer.maskRoots.end();
                                if (ImGui::Selectable(boneName.c_str(), selected) && !selected)
                                {
                                    layer.maskRoots.push_back(boneName);
                                    dirty = true;
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::TreePop();
                    }

                    if (ImGui::TreeNode("Exact Mask Bones"))
                    {
                        for (std::size_t maskIndex = 0; maskIndex < layer.maskBones.size(); ++maskIndex)
                        {
                            ImGui::PushID(static_cast<int>(maskIndex));
                            ImGui::SetNextItemWidth(-36.0f);
                            dirty = ImGui::InputText("##exactBone", &layer.maskBones[maskIndex]) || dirty;
                            ImGui::SameLine();
                            if (ImGui::SmallButton("X"))
                            {
                                layer.maskBones.erase(layer.maskBones.begin() + static_cast<std::ptrdiff_t>(maskIndex));
                                dirty = true;
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                        ModelAsset* maskModel = nullptr;
                        if (!layer.states.empty() && !layer.states.front().modelPath.empty())
                            maskModel = AssetManager::GetModel(AssetManager::LoadModel(layer.states.front().modelPath));
                        if (maskModel != nullptr && ImGui::BeginCombo(AnimationPropertyLabel("Pick Exact Bone").c_str(), "[ select bone ]"))
                        {
                            for (i32 nodeIndex = 0; nodeIndex < maskModel->GetNodeCount(); ++nodeIndex)
                            {
                                const std::string boneName = maskModel->GetNodeName(nodeIndex);
                                if (boneName.empty()) continue;
                                const bool selected = std::find(layer.maskBones.begin(), layer.maskBones.end(), boneName) != layer.maskBones.end();
                                if (ImGui::Selectable(boneName.c_str(), selected) && !selected)
                                {
                                    layer.maskBones.push_back(boneName);
                                    dirty = true;
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::TreePop();
                    }

                    if (ImGui::TreeNode("Weighted Mask Bones"))
                    {
                        for (std::size_t maskIndex = 0; maskIndex < layer.maskWeights.size(); ++maskIndex)
                        {
                            AnimatorMaskBoneWeight& weightedBone = layer.maskWeights[maskIndex];
                            ImGui::PushID(static_cast<int>(maskIndex));
                            dirty = ImGui::InputText(AnimationPropertyLabel("bone").c_str(), &weightedBone.boneName) || dirty;
                            dirty = ImGui::SliderFloat(AnimationPropertyLabel("weight").c_str(), &weightedBone.weight, 0.0f, 1.0f) || dirty;
                            if (ImGui::SmallButton("Delete Weighted Bone"))
                            {
                                layer.maskWeights.erase(layer.maskWeights.begin() + static_cast<std::ptrdiff_t>(maskIndex));
                                dirty = true;
                                ImGui::PopID();
                                break;
                            }
                            ImGui::PopID();
                        }
                        ModelAsset* maskModel = nullptr;
                        if (!layer.states.empty() && !layer.states.front().modelPath.empty())
                            maskModel = AssetManager::GetModel(AssetManager::LoadModel(layer.states.front().modelPath));
                        if (maskModel != nullptr && ImGui::BeginCombo(AnimationPropertyLabel("Add Weighted Bone").c_str(), "[ select bone ]"))
                        {
                            for (i32 nodeIndex = 0; nodeIndex < maskModel->GetNodeCount(); ++nodeIndex)
                            {
                                const std::string boneName = maskModel->GetNodeName(nodeIndex);
                                if (boneName.empty()) continue;
                                const bool selected = std::any_of(
                                    layer.maskWeights.begin(), layer.maskWeights.end(),
                                    [&](const AnimatorMaskBoneWeight& entry) { return entry.boneName == boneName; });
                                if (ImGui::Selectable(boneName.c_str(), selected) && !selected)
                                {
                                    layer.maskWeights.push_back({boneName, 0.5f});
                                    dirty = true;
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::TreePop();
                    }

                    if (ImGui::TreeNode("States"))
                    {
                        for (std::size_t stateIndex = 0; stateIndex < layer.states.size(); ++stateIndex)
                        {
                            AnimatorState& state = layer.states[stateIndex];
                            ImGui::PushID(static_cast<int>(stateIndex));
                            dirty = ImGui::InputText(AnimationPropertyLabel("name").c_str(), &state.name) || dirty;
                            dirty = ImGui::InputText(AnimationPropertyLabel("model path").c_str(), &state.modelPath) || dirty;
                            dirty = ImGui::InputInt(AnimationPropertyLabel("animation index").c_str(), &state.modelAnimationIndex) || dirty;
                            dirty = ImGui::Checkbox(AnimationPropertyLabel("loop").c_str(), &state.loop) || dirty;
                            dirty = ImGui::InputFloat(AnimationPropertyLabel("speed").c_str(), &state.speed) || dirty;
                            if (ImGui::TreeNode("Transitions"))
                            {
                                for (std::size_t transitionIndex = 0; transitionIndex < state.transitions.size(); ++transitionIndex)
                                {
                                    AnimatorTransition& transition = state.transitions[transitionIndex];
                                    ImGui::PushID(static_cast<int>(transitionIndex));
                                    dirty = ImGui::InputText(AnimationPropertyLabel("to state").c_str(), &transition.toState) || dirty;
                                    dirty = ImGui::Checkbox(AnimationPropertyLabel("has exit time").c_str(), &transition.hasExitTime) || dirty;
                                    dirty = ImGui::SliderFloat(AnimationPropertyLabel("exit time").c_str(), &transition.exitTimeNormalized, 0.0f, 1.0f) || dirty;
                                    dirty = ImGui::InputFloat(AnimationPropertyLabel("crossfade").c_str(), &transition.duration) || dirty;
                                    transition.duration = std::max(transition.duration, 0.0f);
                                    if (ImGui::SmallButton("Delete Transition"))
                                    {
                                        state.transitions.erase(state.transitions.begin() + static_cast<std::ptrdiff_t>(transitionIndex));
                                        dirty = true;
                                        ImGui::PopID();
                                        break;
                                    }
                                    ImGui::PopID();
                                }
                                if (ImGui::SmallButton("Add Transition"))
                                {
                                    AnimatorTransition transition = {};
                                    if (!layer.states.empty()) transition.toState = layer.states.front().name;
                                    state.transitions.push_back(transition);
                                    dirty = true;
                                }
                                ImGui::TreePop();
                            }
                            if (ImGui::SmallButton("Delete State"))
                            {
                                layer.states.erase(layer.states.begin() + static_cast<std::ptrdiff_t>(stateIndex));
                                dirty = true;
                                ImGui::PopID();
                                break;
                            }
                            ImGui::Separator();
                            ImGui::PopID();
                        }
                        if (ImGui::SmallButton("Add State"))
                        {
                            layer.states.emplace_back();
                            if (layer.entryState.empty()) layer.entryState = layer.states.back().name;
                            dirty = true;
                        }
                        ImGui::TreePop();
                    }

                    if (ImGui::Button("Delete Layer"))
                    {
                        controller->layers.erase(controller->layers.begin() + static_cast<std::ptrdiff_t>(layerIndex));
                        dirty = true;
                        ImGui::TreePop();
                        ImGui::PopID();
                        break;
                    }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            if (ImGui::Button("Add Animation Layer"))
            {
                AnimatorLayer layer = {};
                layer.name = "Layer " + std::to_string(controller->layers.size() + 1);
                controller->layers.push_back(layer);
                dirty = true;
            }
        }

        if (EditorSectionHeader("States", ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (std::size_t stateIndex = 0; stateIndex < controller->states.size(); ++stateIndex)
            {
                AnimatorState &state = controller->states[stateIndex];
                ImGui::PushID(static_cast<int>(stateIndex));
                if (ImGui::TreeNode(state.name.empty() ? "State" : state.name.c_str()))
                {
                    char nameBuffer[128] = {};
                    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", state.name.c_str());
                    if (ImGui::InputText(AnimationPropertyLabel("name").c_str(), nameBuffer, sizeof(nameBuffer)))
                    {
                        std::string renamedState = nameBuffer;
                        if (renamedState.empty())
                            renamedState = "State";
                        if (renamedState != state.name)
                        {
                            const std::string previousName = state.name;
                            renamedState = MakeUniqueAnimatorStateName(*controller, renamedState);
                            state.name = renamedState;
                            RenameAnimatorStateReferences(*controller, previousName, state.name);
                            dirty = true;
                        }
                    }

                    AnimationClipAssetHandle previousClip = state.clip;
                    if (DrawAnimatorModelMotionField(*this,
                            "3D Motion",
                            "animator_inspector_state_model",
                            state.modelPath))
                    {
                        dirty = true;
                    }
                    if (!state.modelPath.empty())
                    {
                        ModelAsset* stateModel = AssetManager::GetModel(
                            AssetManager::LoadModel(state.modelPath));
                        const int animationCount =
                            stateModel != nullptr
                                ? stateModel->GetAnimationCount()
                                : 0;
                        if (animationCount > 0)
                        {
                            state.modelAnimationIndex = std::clamp(
                                state.modelAnimationIndex,
                                0,
                                animationCount - 1);
                            if (ImGui::InputInt(
                                    AnimationPropertyLabel("animation index").c_str(),
                                    &state.modelAnimationIndex))
                            {
                                state.modelAnimationIndex = std::clamp(
                                    state.modelAnimationIndex,
                                    0,
                                    animationCount - 1);
                                dirty = true;
                            }
                        }
                    }
                    InputAnimationClipAsset(
                        "property clip",
                        "animator_state_clip",
                        state.clip);
                    if (AnimationClipAssetHandleChanged(previousClip, state.clip))
                        dirty = true;
                    if (ImGui::Checkbox(AnimationPropertyLabel("loop").c_str(), &state.loop))
                        dirty = true;
                    if (ImGui::InputFloat(AnimationPropertyLabel("speed").c_str(), &state.speed, 0.0f, 0.0f, "%.3f"))
                        dirty = true;
                    if (ImGui::BeginCombo(
                            AnimationPropertyLabel("speed multiplier").c_str(),
                            state.speedParameter.empty()
                                ? "[ none ]"
                                : state.speedParameter.c_str()))
                    {
                        if (ImGui::Selectable(
                                "[ none ]",
                                state.speedParameter.empty()))
                        {
                            state.speedParameter.clear();
                            dirty = true;
                        }
                        for (const AnimatorParameterDefinition& parameter :
                             controller->parameters)
                        {
                            if (parameter.type != AnimatorParameterType::FLOAT)
                                continue;
                            if (ImGui::Selectable(
                                    parameter.name.c_str(),
                                    parameter.name == state.speedParameter))
                            {
                                state.speedParameter = parameter.name;
                                dirty = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (!state.modelPath.empty() &&
                        ImGui::InputFloat3(
                            AnimationPropertyLabel("lock root motion").c_str(),
                            &state.rootMotionMask.x,
                            "%.2f"))
                    {
                        state.rootMotionMask = glm::clamp(
                            state.rootMotionMask,
                            Vector3(0.0f),
                            Vector3(1.0f));
                        dirty = true;
                    }

                    if (EditorSectionHeader("Transitions", ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        for (std::size_t transitionIndex = 0; transitionIndex < state.transitions.size(); ++transitionIndex)
                        {
                            AnimatorTransition &transition = state.transitions[transitionIndex];
                            ImGui::PushID(static_cast<int>(transitionIndex));
                            if (ImGui::TreeNode(("To " + transition.toState).c_str()))
                            {
                                char toStateBuffer[128] = {};
                                std::snprintf(toStateBuffer, sizeof(toStateBuffer), "%s", transition.toState.c_str());
                                if (ImGui::InputText(AnimationPropertyLabel("toState").c_str(), toStateBuffer, sizeof(toStateBuffer)))
                                {
                                    transition.toState = toStateBuffer;
                                    dirty = true;
                                }

                                if (ImGui::Checkbox(AnimationPropertyLabel("hasExitTime").c_str(), &transition.hasExitTime))
                                    dirty = true;
                                if (transition.hasExitTime && ImGui::InputFloat(AnimationPropertyLabel("exitTimeNormalized").c_str(), &transition.exitTimeNormalized, 0.0f, 0.0f, "%.3f"))
                                {
                                    transition.exitTimeNormalized = std::clamp(transition.exitTimeNormalized, 0.0f, 1.0f);
                                    dirty = true;
                                }
                                if (ImGui::InputFloat(
                                        AnimationPropertyLabel("crossfade duration").c_str(),
                                        &transition.duration,
                                        0.01f,
                                        0.05f,
                                        "%.3f s"))
                                {
                                    transition.duration =
                                        std::max(transition.duration, 0.0f);
                                    dirty = true;
                                }
                                if (ImGui::Checkbox(
                                        AnimationPropertyLabel("match loop phase").c_str(),
                                        &transition.preserveNormalizedTime))
                                {
                                    dirty = true;
                                }

                                for (std::size_t conditionIndex = 0; conditionIndex < transition.conditions.size(); ++conditionIndex)
                                {
                                    AnimatorTransitionCondition &condition = transition.conditions[conditionIndex];
                                    ImGui::PushID(static_cast<int>(conditionIndex));
                                    if (ImGui::TreeNode(("Condition " + std::to_string(conditionIndex)).c_str()))
                                    {
                                        if (ImGui::BeginCombo(AnimationPropertyLabel("parameter").c_str(), condition.parameter.empty() ? "[ none ]" : condition.parameter.c_str()))
                                        {
                                            for (const AnimatorParameterDefinition &parameter : controller->parameters)
                                            {
                                                const bool selected = parameter.name == condition.parameter;
                                                if (ImGui::Selectable(parameter.name.c_str(), selected))
                                                {
                                                    condition.parameter = parameter.name;
                                                    condition.value = parameter.defaultValue.type == AnimationValueType::NONE
                                                        ? MakeDefaultAnimatorParameterValue(parameter.type)
                                                        : parameter.defaultValue;
                                                    dirty = true;
                                                }
                                            }
                                            ImGui::EndCombo();
                                        }

                                        int modeIndex = static_cast<int>(condition.mode);
                                        const char *modeLabels[] = {"Greater", "Less", "Equal", "Not Equal", "If True", "If False", "Triggered"};
                                        if (ImGui::Combo(AnimationPropertyLabel("mode").c_str(), &modeIndex, modeLabels, IM_ARRAYSIZE(modeLabels)))
                                        {
                                            condition.mode = static_cast<AnimatorConditionMode>(std::clamp(modeIndex, 0, 6));
                                            dirty = true;
                                        }

                                        bool allowValue = true;
                                        AnimatorParameterType parameterType = AnimatorParameterType::FLOAT;
                                        for (const AnimatorParameterDefinition &parameter : controller->parameters)
                                        {
                                            if (parameter.name == condition.parameter)
                                            {
                                                parameterType = parameter.type;
                                                break;
                                            }
                                        }

                                        if (condition.mode == AnimatorConditionMode::IF_TRUE ||
                                            condition.mode == AnimatorConditionMode::IF_FALSE ||
                                            condition.mode == AnimatorConditionMode::TRIGGERED)
                                        {
                                            allowValue = false;
                                        }

                                        if (allowValue)
                                        {
                                            if (condition.value.type == AnimationValueType::NONE)
                                                condition.value = MakeDefaultAnimatorParameterValue(parameterType);
                                            dirty = DrawAnimationValueEditor("value", condition.value) || dirty;
                                        }

                                        if (ImGui::SmallButton("Delete Condition"))
                                        {
                                            transition.conditions.erase(transition.conditions.begin() + static_cast<long>(conditionIndex));
                                            dirty = true;
                                            ImGui::TreePop();
                                            ImGui::PopID();
                                            break;
                                        }

                                        ImGui::TreePop();
                                    }
                                    ImGui::PopID();
                                }

                                if (ImGui::Button("Add Condition"))
                                {
                                    AnimatorTransitionCondition condition = {};
                                    if (!controller->parameters.empty())
                                    {
                                        condition.parameter = controller->parameters.front().name;
                                        condition.value = controller->parameters.front().defaultValue.type == AnimationValueType::NONE
                                            ? MakeDefaultAnimatorParameterValue(controller->parameters.front().type)
                                            : controller->parameters.front().defaultValue;
                                    }
                                    transition.conditions.push_back(condition);
                                    dirty = true;
                                }

                                if (ImGui::SmallButton("Delete Transition"))
                                {
                                    state.transitions.erase(state.transitions.begin() + static_cast<long>(transitionIndex));
                                    dirty = true;
                                    ImGui::TreePop();
                                    ImGui::PopID();
                                    break;
                                }

                                ImGui::TreePop();
                            }
                            ImGui::PopID();
                        }

                        if (ImGui::Button("Add Transition"))
                        {
                            AnimatorTransition transition = {};
                            if (!controller->states.empty())
                                transition.toState = controller->states.front().name;
                            state.transitions.push_back(transition);
                            dirty = true;
                        }
                    }

                    if (ImGui::SmallButton("Delete State"))
                    {
                        dirty = RemoveAnimatorState(
                            *controller,
                            stateIndex) || dirty;
                        ImGui::TreePop();
                        ImGui::PopID();
                        break;
                    }

                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            if (ImGui::Button("Add State"))
            {
                AnimatorState state = {};
                state.name = MakeUniqueAnimatorStateName(*controller, "State");
                state.editorPosition = GetNextAnimatorStatePosition(*controller);
                controller->states.push_back(state);
                if (controller->entryState.empty())
                    controller->entryState = state.name;
                dirty = true;
            }
        }

        if (dirty)
            (void)controller->Save();

        return true;
    }

    bool Editor::DrawTerrainAssetInspector(const std::string &_terrainPath)
    {
        MetaFileAsset *meta = AssetManager::GetMetaFile(_terrainPath);
        if (meta == nullptr || meta->type != MetaFileAsset::FileType::TERRAIN)
            return false;

        const std::string terrainPath = meta->path.empty() ? _terrainPath : meta->path;
        TerrainAsset *terrain = AssetManager::GetTerrain(terrainPath);
        if (terrain == nullptr)
            return false;

        DrawEditorAssetHeading(meta->name, terrainPath);
        ImGui::Separator();
        ImGui::Text("Size: %.2f x %.2f", terrain->size.x, terrain->size.y);
        ImGui::Text("Cell Size: %.2f", terrain->cellSize);
        ImGui::Text("Samples: %d x %d", terrain->GetSampleWidth(), terrain->GetSampleDepth());
        ImGui::Text("Paint Samples: %d x %d", terrain->GetSplatmapWidth(), terrain->GetSplatmapHeight());
        ImGui::TextDisabled("Paint weights are stored in the terrain asset.");
        ImGui::Text("Material: %s", terrain->materialPath.empty() ? "[none]" : terrain->materialPath.c_str());

        if (EditorSectionHeader("Paint Layers", ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (int i = 0; i < TerrainAsset::MaxLayers; ++i)
                ImGui::Text("Layer %d: %s", i + 1, terrain->layers[i].texturePath.empty() ? "[none]" : terrain->layers[i].texturePath.c_str());
        }

        if (ImGui::Button("Rebuild Scene Terrain Instances") && m_scene != nullptr)
        {
            for (Entity *entity : m_scene->GetEntities())
            {
                if (entity == nullptr || !entity->HasComponent<Terrain>())
                    continue;

                Terrain &component = entity->GetComponent<Terrain>();
                if (AssetManager::ResolvePath(component.terrain) == terrainPath)
                    RebuildTerrainEntity(*entity);
            }
        }

        return true;
    }

    bool Editor::DrawAnimatorDetails(AnimatorControllerAsset *controller, bool parameters)
    {
        namespace fs = std::filesystem;
        bool dirty=false;
        if (parameters)
        {
            ImGui::SeparatorText("Parameters");
            for (std::size_t parameterIndex = 0; parameterIndex < controller->parameters.size(); ++parameterIndex)
            {
                AnimatorParameterDefinition &parameter = controller->parameters[parameterIndex];
                ImGui::PushID(static_cast<int>(parameterIndex));
                if (ImGui::TreeNodeEx("##parameter", 0, "%s", parameter.name.empty() ? "Parameter" : parameter.name.c_str()))
                {
                    char nameBuffer[128] = {};
                    std::snprintf(nameBuffer, sizeof(nameBuffer), "%s", parameter.name.c_str());
                    if (ImGui::InputText(AnimationPropertyLabel("Name").c_str(), nameBuffer, sizeof(nameBuffer)))
                    {
                        const std::string previousName = parameter.name;
                        parameter.name = nameBuffer;
                        RenameAnimatorParameterReferences(*controller, previousName, parameter.name);
                        dirty = true;
                    }

                    int typeIndex = static_cast<int>(parameter.type);
                    const char *typeLabels[] = {"Float", "Int", "Bool", "Trigger"};
                    if (ImGui::Combo(AnimationPropertyLabel("Type").c_str(), &typeIndex, typeLabels, IM_ARRAYSIZE(typeLabels)))
                    {
                        parameter.type = static_cast<AnimatorParameterType>(std::clamp(typeIndex, 0, 3));
                        parameter.defaultValue = MakeDefaultAnimatorParameterValue(parameter.type);
                        ResetAnimatorParameterReferenceValues(*controller, parameter.name, parameter.type);
                        dirty = true;
                    }

                    if (parameter.type != AnimatorParameterType::TRIGGER)
                        dirty = DrawAnimationValueEditor("Default Value", parameter.defaultValue) || dirty;

                    if (ImGui::SmallButton("Delete Parameter"))
                    {
                        RemoveAnimatorParameterReferences(*controller, parameter.name);
                        controller->parameters.erase(controller->parameters.begin() + static_cast<long>(parameterIndex));
                        dirty = true;
                        ImGui::TreePop();
                        ImGui::PopID();
                        break;
                    }

                    ImGui::TreePop();
                }
                ImGui::PopID();
            }

            if (ImGui::Button("Add Parameter"))
            {
                AnimatorParameterDefinition parameter = {};
                parameter.name = "Parameter";
                for (int i=2; std::any_of(controller->parameters.begin(),controller->parameters.end(),
                    [&](const auto &p){ return p.name==parameter.name; }); ++i)
                    parameter.name="Parameter "+std::to_string(i);
                parameter.type = AnimatorParameterType::FLOAT;
                parameter.defaultValue = AnimationValue::Float(0.0f);
                controller->parameters.push_back(parameter);
                dirty = true;
            }
            return dirty;
        }
        if (m_animatorSelectedState < 0 || m_animatorSelectedState >= static_cast<int>(controller->states.size()))
        {
            ImGui::TextDisabled("Click a node in the graph to edit it.");
        }
        else
        {
            AnimatorState &state = controller->states[static_cast<std::size_t>(m_animatorSelectedState)];

            if (m_animatorSelectedTransition >= int(state.transitions.size())) m_animatorSelectedTransition=-1;
            if (m_animatorSelectedTransition<0)
            {
                ImGui::SeparatorText("State");
                char stateNameBuffer[128] = {};
                std::snprintf(stateNameBuffer, sizeof(stateNameBuffer), "%s", state.name.c_str());
                if (ImGui::InputText(AnimationPropertyLabel("State Name").c_str(), stateNameBuffer, sizeof(stateNameBuffer)))
                {
                    std::string renamedState = stateNameBuffer;
                    if (renamedState.empty())
                        renamedState = "State";
                    if (renamedState != state.name)
                    {
                        const std::string previousName = state.name;
                        renamedState = MakeUniqueAnimatorStateName(*controller, renamedState);
                        state.name = renamedState;
                        RenameAnimatorStateReferences(*controller, previousName, state.name);
                        dirty = true;
                    }
                }

                auto &view = g_animatorGraphViewStates[m_animatorStatePath];
#include "AnimatorHierarchy.inl"
                if (!state.isMachine)
                {
                    if (DrawAnimatorModelMotionField(*this,
                            "3D Motion",
                            "animator_window_state_model",
                            state.modelPath))
                    {
                        dirty = true;
                    }

                    if (!state.modelPath.empty())
                    {
                        ModelAsset* stateModel =
                            AssetManager::GetModel(AssetManager::LoadModel(state.modelPath));
                        const int animationCount =
                            stateModel != nullptr ? stateModel->GetAnimationCount() : 0;
                        if (animationCount <= 0)
                        {
                            ImGui::TextColored(
                                ImVec4(1.0f, 0.55f, 0.4f, 1.0f),
                                "This model contains no animations.");
                        }
                        else
                        {
                            state.modelAnimationIndex = std::clamp(
                                state.modelAnimationIndex,
                                0,
                                animationCount - 1);
                            std::string animationLabel =
                                stateModel->GetAnimationName(state.modelAnimationIndex);
                            if (animationLabel.empty())
                                animationLabel =
                                    "Animation " + std::to_string(state.modelAnimationIndex);
                            if (ImGui::BeginCombo(AnimationPropertyLabel("Animation").c_str(), animationLabel.c_str()))
                            {
                                for (int animationIndex = 0;
                                     animationIndex < animationCount;
                                     ++animationIndex)
                                {
                                    std::string candidateLabel =
                                        stateModel->GetAnimationName(animationIndex);
                                    if (candidateLabel.empty())
                                        candidateLabel =
                                            "Animation " + std::to_string(animationIndex);
                                    if (ImGui::Selectable(
                                            candidateLabel.c_str(),
                                            state.modelAnimationIndex == animationIndex))
                                    {
                                        state.modelAnimationIndex = animationIndex;
                                        dirty = true;
                                    }
                                }
                                ImGui::EndCombo();
                            }
                        }
                    }

                    AnimationClipAssetHandle previousClip = state.clip;
                    InputAnimationClipAsset(
                        "Property Clip",
                        "animator_window_state_clip",
                        state.clip);
                    if (AnimationClipAssetHandleChanged(previousClip, state.clip))
                        dirty = true;

                    const std::string stateClipPath =
                        AssetManager::ResolvePath(state.clip);
                    if (state.modelPath.empty() && !stateClipPath.empty())
                    {
                        if (ImGui::SmallButton("Open Clip In Animation Window"))
                        {
                            m_animationClipStatePath = stateClipPath;
                            RememberLastAnimationClipAssetPath(stateClipPath);
                        }
                    }

                    if (ImGui::Checkbox(AnimationPropertyLabel("Loop").c_str(), &state.loop))
                        dirty = true;
                    if (ImGui::InputFloat(AnimationPropertyLabel("Speed").c_str(), &state.speed, 0.0f, 0.0f, "%.3f"))
                        dirty = true;
                    if (ImGui::BeginCombo(
                            AnimationPropertyLabel("Speed Multiplier").c_str(),
                            state.speedParameter.empty()
                                ? "[ none ]"
                                : state.speedParameter.c_str()))
                    {
                        if (ImGui::Selectable("[ none ]", state.speedParameter.empty()))
                        {
                            state.speedParameter.clear();
                            dirty = true;
                        }
                        for (const AnimatorParameterDefinition& parameter :
                             controller->parameters)
                        {
                            if (parameter.type != AnimatorParameterType::FLOAT)
                                continue;
                            if (ImGui::Selectable(
                                    parameter.name.c_str(),
                                    parameter.name == state.speedParameter))
                            {
                                state.speedParameter = parameter.name;
                                dirty = true;
                            }
                        }
                        ImGui::EndCombo();
                    }
                    if (!state.modelPath.empty())
                    {
                        if (ImGui::InputFloat3(
                                AnimationPropertyLabel("Lock Root Motion XYZ").c_str(),
                                &state.rootMotionMask.x,
                                "%.2f"))
                        {
                            state.rootMotionMask = glm::clamp(
                                state.rootMotionMask,
                                Vector3(0.0f),
                                Vector3(1.0f));
                            dirty = true;
                        }
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("1 locks authored root translation on that axis; 0 keeps it.");
                    }

#include "AnimatorPreview.inl"
                }
                int parentIndex = FindAnimatorStateIndex(*controller,state.parentMachine);
                auto &entryName = parentIndex < 0 ? controller->entryState : controller->states[parentIndex].childEntry;
                bool isEntryState = entryName == state.name;
                if (ImGui::Checkbox(AnimationPropertyLabel("Entry State").c_str(), &isEntryState))
                {
                    if (isEntryState)
                        entryName = state.name;
                    else if (entryName == state.name)
                        entryName.clear();
                    dirty = true;
                }

                ImGui::SeparatorText("Transitions");
                for (std::size_t transitionIndex = 0; transitionIndex < state.transitions.size(); ++transitionIndex)
                {
                    const AnimatorTransition &transition = state.transitions[transitionIndex];
                    std::string label = "To " + (transition.toState.empty() ? std::string("[ none ]") : transition.toState);
                    if (!transition.conditions.empty())
                        label += "    " + AnimatorConditionLabel(transition.conditions.front());
                    label += "##transition" + std::to_string(transitionIndex);
                    if (ImGui::Selectable(label.c_str(), m_animatorSelectedTransition == static_cast<int>(transitionIndex)))
                        m_animatorSelectedTransition = static_cast<int>(transitionIndex);
                }

                if (ImGui::Button("+ Transition"))
                {
                    auto &v=g_animatorGraphViewStates[m_animatorStatePath];
                    v.connect=m_animatorSelectedState;
                    v.dragging=false;
                }
            }
            else
            {
                if (ImGui::SmallButton("< State")) { m_animatorSelectedTransition=-1; return dirty; }
                ImGui::SeparatorText("Transition");
                AnimatorTransition &transition = state.transitions[static_cast<std::size_t>(m_animatorSelectedTransition)];
                ImGui::TextWrapped(
                    "%s -> %s",
                    state.name.c_str(),
                    transition.toState.empty() ? "[ none ]" : transition.toState.c_str());

                if (ImGui::BeginCombo(AnimationPropertyLabel("To State").c_str(), transition.toState.empty() ? "[ none ]" : transition.toState.c_str()))
                {
                    for (const AnimatorState &candidateState : controller->states)
                    {
                        if (candidateState.name == state.name)
                            continue;

                        const bool selected = candidateState.name == transition.toState;
                        if (ImGui::Selectable(candidateState.name.c_str(), selected))
                        {
                            transition.toState = candidateState.name;
                            dirty = true;
                        }
                    }
                    ImGui::EndCombo();
                }

                if (ImGui::Checkbox(AnimationPropertyLabel("Has Exit Time").c_str(), &transition.hasExitTime))
                    dirty = true;
                if (transition.hasExitTime && ImGui::InputFloat(AnimationPropertyLabel("Exit Time Normalized").c_str(), &transition.exitTimeNormalized, 0.0f, 0.0f, "%.3f"))
                {
                    transition.exitTimeNormalized = std::clamp(transition.exitTimeNormalized, 0.0f, 1.0f);
                    dirty = true;
                }
                if (ImGui::InputFloat(
                        AnimationPropertyLabel("Blend Duration").c_str(),
                        &transition.duration,
                        0.01f,
                        0.05f,
                        "%.3f s"))
                {
                    transition.duration = std::max(transition.duration, 0.0f);
                    dirty = true;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Time in seconds spent crossfading from the source animation to the destination.");
                if (ImGui::Checkbox(
                        AnimationPropertyLabel("Match Loop Phase").c_str(),
                        &transition.preserveNormalizedTime))
                {
                    dirty = true;
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Preserves normalized time when entering a looping state.");

                ImGui::SeparatorText("Conditions");
                for (std::size_t conditionIndex = 0; conditionIndex < transition.conditions.size(); ++conditionIndex)
                {
                    AnimatorTransitionCondition &condition = transition.conditions[conditionIndex];
                    ImGui::PushID(static_cast<int>(conditionIndex));
                    if (ImGui::TreeNodeEx("##condition", ImGuiTreeNodeFlags_DefaultOpen, "%s", AnimatorConditionLabel(condition).c_str()))
                    {
                        if (ImGui::BeginCombo(AnimationPropertyLabel("Parameter").c_str(), condition.parameter.empty() ? "[ none ]" : condition.parameter.c_str()))
                        {
                            for (const AnimatorParameterDefinition &parameter : controller->parameters)
                            {
                                const bool selected = parameter.name == condition.parameter;
                                if (ImGui::Selectable(parameter.name.c_str(), selected))
                                {
                                    condition.parameter = parameter.name;
                                    condition.value = parameter.defaultValue.type == AnimationValueType::NONE
                                        ? MakeDefaultAnimatorParameterValue(parameter.type)
                                        : parameter.defaultValue;
                                    dirty = true;
                                }
                            }
                            ImGui::EndCombo();
                        }

                        int modeIndex = static_cast<int>(condition.mode);
                        const char *modeLabels[] = {"Greater", "Less", "Equal", "Not Equal", "If True", "If False", "Triggered"};
                        if (ImGui::Combo(AnimationPropertyLabel("Mode").c_str(), &modeIndex, modeLabels, IM_ARRAYSIZE(modeLabels)))
                        {
                            condition.mode = static_cast<AnimatorConditionMode>(std::clamp(modeIndex, 0, 6));
                            dirty = true;
                        }

                        const bool allowValue =
                            condition.mode != AnimatorConditionMode::IF_TRUE &&
                            condition.mode != AnimatorConditionMode::IF_FALSE &&
                            condition.mode != AnimatorConditionMode::TRIGGERED;
                        if (allowValue)
                        {
                            const AnimatorParameterType parameterType = FindAnimatorParameterType(*controller, condition.parameter);
                            if (condition.value.type == AnimationValueType::NONE)
                                condition.value = MakeDefaultAnimatorParameterValue(parameterType);
                            dirty = DrawAnimationValueEditor("Value", condition.value) || dirty;
                        }

                        if (ImGui::SmallButton("Delete Condition"))
                        {
                            transition.conditions.erase(transition.conditions.begin() + static_cast<long>(conditionIndex));
                            dirty = true;
                            ImGui::TreePop();
                            ImGui::PopID();
                            break;
                        }

                        ImGui::TreePop();
                    }
                    ImGui::PopID();
                }

                if (ImGui::Button("Add Condition"))
                {
                    AnimatorTransitionCondition condition = {};
                    if (!controller->parameters.empty())
                    {
                        condition.parameter = controller->parameters.front().name;
                        condition.value = controller->parameters.front().defaultValue.type == AnimationValueType::NONE
                            ? MakeDefaultAnimatorParameterValue(controller->parameters.front().type)
                            : controller->parameters.front().defaultValue;
                    }
                    transition.conditions.push_back(condition);
                    dirty = true;
                }

                if (ImGui::SmallButton("Delete Transition"))
                {
                    state.transitions.erase(state.transitions.begin() + m_animatorSelectedTransition);
                    m_animatorSelectedTransition=-1;
                    dirty = true;
                }
            }
        }
        return dirty;
    }

    void Editor::DrawAnimatorWindow()
    {
        namespace fs = std::filesystem;

        Entity *selectedEntity = nullptr;
        if (m_scene != nullptr && m_index >= 0 && m_index < static_cast<int>(m_scene->GetEntities().size()))
            selectedEntity = m_scene->GetEntities()[m_index];

        const std::string previousAnimatorPath = m_animatorStatePath;

        MetaFileAsset *selectedAssetMeta = nullptr;
        if (IsAnimatorControllerAssetPath(m_selectedAssetPath, &selectedAssetMeta))
        {
            m_animatorStatePath = selectedAssetMeta->path.empty() ? m_selectedAssetPath : selectedAssetMeta->path;
        }
        else if (selectedEntity != nullptr && selectedEntity->HasComponent<Animator>())
        {
            const std::string selectedAnimatorPath = AssetManager::ResolvePath(selectedEntity->GetComponent<Animator>().controller);
            if (!selectedAnimatorPath.empty())
                m_animatorStatePath = selectedAnimatorPath;
        }

        if (previousAnimatorPath != m_animatorStatePath)
        {
            if (!previousAnimatorPath.empty()) g_animatorGraphViewStates[previousAnimatorPath].connect=-1;
            m_animatorSelectedState = -1;
            m_animatorSelectedTransition = -1;
        }

        if (!m_panelMaximizer.Begin("Animator", &m_showAnimatorPanel))
        {
            ImGui::End();
            return;
        }

        MetaFileAsset *meta = nullptr;
        if (!IsAnimatorControllerAssetPath(m_animatorStatePath, &meta))
        {
            ImGui::TextWrapped("Select an animator controller in Assets or an entity with an Animator component.");
            ImGui::PushTextWrapPos(0);
            ImGui::TextDisabled("Edit states and transitions here. Use Animation to edit clips.");
            ImGui::PopTextWrapPos();
            for (const auto &path : m_assetPaths)
                if (path.ends_with(".animator") && ImGui::Selectable(path.c_str()))
                    SelectAsset(path,false,false);
            ImGui::End();
            return;
        }

        const std::string controllerPath = meta->path.empty() ? m_animatorStatePath : meta->path;
        if (m_animatorStatePath != controllerPath)
            m_animatorStatePath = controllerPath;

        AnimatorControllerAsset *controller = AssetManager::GetAnimatorController(controllerPath);
        if (controller == nullptr)
        {
            ImGui::TextDisabled("Unable to load %s", controllerPath.c_str());
            ImGui::End();
            return;
        }

        bool dirty = EnsureAnimatorStateLayout(*controller);

        Animator *boundAnimator = nullptr;
        if (selectedEntity != nullptr && selectedEntity->HasComponent<Animator>())
        {
            Animator &candidateAnimator = selectedEntity->GetComponent<Animator>();
            const std::string selectedAnimatorPath = AssetManager::ResolvePath(candidateAnimator.controller);
            if (selectedAnimatorPath == controllerPath)
                boundAnimator = &candidateAnimator;
        }

        auto &viewState = g_animatorGraphViewStates[controllerPath];
        viewState.boundModel = boundAnimator && selectedEntity->HasComponent<Model>()
            ? selectedEntity->GetComponent<Model>().modelId : -1;
        if (!viewState.machine.empty() && !AnimatorMotion::Find(*controller,viewState.machine))
            viewState.machine.clear();
        auto navigate = [&](std::string machine) {
            viewState.machine = machine;
            viewState.connect = -1;
            viewState.fitted = false;
            viewState.overview = false;
            m_animatorSelectedState = -1;
            m_animatorSelectedTransition = -1;
        };
        auto entry = [&]() -> std::string& {
            const int parent = FindAnimatorStateIndex(*controller,viewState.machine);
            return parent < 0 ? controller->entryState : controller->states[parent].childEntry;
        };
        if (m_animatorSelectedState < 0 || m_animatorSelectedState >= int(controller->states.size()) ||
            controller->states[m_animatorSelectedState].parentMachine != viewState.machine)
        {
            m_animatorSelectedState = -1;
            m_animatorSelectedTransition = -1;
            for (size_t i=0; i<controller->states.size(); ++i)
                if (controller->states[i].parentMachine == viewState.machine &&
                    (m_animatorSelectedState < 0 || controller->states[i].name == entry()))
                    m_animatorSelectedState = int(i);
        }

        std::string controllerLabel = meta->name;
        if (controllerLabel.empty())
            controllerLabel = fs::path(controllerPath).stem().string();

#include "AnimatorToolbar.inl"

        ImGui::BeginChild("##animator_graph", graphAreaSize, true);

        const ImVec2 canvasScreenPos = ImGui::GetCursorScreenPos();
        const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        const ImRect canvasRect(canvasScreenPos, ImVec2(canvasScreenPos.x + canvasSize.x, canvasScreenPos.y + canvasSize.y));
        const bool graphWindowHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
        AnimatorGraphDelegate delegate(
            *controller,
            m_animatorSelectedState,
            m_animatorSelectedTransition,
            dirty,
            boundAnimator, viewState);
        GraphEditor::Show(delegate, viewState.options, viewState.viewState, true, &fitRequest);
        delegate.FinishConnection();
        const bool removeSelectedWithKeyboard =
            ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) &&
            !ImGui::GetIO().WantTextInput &&
            !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId) &&
            ImGui::IsKeyPressed(ImGuiKey_Delete, false);
        if (removeSelectedWithKeyboard && m_animatorSelectedState>=0 && m_animatorSelectedState<int(controller->states.size()))
        {
            viewState.connect=-1;
            auto &edges=controller->states[m_animatorSelectedState].transitions;
            if (m_animatorSelectedTransition>=0)
            {
                if (m_animatorSelectedTransition<int(edges.size()))
                {
                    edges.erase(edges.begin()+m_animatorSelectedTransition);
                    dirty=true;
                }
                m_animatorSelectedTransition=-1;
            }
            else dirty |= RemoveAnimatorStateAtIndex(*controller,m_animatorSelectedState,m_animatorSelectedState,m_animatorSelectedTransition);
        }

        if (ImGui::BeginDragDropTargetCustom(canvasRect, ImGui::GetID("AnimatorGraphDropTarget")))
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string droppedPath = AssetManager::GetPath(dropped.uuid);
                MetaFileAsset *droppedMeta = AssetManager::GetMetaFile(droppedPath);
                if (droppedMeta != nullptr &&
                    (droppedMeta->type == MetaFileAsset::FileType::ANIMATIONCLIP ||
                     droppedMeta->type == MetaFileAsset::FileType::MODEL))
                {
                    AnimatorState state = {};
                    const std::string baseName = droppedMeta->name.empty() ? fs::path(droppedPath).stem().string() : droppedMeta->name;
                    state.name = MakeUniqueAnimatorStateName(*controller, baseName);
                    if (droppedMeta->type == MetaFileAsset::FileType::MODEL)
                        state.modelPath = droppedMeta->path.empty() ? droppedPath : droppedMeta->path;
                    else
                        state.clip = MakeAnimationClipAssetHandleFromPath(droppedPath);
                    state.editorPosition = ScreenToAnimatorGraphPosition(ImGui::GetMousePos(), canvasScreenPos, viewState.viewState);
                    state.parentMachine = viewState.machine;
                    controller->states.push_back(state);
                    if (entry().empty())
                        entry() = state.name;
                    m_animatorSelectedState = static_cast<int>(controller->states.size()) - 1;
                    m_animatorSelectedTransition = -1;
                    dirty = true;
                }
            }
            ImGui::EndDragDropTarget();
        }

        bool openContextMenu = false;
        ImVec2 popupScreenPos = viewState.contextMousePos;
        ImVec2 delegatePopupScreenPos = ImVec2(0.0f, 0.0f);
        if (delegate.ConsumeContextMenuRequest(delegatePopupScreenPos))
        {
            popupScreenPos = delegatePopupScreenPos;
            const GraphEditor::NodeIndex contextNodeIndex =
                delegate.GetContextNodeIndex();
            viewState.contextStateIndex =
                (contextNodeIndex != kInvalidAnimatorGraphNodeIndex &&
                 contextNodeIndex < controller->states.size())
                    ? static_cast<int>(contextNodeIndex)
                    : -1;
            openContextMenu = true;
        }

        if (!openContextMenu &&
            !ImGui::IsPopupOpen("AnimatorContextMenu") &&
            graphWindowHovered &&
            canvasRect.Contains(ImGui::GetMousePos()) &&
            ImGui::IsMouseReleased(ImGuiMouseButton_Right))
        {
            popupScreenPos = ImGui::GetMousePos();
            viewState.contextStateIndex = -1;
            openContextMenu = true;
        }

        if (openContextMenu)
        {
            viewState.contextMousePos = popupScreenPos;
            ImGui::SetNextWindowPos(viewState.contextMousePos, ImGuiCond_Appearing);
            ImGui::OpenPopup("AnimatorContextMenu");
        }

        if (ImGui::BeginPopup("AnimatorContextMenu"))
        {
            const int contextStateIndex =
                viewState.contextStateIndex >= 0 &&
                viewState.contextStateIndex <
                    static_cast<int>(controller->states.size())
                    ? viewState.contextStateIndex
                    : -1;
            const Vector2 popupGraphPos = ScreenToAnimatorGraphPosition(
                viewState.contextMousePos,
                canvasScreenPos,
                viewState.viewState);

            if (contextStateIndex >= 0)
            {
                AnimatorState &state = controller->states[static_cast<std::size_t>(contextStateIndex)];

                if (ImGui::MenuItem("Make Transition","T"))
                {
                    viewState.connect=contextStateIndex;
                    viewState.dragging=false;
                }
                if (ImGui::MenuItem("Set As Entry"))
                {
                    entry() = state.name;
                    dirty = true;
                }

                if (ImGui::MenuItem("Duplicate State",nullptr,false,!state.isMachine))
                {
                    AnimatorState duplicateState = state;
                    duplicateState.name = MakeUniqueAnimatorStateName(*controller, state.name);
                    duplicateState.editorPosition = state.editorPosition + Vector2(0.0f, kAnimatorGraphNodeHeight + 30.0f);
                    controller->states.push_back(duplicateState);
                    m_animatorSelectedState = static_cast<int>(controller->states.size()) - 1;
                    m_animatorSelectedTransition = -1;
                    dirty = true;
                }

                if (ImGui::MenuItem(state.isMachine ? "Remove Machine and Keep Children" : "Remove State", "Delete"))
                {
                    dirty = RemoveAnimatorStateAtIndex(
                        *controller,
                        contextStateIndex,
                        m_animatorSelectedState,
                        m_animatorSelectedTransition) ||
                        dirty;
                    viewState.contextStateIndex = -1;
                }
            }
            else
            {
                if (ImGui::MenuItem("Add State"))
                {
                    AnimatorState state = {};
                    state.name = MakeUniqueAnimatorStateName(*controller, "State");
                    state.editorPosition = popupGraphPos;
                    state.parentMachine = viewState.machine;
                    controller->states.push_back(state);
                    if (entry().empty())
                        entry() = state.name;
                    m_animatorSelectedState = static_cast<int>(controller->states.size()) - 1;
                    m_animatorSelectedTransition = -1;
                    dirty = true;
                }

                MetaFileAsset *selectedClipMeta = nullptr;
                const bool selectedAnimationClip = (AssetManager::GetMetaFile(m_selectedAssetPath) != nullptr) &&
                    ((selectedClipMeta = AssetManager::GetMetaFile(m_selectedAssetPath))->type == MetaFileAsset::FileType::ANIMATIONCLIP);
                if (selectedAnimationClip && ImGui::MenuItem("Add State From Selected Clip"))
                {
                    AnimatorState state = {};
                    const std::string baseName = selectedClipMeta->name.empty()
                        ? fs::path(m_selectedAssetPath).stem().string()
                        : selectedClipMeta->name;
                    state.name = MakeUniqueAnimatorStateName(*controller, baseName);
                    state.clip = MakeAnimationClipAssetHandleFromPath(selectedClipMeta->path.empty() ? m_selectedAssetPath : selectedClipMeta->path);
                    state.editorPosition = popupGraphPos;
                    state.parentMachine = viewState.machine;
                    controller->states.push_back(state);
                    if (entry().empty())
                        entry() = state.name;
                    m_animatorSelectedState = static_cast<int>(controller->states.size()) - 1;
                    m_animatorSelectedTransition = -1;
                    dirty = true;
                }

                MetaFileAsset *selectedModelMeta = AssetManager::GetMetaFile(m_selectedAssetPath);
                const bool selectedModel =
                    selectedModelMeta != nullptr &&
                    selectedModelMeta->type == MetaFileAsset::FileType::MODEL;
                if (selectedModel && ImGui::MenuItem("Add State From Selected 3D Animation"))
                {
                    AnimatorState state = {};
                    const std::string modelPath = selectedModelMeta->path.empty()
                        ? m_selectedAssetPath
                        : selectedModelMeta->path;
                    const std::string baseName = selectedModelMeta->name.empty()
                        ? fs::path(modelPath).stem().string()
                        : selectedModelMeta->name;
                    state.name = MakeUniqueAnimatorStateName(*controller, baseName);
                    state.modelPath = modelPath;
                    state.editorPosition = popupGraphPos;
                    state.parentMachine = viewState.machine;
                    controller->states.push_back(state);
                    if (entry().empty())
                        entry() = state.name;
                    m_animatorSelectedState =
                        static_cast<int>(controller->states.size()) - 1;
                    m_animatorSelectedTransition = -1;
                    dirty = true;
                }
            }

            ImGui::EndPopup();
        }

        ImGui::EndChild();

        if (sidebar)
        {
            if (split) ImGui::SameLine();
            ImGui::BeginChild("##animator_sidebar",ImVec2(0,0),true);
            if (!external || viewState.details)
            {
                if (ImGui::Selectable("Selection",!viewState.parameters,0,ImVec2(95,0))) viewState.parameters=false;
                ImGui::SameLine();
                if (ImGui::Selectable("Parameters",viewState.parameters,0,ImVec2(105,0))) viewState.parameters=true;
            }
            dirty |= DrawAnimatorDetails(controller,viewState.parameters);
            ImGui::EndChild();
        }
        ImGui::End();

        if (dirty)
            (void)controller->Save();
    }

    void Editor::CaptureAnimationLightingPreview()
    {
        m_animationLightingPreview = {};
        if (!m_scene)
            return;
        auto& state = m_animationLightingPreview;
        state.scene = m_scene;
        state.path = m_scene->GetPath();
        state.captured = true;
        state.wetnessAmount = m_scene->GetSurfaceWetnessSettings().amount;
        state.active = m_scene->HasLightingScenarioPreview();
        if (state.active)
        {
            const auto blend = m_scene->GetLightingScenarioBlend();
            if (blend.from && blend.to)
            {
                state.from = blend.from->id;
                state.to = blend.to->id;
                state.blend = blend.blend;
            }
        }
    }

    void Editor::RestoreAnimationLightingPreview()
    {
        const auto state = std::move(m_animationLightingPreview);
        m_animationLightingPreview = {};
        if (!state.captured || !m_scene || state.scene != m_scene || state.path != m_scene->GetPath())
            return;
        m_scene->GetSurfaceWetnessSettings().amount = state.wetnessAmount;
        m_scene->ClearLightingScenarioPreview();
        if (state.active)
            m_scene->SetLightingScenarioPreview(state.from, state.to, state.blend);
    }

    void Editor::RestoreAnimationPreviewState()
    {
        const bool matchingScene = m_scene &&
            (!m_animationLightingPreview.captured ||
             (m_animationLightingPreview.scene == m_scene && m_animationLightingPreview.path == m_scene->GetPath()));
        Entity* restoreRoot = matchingScene && m_animationPreviewTargetUUID != UUID(0)
            ? m_scene->GetEntityWithUUID(m_animationPreviewTargetUUID) : nullptr;
        if (m_app && restoreRoot)
        {
            for (const AnimationRestoreBinding& binding : m_animationRestoreBindings)
            {
                AnimationTrack track = {};
                track.path = binding.path;
                track.component = binding.component;
                track.property = binding.property;
                track.type = binding.value.type;
                AnimationBindingTarget target = {};
                if (!ResolveAnimationTrackTarget(*m_app, *restoreRoot, track, target))
                    continue;
                auto setter = target.conf->registry.animationSetters.find(binding.property);
                if (setter != target.conf->registry.animationSetters.end())
                    setter->second(target.component, binding.value);
            }
        }
        // Custom setters may themselves create a temporary lighting preview.
        // Restore it last, without changing runtime blend or startup lighting.
        RestoreAnimationLightingPreview();
        m_animationRestoreBindings.clear();
        m_animationPreviewTargetUUID = UUID(0);
        m_animationPreviewClipPath.clear();
    }

    void Editor::DrawAnimationWindow(float _deltaTime)
    {
        Profiler::Scope timing("Editor animation", Profiler::Category::Editor);
        if (!m_panelMaximizer.Begin("Animation", &m_showAnimationPanel))
        {
            ImGui::End();
            return;
        }
        namespace fs = std::filesystem;

        if (m_animationClipStatePath.empty())
            m_animationClipStatePath = ResolveRememberedAnimationClipPath();

        Entity *selectedEntity = nullptr;
        if (m_scene != nullptr && m_index >= 0 && m_index < static_cast<int>(m_scene->GetEntities().size()))
            selectedEntity = m_scene->GetEntities()[m_index];

        Entity *rootEntity = nullptr;
        if (m_scene != nullptr && m_animationTargetUUID != UUID(0))
            rootEntity = m_scene->GetEntityWithUUID(m_animationTargetUUID);

        if (rootEntity == nullptr && selectedEntity != nullptr && m_animationTargetUUID == UUID(0))
            rootEntity = selectedEntity;

        if (m_animationClipStatePath.empty() && rootEntity != nullptr && rootEntity->HasComponent<AnimationPlayer>())
        {
            const std::string playerClipPath = AssetManager::ResolvePath(rootEntity->GetComponent<AnimationPlayer>().clip);
            if (!playerClipPath.empty())
            {
                m_animationClipStatePath = playerClipPath;
                RememberLastAnimationClipAssetPath(playerClipPath);
            }
        }

        if (m_animationClipStatePath.empty() && rootEntity != nullptr && rootEntity->HasComponent<Animator>())
        {
            Animator &animator = rootEntity->GetComponent<Animator>();
            const std::string controllerPath = AssetManager::ResolvePath(animator.controller);
            if (!controllerPath.empty())
            {
                if (AnimatorControllerAsset *controller = AssetManager::GetAnimatorController(controllerPath))
                {
                    const std::string desiredState = animator.currentState.empty()
                        ? (controller->entryState.empty() ? (controller->states.empty() ? std::string{} : controller->states.front().name) : controller->entryState)
                        : animator.currentState;
                    for (const AnimatorState &state : controller->states)
                    {
                        if (state.name != desiredState)
                            continue;

                        const std::string stateClipPath = AssetManager::ResolvePath(state.clip);
                        if (!stateClipPath.empty())
                        {
                            m_animationClipStatePath = stateClipPath;
                            RememberLastAnimationClipAssetPath(stateClipPath);
                        }
                        break;
                    }
                }
            }
        }

        AnimationClipAsset *clip = nullptr;
        MetaFileAsset *clipMeta = nullptr;
        if (!m_animationClipStatePath.empty())
        {
            clipMeta = AssetManager::GetMetaFile(m_animationClipStatePath);
            if (clipMeta != nullptr && clipMeta->type == MetaFileAsset::FileType::ANIMATIONCLIP)
                clip = AssetManager::GetAnimationClip(clipMeta->path.empty() ? m_animationClipStatePath : clipMeta->path);
        }

        auto capturePreviewState = [&](AnimationClipAsset &_clip, Entity &_root) -> void
        {
            RestoreAnimationPreviewState();
            CaptureAnimationLightingPreview();

            std::unordered_set<std::string> seenBindings = {};
            for (const AnimationTrack &track : _clip.tracks)
            {
                const std::string bindingKey = track.path + "\n" + track.component + "\n" + track.property;
                if (!seenBindings.insert(bindingKey).second)
                    continue;

                AnimationValue capturedValue = {};
                if (!CaptureAnimationTrackValue(*m_app, _root, track, capturedValue))
                    continue;

                AnimationRestoreBinding binding = {};
                binding.path = track.path;
                binding.component = track.component;
                binding.property = track.property;
                binding.value = capturedValue;
                m_animationRestoreBindings.push_back(binding);
            }

            m_animationPreviewTargetUUID = _root.GetUUID();
            m_animationPreviewClipPath = m_animationClipStatePath;
        };

        auto createNewClip = [&](const std::string &_nameHint) -> void
        {
            std::string baseName = _nameHint.empty() ? "new_animation" : _nameHint;
            for (char &c : baseName)
            {
                if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_'))
                    c = '_';
            }
            if (baseName.empty())
                baseName = "new_animation";

            std::error_code ec;
            fs::create_directories("assets/animations", ec);

            fs::path targetPath = fs::path("assets/animations") / (baseName + ".animclip");
            int suffix = 1;
            while (fs::exists(targetPath, ec))
            {
                targetPath = fs::path("assets/animations") / (baseName + "_" + std::to_string(suffix) + ".animclip");
                ++suffix;
            }

            AnimationClipAsset newClip = {};
            newClip.length = 1.0f;
            if (!newClip.Save(targetPath.generic_string()))
                return;

            (void)AssetManager::GetMetaFile(targetPath.generic_string());
            m_selectedAssetPath = targetPath.generic_string();
            m_animationClipStatePath = targetPath.generic_string();
            m_animationSelectedTrack = -1;
            m_animationSelectedEvent = -1;
            m_animationFirstFrame = 0;
            m_animationTime = 0.0f;
            RememberLastAnimationClipAssetPath(m_animationClipStatePath);
        };

        std::string clipLabel = "[ none ]";
        if (clipMeta != nullptr)
            clipLabel = clipMeta->name;
        else if (!m_animationClipStatePath.empty())
            clipLabel = m_animationClipStatePath;

        auto seek = [&](float time) {
            m_animationPlaying = false;
            m_animationTime = clip ? NormalizeAnimationSampleTime(time, clip->length, false) : 0.0f;
            m_animationPreviewEnabled = true;
        };
        if (clip)
        {
            AnimationTimeline::Advance(m_animationTime, m_animationPlaying, _deltaTime,
                clip->length, m_animationPlaybackSpeed, m_animationLoopPreview);
            if (ImGui::Button("|<")) seek(0);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("First frame");
            ImGui::SameLine();
            if (ImGui::Button("<")) seek(m_animationTime - 1.0f / kAnimationEditorFramesPerSecond);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Previous frame");
            ImGui::SameLine();
            if (EditorUI::Tool(m_animationPlaying ? EditorUI::Icon::Pause : EditorUI::Icon::Play, m_animationPlaying ? "Pause" : "Play", nullptr, true))
            {
                m_animationPlaying = !m_animationPlaying;
                m_animationPreviewEnabled = true;
                if (m_animationPlaying && m_animationTime >= clip->length) m_animationTime = 0;
            }
            ImGui::SameLine();
            if (EditorUI::Tool(EditorUI::Icon::Stop, "Stop", nullptr, true)) seek(0);
            ImGui::SameLine();
            if (ImGui::Button(">")) seek(m_animationTime + 1.0f / kAnimationEditorFramesPerSecond);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Next frame");
            ImGui::SameLine();
            if (ImGui::Button(">|")) seek(clip->length);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Last frame");
            ImGui::SameLine();
            float seconds=m_animationTime;
            ImGui::SetNextItemWidth(85);
            if(ImGui::InputFloat("##PlayheadSeconds",&seconds,0,0,"%.3f s")) seek(seconds);
            if(ImGui::IsItemHovered()) ImGui::SetTooltip("Playhead in seconds; edit to seek");
            if (ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - ImGui::GetItemRectMax().x > ImGui::GetFontSize() * 14)
                ImGui::SameLine();
        }
        ImGui::TextUnformatted("Clip");
        ImGui::SameLine();
        ImGui::Button(clipLabel.c_str(), ImVec2(std::clamp(ImGui::GetContentRegionAvail().x - ImGui::GetFontSize() * 7, 64.f, 180.f), 0));
        NavigateAssetReference(m_animationClipStatePath);
        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                const std::string path = AssetManager::GetPath(dropped.uuid);
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::ANIMATIONCLIP)
                    {
                        m_animationClipStatePath = path;
                        RememberLastAnimationClipAssetPath(path);
                        m_animationSelectedTrack = -1;
                        m_animationSelectedEvent = -1;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        ImGui::SameLine();
        if (ImGui::SmallButton("New##animation_clip"))
            createNewClip((selectedEntity != nullptr) ? selectedEntity->GetName() : std::string("new_animation"));

        if (!m_animationClipStatePath.empty())
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear##animation_clip"))
            {
                ClearRememberedAnimationClipAssetPathIfMatches(m_animationClipStatePath);
                m_animationClipStatePath.clear();
                m_animationSelectedTrack = -1;
                m_animationSelectedEvent = -1;
            }
        }

        ImGui::Separator();

        bool clipDirty = false;
        if (clip != nullptr)
        {
            clip->length = std::max(clip->length, 0.0f);
            auto selectTrackByBinding = [&](const std::string &_path, const std::string &_component, const std::string &_property) -> void
            {
                m_animationSelectedTrack = -1;
                for (std::size_t i = 0; i < clip->tracks.size(); ++i)
                {
                    const AnimationTrack &track = clip->tracks[i];
                    if (track.path == _path && track.component == _component && track.property == _property)
                    {
                        m_animationSelectedTrack = static_cast<int>(i);
                        break;
                    }
                }
            };

            auto addPropertyTrack = [&](const AnimationPropertyCandidate &_candidate) -> void
            {
                if (rootEntity == nullptr)
                    return;

                AnimationTrack *track = FindOrCreateAnimationTrack(
                    *clip,
                    _candidate.path,
                    _candidate.component,
                    _candidate.property,
                    _candidate.type,
                    _candidate.interpolation);
                if (track == nullptr)
                    return;

                if (track->keys.empty())
                {
                    AnimationValue capturedValue = MakeDefaultAnimationValue(_candidate.type);
                    if (!CaptureAnimationTrackValue(*m_app, *rootEntity, *track, capturedValue))
                        capturedValue = MakeDefaultAnimationValue(_candidate.type);

                    track->keys.push_back(AnimationKeyframe{std::max(m_animationTime, 0.0f), capturedValue});
                    SortAnimationTrackKeys(*track);
                }

                RefreshAnimationClipLength(*clip);
                (void)clip->Save();
                clipDirty = true;
                selectTrackByBinding(_candidate.path, _candidate.component, _candidate.property);
            };

            ImGui::BeginDisabled(rootEntity == nullptr);
            if (ImGui::Button("+ Add Track")) ImGui::OpenPopup("AnimationAddPropertyPopup");
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("+ Event"))
            {
                AnimationEvent event = {};
                event.time = std::max(m_animationTime, 0.0f);
                event.name = "OnAnimationEvent";
                if (rootEntity != nullptr && selectedEntity != nullptr && selectedEntity != rootEntity)
                {
                    std::string relativePath = {};
                    if (BuildAnimationRelativePath(*rootEntity, *selectedEntity, relativePath))
                        event.path = relativePath;
                }

                clip->events.push_back(event);
                std::sort(clip->events.begin(), clip->events.end(), [](const AnimationEvent &_left, const AnimationEvent &_right)
                {
                    return _left.time < _right.time;
                });

                m_animationSelectedEvent = static_cast<int>(clip->events.size()) - 1;
                RefreshAnimationClipLength(*clip);
                clipDirty = true;
            }

            ImGui::SameLine();
            ImGui::SetNextItemWidth(85);
            if (ImGui::InputFloat("Length", &clip->length, 0, 0, "%.2f s"))
            {
                clip->length = std::isfinite(clip->length) ? std::max(clip->length, 0.0f) : 0.0f;
                clipDirty = true;
            }
            ImGui::SameLine(); ImGui::Checkbox("Loop", &m_animationLoopPreview);
            if (ImGui::BeginPopup("AnimationAddPropertyPopup"))
            {
                ImGui::SetNextItemWidth(320.0f);
                ImGui::InputTextWithHint("##animation_property_search", "Search property", &m_animationAddPropertySearch);
                ImGui::Separator();

                std::vector<AnimationPropertyCandidate> candidates = {};
                if (rootEntity != nullptr)
                    CollectAnimationPropertyCandidatesRecursive(*m_app, *rootEntity, *rootEntity, candidates);

                std::sort(candidates.begin(), candidates.end(), [](const AnimationPropertyCandidate &_left, const AnimationPropertyCandidate &_right)
                {
                    return _left.label < _right.label;
                });

                for (const AnimationPropertyCandidate &candidate : candidates)
                {
                    if (!m_animationAddPropertySearch.empty())
                    {
                        std::string haystack = candidate.label;
                        std::string needle = m_animationAddPropertySearch;
                        std::transform(haystack.begin(), haystack.end(), haystack.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        if (haystack.find(needle) == std::string::npos)
                            continue;
                    }

                    const bool alreadyExists = FindAnimationTrack(*clip, candidate.path, candidate.component, candidate.property) != nullptr;
                    const std::string buttonLabel = alreadyExists ? (candidate.label + "  [select]") : candidate.label;
                    if (ImGui::Selectable(buttonLabel.c_str()))
                    {
                        addPropertyTrack(candidate);
                        ImGui::CloseCurrentPopup();
                    }
                }

                ImGui::EndPopup();
            }

            // Fit the entire clip in a compact dope sheet. Keep property labels
            // separate from the ruler so long bindings cannot overlap keys.
            const float timelineHeight = std::min(230.0f, 46.0f + float(clip->tracks.size()) * 25.0f);
            ImGui::BeginChild("AnimationDopesheet", ImVec2(0, timelineHeight), true);
            if (ImGui::BeginTable("AnimationTracks", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
            {
                ImGui::TableSetupColumn("Property", ImGuiTableColumnFlags_WidthFixed, 300.0f);
                ImGui::TableSetupColumn("Timeline", ImGuiTableColumnFlags_WidthStretch);
                const float length = std::max(clip->length, .001f);
                const float span=length/std::max(m_animationTimelineZoom,1.0f);
                m_animationTimelineStart=std::clamp(m_animationTimelineStart,0.0f,length-span);
                int deleteTrack = -1;
                for (int row = -1; row < int(clip->tracks.size()); ++row)
                {
                    ImGui::PushID(row);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    if (row < 0) ImGui::TextDisabled("Property / seconds");
                    else
                    {
                        const auto label = BuildAnimationTrackLabel(clip->tracks[row]);
                        if (ImGui::Selectable(label.c_str(), m_animationSelectedTrack == row)) m_animationSelectedTrack = row;
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", label.c_str());
                        if (ImGui::BeginPopupContextItem("TrackMenu"))
                        {
                            if (ImGui::MenuItem("Delete track")) deleteTrack = row;
                            ImGui::EndPopup();
                        }
                    }
                    ImGui::TableNextColumn();
                    const ImVec2 start = ImGui::GetCursorScreenPos();
                    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
                    ImGui::InvisibleButton("Timeline", ImVec2(width, 22));
                    auto* draw = ImGui::GetWindowDrawList();
                    const auto xAt = [&](float time) { return start.x + (time - m_animationTimelineStart) / span * width; };
                    draw->PushClipRect(start, ImVec2(start.x + width, start.y + 22), true);
                    draw->AddRectFilled(start, ImVec2(start.x+width,start.y+22),
                        m_animationSelectedTrack == row ? IM_COL32(42,57,73,255) : IM_COL32(30,34,40,255));
                    for (int tick=0;tick<=5;++tick)
                    {
                        const float x=start.x + width*float(tick)/5;
                        draw->AddLine(ImVec2(x,start.y),ImVec2(x,start.y+22),IM_COL32(72,78,86,255));
                        if(row<0)
                        {
                            char label[24]; std::snprintf(label,sizeof(label),"%.2f",m_animationTimelineStart+span*tick/5);
                            const float textX=std::min(x+3,start.x+width-ImGui::CalcTextSize(label).x-2);
                            draw->AddText(ImVec2(textX,start.y+3),IM_COL32(190,198,210,255),label);
                        }
                    }
                    if(row>=0)
                        for(const auto& key:clip->tracks[row].keys)
                        {
                            const float x=xAt(key.time), y=start.y+11;
                            draw->AddQuadFilled(ImVec2(x,y-5),ImVec2(x+5,y),ImVec2(x,y+5),ImVec2(x-5,y),IM_COL32(255,190,100,255));
                        }
                    const float playhead=xAt(m_animationTime);
                    draw->AddLine(ImVec2(playhead,start.y),ImVec2(playhead,start.y+22),IM_COL32(255,85,85,255),2);
                    draw->PopClipRect();
                    if(ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
                    {
                        float target=AnimationTimeline::TimeAtFraction((ImGui::GetMousePos().x-start.x)/width,
                            m_animationTimelineStart,span,m_animationSnapToFrames);
                        if(row>=0)
                        {
                            m_animationSelectedTrack=row;
                            for(const auto& key:clip->tracks[row].keys)
                                if(std::abs(xAt(key.time)-ImGui::GetMousePos().x)<6) {target=key.time;break;}
                        }
                        seek(target);
                    }
                    ImGui::PopID();
                }
                if(deleteTrack>=0)
                {
                    clip->tracks.erase(clip->tracks.begin()+deleteTrack);
                    m_animationSelectedTrack=-1;
                    clipDirty=true;
                }
                ImGui::EndTable();
            }
            ImGui::EndChild();
            if (ImGui::RadioButton("Dopesheet", !m_animationShowCurves)) m_animationShowCurves=false;
            ImGui::SameLine();
            if (ImGui::RadioButton("Curves", m_animationShowCurves)) m_animationShowCurves=true;
            ImGui::SameLine(); ImGui::Checkbox("Snap (60 fps)", &m_animationSnapToFrames);
            ImGui::SameLine(); ImGui::SetNextItemWidth(100);
            ImGui::SliderFloat("Zoom", &m_animationTimelineZoom, 1, 10, "%.1fx");
            ImGui::SameLine();
            if(ImGui::Button("Fit")) {m_animationTimelineZoom=1;m_animationTimelineStart=0;}
            if(m_animationTimelineZoom>1)
            {
                ImGui::SameLine(); ImGui::SetNextItemWidth(140);
                ImGui::SliderFloat("View",&m_animationTimelineStart,0,clip->length*(1-1/m_animationTimelineZoom),"%.2f s");
            }
            ImGui::Checkbox("Preview", &m_animationPreviewEnabled);
            ImGui::SameLine(); ImGui::BeginDisabled(rootEntity == nullptr);
            if (ImGui::Checkbox("Record", &m_animationRecordEnabled) && m_animationRecordEnabled)
            {m_animationPreviewEnabled=true;m_animationPlaying=false;}
            ImGui::EndDisabled();
            ImGui::SameLine(); ImGui::SetNextItemWidth(80);
            ImGui::SliderFloat("Speed",&m_animationPlaybackSpeed,.1f,2,"%.1fx");
            if (ImGui::GetContentRegionAvail().x > ImGui::GetFontSize() * 39) ImGui::SameLine();
            if(ImGui::Button("Previous Key")) seek(AnimationTimeline::AdjacentKey(*clip,m_animationTime,false,m_animationSelectedTrack));
            ImGui::SameLine();
            if(ImGui::Button("Next Key")) seek(AnimationTimeline::AdjacentKey(*clip,m_animationTime,true,m_animationSelectedTrack));
            ImGui::SameLine();
            int editFrame=AnimationFrameFromTime(m_animationTime);
            ImGui::SetNextItemWidth(90);
            if(ImGui::InputInt("Frame",&editFrame)) seek(AnimationTimeFromFrame(editFrame));
            if(m_animationRecordEnabled)
                ImGui::TextColored(ImVec4(1,.3f,.25f,1),"RECORDING - property edits create keys at the playhead");
        const char *rootName = (rootEntity != nullptr) ? rootEntity->GetName().c_str() : "[ none ]";
        ImGui::Text("Root: %s", rootName);
        if (selectedEntity != nullptr)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Use Selected As Root"))
                m_animationTargetUUID = selectedEntity->GetUUID();
        }

        if (rootEntity != nullptr && clip != nullptr)
        {
            ImGui::SameLine();
            if (ImGui::SmallButton("Assign To AnimationPlayer"))
            {
                if (!rootEntity->HasComponent<AnimationPlayer>())
                    rootEntity->AddComponent<AnimationPlayer>();

                AnimationPlayer &player = rootEntity->GetComponent<AnimationPlayer>();
                player.clip = MakeAnimationClipAssetHandleFromPath(m_animationClipStatePath);
                NotifySceneChanged();
            }
        }


            if (m_animationSelectedTrack >= 0 && m_animationSelectedTrack < static_cast<int>(clip->tracks.size()))
            {
                AnimationTrack &track = clip->tracks[m_animationSelectedTrack];
                ImGui::Separator();
                ImGui::Text("%s", BuildAnimationTrackLabel(track).c_str());

                int interpolationIndex = (track.interpolation == AnimationInterpolation::STEP) ? 1 : 0;
                const char *interpolationLabels[] = {"Linear", "Step"};
                if (ImGui::Combo(AnimationPropertyLabel("Interpolation").c_str(), &interpolationIndex, interpolationLabels, IM_ARRAYSIZE(interpolationLabels)))
                {
                    track.interpolation = (interpolationIndex == 1) ? AnimationInterpolation::STEP : AnimationInterpolation::LINEAR;
                    clipDirty = true;
                }

                if (rootEntity != nullptr && ImGui::Button("Capture Key At Current Time"))
                {
                    AnimationValue capturedValue = {};
                    if (CaptureAnimationTrackValue(*m_app, *rootEntity, track, capturedValue))
                    {
                        AnimationTimeline::UpsertKey(track, m_animationTime, capturedValue);
                        clipDirty = true;
                    }
                }

                ImGui::SameLine();
                if (ImGui::Button("Add Empty Key"))
                {
                    AnimationValue value = track.keys.empty() ? MakeDefaultAnimationValue(track.type) : EvaluateAnimationTrack(track, std::max(m_animationTime, 0.0f));
                    AnimationTimeline::UpsertKey(track, m_animationTime, value);
                    clipDirty = true;
                }

                if (!m_animationShowCurves || ImGui::CollapsingHeader("Key values"))
                for (std::size_t keyIndex = 0; keyIndex < track.keys.size(); ++keyIndex)
                {
                    AnimationKeyframe &key = track.keys[keyIndex];
                    ImGui::PushID(static_cast<int>(keyIndex));
                    bool keyDirty = false;

                    if (ImGui::InputFloat(AnimationPropertyLabel("time").c_str(), &key.time, 0.0f, 0.0f, "%.3f"))
                    {
                        key.time = std::max(key.time, 0.0f);
                        keyDirty = true;
                    }

                    keyDirty = DrawAnimationValueEditor("value", key.value) || keyDirty;

                    if (ImGui::SmallButton("Set Current Time"))
                        m_animationTime = key.time;

                    ImGui::SameLine();
                    if (ImGui::SmallButton("Delete Key"))
                    {
                        track.keys.erase(track.keys.begin() + static_cast<long>(keyIndex));
                        clipDirty = true;
                        ImGui::PopID();
                        break;
                    }

                    if (keyDirty)
                    {
                        SortAnimationTrackKeys(track);
                        clipDirty = true;
                    }

                    ImGui::Separator();
                    ImGui::PopID();
                }

                if (m_animationShowCurves && !track.keys.empty())
                {
                    struct AnimationTrackCurveDelegate : ImCurveEdit::Delegate
                    {
                        AnimationTrack &track;
                        float clipLength = 1.0f;
                        ImVec2 min = ImVec2(0.0f, -1.0f);
                        ImVec2 max = ImVec2(1.0f, 1.0f);
                        std::vector<std::vector<ImVec2>> points = {};

                        AnimationTrackCurveDelegate(AnimationTrack &_track, float _clipLength)
                            : track(_track), clipLength(std::max(_clipLength, 1.0f))
                        {
                            Rebuild();
                        }

                        void Rebuild()
                        {
                            const int componentCount = std::max(1, GetAnimationValueComponentCount(track.type));
                            points.assign(static_cast<std::size_t>(componentCount), {});

                            float minValue = std::numeric_limits<float>::max();
                            float maxValue = std::numeric_limits<float>::lowest();
                            for (const AnimationKeyframe &key : track.keys)
                            {
                                for (int componentIndex = 0; componentIndex < componentCount; ++componentIndex)
                                {
                                    const float value = GetAnimationValueComponent(key.value, componentIndex);
                                    points[static_cast<std::size_t>(componentIndex)].push_back(ImVec2(key.time, value));
                                    minValue = std::min(minValue, value);
                                    maxValue = std::max(maxValue, value);
                                }
                            }

                            if (track.type == AnimationValueType::BOOL)
                            {
                                minValue = -0.1f;
                                maxValue = 1.1f;
                            }
                            else if (track.type == AnimationValueType::INT && minValue <= maxValue)
                            {
                                minValue -= 1.0f;
                                maxValue += 1.0f;
                            }
                            else if (!(minValue <= maxValue))
                            {
                                minValue = -1.0f;
                                maxValue = 1.0f;
                            }
                            else if (std::fabs(maxValue - minValue) < 0.01f)
                            {
                                minValue -= 1.0f;
                                maxValue += 1.0f;
                            }

                            min = ImVec2(0.0f, minValue);
                            max = ImVec2(std::max(clipLength, 0.1f), maxValue);
                        }

                        size_t GetCurveCount() override
                        {
                            return static_cast<size_t>(std::max(1, GetAnimationValueComponentCount(track.type)));
                        }

                        ImCurveEdit::CurveType GetCurveType(size_t) const override
                        {
                            return AnimationValueIsDiscrete(track.type) || track.interpolation == AnimationInterpolation::STEP
                                ? ImCurveEdit::CurveDiscrete : ImCurveEdit::CurveLinear;
                        }

                        ImVec2& GetMin() override { return min; }
                        ImVec2& GetMax() override { return max; }

                        size_t GetPointCount(size_t) override
                        {
                            return track.keys.size();
                        }

                        uint32_t GetCurveColor(size_t curveIndex) override
                        {
                            return GetAnimationCurveColor(static_cast<int>(curveIndex));
                        }

                        ImVec2* GetPoints(size_t curveIndex) override
                        {
                            Rebuild();
                            return points[curveIndex].data();
                        }

                        int EditPoint(size_t curveIndex, int pointIndex, ImVec2 value) override
                        {
                            if (pointIndex < 0 || pointIndex >= static_cast<int>(track.keys.size()))
                                return pointIndex;

                            AnimationKeyframe editedKey = track.keys[pointIndex];
                            editedKey.time = std::max(value.x, 0.0f);
                            SetAnimationValueComponent(editedKey.value, static_cast<int>(curveIndex), value.y);
                            track.keys[pointIndex] = editedKey;
                            SortAnimationTrackKeys(track);
                            Rebuild();

                            int bestIndex = 0;
                            float bestDistance = std::numeric_limits<float>::max();
                            for (std::size_t i = 0; i < track.keys.size(); ++i)
                            {
                                const float dx = std::fabs(track.keys[i].time - editedKey.time);
                                const float dy = std::fabs(GetAnimationValueComponent(track.keys[i].value, static_cast<int>(curveIndex)) - GetAnimationValueComponent(editedKey.value, static_cast<int>(curveIndex)));
                                const float distance = dx + dy;
                                if (distance < bestDistance)
                                {
                                    bestDistance = distance;
                                    bestIndex = static_cast<int>(i);
                                }
                            }

                            return bestIndex;
                        }

                        void AddPoint(size_t curveIndex, ImVec2 value) override
                        {
                            AnimationKeyframe key = {};
                            key.time = std::max(value.x, 0.0f);
                            key.value = track.keys.empty() ? MakeDefaultAnimationValue(track.type) : EvaluateAnimationTrack(track, key.time);
                            SetAnimationValueComponent(key.value, static_cast<int>(curveIndex), value.y);
                            AnimationTimeline::UpsertKey(track, key.time, key.value);
                            Rebuild();
                        }
                    };

                    ImGui::TextUnformatted("Curves");
                    for (int componentIndex = 0; componentIndex < std::max(1, GetAnimationValueComponentCount(track.type)); ++componentIndex)
                    {
                        ImGui::SameLine(componentIndex == 0 ? 0.0f : 0.0f);
                        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(GetAnimationCurveColor(componentIndex)), "%s", GetAnimationValueComponentName(track.type, componentIndex));
                    }

                    static ImVector<ImCurveEdit::EditPoint> selectedCurvePoints;
                    AnimationTrackCurveDelegate curveDelegate(track, clip->length);
                    if (ImCurveEdit::Edit(curveDelegate, ImVec2(-1.0f, 220.0f), ImGui::GetID("AnimationCurves"), nullptr, &selectedCurvePoints))
                        clipDirty = true;
                }
            }

            ImGui::Separator();
            if (EditorSectionHeader("Events", ImGuiTreeNodeFlags_DefaultOpen))
            {
                for (std::size_t eventIndex = 0; eventIndex < clip->events.size(); ++eventIndex)
                {
                    const AnimationEvent &event = clip->events[eventIndex];
                    std::string label = std::to_string(eventIndex) + ": " + event.name + " @ " + std::to_string(event.time);
                    if (ImGui::Selectable(label.c_str(), m_animationSelectedEvent == static_cast<int>(eventIndex)))
                        m_animationSelectedEvent = static_cast<int>(eventIndex);
                }

                if (m_animationSelectedEvent >= static_cast<int>(clip->events.size()))
                    m_animationSelectedEvent = static_cast<int>(clip->events.size()) - 1;

                if (m_animationSelectedEvent >= 0 && m_animationSelectedEvent < static_cast<int>(clip->events.size()))
                {
                    AnimationEvent &event = clip->events[m_animationSelectedEvent];
                    ImGui::Separator();
                    if (ImGui::InputFloat(AnimationPropertyLabel("event time").c_str(), &event.time, 0.0f, 0.0f, "%.3f"))
                    {
                        event.time = std::max(event.time, 0.0f);
                        std::sort(clip->events.begin(), clip->events.end(), [](const AnimationEvent &_left, const AnimationEvent &_right)
                        {
                            return _left.time < _right.time;
                        });
                        clipDirty = true;
                    }

                    char eventPathBuffer[256] = {};
                    std::snprintf(eventPathBuffer, sizeof(eventPathBuffer), "%s", event.path.c_str());
                    if (ImGui::InputText(AnimationPropertyLabel("target path").c_str(), eventPathBuffer, sizeof(eventPathBuffer)))
                    {
                        event.path = eventPathBuffer;
                        clipDirty = true;
                    }

                    if (rootEntity != nullptr && selectedEntity != nullptr)
                    {
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Use Selected Entity"))
                        {
                            if (selectedEntity == rootEntity)
                            {
                                event.path.clear();
                                clipDirty = true;
                            }
                            else
                            {
                                std::string relativePath = {};
                                if (BuildAnimationRelativePath(*rootEntity, *selectedEntity, relativePath))
                                {
                                    event.path = relativePath;
                                    clipDirty = true;
                                }
                            }
                        }
                    }

                    char eventScriptBuffer[256] = {};
                    std::snprintf(eventScriptBuffer, sizeof(eventScriptBuffer), "%s", event.script.c_str());
                    if (ImGui::InputText(AnimationPropertyLabel("script").c_str(), eventScriptBuffer, sizeof(eventScriptBuffer)))
                    {
                        event.script = eventScriptBuffer;
                        clipDirty = true;
                    }

                    char eventNameBuffer[256] = {};
                    std::snprintf(eventNameBuffer, sizeof(eventNameBuffer), "%s", event.name.c_str());
                    if (ImGui::InputText(AnimationPropertyLabel("event name").c_str(), eventNameBuffer, sizeof(eventNameBuffer)))
                    {
                        event.name = eventNameBuffer;
                        clipDirty = true;
                    }

                    char stringPayloadBuffer[256] = {};
                    std::snprintf(stringPayloadBuffer, sizeof(stringPayloadBuffer), "%s", event.stringPayload.c_str());
                    if (ImGui::InputText(AnimationPropertyLabel("string payload").c_str(), stringPayloadBuffer, sizeof(stringPayloadBuffer)))
                    {
                        event.stringPayload = stringPayloadBuffer;
                        clipDirty = true;
                    }

                    clipDirty = ImGui::InputFloat(AnimationPropertyLabel("float payload").c_str(), &event.floatPayload, 0.0f, 0.0f, "%.3f") || clipDirty;
                    clipDirty = ImGui::InputInt(AnimationPropertyLabel("int payload").c_str(), &event.intPayload) || clipDirty;

                    if (ImGui::SmallButton("Delete Event"))
                    {
                        clip->events.erase(clip->events.begin() + m_animationSelectedEvent);
                        if (m_animationSelectedEvent >= static_cast<int>(clip->events.size()))
                            m_animationSelectedEvent = static_cast<int>(clip->events.size()) - 1;
                        clipDirty = true;
                    }
                }
            }

            if (clipDirty)
            {
                RefreshAnimationClipLength(*clip);
                (void)clip->Save();
            }
        }
        else
        {
            ImGui::TextDisabled("Drop an .animclip here or create a new one.");
        }

        ImGui::End();

        if (clip != nullptr && m_animationTargetUUID == UUID(0) && rootEntity != nullptr)
            m_animationTargetUUID = rootEntity->GetUUID();

        const bool previewActive =
            m_showAnimationPanel &&
            (m_mode == EditorMode::EDIT) &&
            (clip != nullptr) &&
            (rootEntity != nullptr) &&
            (m_animationPreviewEnabled || m_animationRecordEnabled);

        const bool previewTargetChanged =
            m_animationPreviewTargetUUID != ((rootEntity != nullptr) ? rootEntity->GetUUID() : UUID(0)) ||
            m_animationPreviewClipPath != m_animationClipStatePath;

        if (!previewActive)
        {
            RestoreAnimationPreviewState();
            return;
        }

        if (previewTargetChanged || m_animationRestoreBindings.empty())
            capturePreviewState(*clip, *rootEntity);

        const float sampleTime = NormalizeAnimationSampleTime(m_animationTime, clip->length, m_animationPlaying && m_animationLoopPreview);
        (void)ApplyAnimationClip(*m_app, *rootEntity, *clip, sampleTime);
    }

    void Editor::DrawAddComponentDropDown(bool _refresh)
    {
        if (m_index < 0 || m_index >= (int)m_scene->GetEntities().size())
            return;

        Entity *selectedEntity = m_scene->GetEntities()[m_index];
        if (selectedEntity == nullptr)
            return;

        Entity &entity = *selectedEntity;

        if (_refresh)
        {
            m_addComponentSelection = 0;
            m_addComponentSearch.clear();
            m_focusAddComponentSearch = false;
        }

        std::vector<ComponentPickerEntry> componentEntries = BuildComponentPickerEntries(*m_app, entity);
        const bool hasAvailableComponents = !componentEntries.empty();

        if (!hasAvailableComponents)
        {
            ImGui::BeginDisabled();
            ImGui::Button("Add Component", ImVec2(-1.0f, 0.0f));
            ImGui::EndDisabled();
            return;
        }

        if (ImGui::Button("Add Component", ImVec2(-1.0f, 0.0f)))
        {
            m_addComponentSelection = 0;
            m_addComponentSearch.clear();
            m_focusAddComponentSearch = true;
            ImGui::OpenPopup("Add Component");
        }

        if (ImGui::BeginDragDropTarget())
        {
            if (const auto* payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const auto& asset = *static_cast<const AssetDragData*>(payload->Data);
                if (Scripting::AddManagedComponentsFromAsset(entity, asset.path)) NotifySceneChanged();
            }
            ImGui::EndDragDropTarget();
        }

        ImGuiViewport *viewport = ImGui::GetMainViewport();
        if (viewport != nullptr)
        {
            const ImVec2 popupCenter = ImVec2(
                viewport->Pos.x + (viewport->Size.x * 0.5f),
                viewport->Pos.y + (viewport->Size.y * 0.5f));
            ImGui::SetNextWindowPos(popupCenter, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        }
        ImGui::SetNextWindowSize(ImVec2(420.0f, 0.0f), ImGuiCond_Appearing);

        if (ImGui::BeginPopupModal("Add Component", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            auto addSelectedComponent = [&](const std::vector<int> &_filteredIndices) -> bool
            {
                if (_filteredIndices.empty())
                    return false;

                const auto entry = componentEntries[_filteredIndices[m_addComponentSelection]];
                if (!AddPickedComponent(*m_app, entity, entry)) return false;
                NotifySceneChanged();
                ImGui::CloseCurrentPopup();
                m_addComponentSelection = 0;
                m_addComponentSearch.clear();
                return true;
            };

            auto cancelAddComponent = [&]() -> void
            {
                m_addComponentSelection = 0;
                m_addComponentSearch.clear();
                ImGui::CloseCurrentPopup();
            };

            auto matchesSearch = [&](const ComponentPickerEntry &_entry) -> bool
            {
                if (m_addComponentSearch.empty())
                    return true;

                std::string displayName = _entry.displayName;
                std::string componentName = _entry.componentName;
                std::string search = m_addComponentSearch;

                std::transform(displayName.begin(), displayName.end(), displayName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                std::transform(componentName.begin(), componentName.end(), componentName.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                std::transform(search.begin(), search.end(), search.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                return displayName.find(search) != std::string::npos || componentName.find(search) != std::string::npos;
            };

            if (m_focusAddComponentSearch)
            {
                ImGui::SetKeyboardFocusHere();
                m_focusAddComponentSearch = false;
            }

            ImGui::InputTextWithHint("##AddComponentSearch", "Search components...", &m_addComponentSearch);
            ImGui::Separator();

            std::vector<int> filteredIndices = {};
            filteredIndices.reserve(componentEntries.size());
            for (int i = 0; i < static_cast<int>(componentEntries.size()); ++i)
            {
                if (matchesSearch(componentEntries[i]))
                    filteredIndices.push_back(i);
            }

            if (filteredIndices.empty())
            {
                m_addComponentSelection = 0;
                ImGui::TextDisabled("No components match the current search.");
            }
            else
            {
                m_addComponentSelection = std::clamp(m_addComponentSelection, 0, static_cast<int>(filteredIndices.size()) - 1);

                ImGui::BeginChild("##AddComponentList", ImVec2(420.0f, 260.0f), true);
                for (int filteredIndex = 0; filteredIndex < static_cast<int>(filteredIndices.size()); ++filteredIndex)
                {
                    const int componentIndex = filteredIndices[filteredIndex];
                    const bool selected = (filteredIndex == m_addComponentSelection);
                    const ComponentPickerEntry &entry = componentEntries[componentIndex];

                    const auto entryID = std::string(entry.managed ? "managed:" : "native:") + entry.componentName;
                    ImGui::PushID(entryID.c_str());
                    if (ImGui::Selectable(entry.displayName.c_str(), selected))
                        m_addComponentSelection = filteredIndex;

                    if (selected)
                        ImGui::SetItemDefaultFocus();

                    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        addSelectedComponent(filteredIndices);
                    ImGui::PopID();
                }
                ImGui::EndChild();
            }

            if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            {
                cancelAddComponent();
            }
            else if (ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter))
            {
                addSelectedComponent(filteredIndices);
            }

            const bool canAddComponent = !filteredIndices.empty();
            if (!canAddComponent)
                ImGui::BeginDisabled();

            if (ImGui::Button("Add", ImVec2(120.0f, 0.0f)))
                addSelectedComponent(filteredIndices);

            if (!canAddComponent)
                ImGui::EndDisabled();

            ImGui::SameLine();
            if (ImGui::Button("Cancel", ImVec2(120.0f, 0.0f)))
                cancelAddComponent();

            ImGui::EndPopup();
        }
    }

    void Editor::StartEnvironmentBake()
    {
        if(m_environmentBakeRunning || m_mode!=EditorMode::EDIT || !m_scene)return;
        if(!m_scene->GetLightingScenarios().empty()) {
            m_environmentBakeStatus="Use Bake selected or Bake all scenarios in Lighting scenarios above.";return;
        }
        auto snapshot=CaptureLightingBakeScene(*m_scene);
        snapshot["BakeSourceScenePath"]=m_scene->GetPath();
        m_environmentBakeCancel=false;
        LightingBakeOptions options;
        options.cancel=&m_environmentBakeCancel;
        auto directory=std::filesystem::path("assets/Baked")/std::filesystem::path(m_scene->GetPath()).stem().string();
        m_environmentBakeStatus="Baking native vertex lighting...";
        m_environmentBakeRunning=true;
        m_environmentBakeJob=std::async(std::launch::async,[snapshot,directory,options]() mutable {
            return BakeSceneLighting(snapshot,directory,options);
        });
    }
    void Editor::UpdateEnvironmentBake()
    {
        UpdateLightingScenarioBake();
        if(!m_environmentBakeRunning || !m_environmentBakeJob.valid())return;
        if(m_environmentBakeJob.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
        if(m_mode!=EditorMode::EDIT){m_environmentBakeStatus="Bake finished. Return to Edit mode to apply it.";return;}
        m_environmentBakeRunning=false;
        try {
            auto result=m_environmentBakeJob.get();
            if(result.scene["BakeSourceScenePath"].as<std::string>("")!=m_scene->GetPath()) {
                m_environmentBakeStatus="Bake finished for another scene. Its result was not applied to the current scene.";
                return;
            }
            ApplyLightingBake(*m_scene,result);
            if(auto* renderer=m_scene->GetSystem<MeshRenderer3DSystem>()) {
                renderer->InvalidateStaticShadowCache();renderer->InvalidateLightingProbes();
            }
            m_environmentBakeStatus="Native bake finished: "+std::to_string(result.models.size())+" models / "+std::to_string(result.vertices)+" lighting samples. Save the scene to retain the result.";
            NotifySceneChanged();
        } catch(const std::exception& error){m_environmentBakeStatus="Native bake failed: "+std::string(error.what());}
    }

    void Editor::DrawEnvironment()
    {
        if (!m_panelMaximizer.Begin("Environment", &m_showEnvironmentPanel))
        {
            ImGui::End();
            return;
        }
        EditorUI::ScopedFont propertyFont(EditorUI::BodySize);
        SceneHistoryEditScope sceneProperties(m_sceneHistoryEditWasActive);
        auto help = [](const char* text) {
            EditorUI::ScopedFont detailFont(EditorUI::DetailSize);
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("%s", text);
            ImGui::PopStyleColor();
        };
        DrawCloudVolume();
        DrawSurfaceWetness();
        DrawLightingScenarios();
        if (EditorUI::SectionHeader("Scene base lighting", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!m_scene->GetLightingScenarios().empty()) {
                help("Edit the scenario controls above to change the visible lighting. "
                     "These base values are used by Add from current lighting.");
            }
            Color background = m_window->GetClearColor();
            EditorUI::PropertyLabel("Background");
            ImGui::ColorEdit4("##Background", &background.r);

            if (background != m_window->GetClearColor())
                m_window->SetClearColor(background);

            Color ambientLight = m_scene->GetEnvironmentAmbientLight();
            EditorUI::PropertyLabel("Ambient Light");
            if (ImGui::ColorEdit3("##Ambient Light", &ambientLight.r))
            {
                ambientLight.a = 1.0f;
                m_scene->SetEnvironmentAmbientLight(ambientLight);
            }
            float ambientLightIntensity = m_scene->GetEnvironmentAmbientLightIntensity();
            EditorUI::PropertyLabel("Ambient Intensity");
            if (ImGui::SliderFloat("##Ambient Intensity", &ambientLightIntensity, 0.0f, 8.0f, "%.2f"))
                m_scene->SetEnvironmentAmbientLightIntensity(ambientLightIntensity);
            help("Scene-wide fill light for darker areas.");
            Vector3 groundLight = m_scene->GetEnvironmentGroundLight();
            EditorUI::PropertyLabel("Ground Light");
            if (ImGui::ColorEdit3("##Ground Light", &groundLight.x, ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
                m_scene->SetEnvironmentGroundLight(groundLight);
            help("Light that sunlit sand, water or paving throws back up. Black is none.");
            bool reflections = m_scene->GetEnvironmentReflectionsEnabled();
            EditorUI::PropertyLabel("Reflections");
            if (ImGui::Checkbox("##Reflections", &reflections))
                m_scene->SetEnvironmentReflectionsEnabled(reflections);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Enable reflection probes' reflective contribution. Indirect lighting remains active.");
        }

        ImGui::Separator();
        auto& baking=m_scene->GetBakingSettings();
        auto* renderer=m_scene->GetSystem<MeshRenderer3DSystem>();
        if(EditorUI::SectionHeader("Reflection probes / Global illumination",ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& probes=m_scene->GetLightingProbes();
            help("Static scene captures provide box-projected reflections and diffuse indirect light. Captured on load; recapture after changing geometry or lighting.");
            ImGui::BeginDisabled(probes.size()>=MaxLightingProbes);
            if(ImGui::Button("Add lighting probe")) {
                LightingProbe probe;
                if(m_scene->HasLastRenderCamera())probe.position=m_scene->GetLastRenderCameraPosition();
                probes.push_back(probe);
            }
            ImGui::EndDisabled();
            for(size_t i=0;i<probes.size();++i) {
                ImGui::PushID(static_cast<int>(i));
                if(ImGui::TreeNode("Probe","Probe %d",static_cast<int>(i+1))) {
                    auto& p=probes[i];
                    EditorUI::PropertyLabel("Enabled");
                    ImGui::Checkbox("##Enabled",&p.enabled);
                    EditorUI::PropertyLabel("Capture position");
                    ImGui::DragFloat3("##Capture position",&p.position.x,.1f);
                    EditorUI::PropertyLabel("Box half extents");
                    ImGui::DragFloat3("##Box half extents",&p.halfExtents.x,.1f,.01f,10000.f);
                    EditorUI::PropertyLabel("Blend distance");
                    ImGui::DragFloat("##Blend distance",&p.blendDistance,.1f,.001f,10000.f);
                    EditorUI::PropertyLabel("Indirect diffuse");
                    ImGui::SliderFloat("##Indirect diffuse",&p.diffuseIntensity,0,4);
                    EditorUI::PropertyLabel("Reflections");
                    ImGui::SliderFloat("##Reflections",&p.specularIntensity,0,4);
                    EditorUI::PropertyLabel("Capture near");
                    ImGui::DragFloat("##Capture near",&p.nearClip,.01f,.01f,100);
                    EditorUI::PropertyLabel("Capture far");
                    ImGui::DragFloat("##Capture far",&p.farClip,1,1,20000);
                    p.Sanitize();
                    if(ImGui::Button("Remove")) { probes.erase(probes.begin()+i);ImGui::TreePop();ImGui::PopID();break; }
                    ImGui::TreePop();
                }
                ImGui::PopID();
            }
            ImGui::BeginDisabled(!renderer);
            if(ImGui::Button("Recapture lighting probes"))renderer->InvalidateLightingProbes();
            ImGui::EndDisabled();
            EditorUI::PropertyLabel("Ready captures");
            ImGui::Text("%d / %d",renderer?renderer->ReadyLightingProbeCount():0,static_cast<int>(probes.size()));
            help("64px HDR captures, up to six probes. Rough reflections use mipmaps; diffuse uses 9 spherical harmonics coefficients. Save the scene to retain placement.");
        }
        if(EditorUI::SectionHeader("Native lighting bake",ImGuiTreeNodeFlags_DefaultOpen)) {
            EditorUI::PropertyLabel("Use baked lighting");
            ImGui::Checkbox("##Use baked lighting",&baking.lightmaps);
            help("C++ static vertex irradiance: shadowed direct lighting, ambient occlusion and one indirect bounce. Moving objects are excluded. Original collision geometry is retained.");
            ImGui::BeginDisabled(m_environmentBakeRunning || m_lightingScenarioBakeRunning || !m_scene->GetLightingScenarios().empty() || m_mode!=EditorMode::EDIT || !renderer);
            if(ImGui::Button("Bake / rebake lighting"))StartEnvironmentBake();
            ImGui::EndDisabled();
            if(!m_scene->GetLightingScenarios().empty())help("Use the scenario bake controls above for this scene.");
            if(m_environmentBakeRunning && ImGui::Button("Cancel bake"))m_environmentBakeCancel=true;
            if(!m_environmentBakeStatus.empty())ImGui::TextWrapped("%s",m_environmentBakeStatus.c_str());
            EditorUI::PropertyLabel("Cache static shadows");
            ImGui::Checkbox("##Cache static shadows",&baking.staticShadows);
            ImGui::BeginDisabled(!renderer || !baking.staticShadows);
            if(ImGui::Button("Rebuild static shadows"))renderer->InvalidateStaticShadowCache();
            ImGui::EndDisabled();
            EditorUI::PropertyLabel("Use baked occlusion");
            ImGui::Checkbox("##Use baked occlusion",&baking.occlusion);
            help("Native frustum/room visibility remains active. Legacy visibility data is read without launching an external program.");
        }

        ImGui::Separator();
        bool showColliders = m_scene->GetShowColliders();
        EditorUI::PropertyLabel("Show Colliders");
        if (ImGui::Checkbox("##Show Colliders", &showColliders))
            m_scene->SetShowColliders(showColliders);
        help("Draw physics collider wireframes for this scene.");
        ImGui::Separator();

        UUID skyboxUUID = m_scene->GetEnvironmentSkyboxUUID();
        std::string skyboxLabel = "[ none ]";
        if ((uint64_t)skyboxUUID != 0)
        {
            const std::string skyboxPath = AssetManager::GetPath(skyboxUUID);
            if (skyboxPath != "Path was not found in AssetLibrary")
            {
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(skyboxPath))
                    skyboxLabel = meta->name;
                else
                    skyboxLabel = skyboxPath;
            }
        }

        EditorUI::PropertyLabel("Skybox");
        ImGui::Button((skyboxLabel + "##EnvironmentSkybox").c_str(), ImVec2(EditorUI::ControlWidth(), 0));
        NavigateAssetReference(uint64_t(skyboxUUID) != 0 ? AssetManager::GetPath(skyboxUUID) : std::string{});
        if (ImGui::IsItemHovered() && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            m_scene->SetEnvironmentSkyboxUUID(UUID(0));
            NotifySceneChanged();
        }

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                std::string path = AssetManager::GetPath(dropped.uuid);
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::SKYBOX)
                        m_scene->SetEnvironmentSkyboxUUID(meta->uuid);
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("skybox_env_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                m_scene->SetEnvironmentSkyboxUUID(UUID(0));
                NotifySceneChanged();
            }
            ImGui::EndPopup();
        }

        UUID postProcessUUID = m_scene->GetEnvironmentPostProcessUUID();
        std::string postProcessLabel = "[ none ]";
        if ((uint64_t)postProcessUUID != 0)
        {
            const std::string postProcessPath = AssetManager::GetPath(postProcessUUID);
            if (postProcessPath != "Path was not found in AssetLibrary")
            {
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(postProcessPath))
                    postProcessLabel = meta->name;
                else
                    postProcessLabel = postProcessPath;
            }
        }

        EditorUI::PropertyLabel("Post process");
        ImGui::Button((postProcessLabel + "##EnvironmentPostProcess").c_str(), ImVec2(EditorUI::ControlWidth(), 0));
        NavigateAssetReference(uint64_t(postProcessUUID) != 0 ? AssetManager::GetPath(postProcessUUID) : std::string{});
        if (ImGui::IsItemHovered() && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
        {
            m_scene->SetEnvironmentPostProcessUUID(UUID(0));
            NotifySceneChanged();
        }

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                std::string path = AssetManager::GetPath(dropped.uuid);
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(path))
                {
                    if (meta->type == MetaFileAsset::FileType::POSTPROCESS)
                        m_scene->SetEnvironmentPostProcessUUID(meta->uuid);
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (ImGui::BeginPopupContextItem("postprocess_env_ctx"))
        {
            if (ImGui::MenuItem("Clear"))
            {
                m_scene->SetEnvironmentPostProcessUUID(UUID(0));
                NotifySceneChanged();
            }
            ImGui::EndPopup();
        }

        propertyFont.Reset();
        ImGui::End();
    }

    void Editor::CommitAssetRename()
    {
        using namespace std;
        namespace fs = std::filesystem;

        if (!m_isRenamingAsset || m_renamingPath.empty())
            return;

        string newName = m_renameBuffer;
        fs::path oldPath = m_renamingPath;
        const bool renamingDirectory = fs::is_directory(oldPath);
        const std::string extension = renamingDirectory ? "" : oldPath.extension().string();

        // nothing entered, cancel
        if (!Browser::validName(newName) || !Browser::projectPath(oldPath))
        {
            m_isRenamingAsset = false;
            m_focusAssetRenameInput = false;
            return;
        }

        fs::path newPath = oldPath;
        newPath.replace_filename(extension.empty() ? newName : newName + extension);

        // handle no change
        if (newPath == oldPath)
        {
            m_isRenamingAsset = false;
            m_focusAssetRenameInput = false;
            return;
        }

        if (renamingDirectory)
        {
            if (fs::exists(newPath))
            {
                Debug::Warning("Rename target already exists: %s", newPath.string().c_str());
            }
            else
            {
                std::error_code ec;
                fs::rename(oldPath, newPath, ec);
                if (ec)
                {
                    Debug::Warning("Failed to rename folder '%s' to '%s': %s", oldPath.string().c_str(), newPath.string().c_str(), ec.message().c_str());
                }
                else
                {
                    if (m_browser) m_browser->remap(oldPath.generic_string(), newPath.generic_string());
                    const std::string oldPrefix = oldPath.generic_string();
                    const std::string newPrefix = newPath.generic_string();

                    auto remapTrackedPath = [&](std::string &_path)
                    {
                        if (!_path.empty())
                            _path = RemapPathPrefix(fs::path(_path).generic_string(), oldPrefix, newPrefix);
                    };

                    remapTrackedPath(m_selectedAssetPath);
                    remapTrackedPath(m_assetSelectionAnchor);
                    for (auto &selectedPath : m_selectedAssetPaths) remapTrackedPath(selectedPath);
                    remapTrackedPath(m_animationClipStatePath);
                    remapTrackedPath(m_shaderGraphStatePath);

                    auto &assetLibrary = AssetManager::GetAssetLibrary();
                    std::vector<std::pair<std::string, int>> remappedAssetPaths = {};
                    for (const auto &[pathKey, assetId] : assetLibrary.assetPath)
                    {
                        const std::string remappedPath = RemapPathPrefix(fs::path(pathKey).generic_string(), oldPrefix, newPrefix);
                        if (remappedPath != pathKey)
                            remappedAssetPaths.push_back({ pathKey, assetId });
                    }

                    for (const auto &[oldKey, assetId] : remappedAssetPaths)
                    {
                        const std::string newKey = RemapPathPrefix(fs::path(oldKey).generic_string(), oldPrefix, newPrefix);
                        assetLibrary.assetPath.erase(oldKey);
                        assetLibrary.assetPath[newKey] = assetId;

                        if (newKey.size() > 5 && newKey.ends_with(".meta") && assetLibrary.assets.contains(assetId))
                        {
                            if (MetaFileAsset *meta = static_cast<MetaFileAsset *>(assetLibrary.assets[assetId]))
                            {
                                const std::string assetPath = newKey.substr(0, newKey.size() - 5);
                                meta->path = assetPath;
                                meta->name = fs::path(assetPath).filename().string();
                                meta->Save();
                            }
                        }
                    }

                    for (auto &[uuid, pathValue] : assetLibrary.uuidAssetPath)
                        pathValue = RemapPathPrefix(fs::path(pathValue).generic_string(), oldPrefix, newPrefix);

                    m_assetPaths = FindFilesInFolder("assets", "");
                }
            }
        }
        else if (AssetManager::MoveAsset(oldPath.string(), newPath.string()))
        {
            if (m_browser) m_browser->remap(oldPath.generic_string(), newPath.generic_string());
            for (auto &selectedPath : m_selectedAssetPaths)
                if (selectedPath == oldPath.string()) selectedPath = newPath.string();
            if (m_assetSelectionAnchor == oldPath.string()) m_assetSelectionAnchor = newPath.string();
            if (m_selectedAssetPath == oldPath.string())
                m_selectedAssetPath = newPath.string();
            if (m_animationClipStatePath == oldPath.string())
                m_animationClipStatePath = newPath.string();
            if (m_shaderGraphStatePath == oldPath.string())
                m_shaderGraphStatePath = newPath.string();
        }

        m_isRenamingAsset = false;
        m_focusAssetRenameInput = false;
        m_renamingPath.clear();
    }

    void Editor::CommitScriptFolderRename(const std::filesystem::path &_includeRoot, const std::filesystem::path &_sourceRoot)
    {
        namespace fs = std::filesystem;

        if (!m_isRenamingScriptFolder || m_scriptFolderRenamingPath.empty())
            return;

        const std::string newFolderName = m_scriptFolderRenameBuffer;
        if (newFolderName.empty())
        {
            m_isRenamingScriptFolder = false;
            m_focusScriptFolderRenameInput = false;
            m_scriptFolderRenameError.clear();
            m_scriptFolderRenamingPath.clear();
            return;
        }

        // Renaming also rewrites includes in other files. Keep open buffers intact.
        if (!m_scriptDocuments.empty())
        {
            m_scriptFolderRenameError = "Close script tabs before renaming folders.";
            return;
        }
        const fs::path oldIncludeFolderPath = m_scriptFolderRenamingPath;
        fs::path newIncludeFolderPath = {};
        std::string error = "";
        if (!RenameScriptFolderPair(_includeRoot, _sourceRoot, oldIncludeFolderPath, newFolderName, newIncludeFolderPath, error))
        {
            m_scriptFolderRenameError = error.empty() ? "Failed to rename script folder." : error;
            m_focusScriptFolderRenameInput = true;
            return;
        }

        fs::path selectedRelativePath = {};
        if (!m_selectedScriptPath.empty() && TryMakeLexicalRelative(fs::path(m_selectedScriptPath), oldIncludeFolderPath, selectedRelativePath))
            m_selectedScriptPath = (selectedRelativePath == "." ? newIncludeFolderPath : newIncludeFolderPath / selectedRelativePath).string();

        fs::path createTargetRelativePath = {};
        if (!m_scriptCreateTargetDir.empty() && TryMakeLexicalRelative(fs::path(m_scriptCreateTargetDir), oldIncludeFolderPath, createTargetRelativePath))
            m_scriptCreateTargetDir = (createTargetRelativePath == "." ? newIncludeFolderPath : newIncludeFolderPath / createTargetRelativePath).string();

        m_isRenamingScriptFolder = false;
        m_focusScriptFolderRenameInput = false;
        m_scriptFolderRenameError.clear();
        m_scriptFolderRenamingPath.clear();
    }

    void Editor::DrawAssetCreateMenu(const std::filesystem::path &_folderPath)
    {
        namespace fs = std::filesystem;

        const bool nested = !m_browser || !m_browser->createPopup;
        if (nested && !ImGui::BeginMenu("Create"))
            return;

#if CANIS_CSHARP
        if(ImGui::MenuItem("C# Entity Script")) {
            int suffix=0;fs::path path;std::string name;
            do{name="NewBehaviour"+(suffix?std::to_string(suffix):"");path=_folderPath/(name+".cs");++suffix;}while(fs::exists(path));
            std::ofstream file(path);file<<"using Canis;\n\npublic sealed class "<<name<<" : ScriptableEntity\n{\n    [SerializeField] private float speed = 1f;\n    public override void OnCreate() { }\n    public override void Update(float deltaTime) { }\n}\n";file.close();
            if(file){(void)AssetManager::GetMetaFile(path.string());OpenScriptDocument(path);}
        }
        if (ImGui::MenuItem("C# System (experimental)"))
        {
            int suffix = 0;
            fs::path path;
            std::string name;
            do { name = "NewSystem" + (suffix ? std::to_string(suffix) : ""); path = _folderPath / (name + ".cs"); ++suffix; } while (fs::exists(path));
            std::ofstream file(path);
            file << "using Canis;\n\npublic sealed class " << name << " : GameSystem\n{\n"
                 << "    public override void Start() => Log.Info(\"" << name << " started\");\n"
                 << "    public override void Update(float deltaTime) { }\n}\n";
            file.close();
            if (file) { (void)AssetManager::GetMetaFile(path.string()); OpenScriptDocument(path); }
            else Debug::Warning("Could not create C# system: %s", path.string().c_str());
        }
#endif

        auto writeSceneAsset = [&](const fs::path &_targetPath, YAML::Node &_root) -> bool
        {
            std::ofstream out(_targetPath.string());
            if (!out.is_open())
            {
                Debug::Warning("Failed to create scene asset: %s", _targetPath.string().c_str());
                return false;
            }

            out << _root;
            out.close();

            (void)AssetManager::GetMetaFile(_targetPath.string());
            m_selectedAssetPath = _targetPath.string();
            return true;
        };

        auto makeDefaultEnvironment = []() -> YAML::Node
        {
            YAML::Node environment(YAML::NodeType::Map);
            environment["ClearColor"] = Vector4(0.12f, 0.14f, 0.17f, 1.0f);
            environment["AmbientLight"] = Vector4(0.24f, 0.26f, 0.32f, 1.0f);
            environment["AmbientLightIntensity"] = 1.0f;
            environment["ShowColliders"] = false;
            return environment;
        };

        if (ImGui::MenuItem("Folder"))
        {
            fs::path targetPath = _folderPath / "New Folder";
            int index = 1;
            while (fs::exists(targetPath))
            {
                targetPath = _folderPath / ("New Folder " + std::to_string(index));
                ++index;
            }

            std::error_code ec;
            fs::create_directory(targetPath, ec);
            if (ec)
                Debug::Warning("Failed to create folder '%s': %s", targetPath.string().c_str(), ec.message().c_str());
        }

        ImGui::Separator();

        if (ImGui::MenuItem("Scene"))
        {
            fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_scene", ".scene");
            YAML::Node root(YAML::NodeType::Map);
            root["Environment"] = makeDefaultEnvironment();
            root["Entities"] = YAML::Node(YAML::NodeType::Sequence);
            (void)writeSceneAsset(targetPath, root);
        }

        if (ImGui::MenuItem("3D Scene"))
        {
            fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_3d_scene", ".scene");

            uint64_t defaultMaterialUUID = 0;
            if (MetaFileAsset *materialMeta = AssetManager::GetMetaFile("assets/defaults/materials/default.material"))
                defaultMaterialUUID = static_cast<uint64_t>(materialMeta->uuid);

            uint64_t cubeModelUUID = 0;
            if (MetaFileAsset *cubeMeta = AssetManager::GetMetaFile("assets/defaults/models/cube.glb"))
                cubeModelUUID = static_cast<uint64_t>(cubeMeta->uuid);

            YAML::Node root(YAML::NodeType::Map);
            root["Environment"] = makeDefaultEnvironment();
            YAML::Node entities(YAML::NodeType::Sequence);

            YAML::Node camera(YAML::NodeType::Map);
            camera["Entity"] = static_cast<uint64_t>(UUID());
            camera["Name"] = "Camera";
            camera["Tag"] = "MainCamera";
            camera["Active"] = true;
            YAML::Node cameraTransform(YAML::NodeType::Map);
            cameraTransform["active"] = true;
            cameraTransform["position"] = Vector3(0.0f, 2.0f, 6.0f);
            cameraTransform["rotation"] = Vector3(-0.32f, 0.0f, 0.0f);
            cameraTransform["scale"] = Vector3(1.0f);
            cameraTransform["parent"] = static_cast<uint64_t>(0);
            cameraTransform["children"] = YAML::Node(YAML::NodeType::Sequence);
            camera["Canis::Transform"] = cameraTransform;
            YAML::Node cameraComponent(YAML::NodeType::Map);
            cameraComponent["primary"] = true;
            cameraComponent["fovDegrees"] = 60.0f;
            cameraComponent["nearClip"] = 0.1f;
            cameraComponent["farClip"] = 300.0f;
            camera["Canis::Camera"] = cameraComponent;
            entities.push_back(camera);

            YAML::Node light(YAML::NodeType::Map);
            light["Entity"] = static_cast<uint64_t>(UUID());
            light["Name"] = "Directional Light";
            light["Tag"] = "";
            light["Active"] = true;
            YAML::Node lightComponent(YAML::NodeType::Map);
            lightComponent["enabled"] = true;
            lightComponent["color"] = Vector4(1.0f);
            lightComponent["intensity"] = 1.0f;
            lightComponent["direction"] = Vector3(-0.4f, -1.0f, -0.25f);
            light["Canis::DirectionalLight"] = lightComponent;
            entities.push_back(light);

            YAML::Node cube(YAML::NodeType::Map);
            cube["Entity"] = static_cast<uint64_t>(UUID());
            cube["Name"] = "Cube";
            cube["Tag"] = "";
            cube["Active"] = true;
            YAML::Node cubeTransform(YAML::NodeType::Map);
            cubeTransform["active"] = true;
            cubeTransform["position"] = Vector3(0.0f);
            cubeTransform["rotation"] = Vector3(0.0f);
            cubeTransform["scale"] = Vector3(1.0f);
            cubeTransform["parent"] = static_cast<uint64_t>(0);
            cubeTransform["children"] = YAML::Node(YAML::NodeType::Sequence);
            cube["Canis::Transform"] = cubeTransform;
            YAML::Node cubeMaterial(YAML::NodeType::Map);
            cubeMaterial["color"] = Vector4(1.0f);
            YAML::Node materialAsset(YAML::NodeType::Map);
            materialAsset["uuid"] = defaultMaterialUUID;
            cubeMaterial["MaterialAsset"] = materialAsset;
            cube["Canis::Material"] = cubeMaterial;
            YAML::Node cubeModel(YAML::NodeType::Map);
            cubeModel["color"] = Vector4(1.0f);
            YAML::Node modelAsset(YAML::NodeType::Map);
            modelAsset["uuid"] = cubeModelUUID;
            cubeModel["ModelAsset"] = modelAsset;
            cube["Canis::Model"] = cubeModel;
            entities.push_back(cube);

            root["Entities"] = entities;
            (void)writeSceneAsset(targetPath, root);
        }

        if (ImGui::MenuItem("2D Scene"))
        {
            const fs::path templatePath = "assets/defaults/templates/scenes/2d_scene.scene";
            const fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_2d_scene", ".scene");

            std::error_code ec;
            fs::copy_file(templatePath, targetPath, ec);
            if (ec)
            {
                Debug::Warning("Failed to create 2D scene from template: %s", targetPath.string().c_str());
            }
            else
            {
                (void)AssetManager::GetMetaFile(targetPath.string());
                m_selectedAssetPath = targetPath.string();
            }
        }

        if (ImGui::MenuItem("Material"))
        {
            const fs::path templatePath = "assets/defaults/materials/default.material";
            const fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_material", ".material");

            std::error_code ec;
            fs::copy_file(templatePath, targetPath, ec);
            if (ec)
            {
                std::ofstream out(targetPath.string());
                out << "color: [1, 1, 1, 1]\n";
                out << "emissionColor: [1, 1, 1, 1]\n";
                out << "emissionIntensity: 0\n";
                out << "backFaceCulling: true\n";
                out.close();
            }

            (void)AssetManager::GetMetaFile(targetPath.string());
            m_selectedAssetPath = targetPath.string();
        }

        if (ImGui::MenuItem("Terrain"))
        {
            const fs::path terrainPath = BuildUniqueAssetPath(_folderPath, "new_terrain", ".terrain");
            fs::path materialPath = terrainPath;
            materialPath.replace_extension("");
            materialPath = fs::path(materialPath.string() + ".material");

            const auto layerPaths = EnsureDefaultTerrainLayerTextures();
            TerrainAsset terrainAsset = {};
            terrainAsset.size = Vector2(32.0f, 32.0f);
            terrainAsset.cellSize = 0.5f;
            terrainAsset.SetSplatmapSize(TerrainAsset::DefaultSplatmapResolution, TerrainAsset::DefaultSplatmapResolution);
            terrainAsset.materialPath = materialPath.generic_string();
            for (int i = 0; i < TerrainAsset::MaxLayers; ++i)
            {
                terrainAsset.layers[i].texturePath = layerPaths[i];
                if (MetaFileAsset *meta = AssetManager::GetMetaFile(layerPaths[i]))
                    terrainAsset.layers[i].textureUUID = meta->uuid;
            }
            terrainAsset.EnsureDefaults();

            YAML::Node materialRoot(YAML::NodeType::Map);
            materialRoot["shader"] = "assets/shaders/terrain";
            materialRoot["color"] = Vector4(1.0f);
            materialRoot["backFaceCulling"] = false;
            materialRoot["specularValue"] = 0.05f;
            materialRoot["roughnessValue"] = 0.88f;
            materialRoot["metallicValue"] = 0.0f;
            YAML::Node uniforms(YAML::NodeType::Map);
            for (int i = 0; i < TerrainAsset::MaxLayers; ++i)
            {
                YAML::Node uniformNode(YAML::NodeType::Map);
                uniformNode["type"] = "texture";
                uniformNode["value"] = MakeAssetRefNode(layerPaths[i]);
                uniforms["layer" + std::to_string(i)] = uniformNode;
            }
            YAML::Node tileUniform(YAML::NodeType::Map);
            tileUniform["type"] = "float";
            tileUniform["value"] = 8.0f;
            uniforms["tileScale"] = tileUniform;
            materialRoot["uniforms"] = uniforms;

            {
                std::ofstream materialOut(materialPath.string());
                materialOut << materialRoot;
            }
            (void)AssetManager::GetMetaFile(materialPath.generic_string());
            if (MetaFileAsset *materialMeta = AssetManager::GetMetaFile(materialPath.generic_string()))
                terrainAsset.materialUUID = materialMeta->uuid;

            if (terrainAsset.Save(terrainPath.generic_string()))
            {
                (void)AssetManager::GetMetaFile(terrainPath.generic_string());
                m_selectedAssetPath = terrainPath.generic_string();

                if (m_scene != nullptr)
                {
                    Entity *entity = m_scene->CreateEntity("Terrain");
                    if (entity != nullptr)
                    {
                        entity->AddComponent<Transform>();
                        Terrain &terrain = *entity->AddComponent<Terrain>();
                        terrain.terrain = MakeTerrainAssetHandleFromPath(terrainPath.generic_string());
                        Rigidbody &rigidbody = entity->AddOrReplaceComponent<Rigidbody>();
                        rigidbody.motionType = RigidbodyMotionType::STATIC;
                        rigidbody.useGravity = false;
                        rigidbody.layer = Rigidbody::DefaultLayer;
                        rigidbody.mask = Rigidbody::DefaultMask;
                        RebuildTerrainEntity(*entity);
                        FocusEntity(entity);
                        m_terrainToolEnabled = true;
                    }
                }
            }
        }

        if (ImGui::MenuItem("Shader (Model3D Copy)"))
        {
            fs::path basePath = _folderPath / "new_shader";
            fs::path vertexPath = basePath;
            fs::path fragmentPath = basePath;
            vertexPath.replace_extension(".vs");
            fragmentPath.replace_extension(".fs");

            int index = 1;
            while (fs::exists(vertexPath) || fs::exists(fragmentPath) ||
                   fs::exists(basePath.string() + ".wgsl") || fs::exists(basePath.string() + ".wgsl.meta") ||
                   fs::exists(vertexPath.string() + ".meta") || fs::exists(fragmentPath.string() + ".meta"))
            {
                basePath = _folderPath / ("new_shader_" + std::to_string(index));
                vertexPath = basePath;
                fragmentPath = basePath;
                vertexPath.replace_extension(".vs");
                fragmentPath.replace_extension(".fs");
                ++index;
            }

            auto copyTemplateShader = [](const fs::path &_targetPath, const std::vector<fs::path> &_sourceCandidates) -> bool
            {
                std::error_code ec;
                for (const fs::path &candidate : _sourceCandidates)
                {
                    ec.clear();
                    if (!fs::exists(candidate, ec))
                        continue;

                    ec.clear();
                    fs::copy_file(candidate, _targetPath, ec);
                    if (!ec)
                        return true;
                }

                return false;
            };

            const bool copiedVertex = copyTemplateShader(vertexPath, { "assets/shaders/model3d.vs", "project/assets/shaders/model3d.vs" });
            const bool copiedFragment = copyTemplateShader(fragmentPath, { "assets/shaders/model3d.fs", "project/assets/shaders/model3d.fs" });

            if (!copiedVertex)
                Debug::Warning("Failed to create shader vertex file from model3d template: %s", vertexPath.string().c_str());
            if (!copiedFragment)
                Debug::Warning("Failed to create shader fragment file from model3d template: %s", fragmentPath.string().c_str());

            if (copiedVertex)
                (void)AssetManager::GetMetaFile(vertexPath.string());
            if (copiedFragment)
                (void)AssetManager::GetMetaFile(fragmentPath.string());
            if (copiedVertex && copiedFragment)
            {
                const auto companion = basePath.string() + ".wgsl";
                std::ofstream file(companion);
                file << "// Edit this body to customize the WebGPU material.\n"
                        "return canisLit(v, fragmentUV, false);\n";
                file.close();
                if (file)
                    (void)AssetManager::GetMetaFile(companion);
                else
                    Debug::Warning("Could not create WebGPU shader '%s'", companion.c_str());
            }
        }

        if (ImGui::MenuItem("Shader Graph"))
        {
            fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_shader_graph", ".shadergraph");

            ShaderGraphDocument document = MakeDefaultShaderGraphDocument();
            if (!SaveShaderGraphDocument(targetPath.string(), document))
            {
                Debug::Warning("Failed to create shader graph asset: %s", targetPath.string().c_str());
            }
            else
            {
                std::string errorMessage = {};
                if (!GenerateShaderGraphAssets(targetPath.string(), document, &errorMessage) && !errorMessage.empty())
                    Debug::Warning("%s", errorMessage.c_str());

                (void)AssetManager::GetMetaFile(targetPath.string());
                (void)AssetManager::GetMetaFile(GetShaderGraphGeneratedMaterialPath(targetPath.string()));

                m_selectedAssetPath = targetPath.string();
                RememberLastShaderGraphAssetPath(m_selectedAssetPath);
                m_showShaderGraphPanel = true;
                ImGui::SetWindowFocus("ShaderGraph");
                m_shaderGraphStatePath.clear();
                m_shaderGraphSelectedNodeId = -1;
            }
        }

        if (ImGui::MenuItem("Animation Clip"))
        {
            fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_animation", ".animclip");

            AnimationClipAsset clip = {};
            clip.length = 1.0f;
            if (clip.Save(targetPath.string()))
            {
                (void)AssetManager::GetMetaFile(targetPath.string());
                m_selectedAssetPath = targetPath.string();
                m_animationClipStatePath = targetPath.string();
                RememberLastAnimationClipAssetPath(targetPath.string());
            }
        }

        if (ImGui::MenuItem("Animator Controller"))
        {
            fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_animator", ".animator");

            AnimatorControllerAsset controller = {};
            controller.entryState = "Default";
            controller.states.push_back(AnimatorState{});
            controller.states.back().name = "Default";
            if (controller.Save(targetPath.string()))
            {
                (void)AssetManager::GetMetaFile(targetPath.string());
                m_selectedAssetPath = targetPath.string();
            }
        }

        if (ImGui::MenuItem("Skybox"))
        {
            fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_skybox", ".skybox");

            YAML::Node skyboxRoot(YAML::NodeType::Map);
            auto makeFaceRef = []() -> YAML::Node
            {
                YAML::Node node(YAML::NodeType::Map);
                node["uuid"] = static_cast<uint64_t>(0);
                return node;
            };
            skyboxRoot["right"] = makeFaceRef();
            skyboxRoot["left"] = makeFaceRef();
            skyboxRoot["top"] = makeFaceRef();
            skyboxRoot["bottom"] = makeFaceRef();
            skyboxRoot["front"] = makeFaceRef();
            skyboxRoot["back"] = makeFaceRef();

            std::ofstream out(targetPath.string());
            out << skyboxRoot;
            out.close();

            (void)AssetManager::GetMetaFile(targetPath.string());
            m_selectedAssetPath = targetPath.string();
        }

        if (ImGui::MenuItem("PostProcess"))
        {
            const fs::path templatePath = "assets/defaults/postprocess/default.postprocess";
            fs::path targetPath = BuildUniqueAssetPath(_folderPath, "new_postprocess", ".postprocess");

            std::error_code ec;
            fs::copy_file(templatePath, targetPath, ec);
            if (ec)
            {
                YAML::Node root(YAML::NodeType::Map);
                YAML::Node passes(YAML::NodeType::Sequence);
                root["passes"] = passes;
                std::ofstream out(targetPath.string());
                out << root;
                out.close();
            }

            (void)AssetManager::GetMetaFile(targetPath.string());
            m_selectedAssetPath = targetPath.string();
        }

        if (nested) ImGui::EndMenu();
    }

    namespace
    {
        // Asset previews also load assets/allocate render targets. Guard those
        // operations, not only the final draw, so thumbnail work cannot change
        // the editor viewport or inherit its scissor, sampler or lighting state.
        struct AssetPreviewGLState
        {
            GLint program=0, drawFramebuffer=0, readFramebuffer=0, viewport[4]{}, activeTexture=GL_TEXTURE0;
            GLint depthFunction=GL_LESS, cullMode=GL_BACK, frontFace=GL_CCW;
            GLint vertexArray=0, arrayBuffer=0, renderbuffer=0, uniformBuffer=0, skinningBuffer=0;
            GLuint setupVertexArray=0;
            GLint64 skinningStart=0, skinningSize=0;
#ifndef __EMSCRIPTEN__
            GLint polygonMode[2]{GL_FILL,GL_FILL};
#endif
            GLfloat clearColor[4]{}, clearDepth=1.f, depthRange[2]{0,1};
            GLboolean depthMask=GL_TRUE, colorMask[4]{GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE};
            GLboolean depth=false, blend=false, cull=false, scissor=false, stencil=false;
            struct TextureState { GLint texture2D=0, cube=0, sampler=0; };
            std::vector<TextureState> textures;

            AssetPreviewGLState()
            {
                if (GraphicsBackend::webGPUOnly) return;
                glGetIntegerv(GL_CURRENT_PROGRAM,&program);
                glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFramebuffer);
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&readFramebuffer);
                glGetIntegerv(GL_VIEWPORT,viewport);glGetIntegerv(GL_ACTIVE_TEXTURE,&activeTexture);
                glGetIntegerv(GL_DEPTH_FUNC,&depthFunction);glGetIntegerv(GL_CULL_FACE_MODE,&cullMode);
                glGetIntegerv(GL_FRONT_FACE,&frontFace);glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vertexArray);
                glGetIntegerv(GL_ARRAY_BUFFER_BINDING,&arrayBuffer);glGetIntegerv(GL_RENDERBUFFER_BINDING,&renderbuffer);
                glGetIntegerv(GL_UNIFORM_BUFFER_BINDING,&uniformBuffer);
                glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING,4,&skinningBuffer);
                glGetInteger64i_v(GL_UNIFORM_BUFFER_START,4,&skinningStart);
                glGetInteger64i_v(GL_UNIFORM_BUFFER_SIZE,4,&skinningSize);
#ifndef __EMSCRIPTEN__
                glGetIntegerv(GL_POLYGON_MODE,polygonMode);
#endif
                glGetFloatv(GL_COLOR_CLEAR_VALUE,clearColor);glGetFloatv(GL_DEPTH_CLEAR_VALUE,&clearDepth);
                glGetFloatv(GL_DEPTH_RANGE,depthRange);glGetBooleanv(GL_DEPTH_WRITEMASK,&depthMask);
                glGetBooleanv(GL_COLOR_WRITEMASK,colorMask);
                depth=glIsEnabled(GL_DEPTH_TEST);blend=glIsEnabled(GL_BLEND);cull=glIsEnabled(GL_CULL_FACE);
                scissor=glIsEnabled(GL_SCISSOR_TEST);stencil=glIsEnabled(GL_STENCIL_TEST);
                GLint textureUnits=8;glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS,&textureUnits);
                textures.resize(static_cast<size_t>(std::max(textureUnits,8)));
                for(size_t i=0;i<textures.size();++i) {
                    glActiveTexture(GL_TEXTURE0+static_cast<GLenum>(i));
                    glGetIntegerv(GL_TEXTURE_BINDING_2D,&textures[i].texture2D);
                    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP,&textures[i].cube);
                    glGetIntegerv(GL_SAMPLER_BINDING, &textures[i].sampler);
                    // A scene shadow/comparison sampler must not filter a
                    // thumbnail's color/normal textures on the same unit.
                    glBindSampler(static_cast<GLuint>(i),0);
                }
                glActiveTexture(GL_TEXTURE0);
            }
            void BindSetupVertexArray()
            {
                if(!setupVertexArray)glGenVertexArrays(1,&setupVertexArray);
                glBindVertexArray(setupVertexArray);
            }
            ~AssetPreviewGLState()
            {
                if (GraphicsBackend::webGPUOnly) return;
                for(size_t i=0;i<textures.size();++i) {
                    glActiveTexture(GL_TEXTURE0+static_cast<GLenum>(i));
                    glBindTexture(GL_TEXTURE_2D,static_cast<GLuint>(textures[i].texture2D));
                    glBindTexture(GL_TEXTURE_CUBE_MAP,static_cast<GLuint>(textures[i].cube));
                    glBindSampler(static_cast<GLuint>(i),static_cast<GLuint>(textures[i].sampler));
                }
                glActiveTexture(activeTexture);glUseProgram(program);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER,drawFramebuffer);glBindFramebuffer(GL_READ_FRAMEBUFFER,readFramebuffer);
                glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);
                glClearColor(clearColor[0],clearColor[1],clearColor[2],clearColor[3]);glClearDepthf(clearDepth);
                glDepthRangef(depthRange[0],depthRange[1]);glDepthMask(depthMask);glDepthFunc(depthFunction);
                glColorMask(colorMask[0],colorMask[1],colorMask[2],colorMask[3]);
                glCullFace(cullMode);glFrontFace(frontFace);
#ifndef __EMSCRIPTEN__
                glPolygonMode(GL_FRONT_AND_BACK,polygonMode[0]);
#endif
                depth?glEnable(GL_DEPTH_TEST):glDisable(GL_DEPTH_TEST);
                blend?glEnable(GL_BLEND):glDisable(GL_BLEND);
                cull?glEnable(GL_CULL_FACE):glDisable(GL_CULL_FACE);
                scissor?glEnable(GL_SCISSOR_TEST):glDisable(GL_SCISSOR_TEST);
                stencil?glEnable(GL_STENCIL_TEST):glDisable(GL_STENCIL_TEST);
                glBindVertexArray(vertexArray);glBindBuffer(GL_ARRAY_BUFFER,arrayBuffer);
                if(setupVertexArray)glDeleteVertexArrays(1,&setupVertexArray);
                glBindRenderbuffer(GL_RENDERBUFFER,renderbuffer);
                if(skinningBuffer && skinningSize>0)
                    glBindBufferRange(GL_UNIFORM_BUFFER,4,skinningBuffer,skinningStart,skinningSize);
                else glBindBufferBase(GL_UNIFORM_BUFFER,4,skinningBuffer);
                glBindBuffer(GL_UNIFORM_BUFFER,uniformBuffer);
            }
        };

        void SetAssetPreviewStudioState(Shader& shader)
        {
            shader.SetBool("canisDirectCapture",false);
            shader.SetInt("directionalLightMode",LightMode::Realtime);
            shader.SetInt("canisProbeCount",0);shader.SetBool("canisProbeCapture",false);
            shader.SetBool("disableBakedLighting",true);shader.SetBool("useBakedVertexLighting",false);
            shader.SetBool("weatherSurface",false);shader.SetBool("weatherWetnessEnabled",false);
            shader.SetFloat("weatherWetness",0.f);
            shader.SetBool("softDepthAvailable",false);shader.SetFloat("softTime",0.f);
            shader.SetBool("useNormalMap",false);shader.SetBool("useEmbeddedEmissionMap",false);
            shader.SetVec3("embeddedEmissionFactor",Vector3(0.f));
        }

        void BeginAssetPreviewTarget(const RenderTarget& target)
        {
            glBindFramebuffer(GL_FRAMEBUFFER,target.framebuffer);
            glViewport(0,0,target.width,target.height);
            glEnable(GL_DEPTH_TEST);glDepthMask(GL_TRUE);glDepthFunc(GL_LESS);glDepthRangef(0.f,1.f);
            glDisable(GL_BLEND);glDisable(GL_SCISSOR_TEST);glDisable(GL_STENCIL_TEST);
            glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);glFrontFace(GL_CCW);
#ifndef __EMSCRIPTEN__
            glPolygonMode(GL_FRONT_AND_BACK,GL_FILL);
#endif
            glClearDepthf(1.f);glClearColor(.055f,.067f,.086f,1.f);
            glClear(GL_COLOR_BUFFER_BIT|GL_DEPTH_BUFFER_BIT);
        }
    }

    bool Editor::GetMaterialPreviewTexture(const std::string &_materialPath, unsigned int &_textureId)
    {
        if (GraphicsBackend::webGPUOnly) return false;
        _textureId = 0;
        MaterialPreviewCacheEntry &cache = m_materialPreviewCache[_materialPath];
        const double nowSeconds = static_cast<double>(Time::TimeSinceLaunch()) / 1000.0;
        if(cache.renderTarget.colorTexture && cache.diskCacheChecked && cache.lastRenderSeconds>=0 &&
           cache.lastSourceCheckSeconds>=0 && nowSeconds-cache.lastSourceCheckSeconds<1.0) {
            _textureId=cache.renderTarget.colorTexture;return true;
        }
        AssetPreviewGLState previewState;

        MaterialAsset *material = AssetManager::GetMaterial(_materialPath);
        ModelAsset *sphere = AssetManager::GetModel("assets/defaults/models/sphere.glb");
        if (material == nullptr || sphere == nullptr || material->shaderId < 0)
            return false;

        ShaderAsset *shaderAsset = AssetManager::Get<ShaderAsset>(material->shaderId);
        if (shaderAsset == nullptr || shaderAsset->GetShader() == nullptr)
            return false;

        Shader *shader = shaderAsset->GetShader();
        if (!shader->IsLinked())
            shader->Link();
        if (!shader->IsLinked())
            return false;

        std::filesystem::file_time_type sourceWriteTime = cache.writeTime;
        if (!cache.diskCacheChecked ||
            cache.lastSourceCheckSeconds < 0.0 ||
            (nowSeconds - cache.lastSourceCheckSeconds) >= 1.0)
        {
            sourceWriteTime = GetMaterialPreviewSourceWriteTime(_materialPath, *material);
            cache.lastSourceCheckSeconds = nowSeconds;
        }
        const std::filesystem::path cachePath = GetMaterialPreviewCachePath(_materialPath);

        constexpr int previewSize = 256;
        EnsureRenderTarget(cache.renderTarget, previewSize, previewSize);
        if (cache.renderTarget.framebuffer == 0)
            return false;

        bool shouldPersistRenderedPreview = false;
        if (!cache.diskCacheChecked)
        {
            cache.diskCacheChecked = true;

            std::error_code cacheTimeError = {};
            const std::filesystem::file_time_type cacheWriteTime =
                std::filesystem::last_write_time(cachePath, cacheTimeError);
            if (!cacheTimeError &&
                cacheWriteTime >= sourceWriteTime &&
                LoadPngIntoRenderTarget(cachePath, cache.renderTarget))
            {
                cache.writeTime = sourceWriteTime;
                cache.lastRenderSeconds = nowSeconds;
            }
            else
            {
                shouldPersistRenderedPreview = true;
            }
        }

        const bool sourceChanged = cache.writeTime != sourceWriteTime;
        shouldPersistRenderedPreview |= sourceChanged;
        const bool needsRefresh =
            cache.lastRenderSeconds < 0.0 ||
            sourceChanged ||
            (nowSeconds - cache.lastRenderSeconds) >= 1.0;

        if (!needsRefresh)
        {
            _textureId = cache.renderTarget.colorTexture;
            return true;
        }

        BeginAssetPreviewTarget(cache.renderTarget);

        if ((material->info & MATERIAL_BACK_FACE_CULLING) != 0u)
        {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
        }
        else if ((material->info & MATERIAL_FRONT_FACE_CULLING) != 0u)
        {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_FRONT);
        }
        else
        {
            glDisable(GL_CULL_FACE);
        }

        Vector3 minBounds(-0.5f);
        Vector3 maxBounds(0.5f);
        (void)sphere->GetLocalBounds(minBounds, maxBounds);
        const Vector3 center = (minBounds + maxBounds) * 0.5f;
        const Vector3 size = glm::max(maxBounds - minBounds, Vector3(0.001f));
        const float maxDimension = std::max(size.x, std::max(size.y, size.z));
        const float fitScale = (maxDimension > 0.0001f) ? (1.50f / maxDimension) : 1.0f;

        Matrix4 modelMatrix(1.0f);
        modelMatrix = glm::rotate(modelMatrix, DEG2RAD * -12.0f, Vector3(1.0f, 0.0f, 0.0f));
        modelMatrix = glm::rotate(modelMatrix, DEG2RAD * 28.0f, Vector3(0.0f, 1.0f, 0.0f));
        modelMatrix = glm::translate(modelMatrix, -center);
        modelMatrix = glm::scale(modelMatrix, Vector3(fitScale));

        const Vector3 cameraPosition(0.0f, 0.1f, 2.7f);
        const Matrix4 projection = glm::perspective(DEG2RAD * 35.0f, 1.0f, 0.05f, 32.0f);
        const Matrix4 view = glm::lookAt(cameraPosition, Vector3(0.0f), Vector3(0.0f, 1.0f, 0.0f));

        previewState.BindSetupVertexArray();
        shader->Use();
        SetAssetPreviewStudioState(*shader);
        shader->SetVec2("uvScale",Vector2(1.f));
        shader->SetMat4("P", projection);
        shader->SetMat4("V", view);
        shader->SetVec3("cameraPosition", cameraPosition);
        shader->SetVec3("ambientLightColor", 0.22f, 0.25f, 0.31f);
        shader->SetInt("canisProbeCount",0);shader->SetBool("canisProbeCapture",false);
        shader->SetFloat("ambientLightIntensity", 1.0f);
        shader->SetBool("useDirectionalLight", true);
        shader->SetVec3("directionalLightDirection", -0.45f, -0.8f, -0.35f);
        shader->SetVec3("directionalLightColor", 1.0f, 0.93f, 0.82f);
        shader->SetFloat("directionalLightIntensity", 2.0f);
        shader->SetBool("useDirectionalShadow", false);
        shader->SetInt("pointLightCount", 0);
        shader->SetFloat("TIME", 0.f);
        shader->SetFloat("specularValue", material->specularValue);
        shader->SetFloat("roughnessValue", material->roughnessValue);
        shader->SetFloat("metallicValue", material->metallicValue);
        shader->SetVec4("emissionColor", material->emissionColor);
        shader->SetFloat("emissionIntensity", material->emissionIntensity);
        shader->SetBool("useSpecularMap", material->specularId >= 0);
        shader->SetBool("useRoughnessMap", material->roughnessId >= 0);
        shader->SetBool("useMetallicMap", material->metallicId >= 0);
        shader->SetBool("useEmissionMap", material->emissionId >= 0);
        shader->SetInt("specularMap", 1);
        shader->SetInt("roughnessMap", 2);
        shader->SetInt("metallicMap", 3);
        shader->SetInt("emissionMap", 4);
        (void)material->materialFields.Use(*shader, 8);
        SetAssetPreviewStudioState(*shader);

        auto bindMaterialTexture = [](const GLenum _textureUnit, const int _assetId)
        {
            glActiveTexture(_textureUnit);
            TextureAsset *texture = (_assetId >= 0) ? AssetManager::GetTexture(_assetId) : nullptr;
            glBindTexture(GL_TEXTURE_2D, texture != nullptr ? texture->GetGLTexture().id : 0);
        };
        bindMaterialTexture(GL_TEXTURE1, material->specularId);
        bindMaterialTexture(GL_TEXTURE2, material->roughnessId);
        bindMaterialTexture(GL_TEXTURE3, material->metallicId);
        bindMaterialTexture(GL_TEXTURE4, material->emissionId);
        glActiveTexture(GL_TEXTURE0);

        const Color baseColor =
            ((material->info & MATERIAL_HAS_COLOR) != 0u) ? material->color : Color(1.0f);
        sphere->Draw(*shader, modelMatrix, nullptr, material->albedoId, baseColor, nullptr, -1, true, material);
        shader->UnUse();

        if (shouldPersistRenderedPreview &&
            !WriteFramebufferToPng(
                cache.renderTarget.framebuffer,
                cache.renderTarget.width,
                cache.renderTarget.height,
                cachePath, m_browser ? &m_browser->encoding : nullptr))
        {
            Debug::Warning(
                "Failed to cache material preview '%s'.",
                cachePath.string().c_str());
        }

        cache.writeTime = sourceWriteTime;
        cache.lastRenderSeconds = nowSeconds;
        _textureId = cache.renderTarget.colorTexture;
        return _textureId != 0;
    }

    static void BindModelStudio(Shader *shader, const Matrix4 &projection, const Matrix4 &view, const Vector3 &cameraPosition)
    {
        shader->Use();
        SetAssetPreviewStudioState(*shader);
        shader->SetVec2("uvScale",Vector2(1.f));
        shader->SetMat4("P", projection);
        shader->SetMat4("V", view);
        shader->SetVec3("cameraPosition", cameraPosition);
        shader->SetVec3("ambientLightColor", 0.72f, 0.76f, 0.82f);
        shader->SetInt("canisProbeCount",0);shader->SetBool("canisProbeCapture",false);
        shader->SetFloat("ambientLightIntensity", 0.8f);
        shader->SetBool("useDirectionalLight", true);
        shader->SetVec3("directionalLightDirection", -0.45f, -0.8f, -0.35f);
        shader->SetVec3("directionalLightColor", 1.0f, 0.96f, 0.9f);
        shader->SetFloat("directionalLightIntensity", 1.8f);
        shader->SetBool("useDirectionalShadow", false);
        shader->SetInt("pointLightCount", 0);
        shader->SetFloat("TIME", 0.0f);
        shader->SetFloat("specularValue", 0.08f);
        shader->SetFloat("roughnessValue", 0.82f);
        shader->SetFloat("metallicValue", 0.0f);
        shader->SetBool("useSpecularMap", false);
        shader->SetBool("useRoughnessMap", false);
        shader->SetBool("useMetallicMap", false);
        shader->SetBool("useEmissionMap", false);
        shader->SetVec4("emissionColor",Color(1.f));
        shader->SetFloat("emissionIntensity",0.f);
        shader->SetInt("specularMap", 1);
        shader->SetInt("roughnessMap", 2);
        shader->SetInt("metallicMap", 3);

    }

    unsigned int Editor::RenderAnimatorPreview(ModelAsset &model, const ModelAsset::Pose3D &pose,
                                                float yaw, float pitch, float zoom, float aspect)
    {
        if (GraphicsBackend::webGPUOnly) return 0;
        Vector3 low, high;
        if (!model.GetLocalBounds(low,high)) return 0;
        AssetPreviewGLState guard;
        auto *material = AssetManager::GetMaterial("assets/defaults/materials/default.material");
        if (!material || material->shaderId < 0) return 0;
        auto *asset = AssetManager::Get<ShaderAsset>(material->shaderId);
        auto *shader = asset ? asset->GetShader() : nullptr;
        if (!shader) return 0;
        if (!shader->IsLinked()) shader->Link();
        if (!shader->IsLinked()) return 0;

        // This target never enters the browser thumbnail cache. Frame from rest
        // bounds so a walking or gesturing character does not resize each frame.
        auto &target = m_animatorPreviewTarget;
        aspect = std::clamp(aspect,.5f,4.f);
        EnsureRenderTarget(target,int(384*aspect),384);
        if (!target.framebuffer) return 0;
        BeginAssetPreviewTarget(target);
        glDisable(GL_CULL_FACE);
        Matrix4 transform = glm::rotate(Matrix4(1),pitch,Vector3(1,0,0));
        transform = glm::rotate(transform,yaw,Vector3(0,1,0));
        const float extent = std::max(.0001f,glm::length(high-low));
        transform = glm::scale(transform, Vector3(1.72f*std::min(1.f,aspect)*zoom/extent));
        transform = glm::translate(transform,-(low+high)*.5f);
        const Vector3 eye(0,0,3.2f);
        guard.BindSetupVertexArray();
        BindModelStudio(shader,glm::perspective(35.f*DEG2RAD,aspect,.05f,64.f),
                        glm::lookAt(eye,Vector3(0),Vector3(0,1,0)),eye);
        // Keep each primitive's imported albedo texture, tint and normal map.
        model.Draw(*shader,transform,&pose,-1,Color(1.f),nullptr,-1,true,material);
        shader->UnUse();
        return target.colorTexture;
    }

    bool Editor::GetModelPreviewTexture(const std::string &_modelPath, unsigned int &_textureId)
    {
        if (GraphicsBackend::webGPUOnly) return false;
        _textureId = 0;
        MaterialPreviewCacheEntry &cache = m_modelPreviewCache[_modelPath];
        const bool turntable = m_browser && m_browser->spin && m_browser->preview == _modelPath;
        if (turntable) cache.lastSourceCheckSeconds = -1;
        const double nowSeconds = static_cast<double>(Time::TimeSinceLaunch()) / 1000.0;
        if(cache.renderTarget.colorTexture && cache.diskCacheChecked && cache.lastRenderSeconds>=0 &&
           cache.lastSourceCheckSeconds>=0 && nowSeconds-cache.lastSourceCheckSeconds<1.0) {
            _textureId=cache.renderTarget.colorTexture;return true;
        }
        AssetPreviewGLState previewState;

        ModelAsset *model = AssetManager::GetModel(_modelPath);
        MaterialAsset *material = AssetManager::GetMaterial("assets/defaults/materials/default.material");
        if (model == nullptr || material == nullptr || material->shaderId < 0)
            return false;

        ShaderAsset *shaderAsset = AssetManager::Get<ShaderAsset>(material->shaderId);
        if (shaderAsset == nullptr || shaderAsset->GetShader() == nullptr)
            return false;

        Shader *shader = shaderAsset->GetShader();
        if (!shader->IsLinked())
            shader->Link();
        if (!shader->IsLinked())
            return false;

        cache.lastSourceCheckSeconds=nowSeconds;
        std::filesystem::file_time_type sourceWriteTime = GetAssetWriteTime(_modelPath);
        auto binaryPath=std::filesystem::path(_modelPath);binaryPath.replace_extension(".bin");
        sourceWriteTime=std::max(sourceWriteTime,GetAssetWriteTime(binaryPath.string()));
        sourceWriteTime = std::max(
            sourceWriteTime,
            GetMaterialPreviewSourceWriteTime("assets/defaults/materials/default.material", *material));
        const std::filesystem::path cachePath = GetModelPreviewCachePath(_modelPath);

        constexpr int previewSize = 256;
        EnsureRenderTarget(cache.renderTarget, previewSize, previewSize);
        if (cache.renderTarget.framebuffer == 0)
            return false;

        bool shouldPersistRenderedPreview = false;
        if (!cache.diskCacheChecked)
        {
            cache.diskCacheChecked = true;

            std::error_code cacheTimeError = {};
            const std::filesystem::file_time_type cacheWriteTime =
                std::filesystem::last_write_time(cachePath, cacheTimeError);
            if (!cacheTimeError &&
                cacheWriteTime >= sourceWriteTime &&
                LoadPngIntoRenderTarget(cachePath, cache.renderTarget))
            {
                cache.writeTime = sourceWriteTime;
                cache.lastRenderSeconds = nowSeconds;
            }
            else
            {
                shouldPersistRenderedPreview = true;
            }
        }

        const bool sourceChanged = cache.writeTime != sourceWriteTime;
        shouldPersistRenderedPreview |= sourceChanged;
        if (cache.lastRenderSeconds >= 0.0 && !sourceChanged && !turntable)
        {
            _textureId = cache.renderTarget.colorTexture;
            return true;
        }

        Vector3 minBounds(-0.5f);
        Vector3 maxBounds(0.5f);
        if (!model->GetLocalBounds(minBounds, maxBounds))
            return false;

        BeginAssetPreviewTarget(cache.renderTarget);
        glDisable(GL_CULL_FACE);

        const Vector3 center = (minBounds + maxBounds) * 0.5f;
        const Vector3 boundsSize = glm::max(maxBounds - minBounds, Vector3(0.001f));
        const float maxDimension = std::max(boundsSize.x, std::max(boundsSize.y, boundsSize.z));
        const float fitScale = (maxDimension > 0.0001f) ? (1.75f / maxDimension) : 1.0f;

        Matrix4 modelMatrix(1.0f);
        modelMatrix = glm::rotate(modelMatrix, DEG2RAD * -18.0f, Vector3(1.0f, 0.0f, 0.0f));
        modelMatrix = glm::rotate(modelMatrix, DEG2RAD * 32.0f + (turntable ? float(ImGui::GetTime()) : 0.0f), Vector3(0.0f, 1.0f, 0.0f));
        modelMatrix = glm::scale(modelMatrix, Vector3(fitScale));
        modelMatrix = glm::translate(modelMatrix, -center);

        const Vector3 cameraPosition(0.0f, 0.08f, 3.15f);
        const Matrix4 projection = glm::perspective(DEG2RAD * 35.0f, 1.0f, 0.05f, 64.0f);
        const Matrix4 view = glm::lookAt(cameraPosition, Vector3(0.0f), Vector3(0.0f, 1.0f, 0.0f));

        previewState.BindSetupVertexArray();
        BindModelStudio(shader,projection,view,cameraPosition);
        const Color previewColor(0.88f, 0.9f, 0.94f, 1.0f);
        ModelAsset::Pose3D pose;
        const bool animated = turntable && model->GetAnimationCount() > 0 &&
            model->UpdateAnimation(pose, 0, static_cast<float>(ImGui::GetTime()));
        model->Draw(*shader, modelMatrix, animated ? &pose : nullptr, material->albedoId, previewColor, nullptr, -1, true, material);
        shader->UnUse();

        if (!turntable && shouldPersistRenderedPreview &&
            !WriteFramebufferToPng(
                cache.renderTarget.framebuffer,
                cache.renderTarget.width,
                cache.renderTarget.height,
                cachePath, m_browser ? &m_browser->encoding : nullptr))
        {
            Debug::Warning("Failed to cache model preview '%s'.", cachePath.string().c_str());
        }

        cache.writeTime = sourceWriteTime;
        cache.lastRenderSeconds = nowSeconds;
        _textureId = cache.renderTarget.colorTexture;
        return _textureId != 0;
    }

    bool Editor::GetScenePreviewTexture(
        const std::string &_scenePath,
        uint64_t &_textureId,
        int &_width,
        int &_height)
    {
        _textureId = 0;
        _width = 1;
        _height = 1;

        const std::filesystem::path cachePath = GetScenePreviewCachePath(_scenePath);
        std::error_code writeTimeError = {};
        const std::filesystem::file_time_type writeTime =
            std::filesystem::last_write_time(cachePath, writeTimeError);
        if (writeTimeError)
            return false;

        ScenePreviewCacheEntry &cache = m_scenePreviewCache[_scenePath];
        if (!cache.image || cache.writeTime != writeTime)
        {
            int width = 0, height = 0;
            stbi_set_flip_vertically_on_load(false);
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load(cachePath.string().c_str(), &width, &height, nullptr, 4), stbi_image_free);
            if (!pixels)
                return false;

            const auto replacement = EditorGraphics::CreateImage(width, height, pixels.get());
            EditorGraphics::ReleaseImage(cache.image);
            cache.image = replacement;
            cache.width = width;
            cache.height = height;
            cache.writeTime = writeTime;
        }

        _textureId = cache.image;
        _width = cache.width;
        _height = cache.height;
        return _textureId != 0;
    }

    void Editor::DestroyAssetPreviewCache()
    {
#ifdef CANIS_WEBGPU_PREVIEW
        while (!Studio::thumbnails.empty()) Studio::discard(Studio::thumbnails.begin()->first);
#endif
        for (auto &entry : m_materialPreviewCache)
            DestroyRenderTarget(entry.second.renderTarget);
        m_materialPreviewCache.clear();

        for (auto &entry : m_modelPreviewCache)
            DestroyRenderTarget(entry.second.renderTarget);
        m_modelPreviewCache.clear();

        for (auto &entry : m_scenePreviewCache)
            EditorGraphics::ReleaseImage(entry.second.image);
        m_scenePreviewCache.clear();
    }

    bool Editor::DrawAssetPreviewCard(
        const std::string &_assetPath,
        const std::string &_displayName,
        MetaFileAsset *_meta,
        const bool _selected,
        const float _cardWidth,
        const float _cardHeight)
    {
        ImGui::PushID(_assetPath.c_str());
        const bool clicked = ImGui::InvisibleButton("##AssetCard", ImVec2(_cardWidth, _cardHeight));
        const bool hovered = ImGui::IsItemHovered();
        const bool visible = ImGui::IsItemVisible();
        const ImVec2 cardMin = ImGui::GetItemRectMin();
        const ImVec2 cardMax = ImGui::GetItemRectMax();
        ImDrawList *drawList = ImGui::GetWindowDrawList();

        const ImU32 cardColor = ImGui::GetColorU32(
            _selected ? ImGuiCol_HeaderActive : (hovered ? ImGuiCol_HeaderHovered : ImGuiCol_FrameBg));
        const ImU32 borderColor = ImGui::GetColorU32(
            _selected ? ImGuiCol_SliderGrabActive : ImGuiCol_Border);
        drawList->AddRectFilled(cardMin, cardMax, cardColor, 5.0f);
        drawList->AddRect(cardMin, cardMax, borderColor, 5.0f, 0, _selected ? 2.0f : 1.0f);

        const float padding = 7.0f;
        const float labelHeight = ImGui::GetTextLineHeightWithSpacing() * 1.55f;
        const ImVec2 previewMin(cardMin.x + padding, cardMin.y + padding);
        const ImVec2 previewMax(cardMax.x - padding, cardMax.y - labelHeight - padding);
        drawList->AddRectFilled(previewMin, previewMax, IM_COL32(14, 18, 25, 255), 3.0f);

        uint64_t textureId = 0;
        bool flipVertically = false;
        int sourceWidth = 1;
        int sourceHeight = 1;
        if (visible && _meta != nullptr && _meta->type == MetaFileAsset::FileType::TEXTURE)
        {
            if (TextureAsset *textureAsset = AssetManager::GetTexture(_assetPath))
            {
                const GLTexture texture = textureAsset->GetGLTexture();
                textureId = texture.id;
                sourceWidth = std::max(texture.width, 1);
                sourceHeight = std::max(texture.height, 1);
            }
        }
        else if (visible && _meta != nullptr && _meta->type == MetaFileAsset::FileType::MATERIAL)
        {
            auto &cache = m_materialPreviewCache[_assetPath];
            if (visible && m_browser)
            {
                m_browser->visible.push_back(_assetPath);
                if (cache.lastRenderSeconds < 0 && m_browser->decodingPath != _assetPath && !m_browser->failed.contains(_assetPath))
                    m_browser->queue.push(_assetPath);
            }
            if (cache.lastRenderSeconds >= 0) textureId = cache.renderTarget.colorTexture;
            flipVertically = true;
#ifdef CANIS_WEBGPU_PREVIEW
            if (auto it = Studio::thumbnails.find(_assetPath); it != Studio::thumbnails.end())
            {
                textureId = it->second;
                flipVertically = false;
            }
#endif
        }
        else if (visible && _meta != nullptr && _meta->type == MetaFileAsset::FileType::MODEL)
        {
            auto &cache = m_modelPreviewCache[_assetPath];
            if (visible && m_browser)
            {
                m_browser->visible.push_back(_assetPath);
                if (cache.lastRenderSeconds < 0 && m_browser->decodingPath != _assetPath && !m_browser->failed.contains(_assetPath))
                    m_browser->queue.push(_assetPath);
            }
            if (cache.lastRenderSeconds >= 0) textureId = cache.renderTarget.colorTexture;
            flipVertically = true;
#ifdef CANIS_WEBGPU_PREVIEW
            if (auto it = Studio::thumbnails.find(_assetPath); it != Studio::thumbnails.end())
            {
                textureId = it->second;
                flipVertically = false;
            }
#endif
#ifdef CANIS_WEBGPU_PREVIEW
            if (m_browser && m_browser->spin && m_browser->preview == _assetPath && EditorGraphics::UsesWebGPU())
            {
                if (auto view = Studio::asset(Studio::Turntable, _assetPath, true))
                {
                    textureId = view;
                    flipVertically = false;
                }
            }
#endif
        }
        else if (visible && _meta != nullptr && _meta->type == MetaFileAsset::FileType::SCENE)
        {
            (void)GetScenePreviewTexture(
                _assetPath,
                textureId,
                sourceWidth,
                sourceHeight);
        }

        if (textureId != 0)
        {
            const float availableWidth = std::max(previewMax.x - previewMin.x, 1.0f);
            const float availableHeight = std::max(previewMax.y - previewMin.y, 1.0f);
            const float scale = std::min(
                availableWidth / static_cast<float>(sourceWidth),
                availableHeight / static_cast<float>(sourceHeight));
            const ImVec2 imageSize(
                static_cast<float>(sourceWidth) * scale,
                static_cast<float>(sourceHeight) * scale);
            const ImVec2 imageMin(
                previewMin.x + (availableWidth - imageSize.x) * 0.5f,
                previewMin.y + (availableHeight - imageSize.y) * 0.5f);
            const ImVec2 imageMax(imageMin.x + imageSize.x, imageMin.y + imageSize.y);
            drawList->AddImage(
                ImTextureID(textureId),
                imageMin,
                imageMax,
                flipVertically ? ImVec2(0.0f, 1.0f) : ImVec2(0.0f, 0.0f),
                flipVertically ? ImVec2(1.0f, 0.0f) : ImVec2(1.0f, 1.0f));
        }
        else
        {
            const ImU32 typeColors[] =
            {
                IM_COL32(102, 116, 145, 255),
                IM_COL32(122, 100, 190, 255),
                IM_COL32(122, 100, 190, 255),
                IM_COL32(54, 160, 132, 255),
                IM_COL32(67, 145, 198, 255),
                IM_COL32(66, 129, 191, 255),
                IM_COL32(204, 142, 64, 255),
                IM_COL32(204, 142, 64, 255),
                IM_COL32(205, 103, 127, 255),
                IM_COL32(75, 151, 195, 255),
                IM_COL32(184, 119, 72, 255),
                IM_COL32(88, 142, 184, 255),
                IM_COL32(164, 104, 193, 255),
                IM_COL32(104, 164, 206, 255),
            };
            const int typeIndex = (_meta != nullptr) ? static_cast<int>(_meta->type) : 0;
            const int safeIndex = std::clamp(typeIndex, 0, static_cast<int>(std::size(typeColors)) - 1);
            const ImVec2 center(
                (previewMin.x + previewMax.x) * 0.5f,
                (previewMin.y + previewMax.y) * 0.5f);
            const float radius = std::max(12.0f, std::min(previewMax.x - previewMin.x, previewMax.y - previewMin.y) * 0.28f);
            drawList->AddCircleFilled(center, radius, typeColors[safeIndex], 32);

            std::string extension = std::filesystem::path(_assetPath).extension().string();
            if (!extension.empty() && extension.front() == '.')
                extension.erase(extension.begin());
            std::transform(extension.begin(), extension.end(), extension.begin(), [](const unsigned char c) { return static_cast<char>(std::toupper(c)); });
            if (extension.size() > 6)
                extension.resize(6);
            const ImVec2 typeTextSize = ImGui::CalcTextSize(extension.c_str());
            drawList->AddText(
                ImVec2(center.x - typeTextSize.x * 0.5f, center.y - typeTextSize.y * 0.5f),
                IM_COL32(244, 247, 252, 255),
                extension.c_str());
        }

        const std::string label = std::filesystem::path(_displayName).stem().string();
        const ImVec2 labelMin(cardMin.x + padding, previewMax.y + 5.0f);
        const ImVec2 labelMax(cardMax.x - padding, cardMax.y - 3.0f);
        const ImVec4 labelClipRect(labelMin.x, labelMin.y, labelMax.x, labelMax.y);
        drawList->AddText(
            nullptr,
            0.0f,
            labelMin,
            ImGui::GetColorU32(ImGuiCol_Text),
            label.c_str(),
            nullptr,
            std::max(labelMax.x - labelMin.x, 1.0f),
            &labelClipRect);

        ImGui::PopID();
        return clicked;
    }

    void Editor::SyncAssetSelection()
    {
        // Other editor tools can focus an asset or clear asset focus directly.
        if (m_selectedAssetPath.empty())
        {
            m_selectedAssetPaths.clear();
            m_assetSelectionAnchor.clear();
        }
        else if (std::find(m_selectedAssetPaths.begin(), m_selectedAssetPaths.end(), m_selectedAssetPath) == m_selectedAssetPaths.end())
        {
            m_selectedAssetPaths = {m_selectedAssetPath};
            m_assetSelectionAnchor = m_selectedAssetPath;
        }
    }

    void Editor::SelectAsset(const std::string &path, bool toggle, bool range)
    {
        if (path.ends_with("/material.json")) OpenMaterialDesigner(path);
        if (path.ends_with(".vfxgraph")) OpenVfxGraph(path);
        if (path.ends_with(".dialoggraph")) OpenDialogGraph(path);
        SyncAssetSelection();
        const auto anchor = std::find(m_visibleAssetPaths.begin(), m_visibleAssetPaths.end(), m_assetSelectionAnchor);
        const auto target = std::find(m_visibleAssetPaths.begin(), m_visibleAssetPaths.end(), path);
        if (range && anchor != m_visibleAssetPaths.end() && target != m_visibleAssetPaths.end())
        {
            if (!toggle) m_selectedAssetPaths.clear();
            for (auto item = std::min(anchor, target); item <= std::max(anchor, target); ++item)
                if (std::find(m_selectedAssetPaths.begin(), m_selectedAssetPaths.end(), *item) == m_selectedAssetPaths.end())
                    m_selectedAssetPaths.push_back(*item);
        }
        else
        {
            if (!toggle) m_selectedAssetPaths.clear();
            auto item = std::find(m_selectedAssetPaths.begin(), m_selectedAssetPaths.end(), path);
            if (toggle && item != m_selectedAssetPaths.end()) m_selectedAssetPaths.erase(item);
            else m_selectedAssetPaths.push_back(path);
            m_assetSelectionAnchor = path;
        }
        m_selectedAssetPath = std::find(m_selectedAssetPaths.begin(), m_selectedAssetPaths.end(), path) != m_selectedAssetPaths.end()
            ? path : m_selectedAssetPaths.empty() ? std::string{} : m_selectedAssetPaths.back();
    }

#include "AssetBrowserUpdate.inl"

    void Editor::DrawScriptDirectoryRecursive(const std::filesystem::path &_includeRoot, const std::filesystem::path &_currentDir, const std::filesystem::path &_sourceRoot)
    {
        namespace fs = std::filesystem;

        std::vector<fs::directory_entry> entries = {};
        for (const auto &entry : fs::directory_iterator(_currentDir))
            entries.push_back(entry);

        std::sort(entries.begin(), entries.end(), CompareDirectoryEntries);

        for (const auto &entry : entries)
        {
            if (ShouldHideScriptBrowserEntry(entry.path()))
                continue;

            const std::string name = entry.path().filename().string();

            if (entry.is_directory())
            {
                const std::string fullPath = entry.path().string();
                const bool isRenamingThis = m_isRenamingScriptFolder && (m_scriptFolderRenamingPath == fullPath);
                if (isRenamingThis)
                {
                    ImGui::PushID(fullPath.c_str());
                    ImGui::SetNextItemWidth(-1.0f);

                    ImGuiInputTextFlags flags =
                        ImGuiInputTextFlags_EnterReturnsTrue |
                        ImGuiInputTextFlags_CharsNoBlank |
                        ImGuiInputTextFlags_CallbackAlways;

                    if (m_focusScriptFolderRenameInput)
                        ImGui::SetKeyboardFocusHere();

                    if (ImGui::InputText("##rename_script_folder", m_scriptFolderRenameBuffer, sizeof(m_scriptFolderRenameBuffer), flags, PlaceRenameCursorAtEnd, &m_focusScriptFolderRenameInput))
                        CommitScriptFolderRename(_includeRoot, _sourceRoot);

                    if (!m_scriptFolderRenameError.empty())
                        ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", m_scriptFolderRenameError.c_str());

                    if (!ImGui::IsItemActive() &&
                        (ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1)))
                    {
                        m_isRenamingScriptFolder = false;
                        m_focusScriptFolderRenameInput = false;
                        m_scriptFolderRenameError.clear();
                        m_scriptFolderRenamingPath.clear();
                    }

                    ImGui::PopID();
                    continue;
                }

                const ImGuiTreeNodeFlags nodeFlags =
                    ImGuiTreeNodeFlags_OpenOnArrow |
                    ImGuiTreeNodeFlags_SpanAvailWidth;
                const bool open = ImGui::TreeNodeEx(entry.path().string().c_str(), nodeFlags, "%s", name.c_str());

                if (ImGui::BeginPopupContextItem())
                {
                        if (entry.path().extension() == ".cs" && ImGui::MenuItem("Open in Script Editor")) OpenScriptDocument(entry.path());
                    if (ImGui::MenuItem("Rename Folder"))
                    {
                        m_isRenamingScriptFolder = true;
                        m_scriptFolderRenamingPath = fullPath;
                        m_scriptFolderRenameError.clear();
                        m_focusScriptFolderRenameInput = true;

                        std::snprintf(m_scriptFolderRenameBuffer, sizeof(m_scriptFolderRenameBuffer), "%s", name.c_str());
                    }

                    if (ImGui::MenuItem("Create Folder"))
                    {
                        const fs::path includeFolderPath = MakeUniqueDirectoryPath(entry.path(), "NewFolder");
                        const fs::path sourceFolderPath = _sourceRoot / fs::relative(includeFolderPath, _includeRoot);

                        std::error_code includeEc;
                        fs::create_directories(includeFolderPath, includeEc);
                        if (includeEc)
                        {
                            Debug::Warning("Failed to create script folder '%s': %s", includeFolderPath.string().c_str(), includeEc.message().c_str());
                        }
                        else
                        {
                            std::error_code sourceEc;
                            fs::create_directories(sourceFolderPath, sourceEc);
                            if (sourceEc)
                                Debug::Warning("Failed to create matching source folder '%s': %s", sourceFolderPath.string().c_str(), sourceEc.message().c_str());
                        }
                    }

                    if (ImGui::MenuItem("Create Script"))
                    {
                        m_scriptCreateTargetDir = entry.path().string();
                        std::snprintf(m_scriptCreateNameBuffer, sizeof(m_scriptCreateNameBuffer), "%s", "NewScript");
                        m_scriptCreateError.clear();
                        m_focusScriptCreateNameInput = true;
                        m_openScriptCreatePopup = true;
                    }

                    ImGui::EndPopup();
                }

                if (open)
                {
                    DrawScriptDirectoryRecursive(_includeRoot, entry.path(), _sourceRoot);
                    ImGui::TreePop();
                }
            }
            else if (entry.is_regular_file())
            {
                const std::string fullPath = entry.path().string();
                const bool selected = (m_selectedScriptPath == fullPath);
                if (ImGui::Selectable(name.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns))
                    m_selectedScriptPath = fullPath;

                bool deleteScript = false;
                if (ImGui::BeginPopupContextItem())
                {
                    if (ImGui::MenuItem("Open in Script Editor")) OpenScriptDocument(entry.path());
                    if (ImGui::MenuItem("Open in VS Code")) OpenInVSCode(fullPath);
                    const bool hasOpenDocument = std::any_of(m_scriptDocuments.begin(), m_scriptDocuments.end(),
                        [&](const auto& doc) { return doc.path == fs::absolute(entry.path()).lexically_normal() ||
                            doc.path == fs::absolute(GetPairedScriptPath(_includeRoot, _sourceRoot, entry.path())).lexically_normal(); });
                    if (ImGui::MenuItem("Delete (close script tabs first)", nullptr, false, !hasOpenDocument))
                        deleteScript = true;

                    ImGui::EndPopup();
                }

                if (deleteScript)
                {
                    std::string deleteError = "";
                    if (DeleteScriptPair(_includeRoot, _sourceRoot, entry.path(), deleteError))
                    {
                        if (m_selectedScriptPath == fullPath)
                            m_selectedScriptPath.clear();
                    }
                    else
                    {
                        Debug::Warning("Failed to delete script '%s': %s", fullPath.c_str(), deleteError.c_str());
                    }

                    continue;
                }

                if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    m_selectedScriptPath = fullPath;
                    OpenScriptDocument(fullPath);

                    const fs::path pairedPath = GetPairedScriptPath(_includeRoot, _sourceRoot, entry.path());
                    if (!pairedPath.empty() && pairedPath != entry.path() && fs::exists(pairedPath))
                        OpenScriptDocument(pairedPath);
                }
            }
        }
    }

    void Editor::DrawScriptsPanel()
    {
        namespace fs = std::filesystem;

        if (!m_panelMaximizer.Begin("Scripts", &m_showScriptsPanel))
        {
            ImGui::End();
            return;
        }

        const fs::path gameCodeRoot = FindGameCodeRoot();
        if (gameCodeRoot.empty())
        {
            ImGui::TextDisabled("Unable to locate game/include and game/src.");
            ImGui::End();
            return;
        }

        const fs::path includeRoot = gameCodeRoot / "game" / "include";
        const fs::path sourceRoot = gameCodeRoot / "game" / "src";

        {
            ScopedEditorFont treeFont(EditorUI::BodySize);
            DrawScriptDirectoryRecursive(includeRoot, includeRoot, sourceRoot);
        }

        if (ImGui::BeginPopupContextWindow("scripts_root_ctx", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
        {
            if (ImGui::MenuItem("Create Folder"))
            {
                const fs::path includeFolderPath = MakeUniqueDirectoryPath(includeRoot, "NewFolder");
                const fs::path sourceFolderPath = sourceRoot / fs::relative(includeFolderPath, includeRoot);

                std::error_code includeEc;
                fs::create_directories(includeFolderPath, includeEc);
                if (includeEc)
                {
                    Debug::Warning("Failed to create script folder '%s': %s", includeFolderPath.string().c_str(), includeEc.message().c_str());
                }
                else
                {
                    std::error_code sourceEc;
                    fs::create_directories(sourceFolderPath, sourceEc);
                    if (sourceEc)
                        Debug::Warning("Failed to create matching source folder '%s': %s", sourceFolderPath.string().c_str(), sourceEc.message().c_str());
                }
            }

            if (ImGui::MenuItem("Create Script"))
            {
                m_scriptCreateTargetDir = includeRoot.string();
                std::snprintf(m_scriptCreateNameBuffer, sizeof(m_scriptCreateNameBuffer), "%s", "NewScript");
                m_scriptCreateError.clear();
                m_focusScriptCreateNameInput = true;
                m_openScriptCreatePopup = true;
            }

            ImGui::EndPopup();
        }

        if (m_openScriptCreatePopup)
        {
            ImGui::OpenPopup("Create Script");
            m_openScriptCreatePopup = false;
        }

        if (ImGui::BeginPopupModal("Create Script", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted("Choose content type and enter a class name.");
            ImGui::Separator();

            ImGui::Combo("Script Type", &m_scriptCreateTypeSelection, kGameScriptTypeLabels, IM_ARRAYSIZE(kGameScriptTypeLabels));
            if (m_focusScriptCreateNameInput)
            {
                ImGui::SetKeyboardFocusHere();
                m_focusScriptCreateNameInput = false;
            }

            const bool submitByEnter = ImGui::InputTextWithHint(
                "Script Name",
                "Example: PlayerController",
                m_scriptCreateNameBuffer,
                sizeof(m_scriptCreateNameBuffer),
                ImGuiInputTextFlags_EnterReturnsTrue);

            if (!m_scriptCreateError.empty())
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.35f, 1.0f), "%s", m_scriptCreateError.c_str());

            const bool clickedCreate = ImGui::Button("Create");
            const bool shouldCreate = clickedCreate || submitByEnter;
            if (shouldCreate)
            {
                const std::string scriptName = std::string(m_scriptCreateNameBuffer);
                if (!IsValidCppIdentifier(scriptName))
                {
                    m_scriptCreateError = "Script name must be a valid C++ identifier.";
                }
                else
                {
                    fs::path targetDir = includeRoot;
                    if (!m_scriptCreateTargetDir.empty())
                        targetDir = fs::path(m_scriptCreateTargetDir);

                    std::error_code dirEc;
                    if (!fs::is_directory(targetDir, dirEc))
                        targetDir = includeRoot;

                    std::error_code relativeEc;
                    const fs::path relativeDir = fs::relative(targetDir, includeRoot, relativeEc);
                    std::string scriptTarget = scriptName;
                    if (!relativeEc && !relativeDir.empty() && relativeDir != ".")
                        scriptTarget = (relativeDir / scriptName).generic_string();

                    std::string createdHeaderPath = "";
                    std::string createdSourcePath = "";
                    std::string error = "";
                    const GameScriptType selectedType = GetGameScriptTypeFromSelection(m_scriptCreateTypeSelection);
                    if (CreateGameScriptFiles(gameCodeRoot, scriptTarget, selectedType, {}, false, createdHeaderPath, createdSourcePath, error))
                    {
                        m_selectedScriptPath = createdHeaderPath;
                        m_scriptsNeedBuild = true;
                        OpenScriptDocument(createdHeaderPath);
                        OpenScriptDocument(createdSourcePath);
                        m_scriptCreateError.clear();
                        m_scriptCreateTargetDir.clear();
                        ImGui::CloseCurrentPopup();
                    }
                    else
                    {
                        m_scriptCreateError = error.empty() ? "Failed to create script files." : error;
                    }
                }
            }

            ImGui::SameLine();
            if (ImGui::Button("Cancel"))
            {
                m_scriptCreateError.clear();
                m_scriptCreateTargetDir.clear();
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        ImGui::End();
    }

    void Editor::AcceptHierarchyPrefabDrop(const std::filesystem::path &_folderPath)
    {
        const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(
            "ENTITY_DRAG", ImGuiDragDropFlags_AcceptBeforeDelivery);
        if (payload == nullptr || payload->DataSize != sizeof(Canis::UUID))
            return;

        if (m_scene == nullptr || m_mode != EditorMode::EDIT)
        {
            ImGui::SetTooltip("Stop Play mode to create a prefab.");
            return;
        }
        const Canis::UUID uuid = *static_cast<const Canis::UUID *>(payload->Data);
        Canis::Entity *entity = m_scene->GetEntityWithUUID(uuid);
        if (entity == nullptr)
            return;

        ImGui::SetTooltip("Create prefab: %s\nFolder: %s\nIncludes all children; existing files are kept.",
                          entity->GetName().c_str(), _folderPath.generic_string().c_str());
        if (!payload->IsDelivery())
            return;

        FinishMeshOperation(false);
        const auto before = CaptureSceneHistoryState();
        std::string prefabPath;
        try
        {
            if (!ExportHierarchyEntityToPrefabAsset(*m_scene, *entity, _folderPath, prefabPath))
            {
                m_prefabDropStatus = "Could not create prefab in " + _folderPath.generic_string();
                Debug::Warning("%s", m_prefabDropStatus.c_str());
                return;
            }
            const SceneAssetHandle handle = MakeSceneAssetHandleFromPath(prefabPath);
            AssignPrefabInstanceMetadata(entity, handle, entity);
            AssignPrefabHandle(entity, handle);
            CommitSceneHistoryImmediateChange(before);
            m_selectedAssetPath = prefabPath;
            m_prefabDropStatus = "Created prefab: " + prefabPath;
        }
        catch (const std::exception &error)
        {
            m_prefabDropStatus = "Prefab creation failed: " + std::string(error.what());
            Debug::Warning("%s", m_prefabDropStatus.c_str());
        }
    }

#include "AssetBrowserPanel.inl"

    void Editor::DrawSystemPanel()
    {
        if (m_panelMaximizer.Begin("Profiler###Systems", &m_showSystemsPanel))
            Profiler::DrawPanel();
        ImGui::End();
    }

    void Editor::DrawConsolePanel()
    {
        Profiler::Scope timing("Editor console",Profiler::Category::Editor);
        if (!m_panelMaximizer.Begin("Canis Console", &m_showConsolePanel))
        {
            ImGui::End();
            return;
        }

        const std::vector<Canis::Debug::LogEntry> entries = Canis::Debug::GetEntries();
        const std::string lowerSearch = NormalizeAssetSearchQuery(m_consoleSearch);

        // Log rows and source paths are immutable. Rebuild on new/trimmed logs
        // or filter changes instead of doing filesystem work every render frame.
        struct ConsoleCache {
            uint64_t first=0, last=0, diagnosticRevision=0;
            std::string search, directory;
            unsigned flags=~0u;
            int logCount=0, warningCount=0, errorCount=0, fatalCount=0, matchedEntryCount=0;
            std::vector<ConsoleDisplayEntry> rows;
        };
        static ConsoleCache cache;
        const uint64_t first=entries.empty()?0:entries.front().id;
        const uint64_t last=entries.empty()?0:entries.back().id;
        const unsigned flags=unsigned(m_consoleShowLogs) | (unsigned(m_consoleShowWarnings)<<1) |
            (unsigned(m_consoleShowErrors)<<2) | (unsigned(m_consoleShowFatal)<<3) |
            (unsigned(m_consoleCollapseDuplicates)<<4);
        const auto directory=std::filesystem::current_path().generic_string();
        static std::string sourceDirectory;
        static std::unordered_map<std::string,std::pair<std::string,std::string>> sourcePaths;
        if(sourceDirectory!=directory) { sourcePaths.clear(); sourceDirectory=directory; }
        const bool diagnosticsChanged = cache.diagnosticRevision != m_scriptWorkspace.diagnosticRevision;
        if(diagnosticsChanged || cache.first!=first || cache.last!=last || cache.search!=lowerSearch ||
           cache.flags!=flags || cache.directory!=directory) {
            cache={.first=first,.last=last,.diagnosticRevision=m_scriptWorkspace.diagnosticRevision,
                   .search=lowerSearch,.directory=directory,.flags=flags};
            auto &logCount=cache.logCount, &warningCount=cache.warningCount,
                 &errorCount=cache.errorCount, &fatalCount=cache.fatalCount,
                 &matchedEntryCount=cache.matchedEntryCount;
            auto &displayEntries=cache.rows;
            auto append = [&](const Canis::Debug::LogEntry &entry, int scriptColumn) {
                switch (entry.level)
                {
                    case Canis::Debug::LogLevel::Warning: ++warningCount; break;
                    case Canis::Debug::LogLevel::Error: ++errorCount; break;
                    case Canis::Debug::LogLevel::Fatal: ++fatalCount; break;
                    case Canis::Debug::LogLevel::Log:
                    default: ++logCount; break;
                }

                if (ConsoleLogLevelEnabled(entry.level, m_consoleShowLogs, m_consoleShowWarnings, m_consoleShowErrors, m_consoleShowFatal) &&
                    ConsoleEntryMatchesSearch(entry, lowerSearch))
                {
                    ++matchedEntryCount;

                    if (m_consoleCollapseDuplicates)
                    {
                        auto duplicate = std::find_if(displayEntries.begin(), displayEntries.end(), [&entry, scriptColumn](const ConsoleDisplayEntry &_displayEntry)
                        {
                            return scriptColumn == _displayEntry.scriptColumn && ConsoleEntriesAreDuplicates(_displayEntry.entry, entry);
                        });

                        if (duplicate != displayEntries.end())
                        {
                            ++duplicate->count;
                            return;
                        }
                    }

                    auto [source, inserted]=sourcePaths.try_emplace(entry.file);
                    if(inserted) {
                        auto location=entry;location.line=0;
                        source->second={MakeConsoleOpenTarget(location),MakeConsoleSourceDisplayPath(entry.file)};
                    }
                    auto target=source->second.first;
                    if(!target.empty() && entry.line>0)target+=":"+std::to_string(entry.line);
                    displayEntries.push_back(ConsoleDisplayEntry{ .entry = entry, .count = 1,
                        .openTarget = std::move(target), .displayPath = source->second.second, .scriptColumn = scriptColumn });
                }
            };
            for (const auto &entry : entries) append(entry, 0);
            // Overlay current compiler results instead of writing transient
            // diagnostics to the permanent log on every language-service reply.
            uint64_t scriptId = UINT64_MAX;
            auto appendIssue = [&](const ScriptEditing::Diagnostic &issue, const char *prefix) {
                using Level = Canis::Debug::LogLevel;
                auto level = issue.severity == 1 ? Level::Error : issue.severity == 2 ? Level::Warning : Level::Log;
                append({scriptId--, level, prefix + issue.message, issue.path, issue.line}, std::max(1, issue.column));
            };
            for (const auto &issue : m_scriptWorkspace.Issues())
                appendIssue(issue.diagnostic, !issue.build ? "[Script] " : issue.live ? "[Script] [Build] " : "[Build] ");
        }
        const auto &displayEntries=cache.rows;
        const int visibleCount=static_cast<int>(displayEntries.size());
        const int logCount=cache.logCount, warningCount=cache.warningCount, errorCount=cache.errorCount,
                  fatalCount=cache.fatalCount, matchedEntryCount=cache.matchedEntryCount;

        // Keep the log body visible even in a shallow bottom dock.
        const bool narrow = ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 40;
        const float reserved = EditorUI::TrailingButtonWidth("Clear Logs") +
            EditorUI::TrailingButtonWidth("Filters") + ImGui::GetFrameHeight() +
            2 * ImGui::GetStyle().ItemSpacing.x;
        EditorUI::PropertyWidth(reserved + (narrow ? 0 : ImGui::GetFontSize() * 15));
        ImGui::InputTextWithHint("##ConsoleSearch", "Search logs...", &m_consoleSearch);
        ImGui::SameLine();
        ImGui::BeginDisabled(lowerSearch.empty());
        if (EditorUI::Tool(EditorUI::Icon::Clear, "Clear Search", nullptr, true))
            m_consoleSearch.clear();
        ImGui::EndDisabled();

        ImGui::SameLine();
        const bool filtered = !m_consoleShowLogs || !m_consoleShowWarnings || !m_consoleShowErrors || !m_consoleShowFatal;
        if (filtered) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
        if (ImGui::Button("Filters")) ImGui::OpenPopup("ConsoleFilters");
        if (filtered) ImGui::PopStyleColor();
        if (ImGui::BeginPopup("ConsoleFilters"))
        {
            ImGui::Checkbox(("Log (" + std::to_string(logCount) + ")###ConsoleLog").c_str(), &m_consoleShowLogs);
            ImGui::Checkbox(("Warning (" + std::to_string(warningCount) + ")###ConsoleWarning").c_str(), &m_consoleShowWarnings);
            ImGui::Checkbox(("Error (" + std::to_string(errorCount) + ")###ConsoleError").c_str(), &m_consoleShowErrors);
            ImGui::Checkbox(("Fatal (" + std::to_string(fatalCount) + ")###ConsoleFatal").c_str(), &m_consoleShowFatal);
            ImGui::Separator();
            ImGui::Checkbox("Auto-scroll", &m_consoleAutoScroll);
            ImGui::Checkbox("Collapse duplicates", &m_consoleCollapseDuplicates);
            ImGui::TextDisabled("%d rows / %d matching / %zu total", visibleCount, matchedEntryCount, entries.size());
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Clear Logs"))
        {
            Canis::Debug::ClearEntries();
            m_consoleLastEntryId = 0u;
        }
        if (!narrow)
        {
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("Logs %d   Warnings %d   Errors %d", logCount, warningCount, errorCount + fatalCount);
        }

        const uint64_t newestEntryId = entries.empty() ? 0u : entries.back().id;
        const bool hasNewEntries = newestEntryId != 0u && newestEntryId != m_consoleLastEntryId;

        ImGui::BeginChild("##ConsoleLogBody", ImVec2(0.0f, 0.0f), false, ImGuiWindowFlags_HorizontalScrollbar);
        if (ImGui::BeginTable(
            "ConsoleLogTable",
            5,
            ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX))
        {
            ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 84.0f);
            ImGui::TableSetupColumn("Count", ImGuiTableColumnFlags_WidthFixed, 64.0f);
            ImGui::TableSetupColumn("Message", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("File", ImGuiTableColumnFlags_WidthFixed, 220.0f);
            ImGui::TableSetupColumn("Line", ImGuiTableColumnFlags_WidthFixed, 64.0f);
            ImGui::TableHeadersRow();

            for (const ConsoleDisplayEntry &displayEntry : displayEntries)
            {
                const Canis::Debug::LogEntry &entry = displayEntry.entry;

                const auto &openTarget = displayEntry.openTarget;
                const auto &displayPath = displayEntry.displayPath;
                const bool canOpenSource = displayEntry.scriptColumn > 0 || !openTarget.empty();

                ImGui::PushID(static_cast<int>(entry.id));
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);

                ImGui::PushStyleColor(ImGuiCol_Text, ConsoleLogLevelColor(entry.level));
                const bool rowClicked = ImGui::Selectable(
                    Canis::Debug::LogLevelName(entry.level),
                    false,
                    ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap);
                ImGui::PopStyleColor();

                if (rowClicked && canOpenSource)
                {
                    if (displayEntry.scriptColumn || std::filesystem::path(entry.file).extension() == ".cs")
                        OpenScriptDocument(entry.file, entry.line, std::max(1, displayEntry.scriptColumn));
                    else OpenInVSCode(openTarget);
                }

                if (ImGui::IsItemHovered())
                {
                    if (canOpenSource)
                        ImGui::SetTooltip("%s\n%s", entry.message.c_str(), openTarget.c_str());
                    else
                    ImGui::SetTooltip("%s", entry.message.c_str());
                }

                ImGui::TableSetColumnIndex(1);
                if (displayEntry.count > 1)
                    ImGui::Text("x%d", displayEntry.count);
                else
                    ImGui::TextUnformatted("1");

                ImGui::TableSetColumnIndex(2);
                ImGui::TextUnformatted(entry.message.c_str());

                ImGui::TableSetColumnIndex(3);
                if (!displayPath.empty())
                    ImGui::TextUnformatted(displayPath.c_str());
                else
                    ImGui::TextDisabled("-");

                ImGui::TableSetColumnIndex(4);
                if (entry.line > 0)
                    ImGui::Text("%d", entry.line);
                else
                    ImGui::TextDisabled("-");

                ImGui::PopID();
            }

            ImGui::EndTable();
        }

        if (m_consoleAutoScroll && (hasNewEntries || diagnosticsChanged))
            ImGui::SetScrollHereY(1.0f);

        ImGui::EndChild();
        m_consoleLastEntryId = newestEntryId;
        ImGui::End();
    }

    namespace
    {
        template <typename Handle>
        std::string RememberedEditorAssetPath(const Handle &handle)
        {
            if (handle.uuid != UUID(0))
            {
                auto &paths = AssetManager::GetAssetLibrary().uuidAssetPath;
                if (auto found = paths.find(handle.uuid); found != paths.end())
                    return found->second;
            }
            // Metadata is preloaded at editor startup and refreshed by the asset
            // watcher. Keep path fallback, but never scan the asset tree for a
            // stale remembered tab (for example after removing an asset pack).
            std::error_code error;
            if (!handle.path.empty() && std::filesystem::is_regular_file(handle.path, error))
                return handle.path;
            return {};
        }
    }

    std::string Editor::ResolveRememberedShaderGraphPath() const
    {
        const ShaderGraphAssetHandle &remembered = Canis::GetEditorConfig().lastShaderGraph;
        if (remembered.Empty())
            return {};

        const std::string resolvedPath = RememberedEditorAssetPath(remembered);
        if (resolvedPath.empty())
            return {};

        if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
        {
            if (meta->type == MetaFileAsset::FileType::SHADERGRAPH)
                return meta->path;
        }

        return {};
    }

    std::string Editor::ResolveRememberedAnimationClipPath() const
    {
        const AnimationClipAssetHandle &remembered = Canis::GetEditorConfig().lastAnimationClip;
        if (remembered.Empty())
            return {};

        const std::string resolvedPath = RememberedEditorAssetPath(remembered);
        if (!resolvedPath.empty())
        {
            if (MetaFileAsset *meta = AssetManager::GetMetaFile(resolvedPath))
            {
                if (meta->type == MetaFileAsset::FileType::ANIMATIONCLIP)
                    return meta->path;
            }
        }

        return {};
    }

    void Editor::RememberLastAnimationClipAssetPath(const std::string &_path)
    {
        const AnimationClipAssetHandle handle = MakeAnimationClipAssetHandleFromPath(_path);
        if (handle.Empty())
            return;

        AnimationClipAssetHandle &remembered = Canis::GetEditorConfig().lastAnimationClip;
        if (!AnimationClipAssetHandleChanged(remembered, handle))
            return;

        remembered = handle;
        Canis::SaveEditorConfig();
    }

    void Editor::ClearRememberedAnimationClipAssetPathIfMatches(const std::string &_path)
    {
        AnimationClipAssetHandle &remembered = Canis::GetEditorConfig().lastAnimationClip;
        if (remembered.Empty() || _path.empty())
            return;

        bool matches = false;
        if (MetaFileAsset *meta = AssetManager::GetMetaFile(_path))
        {
            matches = meta->type == MetaFileAsset::FileType::ANIMATIONCLIP &&
                remembered.uuid != UUID(0) &&
                meta->uuid == remembered.uuid;
        }

        if (!matches)
            matches = ResolveRememberedAnimationClipPath() == _path;

        if (!matches)
            return;

        remembered = {};
        Canis::SaveEditorConfig();
    }

    void Editor::RememberLastShaderGraphAssetPath(const std::string &_path)
    {
        const ShaderGraphAssetHandle handle = MakeShaderGraphAssetHandleFromPath(_path);
        if (handle.Empty())
            return;

        ShaderGraphAssetHandle &remembered = Canis::GetEditorConfig().lastShaderGraph;
        if (!ShaderGraphAssetHandleChanged(remembered, handle))
            return;

        remembered = handle;
        Canis::SaveEditorConfig();
    }

    void Editor::ClearRememberedShaderGraphAssetPathIfMatches(const std::string &_path)
    {
        ShaderGraphAssetHandle &remembered = Canis::GetEditorConfig().lastShaderGraph;
        if (remembered.Empty() || _path.empty())
            return;

        bool matches = false;
        if (MetaFileAsset *meta = AssetManager::GetMetaFile(_path))
        {
            matches = meta->type == MetaFileAsset::FileType::SHADERGRAPH &&
                remembered.uuid != UUID(0) &&
                meta->uuid == remembered.uuid;
        }

        if (!matches)
            matches = ResolveRememberedShaderGraphPath() == _path;

        if (!matches)
            return;

        remembered = {};
        Canis::SaveEditorConfig();
    }

    void Editor::ApplyEditorTheme(int _theme)
    {
        m_editorThemeSelection = NormalizeEditorThemeSelection(_theme);
        EditorWorkspace::ApplyTheme(m_editorThemeSelection, m_editorUiScale);

        ImGuiStyle &style = ImGui::GetStyle();
        style.FontScaleDpi = m_editorUiScale;
        style.FontSizeBase = ImGui::GetIO().FontDefault->LegacySize;

        Canis::GetEditorConfig().theme = m_editorThemeSelection;
    }

    void Editor::RefreshEditorFontOptions()
    {
        namespace fs = std::filesystem;

        m_editorFontPaths.clear();
        m_editorFontLabels.clear();
        m_editorFontPaths.push_back("");
        m_editorFontLabels.push_back("Fira Sans (default)");

        const fs::path runtimeBasePath = GetEditorRuntimeBasePath();
        const std::vector<fs::path> fontRoots =
        {
            runtimeBasePath / "assets" / "fonts",
            runtimeBasePath / "project" / "assets" / "fonts",
            fs::path("assets") / "fonts",
            fs::path("project") / "assets" / "fonts"
        };

        std::vector<std::string> discoveredFontPaths = {};
        std::unordered_set<std::string> seenFontPaths = {};
        std::error_code ec;

        for (const fs::path &fontRoot : fontRoots)
        {
            ec.clear();
            if (!fs::exists(fontRoot, ec) || !fs::is_directory(fontRoot, ec))
                continue;

            fs::recursive_directory_iterator it(fontRoot, fs::directory_options::skip_permission_denied, ec);
            fs::recursive_directory_iterator end = {};
            while (it != end)
            {
                if (ec)
                {
                    ec.clear();
                    it.increment(ec);
                    continue;
                }

                const fs::directory_entry entry = *it;
                std::error_code fileEc;
                if (entry.is_regular_file(fileEc) && !fileEc && HasSupportedFontExtension(entry.path()))
                {
                    std::string storedPath = entry.path().generic_string();

                    std::error_code relEc;
                    const fs::path relativeToRuntime = fs::relative(entry.path(), runtimeBasePath, relEc);
                    if (!relEc && !relativeToRuntime.empty())
                    {
                        const auto firstPart = relativeToRuntime.begin();
                        if (firstPart == relativeToRuntime.end() || firstPart->string() != "..")
                            storedPath = relativeToRuntime.generic_string();
                    }

                    if (seenFontPaths.insert(storedPath).second)
                        discoveredFontPaths.push_back(storedPath);
                }

                it.increment(ec);
            }
        }

        std::sort(discoveredFontPaths.begin(), discoveredFontPaths.end());
        for (const std::string &fontPath : discoveredFontPaths)
        {
            m_editorFontPaths.push_back(fontPath);

            std::string label = fontPath;
            constexpr const char* kAssetsPrefix = "assets/fonts/";
            constexpr const char* kProjectAssetsPrefix = "project/assets/fonts/";
            if (label.rfind(kAssetsPrefix, 0) == 0)
                label = label.substr(std::char_traits<char>::length(kAssetsPrefix));
            else if (label.rfind(kProjectAssetsPrefix, 0) == 0)
                label = label.substr(std::char_traits<char>::length(kProjectAssetsPrefix));

            m_editorFontLabels.push_back(label);
        }

        m_editorFontSelection = 0;
        const std::string configuredFontPath = Canis::GetEditorConfig().fontPath;
        for (size_t i = 1; i < m_editorFontPaths.size(); ++i)
        {
            if (m_editorFontPaths[i] == configuredFontPath)
            {
                m_editorFontSelection = static_cast<int>(i);
                break;
            }
        }
    }

    bool EditorWorkspace::LoadFonts(const std::string &_fontPath, float scale, const std::string& monoPath)
    {
        ImGuiIO &io = ImGui::GetIO();
        io.Fonts->Clear();
        io.FontDefault = nullptr;

        const std::filesystem::path resolvedFontPath = ResolveEditorFontPath(
            _fontPath.empty() ? "editor_resources/FiraSans-Regular.ttf" : _fontPath);
        const float editorFontSize = 16.0f * NormalizeEditorFontScale(scale);
        ImFont *font = nullptr;
        ImFontConfig defaultFontConfig = {};
        defaultFontConfig.SizePixels = editorFontSize;

        if (!resolvedFontPath.empty())
            font = io.Fonts->AddFontFromFileTTF(resolvedFontPath.string().c_str(), editorFontSize);

        const bool loaded = font != nullptr;
        if (!font) font = io.Fonts->AddFontDefault(&defaultFontConfig);
        io.FontDefault = font;
        // Syntax highlighting and line numbers need fixed character widths.
        const auto mono = ResolveEditorFontPath(monoPath);
        if (!mono.empty())
            io.Fonts->AddFontFromFileTTF(mono.string().c_str(), editorFontSize);
        else
            io.Fonts->AddFontDefault(&defaultFontConfig);

        // Keep runtime text size in sync with the newly selected/rebuilt font.
        ImGuiStyle &style = ImGui::GetStyle();
        style.FontSizeBase = (font != nullptr && font->LegacySize > 0.0f) ? font->LegacySize : editorFontSize;
        return loaded;
    }

    void Editor::ApplyEditorFont(const std::string &_fontPath)
    {
        m_editorFontScale = NormalizeEditorFontScale(m_editorFontScale);
        Canis::GetEditorConfig().fontScale = m_editorFontScale;
        if (EditorWorkspace::LoadFonts(_fontPath, m_editorFontScale, "assets/fonts/CascadiaMono/CaskaydiaMonoNerdFont-Regular.ttf"))
            Canis::GetEditorConfig().fontPath = _fontPath;
        else
        {
            Canis::GetEditorConfig().fontPath.clear();
            m_editorFontSelection = 0;
        }
    }

    void Editor::QueueEditorFontApply(const std::string &_fontPath, bool _saveConfig)
    {
        m_queuedEditorFontPath = _fontPath;
        m_editorFontApplyQueued = true;
        m_editorFontApplyShouldSaveConfig = m_editorFontApplyShouldSaveConfig || _saveConfig;
    }

    void Editor::DrawProjectSettings()
    {
        if (!m_panelMaximizer.Begin("ProjectSettings", &m_showProjectSettingsPanel))
        {
            ImGui::End();
            return;
        }

        EditorUI::ScopedFont bodyFont(EditorUI::BodySize);
        const auto detail = [](const char* text)
        {
            EditorUI::ScopedFont detailFont(EditorUI::DetailSize);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", text);
            ImGui::PopTextWrapPos();
        };

        if (ImGui::Button("Save Project", ImVec2(-1.0f, 0.0f)))
        {
            Canis::SaveProjectConfig();
            Canis::SaveEditorConfig();
        }

        if (EditorUI::SectionHeader("Project", ImGuiTreeNodeFlags_DefaultOpen))
        {
            EditorUI::PropertyLabel("input asset");
            ImGui::InputText("##inputAsset", &Canis::GetProjectConfig().inputAsset);
            if (ImGui::Button("Open Input Actions")) m_showInputActionsPanel = true;
            std::string &gameName = Canis::GetProjectConfig().gameName;
            EditorUI::PropertyLabel("game name");
            if (ImGui::InputText("##gameName", &gameName))
                Canis::SaveProjectConfig();
            detail("Window title shown to players.");

            EditorUI::PropertyLabel("game version");
            if (ImGui::InputText("##gameVersion", &Canis::GetProjectConfig().gameVersion))
                Canis::SaveProjectConfig();
            EditorUI::PropertyLabel("asset version");
            if (ImGui::InputText("##assetVersion", &Canis::GetProjectConfig().assetVersion))
                Canis::SaveProjectConfig();

            static const char* gpuLabels[] = { "Automatic", "Integrated", "Dedicated" };
            int gpuPreference = NormalizeGpuPreference(Canis::GetProjectConfig().gpuPreference);
            EditorUI::PropertyLabel("preferred GPU");
            if (ImGui::Combo("##gpuPreference", &gpuPreference, gpuLabels, IM_ARRAYSIZE(gpuLabels)))
            {
                Canis::GetProjectConfig().gpuPreference = gpuPreference;
                Canis::SaveProjectConfig();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Automatic inherits the launcher/system choice. Linux applies the preference when the GPU can be identified. Other platforms use OS graphics settings. VR may require the headset runtime to use the same GPU.");
            detail("Restart required.");
#ifdef CANIS_WEBGPU_PREVIEW
            if (EditorGraphics::UsesWebGPU())
                ImGui::TextWrapped("Active GPU: %s (WebGPU)", WebGPU::editorAdapterName());
            else
#endif
            {
                const auto *activeGpu = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
                ImGui::TextWrapped("Active GPU: %s", activeGpu ? activeGpu : "Unknown");
            }
            if (!GetGpuPreferenceWarning().empty())
                ImGui::TextWrapped("%s", GetGpuPreferenceWarning().c_str());

            std::string &executableName = Canis::GetProjectConfig().executableName;
            EditorUI::PropertyLabel("executable name");
            if (ImGui::InputText("##executableName", &executableName) &&
                Canis::IsValidProjectExecutableName(executableName))
            {
                Canis::SaveProjectConfig();
            }
            if (Canis::IsValidProjectExecutableName(executableName))
                detail("CMake output name; reconfigure after changing it.");
            else
            {
                EditorUI::ScopedFont detailFont(EditorUI::DetailSize);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.35f, 0.35f, 1.0f));
                ImGui::TextWrapped("Use only letters, numbers, _, ., +, or -.");
                ImGui::PopStyleColor();
            }

            // application icon
            EditorUI::PropertyLabel("icon");
            const std::string iconPath = AssetManager::GetPath(Canis::GetProjectConfig().iconUUID);
            const MetaFileAsset* iconMeta = AssetManager::GetMetaFile(iconPath);
            const std::string iconLabel = (iconMeta ? iconMeta->name : "[ none ]") + std::string("##projectIcon");
            ImGui::Button(iconLabel.c_str(), ImVec2(EditorUI::ControlWidth(), 0.0f));
            NavigateAssetReference(iconPath);

            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                    std::string path = AssetManager::GetPath(dropped.uuid);
                    TextureAsset *asset = AssetManager::GetTexture(path);

                    if (asset) // validate that this is a texture
                    {
                        Canis::GetProjectConfig().iconUUID = dropped.uuid;
                        Canis::SaveProjectConfig();
                        m_window->SetWindowIcon(path);
                    }
                }
                ImGui::EndDragDropTarget();
            }
        }

        if (EditorUI::SectionHeader("Tags"))
        {
            auto& tags = Canis::GetProjectConfig().tags;
            detail("Add tags here, then rebuild game code to use Tags. "
                "Removing a tag keeps existing scene assignments.");
            for (std::size_t i = 0; i < tags.size();)
            {
                ImGui::PushID(static_cast<int>(i));
                EditorUI::PropertyLabel(tags[i].c_str());
                const bool remove = ImGui::SmallButton("Remove");
                ImGui::PopID();
                if (remove)
                {
                    tags.erase(tags.begin() + i);
                    Canis::SaveProjectConfig();
                }
                else
                    ++i;
            }
            static std::string newTag;
            EditorUI::PropertyLabel("new tag");
            ImGui::InputText("##newTag", &newTag);
            const bool validTag = Canis::IsValidProjectTag(newTag) &&
                std::find(tags.begin(), tags.end(), newTag) == tags.end();
            ImGui::BeginDisabled(!validTag);
            if (ImGui::Button("Add Tag"))
            {
                tags.push_back(newTag);
                newTag.clear();
                Canis::SaveProjectConfig();
            }
            ImGui::EndDisabled();
            detail("Start with A-Z; use letters, numbers, or _. None and __ are reserved.");
            if (!newTag.empty() && !validTag)
                detail("Enter a valid, unique tag name.");
        }

        if (EditorUI::SectionHeader("Editor", ImGuiTreeNodeFlags_DefaultOpen))
        {
            bool editorEnabled = Canis::GetProjectConfig().editor;
            EditorUI::PropertyLabel("editor mode");
            if (ImGui::Checkbox("##editorEnabled", &editorEnabled))
            {
                Canis::GetProjectConfig().editor = editorEnabled;
                Canis::SaveProjectConfig();
            }
            detail("Restart required.");

            static const char* editorThemeLabels[] = { "Dark", "Light" };
            int editorThemeSelection = m_editorThemeSelection;
            EditorUI::PropertyLabel("editor theme");
            if (ImGui::Combo("##editorTheme", &editorThemeSelection, editorThemeLabels, IM_ARRAYSIZE(editorThemeLabels)))
            {
                ApplyEditorTheme(editorThemeSelection);
                Canis::SaveEditorConfig();
            }

            EditorUI::PropertyLabel("editor font");
            const char* fontPreview =
                (m_editorFontSelection >= 0 && m_editorFontSelection < static_cast<int>(m_editorFontLabels.size())) ?
                m_editorFontLabels[m_editorFontSelection].c_str() : "Default";
            if (ImGui::BeginCombo("##editorFont", fontPreview))
            {
                for (int i = 0; i < static_cast<int>(m_editorFontLabels.size()); ++i)
                {
                    const bool selected = (i == m_editorFontSelection);
                    if (ImGui::Selectable(m_editorFontLabels[i].c_str(), selected))
                    {
                        m_editorFontSelection = i;
                        const std::string selectedPath =
                            (i >= 0 && i < static_cast<int>(m_editorFontPaths.size())) ? m_editorFontPaths[i] : std::string();
                        QueueEditorFontApply(selectedPath, true);
                    }

                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }

                ImGui::EndCombo();
            }
            if (ImGui::Button("Rescan Fonts##editorFont"))
                RefreshEditorFontOptions();

            float editorFontScale = m_editorFontScale;
            EditorUI::PropertyLabel("editor font scale");
            if (ImGui::SliderFloat("##editorFontScale", &editorFontScale, 0.5f, 2.5f, "%.2fx"))
                m_editorFontScale = NormalizeEditorFontScale(editorFontScale);

            if (ImGui::IsItemDeactivatedAfterEdit())
            {
                const std::string selectedPath =
                    (m_editorFontSelection >= 0 && m_editorFontSelection < static_cast<int>(m_editorFontPaths.size())) ?
                    m_editorFontPaths[m_editorFontSelection] : std::string();
                QueueEditorFontApply(selectedPath, true);
            }
        }

        if (EditorUI::SectionHeader("Launch", ImGuiTreeNodeFlags_DefaultOpen))
        {
            SceneAssetHandle launchScene = Canis::GetProjectConfig().launchScene;
            InputSceneAsset("launch scene", "##launchScene", launchScene);
            if (SceneAssetHandleChanged(launchScene, Canis::GetProjectConfig().launchScene))
            {
                Canis::GetProjectConfig().launchScene = launchScene;
                Canis::SaveProjectConfig();
            }

            std::string &launchExecutablePath = Canis::GetProjectConfig().launchExecutablePath;
            EditorUI::PropertyLabel("launch executable");
            if (ImGui::InputText("##launchExecutablePath", &launchExecutablePath))
                Canis::SaveProjectConfig();

            std::string &launchWorkingDirectory = Canis::GetProjectConfig().launchWorkingDirectory;
            EditorUI::PropertyLabel("launch working dir");
            if (ImGui::InputText("##launchWorkingDirectory", &launchWorkingDirectory))
                Canis::SaveProjectConfig();

            std::string &launchArguments = Canis::GetProjectConfig().launchArguments;
            EditorUI::PropertyLabel("launch arguments");
            if (ImGui::InputText("##launchArguments", &launchArguments))
                Canis::SaveProjectConfig();

            detail(("Launch runs a separate no-editor process. Empty executable defaults to " +
                GetDefaultStandaloneExecutablePath().generic_string()).c_str());
        }

        if (EditorUI::SectionHeader("Window", ImGuiTreeNodeFlags_DefaultOpen))
        {
            int targetGameWidth = Canis::GetProjectConfig().targetGameWidth;
            int targetGameHeight = Canis::GetProjectConfig().targetGameHeight;
            EditorUI::PropertyLabel("target game width");
            if (ImGui::InputInt("##targetGameWidth", &targetGameWidth, 0))
            {
                Canis::GetProjectConfig().targetGameWidth = std::max(1, targetGameWidth);
                Canis::SaveProjectConfig();
            }

            EditorUI::PropertyLabel("target game height");
            if (ImGui::InputInt("##targetGameHeight", &targetGameHeight, 0))
            {
                Canis::GetProjectConfig().targetGameHeight = std::max(1, targetGameHeight);
                Canis::SaveProjectConfig();
            }

            static const char* windowModeLabels[] = {
                "Windowed",
                "Borderless",
                "Fullscreen"
            };
            int windowMode = std::clamp(
                Canis::GetProjectConfig().windowMode,
                static_cast<int>(PROJECT_WINDOW_WINDOWED),
                static_cast<int>(PROJECT_WINDOW_FULLSCREEN));
            EditorUI::PropertyLabel("window mode");
            if (ImGui::Combo("##windowMode", &windowMode, windowModeLabels, IM_ARRAYSIZE(windowModeLabels)))
            {
                Canis::GetProjectConfig().windowMode = windowMode;
                Canis::SaveProjectConfig();
            }

            bool windowResizable = Canis::GetProjectConfig().windowResizable;
            EditorUI::PropertyLabel("resizable");
            if (ImGui::Checkbox("##windowResizable", &windowResizable))
            {
                Canis::GetProjectConfig().windowResizable = windowResizable;
                Canis::SaveProjectConfig();
            }

            bool windowStartMaximized = Canis::GetProjectConfig().windowStartMaximized;
            EditorUI::PropertyLabel("start maximized");
            if (ImGui::Checkbox("##windowStartMaximized", &windowStartMaximized))
            {
                Canis::GetProjectConfig().windowStartMaximized = windowStartMaximized;
                Canis::SaveProjectConfig();
            }
            detail("These window settings are applied only outside the editor.");

            // display sync mode
            static const char* syncLabels[] = { "VSync On", "Sync Off", "Adaptive Sync" };
            int syncIndex = 1;
            switch (Canis::GetProjectConfig().syncMode)
            {
                case PROJECT_SYNC_VSYNC: syncIndex = 0; break;
                case PROJECT_SYNC_ADAPTIVE: syncIndex = 2; break;
                case PROJECT_SYNC_OFF:
                default: syncIndex = 1; break;
            }

            EditorUI::PropertyLabel("display sync");
            if (ImGui::Combo("##displaySync", &syncIndex, syncLabels, IM_ARRAYSIZE(syncLabels)))
            {
                static const int indexToSyncMode[] = { PROJECT_SYNC_VSYNC, PROJECT_SYNC_OFF, PROJECT_SYNC_ADAPTIVE };
                Canis::GetProjectConfig().syncMode = indexToSyncMode[syncIndex];
                m_window->SetSync(static_cast<Window::Sync>(Canis::GetProjectConfig().syncMode));
                Canis::SaveProjectConfig();
            }
        }

        if (EditorUI::SectionHeader("Audio", ImGuiTreeNodeFlags_DefaultOpen))
        {
            bool mute = Canis::GetProjectConfig().mute;
            EditorUI::PropertyLabel("mute audio");
            if (ImGui::Checkbox("##muteAudio", &mute))
            {
                Canis::GetProjectConfig().mute = mute;
                if (mute)
                    AudioManager::Mute();
                else
                    AudioManager::UnMute();
                Canis::SaveProjectConfig();
            }

            float masterVolume = Canis::GetProjectConfig().volume;
            EditorUI::PropertyLabel("master volume");
            if (ImGui::SliderFloat("##masterVolume", &masterVolume, 0.0f, 1.0f, "%.2f"))
            {
                Canis::GetProjectConfig().volume = std::clamp(masterVolume, 0.0f, 1.0f);
                AudioManager::RefreshMixLevels();
                Canis::SaveProjectConfig();
            }

            float musicVolume = Canis::GetProjectConfig().musicVolume;
            EditorUI::PropertyLabel("music volume");
            if (ImGui::SliderFloat("##musicVolume", &musicVolume, 0.0f, 1.0f, "%.2f"))
            {
                Canis::GetProjectConfig().musicVolume = std::clamp(musicVolume, 0.0f, 1.0f);
                AudioManager::RefreshMixLevels();
                Canis::SaveProjectConfig();
            }

            float sfxVolume = Canis::GetProjectConfig().sfxVolume;
            EditorUI::PropertyLabel("sfx volume");
            if (ImGui::SliderFloat("##sfxVolume", &sfxVolume, 0.0f, 1.0f, "%.2f"))
            {
                Canis::GetProjectConfig().sfxVolume = std::clamp(sfxVolume, 0.0f, 1.0f);
                AudioManager::RefreshMixLevels();
                Canis::SaveProjectConfig();
            }
        }

        if (EditorUI::SectionHeader("Performance", ImGuiTreeNodeFlags_DefaultOpen))
        {
            // fps limit checkbox
            EditorUI::PropertyLabel("in-game fps limit");
            if (ImGui::Checkbox("##useFPSLimit", &Canis::GetProjectConfig().useFrameLimit) && m_mode == EditorMode::PLAY)
            {
                if (Canis::GetProjectConfig().useFrameLimit)
                    Time::SetTargetFPS(Canis::GetProjectConfig().frameLimit + 0.0f);
                else
                    Time::SetTargetFPS(100000.0f);
            }

            // fps limit input
            if (Canis::GetProjectConfig().useFrameLimit)
            {
                EditorUI::PropertyLabel("fps limit");
                if (ImGui::InputInt("##frameLimit", &Canis::GetProjectConfig().frameLimit, 0) && m_mode == EditorMode::PLAY)
                    Time::SetTargetFPS(Canis::GetProjectConfig().frameLimit + 0.0f);
            }

            // editor fps limit input
            EditorUI::PropertyLabel("editor fps");
            if (ImGui::InputInt("##editorframeLimit", &Canis::GetProjectConfig().frameLimitEditor, 0) && m_mode == EditorMode::EDIT)
                Time::SetTargetFPS(Canis::GetProjectConfig().frameLimitEditor + 0.0f);
        }

        bodyFont.Reset();
        ImGui::End();
    }

    void Editor::FinalizeReloadBuildIfReady()
    {
        bool shouldFinalizeReload = false;
        bool buildSucceeded = false;
        int buildExitCode = -1;
        {
            std::scoped_lock lock(m_reloadBuildMutex);
            if (m_reloadBuildAwaitingFinalize && m_reloadBuildFinished)
            {
                shouldFinalizeReload = true;
                buildSucceeded = m_reloadBuildSucceeded;
                buildExitCode = m_reloadBuildExitCode;
                m_reloadBuildAwaitingFinalize = false;
            }
        }

        if (!shouldFinalizeReload)
            return;

        if (m_reloadBuildThread.joinable())
            m_reloadBuildThread.join();

        const auto finalizeStart = SDL_GetTicks();
        m_scriptsNeedBuild = !buildSucceeded;
        if (!buildSucceeded)
            Debug::Warning("GameCode build failed (exit code: %d). Attempting to reload existing game library.", buildExitCode);

        if (!buildSucceeded && !m_reloadBuildBackupPath.empty())
        {
            std::error_code ec;
            const std::string backupPath = m_reloadBuildBackupPath;
            const std::string backupSuffix = ".reload.bak";
            std::string livePath = backupPath;
            if (livePath.size() > backupSuffix.size() &&
                livePath.compare(livePath.size() - backupSuffix.size(), backupSuffix.size(), backupSuffix) == 0)
            {
                livePath.erase(livePath.size() - backupSuffix.size());
                std::string restoreError;
                if (!ReloadBuild::CopyLibrary(backupPath, livePath, restoreError))
                    Debug::Warning("Failed to restore previous game shared library after build failure: %s", restoreError.c_str());
                else
                {
                    std::filesystem::remove(backupPath, ec);
                    m_reloadBuildBackupPath.clear();
                }
            }
        }

        if (buildSucceeded && !m_reloadBuildBackupPath.empty())
        {
            std::error_code ec;
            std::filesystem::remove(m_reloadBuildBackupPath, ec);
            m_reloadBuildBackupPath.clear();
        }

        std::string loadError = "";
        if (!LoadGameCodeAfterReload(m_gameSharedLib, m_app, loadError))
            Debug::Warning("Failed to reload game code library after build: %s", loadError.c_str());

        m_scene->LoadSceneNode(g_lastPlaySceneNode);
        ResetSceneHistory();
        {
            std::scoped_lock lock(m_reloadBuildMutex);
            m_reloadBuildOutput += ReloadTiming("Library and scene reload", finalizeStart);
            m_reloadBuildOutput += ReloadTiming("Total reload", m_reloadBuildStartTicks);
        }
    }

    void Editor::DrawReloadBuildPopup()
    {
        bool shouldOpenPopup = false;
        bool shouldDrawPopup = false;
        {
            std::scoped_lock lock(m_reloadBuildMutex);
            if (m_openReloadBuildPopup)
            {
                shouldOpenPopup = true;
                m_openReloadBuildPopup = false;
            }
            shouldDrawPopup = m_showReloadBuildPopup;
        }

        if (shouldOpenPopup)
            ImGui::OpenPopup("Reload Build Output");

        if (!shouldDrawPopup)
            return;

        std::string command = "";
        std::string output = "";
        bool inProgress = false;
        bool finished = false;
        bool succeeded = false;
        bool autoCloseOnSuccess = false;
        int exitCode = -1;
        {
            std::scoped_lock lock(m_reloadBuildMutex);
            command = m_reloadBuildCommand;
            output = m_reloadBuildOutput;
            inProgress = m_reloadBuildInProgress;
            finished = m_reloadBuildFinished;
            succeeded = m_reloadBuildSucceeded;
            autoCloseOnSuccess = m_reloadBuildAutoCloseOnSuccess;
            exitCode = m_reloadBuildExitCode;
        }

        const bool allowClose = !inProgress;
        bool popupOpen = true;
        ImGui::SetNextWindowSize(ImVec2(900.0f, 520.0f), ImGuiCond_FirstUseEver);
        if (ImGui::BeginPopupModal("Reload Build Output", allowClose ? &popupOpen : nullptr))
        {
            if (!command.empty())
                ImGui::TextWrapped("Command: %s", command.c_str());

            if (inProgress)
                ImGui::TextUnformatted("Status: Building...");
            else if (finished && succeeded)
                ImGui::TextUnformatted("Status: Build succeeded.");
            else if (finished)
                ImGui::Text("Status: Build failed (exit code: %d).", exitCode);
            else
                ImGui::TextUnformatted("Status: Waiting...");

            ImGui::Separator();
            ImGui::BeginChild("##ReloadBuildLog", ImVec2(0.0f, -ImGui::GetFrameHeightWithSpacing() - 4.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
            DrawScriptBuildLog(output);
            if (inProgress)
                ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();

            if (ImGui::Checkbox("Auto close on success", &autoCloseOnSuccess))
            {
                {
                    std::scoped_lock lock(m_reloadBuildMutex);
                    m_reloadBuildAutoCloseOnSuccess = autoCloseOnSuccess;
                }
                Canis::GetEditorConfig().reloadBuildAutoCloseOnSuccess = autoCloseOnSuccess;
                Canis::SaveEditorConfig();
            }

            if (allowClose && succeeded && autoCloseOnSuccess && !m_scriptBuildOutputPinned)
            {
                popupOpen = false;
                ImGui::CloseCurrentPopup();
            }

            if (allowClose)
                ImGui::SameLine();
            if (allowClose && ImGui::Button("Close"))
            {
                popupOpen = false;
                ImGui::CloseCurrentPopup();
            }

            ImGui::EndPopup();
        }

        if (allowClose && !popupOpen)
        {
            std::scoped_lock lock(m_reloadBuildMutex);
            m_showReloadBuildPopup = false;
        }
    }

    void Editor::DrawEditorWindowMenu()
    {
        if (EditorUI::Tool(EditorUI::Icon::Windows, "Windows", "Show or hide editor panels", ImGui::GetWindowWidth() < ImGui::GetFontSize() * 43))
            ImGui::OpenPopup("EditorWindowsPopup");

        if (!ImGui::BeginPopup("EditorWindowsPopup"))
            return;

        ImGui::MenuItem("Scene", nullptr, &m_showScenePanel);
        ImGui::MenuItem("Game", nullptr, &m_showGamePanel);
        ImGui::Separator();
        ImGui::MenuItem("Hierarchy", nullptr, &m_showHierarchyPanel);
        ImGui::MenuItem("Inspector", nullptr, &m_showInspectorPanel);
        ImGui::MenuItem("Environment", nullptr, &m_showEnvironmentPanel);
        ImGui::MenuItem("Profiler", nullptr, &m_showSystemsPanel);
        ImGui::MenuItem("Assets", nullptr, &m_showAssetsPanel);
        ImGui::MenuItem("Scripts", nullptr, &m_showScriptsPanel);
        ImGui::MenuItem("Script Editor", nullptr, &m_showScriptEditor);
        ImGui::MenuItem("Console", nullptr, &m_showConsolePanel);
        ImGui::Separator();
        ImGui::MenuItem("Animation", nullptr, &m_showAnimationPanel);
        ImGui::MenuItem("Animator", nullptr, &m_showAnimatorPanel);
        ImGui::MenuItem("ShaderGraph", nullptr, &m_showShaderGraphPanel);
        VfxGraphMenu();
        DialogGraphMenu();
        MaterialDesignerMenu();
        ImGui::MenuItem("Project Settings", nullptr, &m_showProjectSettingsPanel);
        ImGui::MenuItem("Input Actions", nullptr, &m_showInputActionsPanel);

        ImGui::Separator();
#if CANIS_MCP
        Mcp::Menu();
#endif
        ImGui::MenuItem("Hot Reload Assets", nullptr, &m_hotReloadAssets);
        ImGui::Separator();
        if (ImGui::MenuItem("Show All"))
        {
            m_showScenePanel = true;
            m_showGamePanel = true;
            m_showHierarchyPanel = true;
            m_showInspectorPanel = true;
            m_showEnvironmentPanel = true;
            m_showSystemsPanel = true;
            m_showAssetsPanel = true;
            m_showScriptsPanel = true;
            m_showAnimationPanel = true;
            m_showAnimatorPanel = true;
            m_showShaderGraphPanel = true;
            m_showProjectSettingsPanel = true;
            m_showConsolePanel = true;
        }

        ImGui::EndPopup();
    }

    void Editor::DrawEditorPanel()
    {
        Profiler::Scope timing("Editor toolbar",Profiler::Category::Editor);
        FinalizeReloadBuildIfReady();

        static float hotKeyCoolDown = 0.0f;
        const float HOTKEYRESET = 0.1f;

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        using namespace EditorUI;
        const bool compact = viewport->WorkSize.x < ImGui::GetFontSize() * 53;
        EditorWorkspace::BeginToolbar();

        if (m_mode == EditorMode::EDIT)
        {
            const auto *focused = ImGui::GetCurrentContext()->NavWindow;
            const bool graphFocus = focused && focused->RootWindow == ImGui::FindWindowByName("ShaderGraph");
            if (!graphFocus) (void)HandleSceneHistoryShortcuts(hotKeyCoolDown, HOTKEYRESET);

            const bool canUndo = CanUndoSceneEdit();
            if (!canUndo)
                ImGui::BeginDisabled();
            if (Tool(Icon::Undo, "Undo", "Undo (Ctrl+Z)", true))
            {
                hotKeyCoolDown = HOTKEYRESET;
                UndoSceneEdit();
            }
            if (!canUndo)
                ImGui::EndDisabled();

            ImGui::SameLine();
            const bool canRedo = CanRedoSceneEdit();
            if (!canRedo)
                ImGui::BeginDisabled();
            if (Tool(Icon::Redo, "Redo", "Redo (Ctrl+Y or Ctrl+Shift+Z)", true))
            {
                hotKeyCoolDown = HOTKEYRESET;
                RedoSceneEdit();
            }
            if (!canRedo)
                ImGui::EndDisabled();

            ToolDivider();
            if (Tool(Icon::Save, "Save", "Save scene (Ctrl+S)", compact) || (!graphFocus && !ImGui::GetIO().WantTextInput && ImGui::IsKeyDown(ImGuiKey_S) && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && hotKeyCoolDown < 0.0f))
            {
                hotKeyCoolDown = HOTKEYRESET;
                SaveActiveSceneTab();
            }            
            ToolDivider();
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.36f, 0.25f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.17f, 0.46f, 0.32f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.20f, 0.56f, 0.38f, 1.0f));
            ImGui::BeginDisabled(m_playPending);
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
            const bool playPressed = Tool(Icon::Play, "Play", "Play scene (Ctrl+P)", compact);
            ImGui::PopStyleColor(4);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::CalcTextSize("VR Simulation").x + ImGui::GetFrameHeight() + 2 * ImGui::GetStyle().FramePadding.x);
            ImGui::Combo("##PlayTarget", &m_playTarget, "Desktop\0Headset\0VR Simulation\0");
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Choose a desktop, headset or simulated VR session.");
            if (m_playTarget == 1)
            {
                ImGui::SameLine();
                ImGui::SetNextItemWidth(ImGui::CalcTextSize("Eye tracked").x + 38.f);
                ImGui::Combo("##VRFoveation", &m_vrFoveation, "Auto\0Fixed\0Eye tracked\0Off\0");
                ImGui::SetItemTooltip("Foveated rendering. Auto uses eye tracking when available, otherwise fixed. Off keeps full quality.");
            }
            static bool autoPlayRequested=false;
            const char* autoPlay=std::getenv("CANIS_EDITOR_AUTOPLAY");
            const bool startAutomatically=!autoPlayRequested && autoPlay && std::string(autoPlay)=="1";
            if(startAutomatically) {
                autoPlayRequested=true;
                if(const char* target=std::getenv("CANIS_EDITOR_AUTOPLAY_TARGET")) {
                    if(std::string(target)=="vr-sim")m_playTarget=2;
                    else if(std::string(target)=="headset")m_playTarget=1;
                }
            }
            if (!m_playPending && (startAutomatically || playPressed || (ImGui::IsKeyDown(ImGuiKey_P) && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && hotKeyCoolDown < 0.0f)))
            {
                hotKeyCoolDown = HOTKEYRESET;
                StartPlayModeAt(nullptr);
            }
            ToolDivider();
            if (Tool(Icon::Launch, "Launch", "Launch a separate game window", compact))
            {
                std::string launchMessage = "";
                if (LaunchStandaloneGameFromProjectConfig(launchMessage))
                    Debug::Log("%s", launchMessage.c_str());
                else
                    Debug::Error("%s", launchMessage.c_str());
            }
            ImGui::SameLine();
            if (Tool(Icon::Package, "Release", "Build and package a release", compact))
            {
                std::string startup = AssetManager::ResolvePath(GetProjectConfig().launchScene);
                if (startup.empty()) startup = m_scene->m_path;
                m_release.Open(FindGameCodeRoot(), startup);
            }
            ImGui::SameLine();
            if ((Tool(Icon::Reload, "Reload", "Reload game code (Ctrl+R)", compact) || m_scriptBuildRequested || (std::filesystem::path(m_activeScriptDocument).extension() != ".cs" && m_meshEditEntity == UUID(0) && ImGui::IsKeyDown(ImGuiKey_R) && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && hotKeyCoolDown < 0.0f)) && SaveScriptDocuments())
            {
                m_scriptBuildRequested = false;
                ExitMeshEdit();
                hotKeyCoolDown = HOTKEYRESET;

                bool buildAlreadyRunning = false;
                {
                    std::scoped_lock lock(m_reloadBuildMutex);
                    buildAlreadyRunning = m_reloadBuildInProgress;
                }

                if (buildAlreadyRunning)
                {
                    std::scoped_lock lock(m_reloadBuildMutex);
                    m_showReloadBuildPopup = true;
                    m_openReloadBuildPopup = true;
                }
                else
                {
                m_reloadBuildStartTicks = SDL_GetTicks();
                FlushSceneHistoryPendingChange();
                const std::filesystem::path buildDir = CANIS_GAME_BUILD_DIR;
                const GameCodeBuildConfigInfo buildConfigInfo = ReadGameCodeBuildConfigInfo(buildDir);
                if (!buildConfigInfo.singleConfigType.empty())
                {
                    Debug::Log(
                        "Reload build tree is single-config: '%s'. '--config Debug' may be ignored for this generator.",
                        buildConfigInfo.singleConfigType.c_str());
                }
                else if (!buildConfigInfo.multiConfigTypes.empty())
                {
                    Debug::Log(
                        "Reload build tree is multi-config: %s. Building Debug.",
                        buildConfigInfo.multiConfigTypes.c_str());
                }
                else
                {
                    Debug::Warning("Unable to determine build configuration from ../build/CMakeCache.txt.");
                }

                m_assetPaths = FindFilesInFolder("assets", "");
                ReloadEditorShaders();

                // Save scene state before unregistering scripts from game code.
                g_lastPlaySceneNode = m_scene->EncodeScene();

                // Unload scene data while old game code is still loaded.
                m_scene->Unload();

                std::string unloadError = "";
                if (!UnloadGameCodeForReload(m_gameSharedLib, m_app, unloadError, m_reloadBuildBackupPath))
                {
                    Debug::Warning("Reload canceled. Failed to unload current game code: %s", unloadError.c_str());
                    m_scene->LoadSceneNode(g_lastPlaySceneNode);
                }
                else
                {
                    if (m_reloadBuildThread.joinable())
                        m_reloadBuildThread.join();

                    {
                        std::scoped_lock lock(m_reloadBuildMutex);
                        m_reloadBuildCommand = "cmake --build \"" + buildDir.generic_string() + "\" --target GameCode --parallel --";
                        m_reloadBuildOutput = "[build] " + m_reloadBuildCommand + "\n";
                        m_reloadBuildOutput += ReloadTiming("Preparation (assets, scene, backup)", m_reloadBuildStartTicks);
                        m_reloadBuildInProgress = true;
                        m_reloadBuildFinished = false;
                        m_scriptBuildOutputPinned = false;
                        m_reloadBuildSucceeded = false;
                        m_reloadBuildAwaitingFinalize = true;
                        m_reloadBuildExitCode = -1;
                        m_showReloadBuildPopup = true;
                        m_openReloadBuildPopup = true;
                    }

                    m_reloadBuildThread = std::thread([this, buildDir]()
                    {
                        std::string buildCommand = "";
                        std::string buildError = "";
                        int buildExitCode = -1;

                        const auto buildStart = SDL_GetTicks();
                        const bool buildSucceeded = BuildGameCodeForReload(
                            buildDir,
                            buildCommand,
                            buildError,
                            buildExitCode,
                            [this](const std::string &_line)
                            {
                                std::scoped_lock lock(m_reloadBuildMutex);
                                m_reloadBuildOutput += _line;
                            });

                        std::scoped_lock lock(m_reloadBuildMutex);
                        m_reloadBuildOutput += ReloadTiming("GameCode build (generation, compilation, linking)", buildStart);
                        if (!buildCommand.empty())
                            m_reloadBuildCommand = buildCommand;

                        if (!buildError.empty())
                            m_reloadBuildOutput += "[build] " + buildError + "\n";

                        m_reloadBuildExitCode = buildExitCode;
                        m_reloadBuildSucceeded = buildSucceeded;
                        m_reloadBuildInProgress = false;
                        m_reloadBuildFinished = true;
                    });
                }
                }
            }
        }
        else
        {
            if (m_mode == EditorMode::PLAY)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.50f, 0.34f, 0.12f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.43f, 0.15f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.72f, 0.50f, 0.18f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
                const bool pausePressed = Tool(Icon::Pause, "Pause", "Pause (Ctrl+P)", compact);
                ImGui::PopStyleColor(4);
                if (pausePressed || (ImGui::IsKeyDown(ImGuiKey_P) && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && hotKeyCoolDown < 0.0f))
                {
                    hotKeyCoolDown = HOTKEYRESET;
                    ReleasePlayMouseCapture();
                    m_mode = EditorMode::PAUSE;
                    Audio::SetScenePaused(true);
                }
            }
            else if (m_mode == EditorMode::PAUSE)
            {
                ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.50f, 0.34f, 0.12f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.62f, 0.43f, 0.15f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.72f, 0.50f, 0.18f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
                const bool resumePressed = Tool(Icon::Play, "Resume", "Resume (Ctrl+P)", compact);
                ImGui::PopStyleColor(4);
                if (resumePressed || (ImGui::IsKeyDown(ImGuiKey_P) && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && hotKeyCoolDown < 0.0f))
                {
                    hotKeyCoolDown = HOTKEYRESET;
                    ReleasePlayMouseCapture();
                    m_mode = EditorMode::PLAY;
                    Audio::SetScenePaused(false);
                }
            }

            ImGui::SameLine();

            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.50f, 0.18f, 0.19f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.64f, 0.23f, 0.24f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.76f, 0.28f, 0.29f, 1.0f));
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 1, 1, 1));
            const bool stopPressed = Tool(Icon::Stop, "Stop", "Stop and restore edits (Ctrl+Q)", compact);
            ImGui::PopStyleColor(4);
            if (stopPressed || (ImGui::IsKeyDown(ImGuiKey_Q) && ImGui::IsKeyDown(ImGuiKey_LeftCtrl) && hotKeyCoolDown < 0.0f))
            {
                hotKeyCoolDown = HOTKEYRESET;
                StopPlayMode();
            }
        }

        hotKeyCoolDown -= Time::UnscaledDeltaTime();

        if (m_mode == EditorMode::EDIT && !m_playStatus.empty())
        {
            ImGui::SameLine();
            const float maxWidth = std::max(40.f, ImGui::GetContentRegionAvail().x - 16 * ImGui::GetFontSize());
            const auto pos = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(std::min(maxWidth, ImGui::CalcTextSize(m_playStatus.c_str()).x), ImGui::GetFrameHeight()));
            const auto end = ImGui::GetItemRectMax();
            const ImVec4 clip(pos.x, pos.y, end.x, end.y);
            ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                ImVec2(pos.x, pos.y + ImGui::GetStyle().FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text),
                m_playStatus.c_str(), nullptr, 0, &clip);
            ImGui::SetItemTooltip("%s", m_playStatus.c_str());
            if (m_playPending)
            {
                ImGui::SameLine();
                if (ImGui::Button("Cancel##PendingPlay"))
                {
                    m_playPending = false;
                    m_playStatus.clear();
                }
            }
#if CANIS_CSHARP
            else if (m_csharp && m_csharp->HasBuildError())
            {
                ImGui::SameLine();
                if (ImGui::Button("Build errors##PendingPlay")) m_showScriptEditor = true;
            }
#endif
        }

        ToolDivider();
        DrawEditorWindowMenu();

        const float statsWidth = ImGui::GetFontSize() * 6.8f;
        if (ImGui::GetWindowWidth() - ImGui::GetItemRectMax().x + viewport->WorkPos.x > statsWidth + 20)
        {
            ImGui::SameLine(ImGui::GetWindowWidth() - statsWidth - ImGui::GetStyle().WindowPadding.x);
            char fps[32];
            std::snprintf(fps, sizeof(fps), "%.0f FPS", m_app->FPS());
            ImGui::PushID("ToolbarProfiler");
            if (Tool(Icon::Stats, fps, nullptr, false, m_showSystemsPanel))
                m_showSystemsPanel = !m_showSystemsPanel;
            if (ImGui::IsItemHovered())
            {
                const auto &entities = m_scene->GetEntities();
                ImGui::SetTooltip("Toggle Profiler\n%zu entities\nUpdate %.2f ms   Draw %.2f ms   Present %.2f ms",
                    static_cast<size_t>(std::count_if(entities.begin(), entities.end(), [](auto *e) { return e != nullptr; })),
                    m_app->UpdateTimeMs(), m_app->RenderTimeMs(), RenderMetrics::Latest().presentMs);
            }
            ImGui::PopID();
        }

        ImGui::End();
        DrawReloadBuildPopup();
        m_release.Draw(static_cast<SDL_Window*>(m_window->GetSDLWindow()), [this]()
        {
            return SaveScriptDocuments() && SaveActiveSceneTab();
        });
        if (!m_vrPlayError.empty()) ImGui::OpenPopup("Headset Play");
        ImGui::SetNextWindowSize(ImVec2(580,0), ImGuiCond_Appearing);
        if (ImGui::BeginPopupModal("Headset Play", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextWrapped("Unable to keep the headset session running: %s", m_vrPlayError.c_str());
            ImGui::TextWrapped("Check the connected headset and active OpenXR runtime, then try Play again. VR Simulation works without a headset.");
            if (ImGui::Button("Close")) { m_vrPlayError.clear(); ImGui::CloseCurrentPopup(); }
            ImGui::EndPopup();
        }
    }

    bool Editor::TryGetSceneViewMouseRay(Vector3 &_origin, Vector3 &_direction, float &_length) const
    {
        if (!m_gameViewHovered || m_gameViewportDrawWidth <= 0.0f || m_gameViewportDrawHeight <= 0.0f)
            return false;

        const ImVec2 mousePos = ImGui::GetMousePos();
        const float localX = mousePos.x - m_gameViewportPosX;
        const float localY = mousePos.y - m_gameViewportPosY;
        if (localX < 0.0f || localY < 0.0f || localX >= m_gameViewportDrawWidth || localY >= m_gameViewportDrawHeight)
            return false;

        const float ndcX = (localX / m_gameViewportDrawWidth) * 2.0f - 1.0f;
        const float ndcY = 1.0f - (localY / m_gameViewportDrawHeight) * 2.0f;
        const Matrix4 inverseViewProjection = glm::inverse(m_scene->GetEditorCamera3DProjection() * m_scene->GetEditorCamera3DView());
        const Vector4 nearClip = inverseViewProjection * Vector4(ndcX, ndcY, -1.0f, 1.0f);
        const Vector4 farClip = inverseViewProjection * Vector4(ndcX, ndcY, 1.0f, 1.0f);
        if (std::abs(nearClip.w) < 0.00001f || std::abs(farClip.w) < 0.00001f)
            return false;

        const Vector3 worldNear = Vector3(nearClip) / nearClip.w;
        const Vector3 worldFar = Vector3(farClip) / farClip.w;
        const Vector3 ray = worldFar - worldNear;
        const float rayLength = glm::length(ray);
        if (rayLength < 0.00001f)
            return false;

        _origin = worldNear;
        _direction = ray / rayLength;
        _length = rayLength;
        return true;
    }

    bool Editor::TryGetTerrainBrushHit(Entity *_entity, Vector3 &_localPoint, Vector3 &_worldPoint) const
    {
        if (_entity == nullptr || !_entity->HasComponent<Terrain>() || !_entity->HasComponent<Transform>())
            return false;

        TerrainAsset *asset = AssetManager::GetTerrain(AssetManager::ResolvePath(_entity->GetComponent<Terrain>().terrain));
        if (asset == nullptr)
            return false;

        Vector3 rayOrigin = Vector3(0.0f);
        Vector3 rayDirection = Vector3(0.0f);
        float rayLength = 0.0f;
        if (!TryGetSceneViewMouseRay(rayOrigin, rayDirection, rayLength))
            return false;

        TerrainTileInfo tile = {};
        tile.entity = _entity;
        tile.asset = asset;
        tile.center = _entity->GetComponent<Transform>().position;
        tile.model = _entity->GetComponent<Transform>().GetModelMatrix();
        tile.inverseModel = glm::inverse(tile.model);

        float worldDistance = 0.0f;
        return TryIntersectTerrainTile(tile, rayOrigin, rayOrigin + rayDirection * rayLength, _localPoint, _worldPoint, worldDistance);
    }

    bool Editor::TryGetTerrainBrushHit(Vector3 &_worldPoint, Entity *&_hitEntity, Vector3 &_hitLocalPoint) const
    {
        _worldPoint = Vector3(0.0f);
        _hitEntity = nullptr;
        _hitLocalPoint = Vector3(0.0f);

        Vector3 rayOrigin = Vector3(0.0f);
        Vector3 rayDirection = Vector3(0.0f);
        float rayLength = 0.0f;
        if (!TryGetSceneViewMouseRay(rayOrigin, rayDirection, rayLength))
            return false;

        const Vector3 rayEnd = rayOrigin + rayDirection * rayLength;
        const std::vector<TerrainTileInfo> tiles = CollectTerrainTiles(m_scene);
        float bestDistance = std::numeric_limits<float>::max();
        bool hit = false;
        for (const TerrainTileInfo &tile : tiles)
        {
            Vector3 localPoint = Vector3(0.0f);
            Vector3 worldPoint = Vector3(0.0f);
            float worldDistance = 0.0f;
            if (!TryIntersectTerrainTile(tile, rayOrigin, rayEnd, localPoint, worldPoint, worldDistance))
                continue;

            if (worldDistance < bestDistance)
            {
                bestDistance = worldDistance;
                _worldPoint = worldPoint;
                _hitEntity = tile.entity;
                _hitLocalPoint = localPoint;
                hit = true;
            }
        }

        return hit;
    }

    bool Editor::DrawTerrainExpansionGizmos(Entity *_selected, TerrainAsset *_selectedAsset)
    {
        if (_selected == nullptr || _selectedAsset == nullptr || m_scene == nullptr || !_selected->HasComponent<Transform>())
            return false;

        const std::string sourceTerrainPath = AssetManager::ResolvePath(_selected->GetComponent<Terrain>().terrain);
        if (sourceTerrainPath.empty())
            return false;

        const std::vector<TerrainTileInfo> tiles = CollectTerrainTiles(m_scene);
        const TerrainTileInfo *selectedTile = FindTerrainTile(tiles, _selected);
        if (selectedTile == nullptr)
            return false;

        Vector3 rayOrigin = Vector3(0.0f);
        Vector3 rayDirection = Vector3(0.0f);
        float rayLength = 0.0f;
        const bool hasRay = TryGetSceneViewMouseRay(rayOrigin, rayDirection, rayLength);
        const float tolerance = TerrainTileTolerance(*_selectedAsset);
        const TerrainTileDirection directions[] = {
            TerrainTileDirection::NORTH,
            TerrainTileDirection::EAST,
            TerrainTileDirection::SOUTH,
            TerrainTileDirection::WEST};

        for (TerrainTileDirection direction : directions)
        {
            const Vector3 neighborCenter = TerrainTileNeighborCenter(*selectedTile, direction);
            if (FindTerrainTileAtCenter(tiles, neighborCenter, tolerance) != nullptr)
                continue;

            Vector3 hit = Vector3(0.0f);
            const bool hovered = hasRay && RayIntersectsTerrainCell(
                rayOrigin,
                rayDirection,
                rayLength,
                neighborCenter,
                _selectedAsset->size,
                hit);
            const Color color = hovered
                ? Color(0.55f, 0.95f, 1.0f, 1.0f)
                : Color(0.2f, 0.65f, 1.0f, 0.65f);
            DrawTerrainCellOutline(m_scene, neighborCenter, _selectedAsset->size, color);

            if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !m_terrainStrokeActive)
                return TryCreateAdjacentTerrainTile(*_selected, *_selectedAsset, sourceTerrainPath, static_cast<int>(direction));
        }

        return false;
    }

    bool Editor::TryCreateAdjacentTerrainTile(
        Entity &_sourceEntity,
        TerrainAsset &_sourceAsset,
        const std::string &_sourceTerrainPath,
        int _direction)
    {
        if (m_scene == nullptr || !_sourceEntity.HasComponent<Transform>())
            return false;

        const TerrainTileDirection direction = static_cast<TerrainTileDirection>(_direction);
        namespace fs = std::filesystem;
        const fs::path sourcePath(_sourceTerrainPath);
        const fs::path folderPath = sourcePath.parent_path().empty() ? fs::path("assets") : sourcePath.parent_path();
        const std::string newStem = sourcePath.stem().string() + "_" + TerrainTileDirectionName(direction);
        const fs::path terrainPath = BuildUniqueAssetPath(folderPath, newStem, ".terrain");
        const std::string terrainPathString = terrainPath.generic_string();

        TerrainAsset terrainAsset = {};
        terrainAsset.version = _sourceAsset.version;
        terrainAsset.size = _sourceAsset.size;
        terrainAsset.cellSize = _sourceAsset.cellSize;
        terrainAsset.SetSplatmapSize(_sourceAsset.GetSplatmapWidth(), _sourceAsset.GetSplatmapHeight());
        terrainAsset.materialUUID = _sourceAsset.materialUUID;
        terrainAsset.materialPath = _sourceAsset.materialPath;
        terrainAsset.selectedTool = _sourceAsset.selectedTool;
        terrainAsset.selectedLayer = _sourceAsset.selectedLayer;
        terrainAsset.brushRadius = _sourceAsset.brushRadius;
        terrainAsset.brushStrength = _sourceAsset.brushStrength;
        terrainAsset.flattenHeight = _sourceAsset.flattenHeight;
        for (int i = 0; i < TerrainAsset::MaxLayers; ++i)
            terrainAsset.layers[i] = _sourceAsset.layers[i];
        terrainAsset.EnsureDefaults();

        const int sourceWidth = _sourceAsset.GetSampleWidth();
        const int sourceDepth = _sourceAsset.GetSampleDepth();
        const int newWidth = terrainAsset.GetSampleWidth();
        const int newDepth = terrainAsset.GetSampleDepth();
        if (direction == TerrainTileDirection::EAST || direction == TerrainTileDirection::WEST)
        {
            const int sourceX = direction == TerrainTileDirection::EAST ? sourceWidth - 1 : 0;
            for (int z = 0; z < newDepth; ++z)
            {
                const int sourceZ = RemapTerrainEdgeIndex(z, newDepth, sourceDepth);
                const float height = _sourceAsset.GetHeight(sourceX, sourceZ);
                for (int x = 0; x < newWidth; ++x)
                    terrainAsset.SetHeight(x, z, height);
            }
        }
        else
        {
            const int sourceZ = direction == TerrainTileDirection::NORTH ? sourceDepth - 1 : 0;
            for (int x = 0; x < newWidth; ++x)
            {
                const int sourceX = RemapTerrainEdgeIndex(x, newWidth, sourceWidth);
                const float height = _sourceAsset.GetHeight(sourceX, sourceZ);
                for (int z = 0; z < newDepth; ++z)
                    terrainAsset.SetHeight(x, z, height);
            }
        }

        const int sourceSplatWidth = _sourceAsset.GetSplatmapWidth();
        const int sourceSplatHeight = _sourceAsset.GetSplatmapHeight();
        const int newSplatWidth = terrainAsset.GetSplatmapWidth();
        const int newSplatHeight = terrainAsset.GetSplatmapHeight();
        if (direction == TerrainTileDirection::EAST || direction == TerrainTileDirection::WEST)
        {
            const int sourceX = direction == TerrainTileDirection::EAST ? sourceSplatWidth - 1 : 0;
            for (int z = 0; z < newSplatHeight; ++z)
            {
                const int sourceZ = RemapTerrainEdgeIndex(z, newSplatHeight, sourceSplatHeight);
                const auto pixel = GetTerrainSplatPixel(_sourceAsset, sourceX, sourceZ);
                for (int x = 0; x < newSplatWidth; ++x)
                    SetTerrainSplatPixel(terrainAsset, x, z, pixel);
            }
        }
        else
        {
            const int sourceZ = direction == TerrainTileDirection::NORTH ? sourceSplatHeight - 1 : 0;
            for (int x = 0; x < newSplatWidth; ++x)
            {
                const int sourceX = RemapTerrainEdgeIndex(x, newSplatWidth, sourceSplatWidth);
                const auto pixel = GetTerrainSplatPixel(_sourceAsset, sourceX, sourceZ);
                for (int z = 0; z < newSplatHeight; ++z)
                    SetTerrainSplatPixel(terrainAsset, x, z, pixel);
            }
        }
        terrainAsset.MarkSplatmapDirty();

        const SceneHistoryState beforeState = CaptureSceneHistoryState();
        if (!terrainAsset.Save(terrainPathString))
        {
            Debug::Warning("Failed to create adjacent terrain asset '%s'.", terrainPathString.c_str());
            return false;
        }

        (void)AssetManager::GetMetaFile(terrainPathString);
        RefreshMetaFileTimestamp(terrainPathString);

        Transform &sourceTransform = _sourceEntity.GetComponent<Transform>();
        const Vector2 offset = TerrainTileDirectionOffset(direction);
        Entity *entity = m_scene->CreateEntity(MakeUniqueEntityName(*m_scene, std::string("Terrain ") + TerrainTileDirectionName(direction)));
        if (entity == nullptr)
            return false;

        Transform &transform = *entity->AddComponent<Transform>();
        transform.position = Vector3(
            sourceTransform.position.x + offset.x * _sourceAsset.size.x,
            sourceTransform.position.y,
            sourceTransform.position.z + offset.y * _sourceAsset.size.y);
        transform.rotation = sourceTransform.rotation;
        transform.scale = sourceTransform.scale;

        Terrain &terrain = *entity->AddComponent<Terrain>();
        terrain.terrain = MakeTerrainAssetHandleFromPath(terrainPathString);
        Rigidbody &rigidbody = entity->AddOrReplaceComponent<Rigidbody>();
        rigidbody.motionType = RigidbodyMotionType::STATIC;
        rigidbody.useGravity = false;
        rigidbody.layer = Rigidbody::DefaultLayer;
        rigidbody.mask = Rigidbody::DefaultMask;

        RebuildTerrainEntity(*entity);
        RebuildTerrainEntity(_sourceEntity);
        FocusEntity(entity);
        m_terrainToolEnabled = true;
        m_assetPaths = FindFilesInFolder("assets", "");
        CommitSceneHistoryImmediateChange(beforeState);
        return true;
    }

    void Editor::RebuildTerrainEntity(Entity &_entity)
    {
        (void)Canis::RebuildTerrainEntity(_entity);
    }

    void ApplyTerrainBrushSample(TerrainAsset &tileAsset, const Matrix4 &model, Vector3 worldPoint,
        float radius, float strength, int selectedTool, int selectedLayer, float flattenHeight,
        bool shift, bool &changedTileHeights, bool &changedTilePaint, float exponent = 1.0f)
    {
        if (selectedTool != 4)
        {
            const int width = tileAsset.GetSampleWidth();
            const int depth = tileAsset.GetSampleDepth();
            for (int z = 0; z < depth; ++z)
            {
                for (int x = 0; x < width; ++x)
                {
                    const Vector3 localSample = tileAsset.GetLocalPosition(x, z);
                    const Vector3 worldSample = Vector3(model * Vector4(localSample, 1.0f));
                    const float distance = glm::distance(Vector2(worldSample.x, worldSample.z), Vector2(worldPoint.x, worldPoint.z));
                    if (distance > radius)
                        continue;

                    const float falloff = std::pow(1.0f - distance / radius, exponent);
                    const float amount = strength * falloff * 0.08f;
                    if (selectedTool == 0 || selectedTool == 1)
                    {
                        const float direction = (selectedTool == 1 || shift) ? -1.0f : 1.0f;
                        tileAsset.SetHeight(x, z, tileAsset.GetHeight(x, z) + direction * amount);
                        changedTileHeights = true;
                    }
                    else if (selectedTool == 2)
                    {
                        float total = 0.0f;
                        int count = 0;
                        for (int oz = -1; oz <= 1; ++oz)
                        {
                            for (int ox = -1; ox <= 1; ++ox)
                            {
                                total += tileAsset.GetHeight(x + ox, z + oz);
                                count++;
                            }
                        }
                        const float average = total / static_cast<float>(std::max(count, 1));
                        tileAsset.SetHeight(x, z, glm::mix(tileAsset.GetHeight(x, z), average, std::min(amount, 1.0f)));
                        changedTileHeights = true;
                    }
                    else if (selectedTool == 3)
                    {
                        tileAsset.SetHeight(x, z, glm::mix(tileAsset.GetHeight(x, z), flattenHeight, std::min(amount, 1.0f)));
                        changedTileHeights = true;
                    }
                }
            }
        }
        else
        {
            const int splatWidth = tileAsset.GetSplatmapWidth();
            const int splatHeight = tileAsset.GetSplatmapHeight();
            for (int z = 0; z < splatHeight; ++z)
            {
                for (int x = 0; x < splatWidth; ++x)
                {
                    const float px = -tileAsset.size.x * 0.5f + (static_cast<float>(x) / static_cast<float>(std::max(1, splatWidth - 1))) * tileAsset.size.x;
                    const float pz = -tileAsset.size.y * 0.5f + (static_cast<float>(z) / static_cast<float>(std::max(1, splatHeight - 1))) * tileAsset.size.y;
                    const Vector3 worldSample = Vector3(model * Vector4(px, 0.0f, pz, 1.0f));
                    const float distance = glm::distance(Vector2(worldSample.x, worldSample.z), Vector2(worldPoint.x, worldPoint.z));
                    if (distance > radius)
                        continue;

                    const float falloff = std::pow(1.0f - distance / radius, exponent);
                    const float gain = std::clamp(strength * falloff * 0.35f, 0.0f, 1.0f);
                    if (gain <= 0.0f)
                        continue;

                    const int index = tileAsset.GetSplatIndex(x, z);
                    if (index < 0 || index + 3 >= static_cast<int>(tileAsset.splatmap.size()))
                        continue;

                    float weights[TerrainAsset::MaxLayers] = {
                        tileAsset.splatmap[index + 0] / 255.0f,
                        tileAsset.splatmap[index + 1] / 255.0f,
                        tileAsset.splatmap[index + 2] / 255.0f,
                        tileAsset.splatmap[index + 3] / 255.0f
                    };

                    float total = 0.0f;
                    for (float weight : weights)
                        total += weight;

                    if (total <= 0.0001f)
                    {
                        for (int channel = 0; channel < TerrainAsset::MaxLayers; ++channel)
                            weights[channel] = 0.0f;
                        weights[0] = 1.0f;
                        total = 1.0f;
                    }
                    else
                    {
                        for (int channel = 0; channel < TerrainAsset::MaxLayers; ++channel)
                            weights[channel] /= total;
                    }

                    const float selectedBefore = weights[selectedLayer];
                    const float appliedGain = std::min(gain, 1.0f - selectedBefore);
                    const float otherTotal = std::max(1.0f - selectedBefore, 0.0f);
                    if (appliedGain <= 0.0f || otherTotal <= 0.0001f)
                        continue;

                    for (int channel = 0; channel < TerrainAsset::MaxLayers; ++channel)
                    {
                        if (channel == selectedLayer)
                            continue;

                        weights[channel] = std::max(0.0f, weights[channel] - appliedGain * (weights[channel] / otherTotal));
                    }
                    weights[selectedLayer] = std::min(1.0f, selectedBefore + appliedGain);

                    total = 0.0f;
                    for (float weight : weights)
                        total += weight;
                    total = std::max(total, 0.0001f);
                    for (int channel = 0; channel < TerrainAsset::MaxLayers; ++channel)
                        tileAsset.splatmap[index + channel] = static_cast<unsigned char>(std::round(std::clamp(weights[channel] / total, 0.0f, 1.0f) * 255.0f));
                    changedTilePaint = true;
                }
            }
        }
    }

    void Editor::UpdateTerrainBrush()
    {
        if (!m_terrainToolEnabled || m_scene == nullptr || m_mode != EditorMode::EDIT || m_sceneCameraMode != SceneCameraMode::SCENE_CAMERA_3D)
            return;

        m_scene->ClearDebugGizmoLines();

        Entity *selected = nullptr;
        if (m_index >= 0 && m_index < static_cast<int>(m_scene->GetEntities().size()))
            selected = m_scene->GetEntities()[m_index];
        if (selected == nullptr || !selected->HasComponent<Terrain>())
        {
            m_terrainToolEnabled = false;
            m_scene->ClearDebugGizmoLines();
            return;
        }

        Terrain &terrainComponent = selected->GetComponent<Terrain>();
        TerrainAsset *asset = AssetManager::GetTerrain(AssetManager::ResolvePath(terrainComponent.terrain));
        if (asset == nullptr)
        {
            m_terrainToolEnabled = false;
            m_scene->ClearDebugGizmoLines();
            return;
        }

        Vector3 worldPoint = Vector3(0.0f);
        Entity *hitEntity = nullptr;
        Vector3 hitLocalPoint = Vector3(0.0f);
        if (DrawTerrainExpansionGizmos(selected, asset))
            return;

        const bool hasHit = TryGetTerrainBrushHit(worldPoint, hitEntity, hitLocalPoint);
        TerrainAsset *hitAsset = nullptr;
        if (hitEntity != nullptr && hitEntity->HasComponent<Terrain>())
            hitAsset = AssetManager::GetTerrain(AssetManager::ResolvePath(hitEntity->GetComponent<Terrain>().terrain));

        m_terrainBrushDebugValid = false;
        if (hasHit && hitAsset != nullptr)
        {
            const int splatWidth = hitAsset->GetSplatmapWidth();
            const int splatHeight = hitAsset->GetSplatmapHeight();
            const int splatX = std::clamp(
                static_cast<int>(std::round(((hitLocalPoint.x + hitAsset->size.x * 0.5f) / hitAsset->size.x) * static_cast<float>(std::max(1, splatWidth - 1)))),
                0,
                std::max(0, splatWidth - 1));
            const int splatZ = std::clamp(
                static_cast<int>(std::round(((hitLocalPoint.z + hitAsset->size.y * 0.5f) / hitAsset->size.y) * static_cast<float>(std::max(1, splatHeight - 1)))),
                0,
                std::max(0, splatHeight - 1));
            const int splatIndex = hitAsset->GetSplatIndex(splatX, splatZ);
            if (splatIndex >= 0 && splatIndex + 3 < static_cast<int>(hitAsset->splatmap.size()))
            {
                m_terrainBrushDebugValid = true;
                m_terrainBrushDebugX = splatX;
                m_terrainBrushDebugZ = splatZ;
                m_terrainBrushDebugWeights[0] = hitAsset->splatmap[splatIndex + 0];
                m_terrainBrushDebugWeights[1] = hitAsset->splatmap[splatIndex + 1];
                m_terrainBrushDebugWeights[2] = hitAsset->splatmap[splatIndex + 2];
                m_terrainBrushDebugWeights[3] = hitAsset->splatmap[splatIndex + 3];
            }
        }

        if (hasHit)
        {
            constexpr int segments = 32;
            Vector3 previous = Vector3(0.0f);
            bool hasPrevious = false;
            const std::vector<TerrainTileInfo> tiles = CollectTerrainTiles(m_scene);
            for (int i = 0; i <= segments; ++i)
            {
                const float angle = (static_cast<float>(i) / static_cast<float>(segments)) * 6.28318530718f;
                Vector3 ringWorld(
                    worldPoint.x + std::cos(angle) * asset->brushRadius,
                    worldPoint.y,
                    worldPoint.z + std::sin(angle) * asset->brushRadius);
                float ringHeight = 0.0f;
                if (!TrySampleTerrainWorldHeight(tiles, ringWorld, ringHeight))
                    continue;
                ringWorld.y = ringHeight + 0.03f;
                if (hasPrevious)
                    m_scene->DrawDebugGizmoLine(previous, ringWorld, Color(0.2f, 0.75f, 1.0f, 1.0f));
                previous = ringWorld;
                hasPrevious = true;
            }
        }

        const bool mouseDown = hasHit && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool mouseClicked = hasHit && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        if (mouseClicked && !m_terrainStrokeActive)
        {
            m_terrainStrokeActive = true;
            m_terrainStrokeEntity = selected->GetUUID();
            m_terrainStrokeBeforeState = CaptureSceneHistoryState();
        }

        std::unordered_set<Entity*> changedHeightEntities = {};
        std::unordered_set<Entity*> changedPaintEntities = {};
        if (mouseDown)
        {
            const std::vector<TerrainTileInfo> tiles = CollectTerrainTiles(m_scene);
            const float radius = std::max(asset->brushRadius, 0.05f);
            const float strength = std::max(asset->brushStrength, 0.0f);
            const int selectedTool = std::clamp(asset->selectedTool, 0, 4);
            const int selectedLayer = std::clamp(asset->selectedLayer, 0, TerrainAsset::MaxLayers - 1);

            for (const TerrainTileInfo &tile : tiles)
            {
                if (tile.entity == nullptr || tile.asset == nullptr || !TerrainTileIntersectsWorldCircle(tile, worldPoint, radius))
                    continue;

                TerrainAsset &tileAsset = *tile.asset;
                bool changedTileHeights = false;
                bool changedTilePaint = false;
                ApplyTerrainBrushSample(tileAsset, tile.model, worldPoint, radius, strength,
                    selectedTool, selectedLayer, asset->flattenHeight, ImGui::GetIO().KeyShift,
                    changedTileHeights, changedTilePaint);

                if (changedTileHeights)
                    changedHeightEntities.insert(tile.entity);
                if (changedTilePaint)
                {
                    tileAsset.MarkSplatmapDirty();
                    changedPaintEntities.insert(tile.entity);
                }
            }

            if (!changedHeightEntities.empty())
                SynchronizeTerrainHeightEdges(tiles, changedHeightEntities);
            if (!changedPaintEntities.empty())
                SynchronizeTerrainPaintEdges(tiles, changedPaintEntities);
        }

        for (Entity *entity : changedHeightEntities)
        {
            if (entity != nullptr)
                RebuildTerrainEntity(*entity);
        }

        for (Entity *entity : changedPaintEntities)
        {
            if (entity == nullptr || !entity->HasComponent<Terrain>())
                continue;

            TerrainAsset *changedAsset = AssetManager::GetTerrain(AssetManager::ResolvePath(entity->GetComponent<Terrain>().terrain));
            if (changedAsset != nullptr)
                (void)UploadTerrainSplatmapTexture(*changedAsset);
        }

        if (m_terrainStrokeActive && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        {
            m_terrainStrokeActive = false;
            m_terrainStrokeEntity = UUID(0);
            CommitSceneHistoryImmediateChange(m_terrainStrokeBeforeState);
            m_terrainStrokeBeforeState = {};
        }
    }

    void Editor::SelectSprite2D()
    {
        if (ImGuizmo::IsOver() || ImGuizmo::IsUsing())
            return;

        if (!m_gameViewHovered || m_gameViewportWidth <= 0 || m_gameViewportHeight <= 0 ||
            m_gameViewportDrawWidth <= 0.0f || m_gameViewportDrawHeight <= 0.0f)
            return;

        ScopedSceneCanvasLayout canvasLayout(m_scene,m_window,m_sceneCameraMode==SceneCameraMode::SCENE_CAMERA_2D,
            m_gameViewportWidth,m_gameViewportHeight,m_editorCamera2DPosition,m_editorCamera2DScale);

        ImVec2 mousePos = ImGui::GetMousePos();
        float localX = mousePos.x - m_gameViewportPosX;
        float localY = mousePos.y - m_gameViewportPosY;
        float logicalWidth = static_cast<float>((m_gameTextureWidth > 0) ? m_gameTextureWidth : m_window->GetWindowWidth());
        float logicalHeight = static_cast<float>((m_gameTextureHeight > 0) ? m_gameTextureHeight : m_window->GetWindowHeight());
        float scaleX = logicalWidth / m_gameViewportDrawWidth;
        float scaleY = logicalHeight / m_gameViewportDrawHeight;
        localX *= scaleX;
        localY *= scaleY;
        Vector2 mouse(localX, logicalHeight - localY);

        mouse = mouse - (Vector2(logicalWidth, logicalHeight) / 2.0f);

        const bool useEditorSceneCamera2D =
            m_mode != EditorMode::HIDDEN &&
            m_sceneCameraMode == SceneCameraMode::SCENE_CAMERA_2D;

        if (useEditorSceneCamera2D)
        {
            // The Scene camera scales the world before subtracting its pan.
            mouse = (mouse + m_editorCamera2DPosition) / m_editorCamera2DScale;
        }
        else
        {
            std::vector<Entity *> &entities = m_scene->GetEntities();
            for (Entity *entity : entities)
            {
                if (!entity)
                    continue;
                if (Camera2D *camera = (entity != nullptr && entity->HasComponent<Camera2D>() ? &entity->GetComponent<Camera2D>() : nullptr))
                {
                    if (camera->GetScale() != 0.f)
                        mouse = mouse / camera->GetScale() + camera->GetPosition();
                    break;
                }
            }
        }

        m_selectionMouseWorld = mouse;

        if (!m_sceneViewClicked)
            return;

        bool pickedDrawable = false;
        Entity* picked = nullptr;
        float pickedDepth = -FLT_MAX;
        float pickedArea = FLT_MAX;

        for (int i = 0; i < m_scene->GetEntities().size(); i++)
        {
            if (m_scene->GetEntities()[i] == nullptr)
                continue;

            Entity* candidate = m_scene->GetEntities()[i];
            RectLayout *transform = (candidate != nullptr && candidate->HasComponent<RectLayout>())
                ? &candidate->GetComponent<RectLayout>()
                : nullptr;

            if (transform == nullptr)
                continue;

            if (!transform->IsActiveInHierarchy() ||
                transform->GetCanvasRenderMode() == CanvasRenderMode::WORLD_SPACE)
                continue;

            const RectLayoutRenderBounds bounds = GetRenderBounds(*candidate, *transform);
            float globalRotation = transform->GetRotation();
            Vector2 selectionMouse = mouse;

            if (globalRotation != 0.0f)
            {
                RotatePointAroundPivot(
                    selectionMouse,
                    bounds.rotationPivot,
                    globalRotation);
            }

            if (selectionMouse.x > bounds.min.x &&
                selectionMouse.x < bounds.min.x + bounds.size.x &&
                selectionMouse.y > bounds.min.y &&
                selectionMouse.y < bounds.min.y + bounds.size.y)
            {
                auto* sprite = candidate->TryGetComponent<Sprite2D>();
                auto* text = candidate->TryGetComponent<Text>();
                const bool drawable = (sprite && sprite->color.a > 0) ||
                                      (text && !text->text.empty() && text->color.a > 0);
                const float depth = transform->GetDepth();
                const float area = bounds.size.x * bounds.size.y;
                // Stretched grouping rects must not steal clicks from their visible children.
                if ((drawable && (!pickedDrawable || depth >= pickedDepth)) ||
                    (!drawable && !pickedDrawable && area < pickedArea))
                {
                    picked = candidate;
                    pickedDrawable = drawable;
                    pickedDepth = depth;
                    pickedArea = area;
                }
            }
        }
        if (picked && !picked->EditorLocked())
            SelectEntity(picked, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyCtrl);
    }

    void Editor::SelectModel3D()
    {
        if (ImGuizmo::IsOver() || ImGuizmo::IsUsing())
            return;

        if (m_scene == nullptr || m_window == nullptr)
            return;

        if (!m_gameViewHovered || m_gameViewportWidth <= 0 || m_gameViewportHeight <= 0 ||
            m_gameViewportDrawWidth <= 0.0f || m_gameViewportDrawHeight <= 0.0f)
        {
            return;
        }

        if (!m_sceneViewClicked)
            return;

        const int targetWidth = (m_gameTextureWidth > 0) ? m_gameTextureWidth : m_window->GetWindowWidth();
        const int targetHeight = (m_gameTextureHeight > 0) ? m_gameTextureHeight : m_window->GetWindowHeight();
        if (targetWidth <= 0 || targetHeight <= 0)
            return;

        ImVec2 mousePos = ImGui::GetMousePos();
        const float localX = mousePos.x - m_gameViewportPosX;
        const float localY = mousePos.y - m_gameViewportPosY;
        if (localX < 0.0f || localY < 0.0f || localX >= m_gameViewportDrawWidth || localY >= m_gameViewportDrawHeight)
            return;

        const float scaleX = static_cast<float>(targetWidth) / m_gameViewportDrawWidth;
        const float scaleY = static_cast<float>(targetHeight) / m_gameViewportDrawHeight;
        const int pixelX = std::clamp(static_cast<int>(localX * scaleX), 0, targetWidth - 1);
        const int pixelY = std::clamp(targetHeight - 1 - static_cast<int>(localY * scaleY), 0, targetHeight - 1);

        if (auto *views = m_scene->GetRegistry().ctx().find<SceneGrid>(); views && views->sceneImage)
        {
            // WebGPU textures start at the top left. GL uses the opposite Y origin.
            const auto id = EditorGraphics::PickViewport(pixelX, targetHeight - 1 - pixelY);
            auto &entities = m_scene->GetEntities();
            if (id && id <= entities.size() && entities[id - 1])
                SelectEntity(entities[id - 1], ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyShift, ImGui::GetIO().KeyCtrl);
            return;
        }

        if (GraphicsBackend::webGPUOnly) return;
        EnsureGamePickingRenderTarget(targetWidth, targetHeight);
        if (m_gamePickingFramebuffer == 0)
            return;

        Shader &pickingShader = GetModelPickingShader();
        entt::registry &registry = m_scene->GetRegistry();

        glBindFramebuffer(GL_FRAMEBUFFER, m_gamePickingFramebuffer);
        glViewport(0, 0, targetWidth, targetHeight);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glDisable(GL_DITHER);
        glDepthMask(GL_TRUE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

        pickingShader.Use();
        pickingShader.SetMat4("P", m_scene->GetEditorCamera3DProjection());
        pickingShader.SetMat4("V", m_scene->GetEditorCamera3DView());

        auto modelView = registry.view<Transform, Model>();
        for (const entt::entity entityHandle : modelView)
        {
            Transform &transform = modelView.get<Transform>(entityHandle);
            Model &modelRenderer = modelView.get<Model>(entityHandle);
            Entity *entity = modelRenderer.entity;
            if (entity == nullptr)
                entity = transform.entity;

            const int entityIndex = entity ? m_scene->GetEntityIndex(*entity) : -1;
            if (entityIndex < 0 || !transform.IsActiveInHierarchy() || modelRenderer.modelId < 0)
                continue;

            ModelAsset *model = AssetManager::GetModel(modelRenderer.modelId);
            if (model == nullptr)
                continue;

            const ModelAsset::Pose3D *pose = nullptr;
            if (ModelAnimation *animation = registry.try_get<ModelAnimation>(entityHandle))
            {
                if (animation->poseModelId == modelRenderer.modelId &&
                    animation->poseGeometryRevision == model->GetGeometryRevision())
                    pose = &animation->pose;
            }

            const uint32_t entityId = static_cast<uint32_t>(entityIndex + 1);
            pickingShader.SetVec4("entityIdColor", EncodeEntityIdColor(entityId));
            model->Draw(
                pickingShader,
                transform.GetModelMatrix(),
                pose,
                -1,
                Color(1.0f),
                nullptr,
                modelRenderer.nodeIndex,
                modelRenderer.applyNodeTransform);
        }

        pickingShader.UnUse();

        unsigned char pixel[4] = {0, 0, 0, 0};
        glReadPixels(pixelX, pixelY, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);

        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, m_window->GetWindowWidth(), m_window->GetWindowHeight());
        glEnable(GL_DITHER);
        glDisable(GL_DEPTH_TEST);

        const uint32_t entityId = DecodeEntityIdColor(pixel);
        if (entityId == 0)
            return;

        const int entityIndex = static_cast<int>(entityId) - 1;
        std::vector<Entity *> &entities = m_scene->GetEntities();
        if (entityIndex < 0 || entityIndex >= static_cast<int>(entities.size()) || entities[entityIndex] == nullptr)
            return;

        const bool additive = ImGui::GetIO().KeyCtrl || ImGui::GetIO().KeyShift;
        SelectEntity(entities[entityIndex], additive, ImGui::GetIO().KeyCtrl);
    }

    void Editor::DrawSelectionMouseDebug(Camera2D *_camera2D)
    {
        if (_camera2D == nullptr)
            return;

        Matrix4 projection = Matrix4(1.0f);
        if (m_scene != nullptr && m_scene->HasEditorCamera2DOverride())
        {
            projection = m_scene->GetEditorCamera2DMatrix();
        }
        else
        {
            _camera2D->UpdateMatrix();
            projection = _camera2D->GetCameraMatrix();
        }

        Canis::Shader &debugLineShader = GetDebugLineShader();

        const float halfSize = m_scene && m_scene->HasEditorCamera2DOverride()
            ? 7.f / m_editorCamera2DScale : 7.f;
        Vector2 vertices[4] = {
            Vector2(m_selectionMouseWorld.x - halfSize, m_selectionMouseWorld.y),
            Vector2(m_selectionMouseWorld.x + halfSize, m_selectionMouseWorld.y),
            Vector2(m_selectionMouseWorld.x, m_selectionMouseWorld.y - halfSize),
            Vector2(m_selectionMouseWorld.x, m_selectionMouseWorld.y + halfSize)
        };

        for (Vector2 &v : vertices)
            v = Vector2(projection * Vector4(v.x, v.y, 0.0f, 1.0f));

        GLuint VAO, VBO;
        glGenVertexArrays(1, &VAO);
        glGenBuffers(1, &VBO);

        glBindVertexArray(VAO);
        glBindBuffer(GL_ARRAY_BUFFER, VBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
        glEnableVertexAttribArray(0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(0);

        debugLineShader.Use();
        glBindVertexArray(VAO);
        glDrawArrays(GL_LINES, 0, 4);
        debugLineShader.UnUse();

        glDeleteVertexArrays(1, &VAO);
        glDeleteBuffers(1, &VBO);
    }

    void Editor::DrawBoundingBox(Camera2D *_camera2D)
    {
        if (_camera2D == nullptr)
            return;

        Matrix4 projection = Matrix4(1.0f);
        if (m_scene != nullptr && m_scene->HasEditorCamera2DOverride())
        {
            projection = m_scene->GetEditorCamera2DMatrix();
        }
        else
        {
            _camera2D->UpdateMatrix();
            projection = _camera2D->GetCameraMatrix();
        }

        Canis::Shader &debugLineShader = GetDebugLineShader();
        Entity &debugRectLayoutEntity = *m_scene->GetEntities()[m_index];
        RectLayout &rtc = debugRectLayoutEntity.GetComponent<RectLayout>();
        const RectLayoutRenderBounds bounds = GetRenderBounds(debugRectLayoutEntity, rtc);
        Vector2 vertices[4];

        vertices[0] = {bounds.min.x, bounds.min.y};
        vertices[1] = {bounds.min.x + bounds.size.x, bounds.min.y};
        vertices[2] = {bounds.min.x + bounds.size.x, bounds.min.y + bounds.size.y};
        vertices[3] = {bounds.min.x, bounds.min.y + bounds.size.y};


        for (Vector2 &v : vertices)
            RotatePointAroundPivot(
                v,
                bounds.rotationPivot,
                -rtc.GetRotation()
            );

        for (Vector2 &v : vertices)
            v = Vector2(projection * Vector4(v.x, v.y, 0.0f, 1.0f));

        GLuint VAO, VBO;
        glGenVertexArrays(1, &VAO);
        glGenBuffers(1, &VBO);

        glBindVertexArray(VAO);

        glBindBuffer(GL_ARRAY_BUFFER, VBO);
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void *)0);
        glEnableVertexAttribArray(0);

        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(0);

        debugLineShader.Use();

        glBindVertexArray(VAO);
        glDrawArrays(GL_LINE_LOOP, 0, 4);
        debugLineShader.UnUse();

        // clean up
        glDeleteVertexArrays(1, &VAO);
        glDeleteBuffers(1, &VBO);
    }
}
