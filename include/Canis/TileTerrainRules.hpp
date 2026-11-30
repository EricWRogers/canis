#pragma once

#include <Canis/UUID.hpp>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Canis
{
    struct TileTerrainAssetHandle
    {
        UUID uuid{0};
        std::string path;
        bool Empty() const { return uuid == UUID(0) && path.empty(); }
    };

    // Masks use bits 0..8 in row-major order, with the center at bit 4.
    // A corner connects only when both adjacent side cells also connect.
    struct TileTerrainRules
    {
        std::string name;
        int tileSize = 0;
        int atlasColumns = 0;
        int atlasRows = 0;
        int fallbackTile = 0;
        std::map<int, std::vector<int>> rules;

        bool ContainsTile(int tile) const { return m_tiles.contains(tile); }
        int ChooseTile(int mask, int column, int row, int currentTile) const;
        // Loads and validates the complete rule asset or throws with a diagnostic.
        static TileTerrainRules Load(const std::string& path);

    private:
        std::set<int> m_tiles;
    };
}
