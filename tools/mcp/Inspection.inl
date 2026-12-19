Json blockout(Editor &e, const Json &p) {
  auto &entity = resolve(*e.m_scene, p.at("uuid").get<std::string>());
  auto *b = entity.TryGetComponent<BlockoutShape>();
  require(b, "missing_blockout");
  BlockoutMeshData mesh;
  require(BuildBlockoutMesh(*b, mesh), "invalid_geometry");
  auto result = summary(e, entity, true);
  auto &info = result["BlockoutShape"];
  info["boundsMin"] = vec(mesh.boundsMin);
  info["boundsMax"] = vec(mesh.boundsMax);
  info["visible"] = b->visibleInGame;
  info["steps"] = b->stepCount;
  info["sides"] = b->sides;
  info["uvScale"] = vec(b->uvScale);
  auto start = p.value("offset", size_t(0));
  const auto &faces = b->meshEdited ? b->editMesh.faces : mesh.faces;
  Json vertices = Json::array(), polygons = Json::array();
  for (size_t i = start; i < faces.size() && i - start < 64; i++)
    polygons.push_back({{"slot", i}, {"vertices", faces[i].vertices}});
  for (size_t i = start; i < b->editMesh.vertices.size() && i - start < 64; i++)
    vertices.push_back(
        {{"index", i}, {"position", vec(b->editMesh.vertices[i])}});
  std::set<std::pair<u32, u32>> edges;
  if (b->meshEdited)
    for (const auto &face : faces) {
      const auto &indices = face.vertices;
      for (size_t i = 0; i < indices.size(); ++i)
        edges.emplace(
            std::minmax(indices[i], indices[(i + 1) % indices.size()]));
    }
  info["edges"] = Json::array();
  size_t n = 0;
  for (const auto &[a, b] : edges) {
    if (n++ < start)
      continue;
    info["edges"].push_back({a, b});
    if (info["edges"].size() == 64)
      break;
  }
  info["vertices"] = vertices;
  info["faces"] = polygons;
  info["next"] = start + 64 < std::max({edges.size(), faces.size(),
                                        b->editMesh.vertices.size()})
                     ? Json(start + 64)
                     : Json(nullptr);
  return result;
}
Json metrics(const Json &p) {
  auto &render = RenderMetrics::Latest();
  auto &profiler = Profiler::Get();
  auto &frames = profiler.Frames();
  auto count = std::min(frames.size(), std::clamp(p.value("frames", size_t(60)),
                                                  size_t(1), size_t(300)));
  std::vector<double> totals;
  std::array<double, Profiler::CategoryCount> sums{};
  for (size_t i = frames.size() - count; i < frames.size(); ++i) {
    auto &data = frames[i];
    totals.push_back(data.totalMs);
    for (size_t j = 0; j < sums.size(); ++j)
      sums[j] += data.categories[j];
  }
  Json result = {{"recording", profiler.IsRecording()},
                 {"frames", count},
                 {"renderFrame", render.id},
                 {"cpuSubmitMs", render.cpuSubmitMs},
                 {"presentMs", render.presentMs},
                 {"gpuMs", render.gpuMs},
                 {"draws", render.draws},
                 {"triangles", render.triangles},
                 {"instances", render.instances}};
  if (count) {
    std::sort(totals.begin(), totals.end());
    result["medianMs"] = totals[count / 2];
    result["p95Ms"] = totals[(95 * count + 99) / 100 - 1];
    for (size_t j = 0; j < sums.size(); ++j)
      result["meanMs"]
            [Profiler::CategoryName(static_cast<Profiler::Category>(j))] =
                sums[j] / count;
  }
  return result;
}
Json registeredData(Editor &e, Entity &entity) {
  Json fields = Json::object();
  for (auto &[component, properties] : readers.items()) {
    auto *conf = e.m_app->GetScriptConf(component);
    if (!conf || !conf->Has || !conf->Get || !conf->Has(entity))
      continue;
    auto *data = conf->Get(entity);
    if (!data)
      continue;
    for (auto &property : properties) {
      auto key = property.get<std::string>();
      auto it = conf->registry.getters.find(key);
      if (it == conf->registry.getters.end())
        continue;
      auto node = it->second(data);
      if (node.IsScalar())
        fields[component][key] = node.Scalar();
      else
        fields[component][key] = YAML::Dump(node).substr(0, 8192);
    }
  }
  return fields;
}
Json readers = Json::object();
Json previewImage(Editor &e, const Json &p, Mcp::Request &request) {
  require(edit && !preview.empty() && p.at("preview") == preview &&
              token == previewToken && revision == previewRevision &&
              Mcp::Clock::now() < expiry,
          "expired_preview");
  auto tiles = terrainPlan(e, changes);
  auto drafts = plan(e, changes, tiles);
  auto image = std::make_shared<Mcp::Preview>();
  for (auto &[key, d] : drafts) {
    if (!d.shape)
      continue;
    BlockoutMeshData mesh;
    require(BuildBlockoutMesh(*d.shape, mesh), "invalid_geometry");
    Matrix4 parent{1};
    if (!d.uuid.empty()) {
      auto &transform = resolve(*e.m_scene, d.uuid).GetComponent<Transform>();
      if (transform.parent)
        parent = transform.parent.GetComponent<Transform>().GetModelMatrix();
    }
    auto pos = [&](int i) {
      auto v = mesh.vertices.at(mesh.indices.at(i)).position;
      return Vector3(parent *
                     Vector4(d.position + d.rotation * (d.scale * v), 1));
    };
    for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
      image->add(pos(i), pos(i + 1), pos(i + 2), Vector3(236, 188, 116));
  }
  for (auto &[key, t] : tiles) {
    auto &a = t.data;
    int w = a.GetSampleWidth(), h = a.GetSampleDepth();
    int stride = std::max(1, (std::max(w, h) + 79) / 80);
    auto point = [&](int x, int z) {
      return a.GetLocalPosition(std::min(x, w - 1), std::min(z, h - 1)) +
             t.center;
    };
    for (int z = 0; z < h - 1; z += stride)
      for (int x = 0; x < w - 1; x += stride) {
        auto index = a.GetSplatIndex(x * (a.GetSplatmapWidth() - 1) / (w - 1),
                                     z * (a.GetSplatmapHeight() - 1) / (h - 1));
        Vector3 colors[4] = {
            {107, 173, 125}, {223, 174, 102}, {150, 153, 165}, {106, 169, 215}};
        Vector3 color{0};
        for (int k = 0; k < 4; ++k)
          color += colors[k] * (a.splatmap.at(index + k) / 255.f);
        auto a0 = point(x, z), a1 = point(x + stride, z),
             b0 = point(x, z + stride), b1 = point(x + stride, z + stride);
        image->add(a0, b0, b1, color);
        image->add(a0, b1, a1, color);
      }
  }
  require(!image->triangles.empty(), "no_preview_geometry");
  request.preview = image;
  return {{"width", Mcp::Preview::width},
          {"height", Mcp::Preview::height},
          {"source", p.at("source")}};
}
Json raycast(Editor &e, const Json &p) {
  require(playing, "play_required");
  auto origin = vectorInput(p.at("origin")),
       direction = vectorInput(p.at("direction"));
  auto distance = p.value("distance", 100.f);
  require(glm::length(direction) > .00001f && distance > 0 &&
              distance <= 100000,
          "invalid_ray");
  RaycastHit hit;
  if (!e.m_scene->Raycast(origin, glm::normalize(direction), hit, distance))
    return {{"hit", false}, {"frame", frame}};
  return {{"hit", true},
          {"uuid", hit.entity ? id(hit.entity) : ""},
          {"position", vec(hit.point)},
          {"normal", vec(hit.normal)},
          {"distance", hit.distance},
          {"frame", frame}};
}
// Read only saved identities and the profile's registered signal fields.
Json validatePage(Editor &e, const Json &p) {
  auto &entities = e.m_scene->GetEntities();
  auto cursor = p.value("offset", size_t(0));
  require(cursor <= entities.size(), "invalid_offset");
  auto end = std::min(entities.size(), cursor + 64);
  Json warnings = Json::array();
  for (; cursor < end && warnings.size() < 128; ++cursor) {
    auto *ent = entities[cursor];
    if (!ent || !ent->IsValid())
      continue;
    auto warn = [&](std::string field, std::string issue) {
      if (warnings.size() < 128)
        warnings.push_back(
            {{"uuid", id(*ent)}, {"field", field}, {"issue", issue}});
    };
    if ((ent->HasComponent<Terrain>() || ent->HasComponent<BlockoutShape>() ||
         ent->HasComponent<RectLayout>()) &&
        !ent->HasComponent<Transform>())
      warn("Transform", "missing_dependency");
    if (auto *terrain = ent->TryGetComponent<Terrain>()) {
      auto path = AssetManager::GetPath(terrain->terrain.uuid);
      if (!newPaths.contains(path) && !std::filesystem::is_regular_file(path))
        warn("Terrain", "missing_asset");
    }
    if (!ent->HasComponent<Terrain>() && !ent->HasComponent<BlockoutShape>()) {
      if (auto *model = ent->TryGetComponent<Model>();
          model && model->modelId < 0)
        warn("Model", "unassigned_model");
      if (auto *mat = ent->TryGetComponent<Material>();
          mat && mat->materialId < 0 && mat->materialIds.empty())
        warn("Material", "unassigned_material");
    }
    if (auto *scripts = ent->TryGetComponent<Scripting::ManagedComponents>())
      for (auto &item : scripts->items) {
        if (!item->type.empty() &&
            item->type.find_first_not_of("0123456789") == std::string::npos) {
          auto path = AssetManager::GetPath(UUID(std::stoull(item->type)));
          if (!std::filesystem::is_regular_file(path))
            warn(item->type, "missing_script_asset");
        }
        for (auto &[field, target] : item->references)
          if (!target)
            warn(item->type + field, "unresolved_reference");
      }
    auto fields = registeredData(e, *ent);
    for (auto &[name, values] : fields.items())
      for (auto &[key, value] : values.items()) {
        auto text = value.get<std::string>();
        if (!text.starts_with("- target:"))
          continue;
        for (auto listener : YAML::Load(text)) {
          auto uuid = listener["target"].as<uint64_t>(0);
          auto *target = e.m_scene->GetEntityWithUUID(UUID(uuid));
          auto *conf =
              e.m_app->GetScriptConf(listener["script"].as<std::string>(""));
          if (!target)
            warn(name + "." + key, "missing_signal_target");
          else if (!conf || !conf->Has || !conf->Has(*target) ||
                   !conf->signalActions.contains(
                       listener["method"].as<std::string>("")))
            warn(name + "." + key, "unresolved_signal_action");
        }
      }
  }
  return {{"warnings", warnings},
          {"revision", revision},
          {"frame", frame},
          {"next", cursor < entities.size() ? Json(cursor) : Json(nullptr)}};
}
