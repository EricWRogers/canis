#pragma once

#include <Canis/Asset.hpp>
#include <Canis/TerrainChunks.hpp>
#include <memory>
#include <functional>

namespace Canis
{
    class Entity;
    struct TerrainFoliage;
    // The small overview stays resident. Only high-detail render meshes page
    // in and out. Physics and surface queries use the same full height field.
    struct TerrainStream
    {
        struct Tile
        {
            ModelAsset::IndexRange3D range;
            Vector3 low{}, high{};
            std::shared_ptr<ModelAsset> detail;
        };

        std::shared_ptr<TerrainFoliage> foliage;
        using VisitPatch = std::function<bool(ModelAsset&, const std::vector<Matrix4>&, Vector2)>;
        bool VisitVisibleFoliage(const VisibilityView& view, const VisitPatch& visit);
        void DrawFoliage(Shader& _shader, const VisibilityView& _view, const MaterialAsset* _material);
        TerrainResidency residency;
        std::vector<Tile> tiles;
        void Rebuild(Entity& _entity, TerrainAsset& _terrain, ModelAsset::PrimitiveBuild3D& _overview);
        void Update(Entity& _entity, TerrainAsset& _terrain, Vector3 _eye);
    };

    bool SampleTerrainSurface(const TerrainAsset& _terrain, const Matrix4& _model,
        const Vector3& _point, float& _height, Vector3& _normal);
    bool BuildTerrainCollision(const TerrainAsset& _terrain,
        std::vector<Vector3>& _vertices, std::vector<u32>& _indices);
}
