#include <Canis/TileMap2D.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Canis;
namespace fs = std::filesystem;

namespace
{
    void Check(bool value, const char* message)
    {
        if (!value) throw std::runtime_error(message);
    }

    struct RuleFixture
    {
        fs::path folder = fs::temp_directory_path() /
            ("canis-tile-rules-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::path rules = folder / "Land.tileterrain";
        fs::path atlas = folder / "Atlas.ppm";
        static constexpr const char* valid = R"(name: Land
tileSize: 1
atlasColumns: 4
atlasRows: 4
fallbackTile: 16
rules:
  - {mask: 16, tile: 1}
  - {mask: 16, tile: 9}
  - {mask: 24, tile: 2}
  - {mask: 48, tile: 3}
  - {mask: 56, tile: 4}
  - {mask: 18, tile: 5}
  - {mask: 144, tile: 6}
  - {mask: 26, tile: 7}
  - {mask: 27, tile: 8}
)";
        RuleFixture()
        {
            fs::create_directory(folder);
            std::ofstream(rules) << valid;
            std::ofstream(atlas, std::ios::binary) << "P6\n4 4\n255\n" << std::string(48, '\0');
        }
        ~RuleFixture() { std::error_code ec; fs::remove_all(folder, ec); }

        TileMap2D MakeMap() const
        {
            TileMap2D map;
            map.Resize(7, 7);
            map.tileSize = 1;
            map.atlasColumns = 4;
            map.atlas.path = atlas.string();
            map.terrainRules.path = rules.string();
            return map;
        }
    };

    void Strokes(const RuleFixture& fixture)
    {
        auto map = fixture.MakeMap();
        Check(map.GetTerrainRules() && map.GetTerrainRulesError().empty(), "Valid rules were rejected");
        Check(!map.terrainBrush, "Terrain mode should require an explicit editor selection");
        Check(!map.PaintTerrain(-1, 0) && !map.PaintTerrain(7, 0), "A stroke escaped the map");
        map.SetCell(3, 1, 10); // unrelated atlas art
        map.SetCell(5, 4, 2);  // hand-selected terrain outside the affected neighborhood
        Check(map.PaintTerrain(1, 2) && map.PaintTerrain(2, 2) && map.PaintTerrain(3, 2), "Paint failed");
        Check(map.GetCell(1, 2) == 3 && map.GetCell(2, 2) == 4 && map.GetCell(3, 2) == 2,
              "A three-tile strip did not update both ends and middle");
        Check(map.GetCell(3, 1) == 10 && map.GetCell(5, 4) == 2, "Painting replaced unrelated artwork");
        const auto original = map.cells;
        Check(!map.PaintTerrain(2, 2) && map.cells == original, "Repeat stroke changed valid artwork");
        Check(map.PaintTerrain(2, 2, true) && !map.IsSolid(2, 2), "Erase retained terrain collision");
        const auto* rules = map.GetTerrainRules();
        Check(map.GetCell(1, 2) == rules->ChooseTile(16, 1, 2, 0) &&
              map.GetCell(3, 2) == rules->ChooseTile(16, 3, 2, 0), "Erase left connected end caps");
        Check(!map.PaintTerrain(2, 2, true), "Empty erase should not record a change");
        Check(map.PaintTerrain(2, 2) && map.cells == original, "Repainting changed the completed strip");
        map.SetCell(2, 2, 0);
        Check(map.GetCell(1, 2) == 3 && map.GetCell(3, 2) == 2, "Manual atlas placement auto-tiled its neighbors");
        for (int x = 1; x <= 3; ++x) map.SetCell(x, 2, 8);
        Check(map.PaintTerrain(2, 2) && map.cells == original,
              "A terrain stroke did not repair a manually stamped platform");
        Check(!map.PaintTerrain(2, 2), "Repairing valid terrain should not dirty the map");
        Check(map.PaintTerrain(3, 1) && map.GetCell(3, 1) != 10, "Explicit paint failed to replace manual art");
    }

    void CornersAndVariants(const RuleFixture& fixture)
    {
        auto map = fixture.MakeMap();
        map.SetCell(0, 0, 9); // authored, noncanonical choice of isolated variant
        map.PaintTerrain(1, 1);
        Check(map.GetCell(0, 0) == 9, "Diagonal-only terrain changed an existing matching variant");
        map.PaintTerrain(1, 0);
        Check(map.GetCell(1, 1) == 5, "Diagonal connected through an empty side");
        map.PaintTerrain(0, 1);
        Check(map.GetCell(1, 1) == 8, "Filled inner corner omitted its diagonal");
        map.PaintTerrain(0, 0, true);
        Check(map.GetCell(1, 1) == 7, "Erasing a diagonal did not restore the inner corner");
        map.PaintTerrain(2, 1);
        Check(map.GetCell(1, 1) == 16, "An unmatched mask did not use the authored fallback");
        map.PaintTerrain(2, 1, true);
        Check(map.GetCell(1, 1) == 7, "Fallback was lost from terrain membership");
    }

    void InvalidAssets(const RuleFixture& fixture)
    {
        auto map = fixture.MakeMap();
        map.tileSize = 2;
        Check(!map.PaintTerrain(0, 0) && !map.GetTerrainRulesError().empty(), "Tile-size mismatch accepted");
        map.tileSize = 1;
        map.atlasColumns = 2;
        Check(!map.GetTerrainRules(), "Atlas column mismatch accepted");
        map.atlasColumns = 4;
        const auto missing = fixture.folder / "Missing.tileterrain";
        map.terrainRules.path = missing.string();
        Check(!map.GetTerrainRules(), "Missing asset was accepted");
        std::ofstream(missing) << RuleFixture::valid;
        Check(map.GetTerrainRules() != nullptr, "Restored rule asset stayed invalid");
        const auto stamp = fs::last_write_time(missing);
        for (const auto* entry : {"  - {mask: 17, tile: 10}\n", "  - {mask: 0, tile: 10}\n",
                                  "  - {mask: 16, tile: 17}\n", "  - {mask: 16, tile: 1}\n"})
        {
            std::ofstream(missing) << RuleFixture::valid << entry;
            fs::last_write_time(missing, stamp + std::chrono::seconds(1));
            Check(!map.PaintTerrain(0, 0) && !map.IsSolid(0, 0), "Invalid asset changed a cell");
            std::ofstream(missing) << RuleFixture::valid;
            fs::last_write_time(missing, stamp);
            Check(map.GetTerrainRules() != nullptr, "Corrected rules did not reload");
        }
        const auto small = fixture.folder / "Small.ppm";
        std::ofstream(small, std::ios::binary) << "P6\n4 2\n255\n" << std::string(24, '\0');
        map.atlas.path = small.string();
        Check(!map.GetTerrainRules(), "Mismatched image height was accepted");
        map.atlas = {};
        Check(!map.GetTerrainRules(), "Missing atlas was accepted");
    }
}

int main()
{
    try
    {
        RuleFixture fixture;
        Strokes(fixture);
        CornersAndVariants(fixture);
        InvalidAssets(fixture);
        std::cout << "Tile terrain painting, erasing, variants, atlas validation and reload passed\n";
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
