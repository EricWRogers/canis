#include <Canis/FoliageBounds.hpp>
#include <Canis/Frustum.hpp>
#include <Canis/RenderMetrics.hpp>
#include <Canis/Shader.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <Canis/TerrainStream.hpp>
#include <cstdio>
#include <cstdlib>
#include <Canis/Terrain.hpp>

#include <Canis/AssetManager.hpp>

#include <algorithm>
#include <cmath>

namespace Canis
{
    namespace
    {
        bool SampleClampedTerrainHeight(
            const TerrainAsset &_terrain,
            float _localX,
            float _localZ,
            float &_height)
        {
            const int width = _terrain.GetSampleWidth();
            const int depth = _terrain.GetSampleDepth();
            if (width < 2 || depth < 2)
                return false;

            const float minX = -static_cast<float>(width - 1) * _terrain.cellSize * 0.5f;
            const float minZ = -static_cast<float>(depth - 1) * _terrain.cellSize * 0.5f;
            const float maxX = minX + static_cast<float>(width - 1) * _terrain.cellSize;
            const float maxZ = minZ + static_cast<float>(depth - 1) * _terrain.cellSize;
            return _terrain.SampleHeightBilinear(
                std::clamp(_localX, minX, maxX),
                std::clamp(_localZ, minZ, maxZ),
                _height);
        }

        bool TrySampleNeighborTerrainHeight(
            Entity &_entity,
            const TerrainAsset &_terrain,
            const Matrix4 &_sourceModel,
            const Matrix4 &_sourceInverseModel,
            float _localX,
            float _localZ,
            float &_height)
        {
            const Vector3 worldFlatPoint = Vector3(_sourceModel * Vector4(_localX, 0.0f, _localZ, 1.0f));

            for (Entity *candidate : _entity.scene.GetEntities())
            {
                if (candidate == nullptr || candidate == &_entity ||
                    !candidate->HasComponent<Terrain>() || !candidate->HasComponent<Transform>())
                    continue;

                const std::string terrainPath = AssetManager::ResolvePath(candidate->GetComponent<Terrain>().terrain);
                if (terrainPath.empty())
                    continue;

                TerrainAsset *neighborTerrain = AssetManager::GetTerrain(terrainPath);
                if (neighborTerrain == nullptr || neighborTerrain == &_terrain)
                    continue;

                const Transform &neighborTransform = candidate->GetComponent<Transform>();
                const Matrix4 neighborModel = neighborTransform.GetModelMatrix();
                const Matrix4 neighborInverseModel = glm::inverse(neighborModel);
                const Vector3 neighborLocal = Vector3(neighborInverseModel * Vector4(worldFlatPoint, 1.0f));

                float neighborHeight = 0.0f;
                if (!neighborTerrain->SampleHeightBilinear(neighborLocal.x, neighborLocal.z, neighborHeight))
                    continue;

                const Vector3 neighborWorldHeight = Vector3(neighborModel * Vector4(neighborLocal.x, neighborHeight, neighborLocal.z, 1.0f));
                const Vector3 sourceLocalHeight = Vector3(_sourceInverseModel * Vector4(neighborWorldHeight, 1.0f));
                _height = sourceLocalHeight.y;
                return true;
            }

            return false;
        }

        float SampleTerrainHeightForNormal(
            Entity &_entity,
            const TerrainAsset &_terrain,
            const Matrix4 &_sourceModel,
            const Matrix4 &_sourceInverseModel,
            float _localX,
            float _localZ)
        {
            float height = 0.0f;
            if (_terrain.SampleHeightBilinear(_localX, _localZ, height))
                return height;

            if (TrySampleNeighborTerrainHeight(
                    _entity,
                    _terrain,
                    _sourceModel,
                    _sourceInverseModel,
                    _localX,
                    _localZ,
                    height))
                return height;

            if (SampleClampedTerrainHeight(_terrain, _localX, _localZ, height))
                return height;

            return 0.0f;
        }

        Vector3 CalculateTerrainNormal(
            Entity &_entity,
            const TerrainAsset &_terrain,
            const Matrix4 &_sourceModel,
            const Matrix4 &_sourceInverseModel,
            int _x,
            int _z)
        {
            const Vector3 localPosition = _terrain.GetLocalPosition(_x, _z);
            const float cellSize = std::max(_terrain.cellSize, 0.01f);
            const float left = SampleTerrainHeightForNormal(_entity, _terrain, _sourceModel, _sourceInverseModel, localPosition.x - cellSize, localPosition.z);
            const float right = SampleTerrainHeightForNormal(_entity, _terrain, _sourceModel, _sourceInverseModel, localPosition.x + cellSize, localPosition.z);
            const float down = SampleTerrainHeightForNormal(_entity, _terrain, _sourceModel, _sourceInverseModel, localPosition.x, localPosition.z - cellSize);
            const float up = SampleTerrainHeightForNormal(_entity, _terrain, _sourceModel, _sourceInverseModel, localPosition.x, localPosition.z + cellSize);
            return glm::normalize(Vector3(left - right, 2.0f * std::max(_terrain.cellSize, 0.01f), down - up));
        }
    }

    namespace
    {
        void AppendChunk(Entity& _entity, TerrainAsset& _terrain, const TerrainChunk& _chunk,
                         bool _detail, ModelAsset::PrimitiveBuild3D& _out) {
            const auto* transform = _entity.TryGetComponent<Transform>();
            const auto matrix = transform ? transform->GetModelMatrix() : Matrix4(1);
            const auto inverse = glm::inverse(matrix);
            const Vector2 extent(_terrain.GetSampleWidth() - 1, _terrain.GetSampleDepth() - 1);
            _chunk.Build(_detail, [&](int x, int z) {
                ModelAsset::RenderVertex3D vertex;
                vertex.position = _terrain.GetLocalPosition(x, z);
                vertex.normal = CalculateTerrainNormal(_entity, _terrain, matrix, inverse, x, z);
                vertex.uv = Vector2(x, z) / extent;
                _out.vertices.push_back(vertex);
                return int(_out.vertices.size()) - 1;
            }, [&](unsigned a, unsigned b, unsigned c) {
                _out.indices.insert(_out.indices.end(), {a, b, c});
            });
        }
    }

    // A sibling .foliage file describes ground-anchored instance sets.
    // Keep compact plant records for the island. Only visible patches need
    // expanded instance matrices, retained briefly during camera turns.
    struct TerrainFoliage
    {
        struct Plant
        {
            Vector3 position;
            float yaw, scale;
        };

        struct Patch
        {
            int model = -1;
            Vector2 range{};
            Vector3 low{}, high{};
            FoliageBounds bounds;
            std::vector<Plant> plants;
            std::vector<Matrix4> matrices;
            std::chrono::steady_clock::time_point lastVisible{};

            void Prepare(const Matrix4& _matrix) {
                if (!matrices.empty())
                    return;
                matrices.reserve(plants.size());
                for (const auto& plant : plants)
                {
                    auto root = glm::translate(_matrix, plant.position);
                    auto oriented = glm::rotate(root, plant.yaw, Vector3(0,1,0));
                    matrices.push_back(glm::scale(oriented, Vector3(plant.scale)));
                }
            }
        };
        std::vector<Patch> patches;
        std::filesystem::file_time_type stamp{};
        std::chrono::steady_clock::time_point nextCheck{};
        Matrix4 transform{1};

        bool Load(const std::filesystem::path& _path, const TerrainAsset& _terrain, const Matrix4& _matrix) {
            std::ifstream input(_path);
            std::string word;
            int version = 0;
            if (!(input >> word >> version) || word != "CANIS_FOLIAGE" || version != 1)
                return false;

            std::vector<Patch> pending;
            size_t total = 0;
            while (input >> word)
            {
                std::string modelPath;
                Vector2 range;
                float margin;
                unsigned count;
                if (word != "layer" || !(input >> std::quoted(modelPath) >> range.x >> range.y >> margin >> count) ||
                    range.x < 0 || range.y <= range.x || margin <= 0 || count > 1000000 - total ||
                    modelPath.rfind("assets/", 0) != 0 || modelPath.find("..") != std::string::npos ||
                    !std::filesystem::is_regular_file(modelPath))
                    return false;

                int model = AssetManager::LoadModel(modelPath);
                if (model < 0)
                    return false;
                std::map<std::pair<int,int>, size_t> tiles;
                total += count;
                for (unsigned i = 0; i < count; ++i)
                {
                    float x, z, offset, scale, yaw, height;
                    Vector3 normal;
                    if (!(input >> x >> z >> offset >> scale >> yaw) || scale <= 0 ||
                        !SampleTerrainSurface(_terrain, Matrix4(1), {x,0,z}, height, normal))
                        return false;

                    // Smaller patches avoid drawing an entire terrain chunk for near grass.
                    const float span = std::min(TerrainChunk::cells * _terrain.cellSize,
                                                std::max(8.f * _terrain.cellSize, range.y * .55f));
                    const auto key = std::make_pair(int(std::floor((x + _terrain.size.x * .5f) / span)),
                                                    int(std::floor((z + _terrain.size.y * .5f) / span)));
                    const Vector3 root(x, height + offset, z);
                    auto [slot, created] = tiles.emplace(key, pending.size());
                    if (created)
                        pending.push_back({model, range, root, root, FoliageBounds(_matrix, root, root)});
                    auto& patch = pending[slot->second];
                    patch.low = glm::min(patch.low, root - Vector3(scale * margin));
                    patch.high = glm::max(patch.high, root + Vector3(scale * margin));
                    patch.plants.push_back({root, yaw, scale});
                }
            }
            if (!input.eof())
                return false;
            for (auto& patch : pending)
            {
                patch.bounds = FoliageBounds(_matrix, patch.low, patch.high);
                patch.plants.shrink_to_fit();
            }
            patches.swap(pending);
            if (std::getenv("CANIS_TERRAIN_TRACE"))
                std::fprintf(stderr, "Terrain foliage: %zu instances in %zu patches\n", total, patches.size());
            return true;
        }

        void Refresh(const TerrainAsset& _terrain, const Matrix4& _matrix) {
            const auto now = std::chrono::steady_clock::now();
            const bool moved = transform != _matrix;
            if (!moved && now < nextCheck)
                return;
            nextCheck = now + std::chrono::milliseconds(600);
            for (auto& patch : patches)
                if (!patch.matrices.empty() && now - patch.lastVisible > std::chrono::seconds(2))
                    std::vector<Matrix4>().swap(patch.matrices);
            auto path = std::filesystem::path(_terrain.GetPath()).replace_extension(".foliage");
            std::error_code ec;
            auto modified = std::filesystem::last_write_time(path, ec);
            if (ec)
            {
                if (ec == std::errc::no_such_file_or_directory)
                {
                    patches.clear();
                    stamp = {};
                }
                return;
            }
            if (!moved && stamp == modified)
                return;
            stamp = modified;
            if (moved)
            {
                transform = _matrix;
                for (auto& patch : patches)
                {
                    patch.bounds = FoliageBounds(transform, patch.low, patch.high);
                    patch.matrices.clear();
                }
            }
            if (!Load(path, _terrain, _matrix))
                std::fprintf(stderr, "Rejected foliage update for %s, keeping previous patches\n", path.string().c_str());
        }
    };

    void TerrainStream::DrawFoliage(Shader& _shader, const VisibilityView& _view, const MaterialAsset* _material) {
        if (!foliage || foliage->patches.empty())
            return;
        _shader.SetBool("canisTerrain", false);
        VisitVisibleFoliage(_view, [&](ModelAsset& model, const std::vector<Matrix4>& matrices, Vector2 range) {
            _shader.SetVec2("canisFoliageRange", range);
            model.DrawInstanced(_shader, matrices, -1, Color(1.f), -1, true, nullptr, _material);
            return true;
        });
        _shader.SetVec2("canisFoliageRange", Vector2(0));
    }

    bool TerrainStream::VisitVisibleFoliage(const VisibilityView& _view, const VisitPatch& visit) {
        if (!foliage) return true;
        const auto now = std::chrono::steady_clock::now();
        for (auto& patch : foliage->patches)
        {
            bool visible = false;
            for (int eye = 0; eye < _view.count && !visible; ++eye)
                visible = patch.bounds.InRange(_view.eye[eye], patch.range) &&
                    !BoundsOutsideFrustum(_view.clip[eye] * foliage->transform, patch.low, patch.high);
            const int level = patch.range.x > 0 ? 1 : 0;
            RenderMetrics::LOD(level, !visible);
            if (!visible)
                continue;
            if (auto* model = AssetManager::GetModel(patch.model))
            {
                patch.lastVisible = now;
                patch.Prepare(foliage->transform);
                RenderMetrics::SetLODLevel(level);
                if (!visit(*model, patch.matrices, patch.range)) return false;
            }
        }
        return true;
    }

    void TerrainStream::Rebuild(Entity& _entity, TerrainAsset& _terrain, ModelAsset::PrimitiveBuild3D& _overview) {
        foliage = std::make_shared<TerrainFoliage>();
        residency.Reset(_terrain.GetSampleWidth() - 1, _terrain.GetSampleDepth() - 1);
        tiles.clear();
        for (const auto& chunk : residency.chunks)
        {
            Tile tile;
            tile.range.first = unsigned(_overview.indices.size());
            AppendChunk(_entity, _terrain, chunk, false, _overview);
            tile.range.count = unsigned(_overview.indices.size()) - tile.range.first;
            tile.low = _terrain.GetLocalPosition(chunk.x, chunk.z);
            tile.high = _terrain.GetLocalPosition(chunk.x + chunk.width, chunk.z + chunk.depth);
            for (int z = chunk.z; z <= chunk.z + chunk.depth; ++z)
            {
                for (int x = chunk.x; x <= chunk.x + chunk.width; ++x)
                {
                    const float height = _terrain.GetHeight(x, z);
                    tile.low.y = std::min(tile.low.y, height);
                    tile.high.y = std::max(tile.high.y, height);
                }
            }
            tiles.push_back(tile);
        }
    }

    void TerrainStream::Update(Entity& _entity, TerrainAsset& _terrain, Vector3 _eye) {
        const auto matrix = _entity.GetComponent<Transform>().GetModelMatrix();
        if (foliage)
            foliage->Refresh(_terrain, matrix);
        const auto local = glm::inverse(matrix) * Vector4(_eye, 1);
        const float x = local.x / _terrain.cellSize + (_terrain.GetSampleWidth() - 1) * 0.5f;
        const float z = local.z / _terrain.cellSize + (_terrain.GetSampleDepth() - 1) * 0.5f;
        int loads = 0, evictions = 0;
        residency.Update(x, z, [&](int i) {
            std::vector<ModelAsset::PrimitiveBuild3D> geometry(1);
            geometry[0].materialSlot = 0;
            AppendChunk(_entity, _terrain, residency.chunks[i], true, geometry[0]);
            auto model = std::shared_ptr<ModelAsset>(new ModelAsset(), [](ModelAsset* asset) {
                asset->Free();
                delete asset;
            });
            if (!model->SetRuntimePrimitives(geometry, {"Terrain"}))
                return false;

            tiles[i].detail = std::move(model);
            ++loads;
            return true;
        }, [&](int i) {
            tiles[i].detail.reset();
            ++evictions;
        });
        if ((loads || evictions) && std::getenv("CANIS_TERRAIN_TRACE"))
        {
            int resident = 0;
            for (const auto& tile : tiles)
                resident += tile.detail != nullptr;
            std::fprintf(stderr, "Terrain chunks: loaded=%d evicted=%d resident=%d total=%zu\n",
                loads, evictions, resident, tiles.size());
        }
    }

    bool BuildTerrainCollision(const TerrainAsset& _terrain, std::vector<Vector3>& _vertices,
                               std::vector<u32>& _indices) {
        const int w = _terrain.GetSampleWidth(), d = _terrain.GetSampleDepth();
        _vertices.reserve(size_t(w) * d);
        _indices.reserve(size_t(w - 1) * (d - 1) * 6);
        TerrainChunk{0, 0, w - 1, d - 1}.Build(true, [&](int x, int z) {
            _vertices.push_back(_terrain.GetLocalPosition(x, z));
            return int(_vertices.size()) - 1;
        }, [&](unsigned a, unsigned b, unsigned c) {
            _indices.insert(_indices.end(), {a, b, c});
        });
        return !_indices.empty();
    }

    bool SampleTerrainSurface(Entity& _entity, const Vector3& _point, float& _height, Vector3& _normal) {
        auto* component = _entity.TryGetComponent<Terrain>();
        auto* transform = _entity.TryGetComponent<Transform>();
        if (!component || !transform)
            return false;

        const auto path = AssetManager::ResolvePath(component->terrain);
        auto* terrain = path.empty() ? nullptr : AssetManager::GetTerrain(path);
        if (!terrain || !(terrain->cellSize > 0))
            return false;

        return SampleTerrainSurface(*terrain, transform->GetModelMatrix(), _point, _height, _normal);
    }

    bool SampleTerrainSurface(const TerrainAsset& _terrain, const Matrix4& _model,
        const Vector3& _point, float& _height, Vector3& _normal) {
        if (!(_terrain.cellSize > 0))
            return false;
        // A tilted height field needs a vertical ray instead of a single XZ lookup.
        if (std::abs(_model[1].x) > 1e-6f || std::abs(_model[1].z) > 1e-6f || _model[1].y <= 0 ||
            std::abs(glm::determinant(_model)) < 1e-9f)
            return false;

        const auto inverse = glm::inverse(_model);
        const auto local = inverse * Vector4(_point, 1);
        const int lastX = _terrain.GetSampleWidth() - 1;
        const int lastZ = _terrain.GetSampleDepth() - 1;
        const float x = local.x / _terrain.cellSize + lastX * 0.5f;
        const float z = local.z / _terrain.cellSize + lastZ * 0.5f;
        if (lastX < 1 || lastZ < 1 || !(x >= 0 && z >= 0 && x <= lastX && z <= lastZ))
            return false;

        const int col = std::min(int(x), lastX - 1);
        const int row = std::min(int(z), lastZ - 1);
        // Use the same diagonal as RebuildTerrainEntity, including at cell edges.
        const auto a = _terrain.GetLocalPosition(col + 1, row);
        const auto b = _terrain.GetLocalPosition(col, row + 1);
        const auto c = x - col + z - row <= 1 ? _terrain.GetLocalPosition(col, row)
                                              : _terrain.GetLocalPosition(col + 1, row + 1);
        auto n = glm::cross(b - a, c - a);
        if (n.y < 0)
            n = -n;
        const float y = a.y - (n.x * (local.x - a.x) + n.z * (local.z - a.z)) / n.y;
        _height = (_model * Vector4(local.x, y, local.z, 1)).y;
        _normal = glm::normalize(Vector3(glm::transpose(inverse) * Vector4(n, 0)));
        return true;
    }

    bool RebuildTerrainEntity(Entity &_entity)
    {
        if (!_entity.HasComponent<Terrain>())
            return false;

        Terrain &terrainComponent = _entity.GetComponent<Terrain>();
        const std::string terrainPath = AssetManager::ResolvePath(terrainComponent.terrain);
        if (terrainPath.empty())
            return false;

        TerrainAsset *terrain = AssetManager::GetTerrain(terrainPath);
        if (terrain == nullptr)
            return false;

        terrainComponent.terrain.path = terrainPath;
        if (MetaFileAsset *meta = AssetManager::GetMetaFile(terrainPath))
            terrainComponent.terrain.uuid = meta->uuid;

        const int width = terrain->GetSampleWidth();
        const int depth = terrain->GetSampleDepth();
        if (width < 2 || depth < 2)
            return false;

        ModelAsset::PrimitiveBuild3D primitive = {};
        primitive.materialSlot = 0;
        if (auto* stream = _entity.TryGetComponent<TerrainStream>())
            stream->Rebuild(_entity, *terrain, primitive);
        else
        {
            primitive.vertices.reserve(size_t(width) * depth);
            primitive.indices.reserve(size_t(width - 1) * (depth - 1) * 6);
            AppendChunk(_entity, *terrain, {0, 0, width - 1, depth - 1}, true, primitive);
        }

        if (terrainComponent.runtimeModelId < 0)
            terrainComponent.runtimeModelId = AssetManager::CreateModel();

        ModelAsset *modelAsset = AssetManager::GetModel(terrainComponent.runtimeModelId);
        if (modelAsset == nullptr)
            return false;

        if (!modelAsset->SetRuntimePrimitives({primitive}, {"Terrain"}))
            return false;

        terrainComponent.runtimeRevision = modelAsset->GetGeometryRevision();

        Model &model = _entity.AddOrReplaceComponent<Model>();
        model.modelId = terrainComponent.runtimeModelId;
        model.color = Color(1.0f);
        model.staticModel = true;

        if (!terrain->materialPath.empty())
        {
            Material &material = _entity.AddOrReplaceComponent<Material>();
            material.materialId = AssetManager::LoadMaterial(terrain->materialPath);
            material.color = Color(1.0f);
        }

        MeshCollider &meshCollider = _entity.AddOrReplaceComponent<MeshCollider>();
        meshCollider.useAttachedModel = true;
        meshCollider.modelId = -1;
        meshCollider.modelPath.clear();
        meshCollider.active = true;

        return true;
    }
}
