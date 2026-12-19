// Part of McpBridge. Drafts contain value copies only and are rebuilt on apply.
struct Draft {
  std::string name, uuid;
  Vector3 position{}, scale{1};
  Quaternion rotation{Vector3(0)};
  bool spatial = false, transformChanged = false, geometryChanged = false;
  std::optional<BlockoutShape> shape;
  std::set<std::string> attach;
  std::map<uint64_t, Json> managedFields;
};
using Drafts = std::map<std::string, Draft>;
std::string preview, previewToken;
Json changes;
Editor::SceneHistoryState previewState;
uint64_t previewRevision = 0;
Mcp::Clock::time_point expiry;
bool approved = false;
std::map<std::string, std::pair<std::string, Json>> results;
std::map<std::string, std::filesystem::file_time_type> diskTimes;

static Vector3 vectorInput(const Json &value) {
  require(value.is_array() && value.size() == 3, "expected_vector");
  Vector3 result;
  for (int i = 0; i < 3; i++) {
    result[i] = value.at(i).get<float>();
    require(std::isfinite(result[i]) && std::abs(result[i]) <= 100000,
            "invalid_coordinate");
  }
  return result;
}
static void positive(Vector3 v) {
  require(v.x >= 0.001f && v.y >= 0.001f && v.z >= 0.001f,
          "invalid_dimensions");
}
static Entity &resolve(Scene &scene, const std::string &uuid) {
  require(!uuid.empty() && uuid.size() <= 20 &&
              uuid.find_first_not_of("0123456789") == std::string::npos,
          "invalid_uuid");
  auto *entity = scene.GetEntityWithUUID(UUID(std::stoull(uuid)));
  require(entity && entity->IsValid() && id(*entity) == uuid, "missing_entity");
  return *entity;
}
static void shapeEdit(Draft &d, const Json &op, const std::string &kind) {
  if (kind == "blockout.create")
    d.shape.emplace();
  require(d.shape.has_value(), "missing_blockout");
  auto &shape = *d.shape;
  if (kind == "blockout.create" || kind == "blockout.update") {
    require(!shape.meshEdited, "edited_shape");
    static const std::map<std::string, int> types = {
        {"box", BlockoutShapeType::BOX},
        {"plane", BlockoutShapeType::PLANE},
        {"ramp", BlockoutShapeType::RAMP},
        {"stairs", BlockoutShapeType::STAIRS},
        {"cylinder", BlockoutShapeType::CYLINDER}};
    if (op.contains("shape"))
      shape.type = types.at(op.at("shape").get<std::string>());
    if (op.contains("size"))
      shape.size = vectorInput(op.at("size"));
    positive(shape.size);
    shape.stepCount = op.value("steps", shape.stepCount);
    shape.sides = op.value("sides", shape.sides);
    require(shape.stepCount > 0 && shape.stepCount <= 64 && shape.sides >= 3 &&
                shape.sides <= 64,
            "invalid_shape_count");
    shape.generateCollision = op.value("collision", shape.generateCollision);
    if (op.contains("uvScale")) {
      auto &uv = op.at("uvScale");
      shape.uvScale = {uv.at(0).get<float>(), uv.at(1).get<float>()};
      require(shape.uvScale.x > 0 && shape.uvScale.y > 0 &&
                  shape.uvScale.x <= 1000 && shape.uvScale.y <= 1000,
              "invalid_uv");
    }
  } else {
    require(op.at("meshRevision") == shape.revision, "stale_mesh");
    std::string error;
    bool ok = false;
    if (kind == "blockout.convert")
      ok = ConvertBlockoutToEditable(shape, error);
    else {
      require(shape.meshEdited, "convert_first");
      if (kind == "blockout.extrude") {
        auto faces = op.at("faces").get<std::vector<u32>>();
        float distance = op.at("distance").get<float>();
        require(!faces.empty() && faces.size() <= 256 &&
                    std::abs(distance) <= 1000,
                "invalid_extrusion");
        ok = ExtrudeBlockoutFaces(shape.editMesh, faces, distance, error);
      } else {
        auto a = op.at("edge").at(0).get<u32>(),
             b = op.at("edge").at(1).get<u32>();
        if (kind == "blockout.loop_cut") {
          int cuts = op.at("cuts").get<int>();
          require(cuts > 0 && cuts <= 32, "invalid_cut_count");
          ok = CutBlockoutLoop(shape.editMesh, a, b, cuts, error);
        } else if (kind == "blockout.dissolve")
          ok = DissolveBlockoutEdge(shape.editMesh, a, b, error);
      }
    }
    require(ok && shape.editMesh.vertices.size() <= 16384 &&
                ValidateBlockoutTopology(shape.editMesh, error),
            "invalid_geometry");
  }
  BlockoutMeshData mesh;
  require(BuildBlockoutMesh(shape, mesh) && mesh.indices.size() <= 196608,
          "invalid_mesh");
  d.geometryChanged = true;
}
#include "Save.inl"
#include "Terrain.inl"
Drafts plan(Editor &e, const Json &ops, const Tiles &tiles) {
  require(ops.is_array() && !ops.empty() && ops.size() <= 128, "invalid_batch");
  Drafts drafts;
  for (auto &op : ops) {
    auto kind = op.at("op").get<std::string>();
    if (kind.starts_with("terrain."))
      continue;
    bool create = kind == "create" || kind == "blockout.create";
    std::string key;
    if (create) {
      key = "@" + op.at("alias").get<std::string>();
      require(key.size() > 1 && key.size() <= 65 && !tiles.contains(key) &&
                  !drafts.contains(key),
              "invalid_alias");
      auto &d = drafts[key];
      d.name = op.at("name").get<std::string>();
      d.spatial = d.transformChanged = true;
    } else {
      auto &target = op.at("target");
      if (target.is_object()) {
        key = "@" + target.at("alias").get<std::string>();
        require(drafts.contains(key), "unknown_alias");
      } else {
        key = target.get<std::string>();
        if (!drafts.contains(key)) {
          auto &entity = resolve(*e.m_scene, key);
          require(!entity.GetMetadata().editorLocked, "locked_entity");
          auto &d = drafts[key];
          d.name = entity.GetName();
          d.uuid = key;
          if (auto *t = entity.TryGetComponent<Transform>()) {
            d.spatial = true;
            d.position = t->position;
            d.rotation = t->rotation;
            d.scale = t->scale;
          }
          if (auto *b = entity.TryGetComponent<BlockoutShape>())
            d.shape = *b;
        }
      }
    }
    auto &d = drafts.at(key);
    if (kind == "rename")
      d.name = op.at("name").get<std::string>();
    else if (kind == "managed.attach" || kind == "managed.set") {
      require(!d.uuid.empty(), "existing_entity_required");
      auto &owner = resolve(*e.m_scene, d.uuid);
      if (kind == "managed.attach") {
        auto type = op.at("type").get<std::string>();
        auto options = Scripting::GetAvailableManagedComponents(owner);
        require(
            std::any_of(options.begin(), options.end(),
                        [&](auto &option) { return option.type == type; }) &&
                d.attach.insert(type).second,
            "invalid_managed_type");
      } else {
        auto token = std::stoull(op.at("token").get<std::string>());
        auto key = op.at("field").get<std::string>();
        auto value = op.at("value");
        auto *components =
            owner.TryGetComponent<Scripting::ManagedComponents>();
        require(components, "missing_script");
        bool found = false;
        for (auto &item : components->items)
          if (item->token == token) {
            require(item->fields.contains(key), "missing_field");
            auto &previous = item->fields.at(key);
            require((previous.is_boolean() && value.is_boolean()) ||
                        (previous.is_number_integer() &&
                         value.is_number_integer()) ||
                        (previous.is_number_float() && value.is_number()) ||
                        (previous.is_string() && value.is_string()),
                    "unsupported_field_type");
            if (!d.managedFields.contains(token))
              d.managedFields[token] = Json::object();
            d.managedFields[token][key] = value;
            found = true;
          }
        require(found, "stale_script");
      }
    } else if (kind == "add_component") {
      require(op.at("component") == "Transform" && !d.spatial,
              "unsupported_component");
      d.spatial = d.transformChanged = true;
    } else if (kind == "set") {
      require(d.spatial && op.at("component") == "Transform",
              "unsupported_component");
      auto value = vectorInput(op.at("value"));
      auto field = op.at("field").get<std::string>();
      if (field == "localPosition")
        d.position = value;
      else if (field == "localScale") {
        positive(value);
        d.scale = value;
      } else if (field == "localEulerDegrees")
        d.rotation = Quaternion(glm::radians(value));
      else
        throw std::runtime_error("unsupported_field");
      d.transformChanged = true;
    } else if (kind == "blockout.place_on_terrain") {
      if (!d.uuid.empty())
        require(!resolve(*e.m_scene, d.uuid).GetComponent<Transform>().parent,
                "parented_blockout");
      place(d, op, tiles);
    } else if (create || kind.starts_with("blockout.")) {
      if (op.contains("position")) {
        d.position = vectorInput(op.at("position"));
        d.transformChanged = true;
      }
      if (op.contains("rotationDegrees")) {
        d.rotation =
            Quaternion(glm::radians(vectorInput(op.at("rotationDegrees"))));
        d.transformChanged = true;
      }
      if (op.contains("grid")) {
        float grid = op.at("grid").get<float>();
        require(grid >= .001f && grid <= 1000, "invalid_grid");
        d.position = glm::round(d.position / grid) * grid;
        d.transformChanged = true;
      }
      if (kind != "create")
        shapeEdit(d, op, kind);
    } else
      throw std::runtime_error("unsupported_operation");
    require(!d.name.empty() && d.name.size() <= 128 &&
                d.name.find('\0') == std::string::npos,
            "invalid_name");
  }
  return drafts;
}
Json commit(Editor &e, const Drafts &drafts, const Tiles &tiles) {
  auto before = e.CaptureSceneHistoryState();
  require(!before.sceneYaml.empty() &&
              e.SceneHistoryContentEquals(before, previewState),
          "stale_history");
  Json targets = Json::object();
  std::vector<TileRegistration> created;
  auto transferAssets = [&] {
    for (auto &t : created) {
      t.terrain.release();
      t.meta.release();
    }
  };
  try {
    applyTiles(e, tiles, targets, created);
#ifdef CANIS_MCP_TESTING
    static bool failTiles = std::getenv("CANIS_MCP_FAULTS") != nullptr;
    if (failTiles && !created.empty()) {
      failTiles = false;
      throw std::runtime_error("injected_tile_failure");
    }
#endif
    for (auto &[key, d] : drafts) {
      Entity *entity =
          d.uuid.empty()
              ? static_cast<Entity *>(e.m_scene->CreateEntity(d.name))
              : &resolve(*e.m_scene, d.uuid);
      require(entity, "create_failed");
      if (d.uuid.empty())
        e.m_hierarchyRootOrder.push_back(entity->GetUUID());
      entity->SetName(d.name);
      targets[key] = id(*entity);
      if (d.transformChanged) {
        auto &t = entity->GetOrAddComponent<Transform>();
        t.position = d.position;
        t.scale = d.scale;
        t.rotation = d.rotation;
      }
      for (auto &type : d.attach)
        require(Scripting::AddManagedComponent(*entity, type), "attach_failed");
      for (auto &[token, values] : d.managedFields) {
        auto item = Scripting::GetManagedComponentValues(*entity, token);
        require(item.IsMap(), "stale_script");
        for (auto &[key, v] : values.items()) {
          if (v.is_string())
            item["fields"][key] = v.get<std::string>();
          else
            item["fields"][key] = YAML::Load(v.dump());
        }
        require(Scripting::SetManagedComponentValues(*entity, token, item),
                "field_update_failed");
      }
      if (d.geometryChanged) {
        auto &shape = entity->GetOrAddComponent<BlockoutShape>();
        shape = *d.shape;
        shape.entity = entity;
        shape.MarkDirty();
        require(RebuildBlockoutEntity(*entity), "rebuild_failed");
      }
#ifdef CANIS_MCP_TESTING
      static bool failOnce = std::getenv("CANIS_MCP_FAULTS") != nullptr;
      if (failOnce) {
        failOnce = false;
        throw std::runtime_error("injected_batch_failure");
      }
#endif
    }
    e.CommitSceneHistoryImmediateChange(before);
  } catch (...) {
    // Keep registered assets alive if the editor cannot restore the scene.
    try {
      e.RestoreSceneHistoryState(before);
    } catch (...) {
      transferAssets();
      edit = save = false;
      throw std::runtime_error("rollback_failed");
    }
    if (!e.SceneHistoryContentEquals(before, e.m_sceneHistoryCurrentState)) {
      edit = save = false;
      transferAssets();
      Debug::Error("MCP rollback failed. Inspect scene before saving.");
      throw std::runtime_error("rollback_failed");
    }
    unregisterTiles(created);
    throw;
  }
  transferAssets();
  refresh(e);
  auto result = state(e);
  result["targets"] = targets;
  return result;
}
Json author(Editor &e, const std::string &method, const Json &p) {
  require(edit, "edit_denied");
  require(!recoveryNeeded && !std::filesystem::exists(recoveryPath()),
          "recovery_required");
  require(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId |
                                           ImGuiPopupFlags_AnyPopupLevel),
          "busy");
#if CANIS_CSHARP
  require(!e.m_csharp || !e.m_csharp->Busy(), "busy");
#endif
  require(e.CanTrackSceneHistory() && !e.IsPlayPending() &&
              !e.IsSceneHistoryEditInProgress() &&
              !e.m_sceneHistoryEditWasActive &&
              !e.m_hasSceneHistoryPendingBeforeState &&
              e.m_pendingSceneTabClose < 0 && e.m_meshEditEntity == UUID(0) &&
              tab >= 0,
          "busy");
  if (method == "apply_edits") {
    auto key = p.at("operationKey").get<std::string>();
    require(!key.empty() && key.size() <= 128, "invalid_key");
    if (results.contains(key)) {
      require(results.at(key).first == p.at("preview"), "key_conflict");
      return results.at(key).second;
    }
    require(!preview.empty() && preview == p.at("preview") &&
                previewToken == token && previewRevision == revision &&
                Mcp::Clock::now() < expiry,
            "expired_preview");
    require(approved, "local_approval_required");
    require(results.size() < 256, "session_limit");
    auto tiles = terrainPlan(e, changes);
    auto result = commit(e, plan(e, changes, tiles), tiles);
    results[key] = {preview, result};
    discardPreview();
    return result;
  }
  require(p.at("expectedRevision") == revision, "stale_revision");
  if (method == "preview_edits") {
    discardPreview();
    terrainPaths.clear();
    auto tiles = terrainPlan(e, p.at("operations"));
    auto drafts = plan(e, p.at("operations"), tiles);
    changes = p.at("operations");
    previewState = e.CaptureSceneHistoryState();
    preview = Mcp::nonce();
    previewToken = token;
    previewRevision = revision;
    approved = unattended;
    expiry = Mcp::Clock::now() + std::chrono::minutes(2);
    Json affected = Json::array();
    for (auto &[key, d] : drafts)
      affected.push_back({{"target", key},
                          {"name", d.name},
                          {"position", vec(d.position)},
                          {"geometry", d.geometryChanged}});
    for (auto &[key, t] : tiles)
      if (t.changed) {
        auto info = describeTile(t);
        info["target"] = key;
        const auto &a = t.data;
        auto *original =
            t.uuid.empty() ? nullptr : AssetManager::GetTerrain(t.path);
        if (original) {
          auto [lo, hi] = std::minmax_element(original->heights.begin(),
                                              original->heights.end());
          info["beforeHeightRange"] = {*lo + t.center.y, *hi + t.center.y};
        }
        float gradient = 0;
        size_t modified = 0;
        for (int z = 0; z < a.GetSampleDepth(); ++z)
          for (int x = 0; x < a.GetSampleWidth(); ++x) {
            auto h = a.GetHeight(x, z);
            modified += !original || original->GetHeight(x, z) != h;
            float dx = x ? h - a.GetHeight(x - 1, z) : 0;
            float dz = z ? h - a.GetHeight(x, z - 1) : 0;
            gradient = std::max(gradient, dx * dx + dz * dz);
          }
        info["modifiedHeights"] = modified;
        info["maxSlopeDegrees"] =
            glm::degrees(std::atan(std::sqrt(gradient) / a.cellSize));
        size_t paint = 0;
        for (size_t n = 0; n < a.splatmap.size(); n += 4)
          paint += !original || !std::equal(a.splatmap.begin() + n,
                                            a.splatmap.begin() + n + 4,
                                            original->splatmap.begin() + n);
        info["modifiedPaintPixels"] = paint;
        affected.push_back(info);
      }
    return {{"preview", preview},
            {"affected", affected},
            {"operations", changes},
            {"approvalRequired", !approved}};
  }
  if (method == "undo") {
    require(e.CanUndoSceneEdit(), "no_undo");
    e.UndoSceneEdit();
  } else if (method == "redo") {
    require(e.CanRedoSceneEdit(), "no_redo");
    e.RedoSceneEdit();
  } else if (method == "save_scene") {
    require(save, "save_denied");
    saveFiles(e, p);
  } else
    throw std::runtime_error("unknown_method");
  discardPreview();
  refresh(e);
  return state(e);
}
