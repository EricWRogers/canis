#include <Canis/TileMap2D.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/ConfigHelper.hpp>
#include <Canis/Math.hpp>
#include <filesystem>

namespace Canis
{
    bool TileMap2D::Contains(int column, int row) const
    {
        return column >= 0 && column < columns && row >= 0 && row < rows;
    }

    int TileMap2D::GetCell(int column, int row) const
    {
        if (!Contains(column, row)) return 0;
        const size_t index = size_t(row) * columns + column;
        return index < cells.size() ? cells[index] : 0;
    }

    bool TileMap2D::SetCell(int column, int row, int tile)
    {
        if (!Contains(column, row) || tile < 0) return false;
        const size_t index = size_t(row) * columns + column;
        if (index >= cells.size() || cells[index] == tile) return false;
        cells[index] = tile;
        return true;
    }

    void TileMap2D::Resize(int newColumns, int newRows)
    {
        newColumns = Clamp(newColumns, 1, 4096);
        newRows = Clamp(newRows, 1, 4096);
        if (columns == newColumns && rows == newRows) return;
        std::vector<int> resized(size_t(newColumns) * newRows);
        for (int row = 0; row < Min(rows, newRows); ++row)
            for (int column = 0; column < Min(columns, newColumns); ++column)
                resized[size_t(row) * newColumns + column] = GetCell(column, row);
        cells.swap(resized);
        columns = newColumns;
        rows = newRows;
    }

    const TextureHandle& TileMap2D::GetAtlasTexture()
    {
        if (m_loadedAtlas.uuid != atlas.uuid || m_loadedAtlas.path != atlas.path)
        {
            m_texture = {};
            m_loadedAtlas = atlas;
            if (!atlas.Empty())
            {
                const std::string path = AssetManager::ResolvePath(atlas);
                if (!path.empty()) m_texture.id = AssetManager::LoadTexture(path);
            }
        }
        if (m_texture.id >= 0)
            if (auto* asset = AssetManager::GetTexture(m_texture.id))
                m_texture.texture = asset->GetGLTexture();
        return m_texture;
    }

    namespace
    {
        void UpdateMapRect(Entity& owner, const TileMap2D& map)
        {
            auto& rect = owner.GetOrAddComponent<RectLayout>();
            rect.size = Vector2(map.columns, map.rows) * float(map.tileSize);
            rect.pivot = {0, 1};
        }

        void DrawAtlasPalette(TileMap2D& map)
        {
            const GLTexture texture = map.GetAtlasTexture().texture;
            if (texture.width <= 0 || texture.height <= 0 || texture.id == 0) return;

            const float zoom = Min(4.f, ImGui::GetContentRegionAvail().x / texture.width);
            if (zoom <= 0) return;
            const ImVec2 start = ImGui::GetCursorScreenPos();
            const float cell = zoom * map.tileSize;
            const int columns = Min(map.atlasColumns, texture.width / map.tileSize);
            const int rows = texture.height / map.tileSize;
            ImGui::Image((ImTextureID)(intptr_t)texture.id, ImVec2(zoom * texture.width, zoom * texture.height));
            if (ImGui::IsItemClicked())
            {
                const ImVec2 mouse = ImGui::GetMousePos();
                const int x = int((mouse.x - start.x) / cell);
                const int y = int((mouse.y - start.y) / cell);
                if (x >= 0 && x < columns && y >= 0 && y < rows)
                {
                    map.brush = 1 + y * map.atlasColumns + x;
                    map.terrainBrush = false;
                }
            }
            if (map.terrainBrush)
            {
                ImGui::SetItemTooltip("Click a tile to switch to manual painting.");
                return;
            }
            const int tile = map.brush - 1;
            if (tile >= 0 && tile / map.atlasColumns < rows)
            {
                const float x = start.x + cell * (tile % map.atlasColumns);
                const float y = start.y + cell * (tile / map.atlasColumns);
                ImGui::GetWindowDrawList()->AddRect(ImVec2(x, y), ImVec2(x + cell, y + cell),
                                                     IM_COL32(255, 218, 70, 255), 0, 0, 2);
            }
        }

        void DrawTerrainRulesField(Editor& editor, TileMap2D& map)
        {
            auto& handle = map.terrainRules;
            EditorUI::PropertyLabel("Terrain rules");
            const bool assigned = !handle.Empty();
            if (handle.uuid != UUID(0))
            {
                const auto path = AssetManager::GetPath(handle.uuid);
                if (path != "Path was not found in AssetLibrary") handle.path = path;
            }
            const auto label = assigned ? std::filesystem::path(handle.path).filename().string() : "Drop .tileterrain";
            const float trailingWidth = assigned ? EditorUI::TrailingButtonWidth("X") : 0.f;
            ImGui::Button((label + "###TerrainRules").c_str(), ImVec2(EditorUI::ControlWidth(trailingWidth), 0));
            editor.NavigateAssetReference(handle.path);
            if (ImGui::BeginDragDropTarget())
            {
                if (const auto* payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                {
                    const auto& asset = *static_cast<const AssetDragData*>(payload->Data);
                    if (auto* meta = AssetManager::GetMetaFile(asset.path);
                        meta && meta->type == MetaFileAsset::FileType::TILETERRAIN)
                    {
                        handle = {asset.uuid, meta->path};
                        editor.NotifySceneChanged();
                    }
                }
                ImGui::EndDragDropTarget();
            }
            if (assigned)
            {
                ImGui::SameLine();
                if (ImGui::SmallButton("X##clearTerrainRules"))
                {
                    handle = {};
                    map.terrainBrush = false;
                    editor.NotifySceneChanged();
                }
            }
        }
    }

    void RegisterTileMap2D(App& app)
    {
        ComponentConf conf;
        conf.name = TileMap2D::ScriptName;
        conf.Add = [](Entity& owner) { UpdateMapRect(owner, *owner.AddComponent<TileMap2D>()); };
        conf.Has = [](Entity& owner) { return owner.HasComponent<TileMap2D>(); };
        conf.Remove = [](Entity& owner) { owner.RemoveComponent<TileMap2D>(); };
        conf.Get = [](Entity& owner) -> void* { return owner.TryGetComponent<TileMap2D>(); };
        conf.Encode = [](YAML::Node& node, Entity& owner)
        {
            auto* map = owner.TryGetComponent<TileMap2D>();
            if (!map) return;
            auto props = node[TileMap2D::ScriptName];
            props["active"] = map->active;
            props["atlas"] = map->atlas;
            if (!map->terrainRules.Empty())
                props["terrainRules"] = YAMLEncodeAssetReference(map->terrainRules.uuid, map->terrainRules.path);
            props["columns"] = map->columns;
            props["rows"] = map->rows;
            props["tileSize"] = map->tileSize;
            props["atlasColumns"] = map->atlasColumns;
            props["collisionLayer"] = map->collisionLayer;
            auto cells = props["cells"];
            for (int y = 0; y < map->rows; ++y)
            {
                YAML::Node row(YAML::NodeType::Sequence);
                row.SetStyle(YAML::EmitterStyle::Flow);
                for (int x = 0; x < map->columns; ++x) row.push_back(map->GetCell(x, y));
                cells.push_back(row);
            }
        };
        conf.Decode = [](YAML::Node& node, Entity& owner, bool)
        {
            const auto props = node[TileMap2D::ScriptName];
            if (!props) return;
            auto& map = owner.GetOrAddComponent<TileMap2D>();
            map.active = props["active"].as<bool>(true);
            map.atlas = props["atlas"].as<TextureAssetHandle>(TextureAssetHandle{});
            const auto terrain = YAMLDecodeSceneAssetHandle(props["terrainRules"]);
            map.terrainRules = {terrain.uuid, terrain.path};
            map.Resize(props["columns"].as<int>(16), props["rows"].as<int>(12));
            map.tileSize = Clamp(props["tileSize"].as<int>(8), 1, 4096);
            map.atlasColumns = Clamp(props["atlasColumns"].as<int>(1), 1, 4096);
            map.collisionLayer = props["collisionLayer"].as<Mask>(Mask{1u});
            std::fill(map.cells.begin(), map.cells.end(), 0);
            const auto cells = props["cells"];
            if (cells.IsSequence() && cells.size() && cells[0].IsSequence())
            {
                for (size_t y = 0; y < Min(cells.size(), size_t(map.rows)); ++y)
                {
                    const auto row = cells[y];
                    if (!row.IsSequence()) continue;
                    for (size_t x = 0; x < Min(row.size(), size_t(map.columns)); ++x)
                        map.SetCell(int(x), int(y), row[x].as<int>(0));
                }
            }
            else if (cells.IsSequence())
            {
                for (size_t i = 0; i < Min(cells.size(), map.cells.size()); ++i)
                    map.cells[i] = Max(0, cells[i].as<int>(0));
            }
            UpdateMapRect(owner, map);
        };
        conf.DrawInspector = [](Editor& editor, Entity& owner, const ScriptConf&)
        {
            auto& map = owner.GetComponent<TileMap2D>();
            ImGui::PushID(TileMap2D::ScriptName);
            if (ImGui::Checkbox("Active", &map.active)) editor.NotifySceneChanged();
            const auto oldAtlas = map.atlas;
            DrawInspectorField(editor, "Atlas", map.atlas);
            if (oldAtlas.uuid != map.atlas.uuid || oldAtlas.path != map.atlas.path)
            {
                const int width = map.GetAtlasTexture().texture.width;
                map.atlasColumns = Max(1, width / map.tileSize);
                map.brush = 1;
                editor.NotifySceneChanged();
            }
            int dimensions[] = {map.columns, map.rows};
            if (ImGui::InputInt2("Grid size", dimensions, ImGuiInputTextFlags_EnterReturnsTrue))
            {
                map.Resize(dimensions[0], dimensions[1]);
                UpdateMapRect(owner, map);
                editor.NotifySceneChanged();
            }
            if (ImGui::InputInt("Tile size", &map.tileSize))
            {
                map.tileSize = Clamp(map.tileSize, 1, 4096);
                map.atlasColumns = Max(1, map.GetAtlasTexture().texture.width / map.tileSize);
                UpdateMapRect(owner, map);
                editor.NotifySceneChanged();
            }
            const auto oldLayer = map.collisionLayer;
            DrawInspectorField(editor, "Collision layer", map.collisionLayer);
            if (oldLayer != map.collisionLayer) editor.NotifySceneChanged();
            DrawAtlasPalette(map);
            ImGui::Checkbox("Paint in 2D Scene", &map.paintInScene);
            if (map.paintInScene)
            {
                const bool hasRules = map.GetTerrainRules() != nullptr;
                ImGui::BeginDisabled(!hasRules && !map.terrainBrush);
                ImGui::Checkbox("Auto Paint", &map.terrainBrush);
                ImGui::EndDisabled();
                if (!hasRules && !map.terrainRules.Empty())
                    ImGui::TextWrapped("%s", map.GetTerrainRulesError().c_str());
                else if (!hasRules)
                    ImGui::TextWrapped("Assign terrain rules to enable Auto Paint.");
                if (map.terrainBrush && hasRules)
                    ImGui::TextWrapped("Drag to connect terrain. Shift-drag to erase. Esc exits.");
                else if (!map.terrainBrush)
                    ImGui::TextWrapped("Drag to paint. Hold Shift to erase. Esc exits.");
                DrawTerrainRulesField(editor, map);
            }
            ImGui::PopID();
        };
        app.RegisterComponent(conf);
    }
}
