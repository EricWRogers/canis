#include <Canis/TileMap2D.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/Math.hpp>
#include <stb_image.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <filesystem>
#include <stdexcept>

namespace Canis
{
    namespace
    {
        constexpr int center = 16;

        int MinimalMask(int mask)
        {
            // Corner bits in a 3×3 minimal mask cannot wrap an empty side.
            if ((mask & (2 | 8)) != (2 | 8)) mask &= ~1;
            if ((mask & (2 | 32)) != (2 | 32)) mask &= ~4;
            if ((mask & (128 | 8)) != (128 | 8)) mask &= ~64;
            if ((mask & (128 | 32)) != (128 | 32)) mask &= ~256;
            return mask;
        }

        int Neighbors(const TileMap2D& map, const TileTerrainRules& terrain, int column, int row)
        {
            int mask = 0;
            int bit = 1;
            for (int y = row - 1; y <= row + 1; ++y)
                for (int x = column - 1; x <= column + 1; ++x, bit <<= 1)
                    if (terrain.ContainsTile(map.GetCell(x, y))) mask |= bit;
            return MinimalMask(mask);
        }

        int RequiredInt(const YAML::Node& node, const char* name, int minimum, int maximum)
        {
            const int value = node[name].as<int>(minimum - 1);
            if (value < minimum || value > maximum)
                throw std::runtime_error(std::string("Invalid terrain rule field: ") + name);
            return value;
        }

        struct SourceFile
        {
            UUID uuid{0};
            std::string path;
            std::string resolved;
            std::filesystem::file_time_type modified{};
            bool operator==(const SourceFile&) const = default;
        };

        // Re-resolve on asset drag/drop or an indexed asset move. Checking the
        // file timestamp also picks up edits and repairs to a rule asset.
        template <class Handle>
        SourceFile InspectFile(const Handle& ref, const SourceFile* previous)
        {
            SourceFile file{ref.uuid, ref.path, ref.path};
            if (ref.uuid != UUID(0))
            {
                const auto& paths = AssetManager::GetAssetLibrary().uuidAssetPath;
                if (const auto found = paths.find(ref.uuid); found != paths.end())
                    file.resolved = found->second;
                else if (previous && previous->uuid == ref.uuid && previous->path == ref.path)
                    file.resolved = previous->resolved;
                else
                    file.resolved = AssetManager::ResolvePath(SceneAssetHandle{ref.uuid, ref.path});
            }
            std::error_code error;
            file.modified = std::filesystem::last_write_time(file.resolved, error);
            return file;
        }
    }

    TileTerrainRules TileTerrainRules::Load(const std::string& path)
    {
        const auto root = YAML::LoadFile(path);
        if (!root.IsMap()) throw std::runtime_error("Expected a terrain rule asset");
        TileTerrainRules result;
        result.name = root["name"].as<std::string>("");
        if (result.name.empty()) throw std::runtime_error("Terrain name is missing");
        result.tileSize = RequiredInt(root, "tileSize", 1, 4096);
        result.atlasColumns = RequiredInt(root, "atlasColumns", 1, 4096);
        result.atlasRows = RequiredInt(root, "atlasRows", 1, 4096);
        const int tileCount = result.atlasColumns * result.atlasRows;
        result.fallbackTile = RequiredInt(root, "fallbackTile", 1, tileCount);
        const auto entries = root["rules"];
        if (!entries.IsSequence() || entries.size() == 0)
            throw std::runtime_error("Terrain requires at least one mask and tile");
        for (const auto& entry : entries)
        {
            if (!entry.IsMap()) throw std::runtime_error("Expected a mask and tile in terrain rules");
            const int mask = RequiredInt(entry, "mask", 0, 511);
            const int tile = RequiredInt(entry, "tile", 1, tileCount);
            if (!(mask & center) || MinimalMask(mask) != mask)
                throw std::runtime_error("Invalid 3×3 minimal terrain mask: " + std::to_string(mask));
            if (!result.m_tiles.insert(tile).second)
                throw std::runtime_error("Duplicate terrain atlas tile: " + std::to_string(tile));
            result.rules[mask].push_back(tile);
        }
        result.m_tiles.insert(result.fallbackTile);
        for (auto& [mask, variants] : result.rules)
            std::sort(variants.begin(), variants.end());
        return result;
    }

    int TileTerrainRules::ChooseTile(int mask, int column, int row, int currentTile) const
    {
        const auto found = rules.find(mask);
        if (found == rules.end()) return fallbackTile;
        const auto& variants = found->second;
        if (std::binary_search(variants.begin(), variants.end(), currentTile)) return currentTile;
        // Fixed-width arithmetic keeps variant selection identical across platforms.
        const uint32_t hash = uint32_t(column) * 73856093u ^ uint32_t(row) * 19349663u;
        return variants[hash % variants.size()];
    }

    struct TileTerrainCache
    {
        SourceFile asset;
        SourceFile atlas;
        TileTerrainRules terrain;
        std::string error;
    };

    const TileTerrainRules* TileMap2D::GetTerrainRules() const
    {
        if (terrainRules.Empty())
        {
            m_terrainCache.reset();
            return nullptr;
        }
        const auto assetFile = InspectFile(terrainRules, m_terrainCache ? &m_terrainCache->asset : nullptr);
        const auto atlasFile = InspectFile(atlas, m_terrainCache ? &m_terrainCache->atlas : nullptr);
        if (!m_terrainCache || assetFile != m_terrainCache->asset || atlasFile != m_terrainCache->atlas)
        {
            auto cache = std::make_shared<TileTerrainCache>();
            cache->asset = assetFile;
            cache->atlas = atlasFile;
            try
            {
                cache->terrain = TileTerrainRules::Load(assetFile.resolved);
                if (atlas.Empty()) throw std::runtime_error("Assign a tile atlas to use terrain");
                int width = 0, height = 0, channels = 0;
                if (!stbi_info(atlasFile.resolved.c_str(), &width, &height, &channels))
                    throw std::runtime_error("Cannot read the terrain atlas image");
                const auto& t = cache->terrain;
                if (width != t.atlasColumns * t.tileSize || height != t.atlasRows * t.tileSize)
                    throw std::runtime_error("Atlas image dimensions do not match the terrain rules");
            }
            catch (const std::exception& error)
            {
                cache->error = error.what();
            }
            m_terrainCache = std::move(cache);
        }
        const auto& t = m_terrainCache->terrain;
        return m_terrainCache->error.empty() && t.tileSize == tileSize && t.atlasColumns == atlasColumns ? &t : nullptr;
    }

    std::string TileMap2D::GetTerrainRulesError() const
    {
        if (GetTerrainRules()) return {};
        if (!m_terrainCache) return "Assign a terrain rule asset";
        if (!m_terrainCache->error.empty()) return m_terrainCache->error;
        return "Tile size or atlas columns do not match the terrain rules";
    }

    bool TileMap2D::PaintTerrain(int column, int row, bool erase)
    {
        if (!Contains(column, row)) return false;
        const auto* terrain = GetTerrainRules();
        if (!terrain) return false;
        const int oldTile = GetCell(column, row);
        const bool wasTerrain = terrain->ContainsTile(oldTile);
        if (erase && oldTile == 0) return false;
        bool changed = false;
        if (erase || !wasTerrain)
        {
            changed = SetCell(column, row, erase ? 0 : terrain->fallbackTile);
            if (!changed || (erase && !wasTerrain)) return changed;
        }
        // Rules only consider terrain membership, which is now fixed for the
        // whole stroke. Changing artwork cannot affect another cell's mask.
        for (int y = Max(0, row - 1); y <= Min(rows - 1, row + 1); ++y)
            for (int x = Max(0, column - 1); x <= Min(columns - 1, column + 1); ++x)
            {
                const int tile = GetCell(x, y);
                if (!terrain->ContainsTile(tile)) continue;
                const int mask = Neighbors(*this, *terrain, x, y);
                const int prior = (x == column && y == row) ? oldTile : tile;
                if (SetCell(x, y, terrain->ChooseTile(mask, x, y, prior))) changed = true;
            }
        return changed;
    }
}
