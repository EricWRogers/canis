#pragma once

#include <Canis/AssetHandle.hpp>
#include <Canis/Data/Types.hpp>
#include <vector>

namespace Canis
{
    class App;

    // The map origin is its top-left corner. Rows extend down the local -Y axis.
    // A nonzero cell draws atlas tile (value - 1) and has a full-cell collider.
    struct TileMap2D
    {
        static constexpr const char* ScriptName = "Canis::TileMap2D";
        bool active = true;
        int columns = 16;
        int rows = 12;
        int tileSize = 8;
        int atlasColumns = 1;
        TextureAssetHandle atlas;
        Mask collisionLayer{1u};
        std::vector<int> cells = std::vector<int>(columns * rows, 0);

        bool Contains(int column, int row) const;
        int GetCell(int column, int row) const;
        bool IsSolid(int column, int row) const { return GetCell(column, row) > 0; }
        bool SetCell(int column, int row, int tile);
        void Resize(int newColumns, int newRows);
        const TextureHandle& GetAtlasTexture();

        // Transient inspector state, excluded from scene and prefab serialization.
        int brush = 1;
        bool paintInScene = false;

    private:
        TextureAssetHandle m_loadedAtlas;
        TextureHandle m_texture{};
    };

    void RegisterTileMap2D(App& app);
}
