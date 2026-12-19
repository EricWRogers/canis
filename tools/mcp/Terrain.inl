// Terrain drafts use detached CPU data, with no copied texture ownership.
struct Tile {
  TerrainAsset data;
  std::string uuid, path, name;
  Vector3 center{0};
  bool changed = false;
  uint64_t assetRevision = 0;
};
std::map<std::string, std::string> terrainPaths;
using Tiles = std::map<std::string, Tile>;
static void copyTerrain(TerrainAsset &to, const TerrainAsset &from) {
  to.size = from.size;
  to.cellSize = from.cellSize;
  to.heights = from.heights;
  to.SetSplatmapSize(from.GetSplatmapWidth(), from.GetSplatmapHeight());
  to.splatmap = from.splatmap;
  for (int i = 0; i < 4; i++)
    to.layers[i] = from.layers[i];
  to.materialUUID = from.materialUUID;
  to.materialPath = from.materialPath;
  to.MarkSplatmapDirty();
}
Tiles collectTiles(Editor &e, bool writing) {
  Tiles tiles;
  size_t memory = 0;
  std::set<std::string> paths;
  for (auto *entity : e.m_scene->GetEntities()) {
    if (!entity || !entity->HasComponent<Terrain>())
      continue;
    auto &transform = entity->GetComponent<Transform>();
    require(!transform.parent && transform.scale == Vector3(1) &&
                transform.rotation == Quaternion(Vector3(0)) &&
                !transform.useLocalMatrixPrefix,
            "unsupported_terrain_transform");
    auto path =
        AssetManager::ResolvePath(entity->GetComponent<Terrain>().terrain);
    require(std::filesystem::path(path).extension() == ".terrain",
            "invalid_terrain");
    if (writing) {
      require(!entity->GetMetadata().editorLocked && paths.insert(path).second,
              "locked_or_shared_terrain");
      for (int i = 0; i < int(e.m_sceneTabs.size()); ++i)
        if (i != tab)
          for (auto &other : e.m_sceneTabs[i].workingState.terrainAssets)
            require(other.path != path, "shared_terrain_tab");
    }
    auto *asset = AssetManager::GetTerrain(path);
    require(asset && !asset->heights.empty() && !asset->splatmap.empty(),
            "missing_terrain");
    memory += asset->heights.size() * sizeof(float) + asset->splatmap.size();
    require(tiles.size() < 16 && memory <= 32 * 1024 * 1024, "terrain_budget");
    auto &tile = tiles[id(*entity)];
    tile.assetRevision = entity->GetComponent<Terrain>().runtimeRevision;
    tile.name = entity->GetName();
    tile.uuid = id(*entity);
    tile.center = transform.position;
    tile.path = path;
    copyTerrain(tile.data, *asset);
  }
  return tiles;
}
static Json sample(const Tile &tile, float x, float z) {
  auto &a = tile.data;
  x -= tile.center.x;
  z -= tile.center.z;
  float y = 0;
  if (!a.SampleHeightBilinear(x, z, y))
    return nullptr;
  auto height = [&](float u, float v) {
    float h = y;
    a.SampleHeightBilinear(std::clamp(u, -a.size.x / 2, a.size.x / 2),
                           std::clamp(v, -a.size.y / 2, a.size.y / 2), h);
    return h;
  };
  float c = a.cellSize;
  auto normal =
      glm::normalize(Vector3(height(x - c, z) - height(x + c, z), 2 * c,
                             height(x, z - c) - height(x, z + c)));
  int i = a.GetSplatIndex(
      int(std::round((x / a.size.x + .5f) * (a.GetSplatmapWidth() - 1))),
      int(std::round((z / a.size.y + .5f) * (a.GetSplatmapHeight() - 1))));
  Json weights = Json::array();
  for (int k = 0; k < 4; k++)
    weights.push_back(a.splatmap.at(i + k) / 255.0);
  return {{"tile", tile.uuid},
          {"height", y + tile.center.y},
          {"normal", vec(normal)},
          {"slopeDegrees",
           glm::degrees(std::acos(std::clamp(normal.y, -1.f, 1.f)))},
          {"weights", weights}};
}
static Json describeTile(const Tile &tile) {
  auto &a = tile.data;
  auto range = std::minmax_element(a.heights.begin(), a.heights.end());
  Json layers = Json::array();
  for (auto &l : a.layers)
    layers.push_back(std::to_string(uint64_t(l.textureUUID)));
  return {{"uuid", tile.uuid},
          {"path", tile.path},
          {"assetRevision", tile.assetRevision},
          {"boundsXZ",
           {tile.center.x - a.size.x / 2, tile.center.z - a.size.y / 2,
            tile.center.x + a.size.x / 2, tile.center.z + a.size.y / 2}},
          {"center", vec(tile.center)},
          {"size", vec(a.size)},
          {"cellSize", a.cellSize},
          {"samples", {a.GetSampleWidth(), a.GetSampleDepth()}},
          {"splatmap", {a.GetSplatmapWidth(), a.GetSplatmapHeight()}},
          {"heightRange",
           {*range.first + tile.center.y, *range.second + tile.center.y}},
          {"layers", layers},
          {"material", a.materialPath}};
}
Json terrainRead(Editor &e, const Json &p) {
  auto tiles = collectTiles(e, false);
  Json list = Json::array(), samples = Json::array();
  for (auto &[key, t] : tiles) {
    Json info = describeTile(t);
    Json neighbors = Json::array(), shared = Json::array();
    for (auto &[other, u] : tiles) {
      if (other == key)
        continue;
      if (t.path == u.path)
        shared.push_back(other);
      float dx = std::abs(t.center.x - u.center.x) -
                 (t.data.size.x + u.data.size.x) * .5f;
      float dz = std::abs(t.center.z - u.center.z) -
                 (t.data.size.y + u.data.size.y) * .5f;
      if ((std::abs(dx) < .0001f && dz < 0) ||
          (std::abs(dz) < .0001f && dx < 0))
        neighbors.push_back(other);
    }
    info["neighbors"] = neighbors;
    info["sharedEntities"] = shared;
    info["sharedTabs"] = Json::array();
    for (int i = 0; i < int(e.m_sceneTabs.size()); ++i)
      if (i != tab)
        for (auto &other : e.m_sceneTabs[i].workingState.terrainAssets)
          if (other.path == t.path)
            info["sharedTabs"].push_back(i);
    list.push_back(info);
  }
  if (p.contains("points")) {
    require(p.at("points").size() <= 512, "sample_limit");
    for (auto &point : p.at("points")) {
      Json result = nullptr;
      for (auto &[key, t] : tiles) {
        result = sample(t, point.at(0).get<float>(), point.at(1).get<float>());
        if (!result.is_null())
          break;
      }
      samples.push_back(result);
    }
  }
  Json files = Json::array();
  for (auto &[key, t] : tiles) {
    files.push_back(t.path);
    files.push_back(t.path + ".meta");
  }
  files.push_back(e.m_scene->GetPath());
  return {{"saveFiles", files},
          {"tiles", list},
          {"samples", samples},
          {"frame", frame},
          {"revision", revision}};
}
static void extendEdge(Tile &tile, const Tile &source,
                       const std::string &direction) {
  auto &a = tile.data;
  bool horizontal = direction == "east" || direction == "west";
  int sign = direction == "east" || direction == "north" ? 1 : -1;
  require(horizontal || direction == "north" || direction == "south",
          "invalid_direction");
  copyTerrain(a, source.data);
  tile.center = source.center;
  if (horizontal)
    tile.center.x += sign * a.size.x;
  else
    tile.center.z += sign * a.size.y;
  auto edge = [&](int count) { return sign > 0 ? count - 1 : 0; };
  for (int z = 0; z < a.GetSampleDepth(); z++)
    for (int x = 0; x < a.GetSampleWidth(); x++)
      a.SetHeight(
          x, z,
          source.data.GetHeight(horizontal ? edge(a.GetSampleWidth()) : x,
                                horizontal ? z : edge(a.GetSampleDepth())));
  for (int z = 0; z < a.GetSplatmapHeight(); z++)
    for (int x = 0; x < a.GetSplatmapWidth(); x++) {
      auto src = a.GetSplatIndex(horizontal ? edge(a.GetSplatmapWidth()) : x,
                                 horizontal ? z : edge(a.GetSplatmapHeight()));
      std::copy_n(source.data.splatmap.begin() + src, 4,
                  a.splatmap.begin() + a.GetSplatIndex(x, z));
    }
}
static std::string tileKey(const Json &t) {
  return t.is_object() ? "@" + t.at("alias").get<std::string>()
                       : t.get<std::string>();
}
static void synchronize(Tiles &tiles, bool paint,
                        const std::string &created = {}) {
  // Match boundary samples in world space, including four-way corners.
  std::map<std::pair<int64_t, int64_t>, std::vector<std::pair<Tile *, int>>>
      edges;
  for (auto &[key, t] : tiles) {
    auto &a = t.data;
    int w = paint ? a.GetSplatmapWidth() : a.GetSampleWidth(),
        h = paint ? a.GetSplatmapHeight() : a.GetSampleDepth();
    for (int z = 0; z < h; z++)
      for (int x = 0; x < w; x += (z == 0 || z == h - 1) ? 1 : w - 1) {
        auto coord = std::make_pair(
            std::llround((t.center.x + a.size.x * (double(x) / (w - 1) - .5)) *
                         10000),
            std::llround((t.center.z + a.size.y * (double(z) / (h - 1) - .5)) *
                         10000));
        int index = paint ? a.GetSplatIndex(x, z) : a.GetHeightIndex(x, z);
        edges[coord].emplace_back(&t, index);
      }
  }
  for (auto &[coord, entries] : edges) {
    if (entries.size() < 2)
      continue;
    // An added tile must inherit existing edges regardless of alias sort order.
    auto source = std::find_if(entries.begin(), entries.end(), [&](auto entry) {
      return created.empty() ? entry.first->changed
                             : entry.first != &tiles.at(created);
    });
    if (source == entries.end())
      continue;
    auto [first, other] = *source;
    for (auto [tile, index] : entries) {
      if (tile == first)
        continue;
      auto &a = tile->data;
      auto &b = first->data;
      if (paint) {
        auto from = b.splatmap.begin() + other, to = a.splatmap.begin() + index;
        if (std::equal(from, from + 4, to))
          continue;
        std::copy_n(from, 4, to);
      } else {
        auto height = b.heights.at(other) + first->center.y - tile->center.y;
        if (a.heights.at(index) == height)
          continue;
        a.heights.at(index) = height;
      }
      tile->changed = true;
    }
  }
}
Tiles terrainPlan(Editor &e, const Json &ops) {
  Tiles tiles;
  if (std::none_of(ops.begin(), ops.end(), [](auto &op) {
        return op.value("op", "").starts_with("terrain.") ||
               op.value("op", "") == "blockout.place_on_terrain";
      }))
    return tiles;
  tiles = collectTiles(e, true);
  uint64_t budget = 0;
  for (auto &op : ops) {
    auto kind = op.value("op", "");
    if (!kind.starts_with("terrain."))
      continue;
    if (kind == "terrain.create" || kind == "terrain.expand") {
      auto key = "@" + op.at("alias").get<std::string>();
      require(key.size() > 1 && key.size() <= 65 && !tiles.contains(key) &&
                  tiles.size() < 16,
              "invalid_alias");
      auto &tile = tiles[key];
      tile.name = op.at("name").get<std::string>();
      require(!tile.name.empty() && tile.name.size() <= 128, "invalid_name");
      if (!terrainPaths.contains(key))
        terrainPaths[key] = "assets/terrain-" + Mcp::nonce() + ".terrain";
      tile.path = terrainPaths.at(key);
      if (kind == "terrain.expand") {
        auto source = tileKey(op.at("source"));
        require(source != key && tiles.contains(source), "missing_source");
        extendEdge(tile, tiles.at(source),
                   op.at("direction").get<std::string>());
      } else {
        tile.center = vectorInput(op.at("position"));
        auto &a = tile.data;
        auto &size = op.at("size");
        a.size = {size.at(0).get<float>(), size.at(1).get<float>()};
        a.cellSize = op.value("cellSize", .5f);
        for (auto n : {a.size.x, a.size.y})
          require(a.cellSize >= .05f && n >= a.cellSize && n <= 1024 &&
                      n / a.cellSize <= 512 &&
                      std::abs(n / a.cellSize - std::round(n / a.cellSize)) <
                          .0001f,
                  "invalid_terrain_grid");
        a.EnsureDefaults();
      }
      for (auto &[k, t] : tiles)
        if (k != key)
          require(std::abs(t.center.x - tile.center.x) >=
                          (t.data.size.x + tile.data.size.x) * .5f - .0001f ||
                      std::abs(t.center.z - tile.center.z) >=
                          (t.data.size.y + tile.data.size.y) * .5f - .0001f,
                  "overlap");
      tile.changed = true;
      size_t bytes = 0;
      for (auto &[other, u] : tiles) {
        bytes += u.data.heights.size() * sizeof(float) + u.data.splatmap.size();
        if (other == key)
          continue;
        float dx = std::abs(tile.center.x - u.center.x) -
                   (tile.data.size.x + u.data.size.x) * .5f;
        float dz = std::abs(tile.center.z - u.center.z) -
                   (tile.data.size.y + u.data.size.y) * .5f;
        if ((std::abs(dx) < .0001f && dz < 0) ||
            (std::abs(dz) < .0001f && dx < 0))
          require(
              tile.data.cellSize == u.data.cellSize &&
                  tile.data.size == u.data.size &&
                  tile.data.GetSplatmapWidth() == u.data.GetSplatmapWidth() &&
                  tile.data.GetSplatmapHeight() == u.data.GetSplatmapHeight() &&
                  (std::abs(tile.center.x - u.center.x) < .0001f ||
                   std::abs(tile.center.z - u.center.z) < .0001f),
              "incompatible_seam");
      }
      require(bytes <= 32 * 1024 * 1024, "terrain_budget");
      synchronize(tiles, false, key);
      synchronize(tiles, true, key);
      continue;
    }
    int layer = op.value("layer", 0);
    require(layer >= 0 && layer < 4, "invalid_layer");
    if (kind == "terrain.set_layer") {
      auto &tile = tiles.at(tileKey(op.at("target")));
      auto uuid = UUID(std::stoull(op.at("texture").get<std::string>()));
      auto path = AssetManager::GetPath(uuid);
      require(std::filesystem::is_regular_file(path) &&
                  AssetManager::GetMetaFile(path) &&
                  AssetManager::GetMetaFile(path)->type ==
                      MetaFileAsset::TEXTURE,
              "invalid_texture");
      tile.data.layers[layer] = {uuid, path};
      tile.changed = true;
      continue;
    }
    require(kind == "terrain.sculpt" || kind == "terrain.paint",
            "unsupported_terrain_operation");
    static const std::map<std::string, int> tools = {
        {"raise", 0}, {"lower", 1}, {"smooth", 2}, {"flatten", 3}};
    int tool = kind == "terrain.paint"
                   ? 4
                   : tools.at(op.at("tool").get<std::string>());
    float radius = op.at("radius").get<float>(),
          strength = op.value("strength", 1.f),
          height = op.value("height", 0.f);
    int passes = op.value("passes", 1);
    float exponent = op.value("falloff", 1.f);
    require(exponent >= .1f && exponent <= 8.f, "invalid_falloff");
    auto &points = op.at("path");
    require(radius >= .05f && radius <= 1024 && strength > 0 &&
                strength <= 100 && passes > 0 && passes <= 32 &&
                std::abs(height) <= 10000 && points.is_array() &&
                points.size() > 0 && points.size() <= 256,
            "invalid_brush");
    for (int pass = 0; pass < passes; ++pass)
      for (auto &point : points) {
        auto world = vectorInput(point);
        for (auto &[key, t] : tiles) {
          auto &a = t.data;
          if (std::abs(t.center.x - world.x) > radius + a.size.x / 2 ||
              std::abs(t.center.z - world.z) > radius + a.size.y / 2)
            continue;
          budget += tool == 4 ? a.splatmap.size() / 4 : a.heights.size();
          require(budget <= 8000000, "stroke_budget");
          bool heights = false, paint = false;
          ApplyTerrainBrushSample(a, glm::translate(Matrix4(1), t.center),
                                  world, radius, strength, tool, layer,
                                  height - t.center.y, false, heights, paint,
                                  exponent);
          t.changed |= heights || paint;
        }
        synchronize(tiles, tool == 4);
      }
  }
  return tiles;
}
struct TileRegistration {
  std::string path;
  int assetId, metaId;
  UUID uuid;
  std::unique_ptr<TerrainAsset> terrain;
  std::unique_ptr<MetaFileAsset> meta;
};
void unregisterTiles(const std::vector<TileRegistration> &created) {
  auto &library = AssetManager::GetAssetLibrary();
  for (auto &t : created) {
    library.assets.erase(t.assetId);
    library.assets.erase(t.metaId);
    library.assetPath.erase(t.path);
    library.assetPath.erase(t.path + ".meta");
    library.uuidAssetPath.erase(t.uuid);
    newPaths.erase(t.path);
    newPaths.erase(t.path + ".meta");
  }
}
void applyTiles(Editor &e, const Tiles &tiles, Json &targets,
                std::vector<TileRegistration> &created) {
  auto &library = AssetManager::GetAssetLibrary();
  std::vector<Entity *> rebuild;
  for (auto &[key, t] : tiles) {
    if (!t.changed)
      continue;
    Entity *entity = nullptr;
    if (t.uuid.empty()) {
      require(!std::filesystem::exists(t.path) &&
                  !std::filesystem::exists(t.path + ".meta") &&
                  !library.assetPath.contains(t.path) &&
                  !library.assetPath.contains(t.path + ".meta"),
              "asset_conflict");
      auto meta = std::make_unique<MetaFileAsset>();
      meta->path = t.path;
      meta->name = std::filesystem::path(t.path).stem().string();
      meta->extension = "terrain";
      meta->type = MetaFileAsset::TERRAIN;
      auto uuid = meta->uuid;
      require(!library.uuidAssetPath.contains(uuid), "asset_conflict");
      auto terrain = std::make_unique<TerrainAsset>();
      copyTerrain(*terrain, t.data);
      int assetId = library.nextId++, metaId = library.nextId++;
      created.push_back(
          {t.path, assetId, metaId, uuid, std::move(terrain), std::move(meta)});
      library.assetPath[t.path] = assetId;
      library.assetPath[t.path + ".meta"] = metaId;
      library.uuidAssetPath[uuid] = t.path;
      newPaths.insert(t.path);
      newPaths.insert(t.path + ".meta");
      library.assets[assetId] = created.back().terrain.get();
      library.assets[metaId] = created.back().meta.get();
      entity = e.m_scene->CreateEntity(t.name);
      require(entity, "create_failed");
      e.m_hierarchyRootOrder.push_back(entity->GetUUID());
      entity->GetOrAddComponent<Transform>().position = t.center;
      entity->GetOrAddComponent<Terrain>().terrain = {uuid, t.path};
      auto &body = entity->GetOrAddComponent<Rigidbody>();
      body.motionType = RigidbodyMotionType::STATIC;
      body.useGravity = false;
      body.layer = Rigidbody::DefaultLayer;
      body.mask = Rigidbody::DefaultMask;
    } else {
      entity = &resolve(*e.m_scene, t.uuid);
      auto *a = AssetManager::GetTerrain(t.path);
      require(a, "missing_terrain");
      copyTerrain(*a, t.data);
    }
    targets[key] = id(*entity);
    rebuild.push_back(entity);
  }
  for (auto *entity : rebuild)
    require(Canis::RebuildTerrainEntity(*entity), "terrain_rebuild_failed");
  if (!rebuild.empty())
    for (auto *candidate : e.m_scene->GetEntities()) {
      if (candidate && candidate->HasComponent<NavMeshSurface>())
        e.m_scene->InvalidateNavMesh(*candidate);
      if (candidate && candidate->HasComponent<CloudNavSurface>())
        e.m_scene->InvalidateCloudNav(*candidate);
    }
}
static void place(Draft &d, const Json &op, const Tiles &tiles) {
  require(d.shape && d.spatial, "missing_blockout");
  if (op.contains("position"))
    d.position = vectorInput(op.at("position"));
  float base = 0, low = 0, high = 0;
  Vector3 normal{0, 1, 0};
  for (int i = 0; i < 5; i++) {
    Vector3 p = d.position;
    if (i)
      p += d.rotation * (d.shape->size * d.scale *
                         Vector3(i % 2 ? -.5f : .5f, 0, i > 2 ? -.5f : .5f));
    Json contact = nullptr;
    for (auto &[key, t] : tiles) {
      contact = sample(t, p.x, p.z);
      if (!contact.is_null())
        break;
    }
    require(!contact.is_null(), "outside_terrain");
    require(contact.at("slopeDegrees").get<float>() <=
                op.value("maxSlope", 90.f),
            "slope_limit");
    float h = contact.at("height").get<float>();
    if (!i) {
      base = low = high = h;
      normal = vectorInput(contact.at("normal"));
    }
    low = std::min(low, h);
    high = std::max(high, h);
  }
  require(high - low <= op.value("maxRelief", .25f), "uneven_footprint");
  BlockoutMeshData bounds;
  require(BuildBlockoutMesh(*d.shape, bounds), "invalid_geometry");
  d.position.y =
      base - d.scale.y * bounds.boundsMin.y + op.value("offset", 0.f);
  require(std::isfinite(d.position.y) && std::abs(d.position.y) < 100000,
          "invalid_offset");
  if (op.value("align", false))
    d.rotation = Quaternion(Vector3(0, 1, 0), normal) * d.rotation;
  d.transformChanged = true;
}
