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

    void TerrainStream::Rebuild(Entity& _entity, TerrainAsset& _terrain, ModelAsset::PrimitiveBuild3D& _overview) {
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
        const auto local = glm::inverse(_entity.GetComponent<Transform>().GetModelMatrix()) * Vector4(_eye, 1);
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
