// Keep a recoverable set of original files until the entire save is verified.
std::set<std::string> newPaths;
bool recoveryNeeded = false;
void rememberFiles(Editor &e) {
  for (auto &terrain : e.m_sceneHistoryCurrentState.terrainAssets)
    for (auto path : {terrain.path, terrain.path + ".meta"})
      if (!diskTimes.contains(path) && !newPaths.contains(path) &&
          std::filesystem::is_regular_file(path))
        diskTimes[path] = std::filesystem::last_write_time(path);
}
static void writeFile(const std::filesystem::path &path,
                      const std::string &bytes) {
  std::ofstream out(path, std::ios::binary);
  out.write(bytes.data(), bytes.size());
  out.close();
  require(out.good(), "write_failed");
}
static std::filesystem::path recoveryPath() {
  return std::filesystem::path("user_settings") / "mcp" / "recovery";
}
static bool identical(const std::filesystem::path &a,
                      const std::filesystem::path &b) {
  std::ifstream left(a, std::ios::binary), right(b, std::ios::binary);
  if (!left || !right)
    return false;
  char x[16384], y[16384];
  do {
    left.read(x, sizeof x);
    right.read(y, sizeof y);
    if (left.gcount() != right.gcount() || !std::equal(x, x + left.gcount(), y))
      return false;
  } while (left && right);
  return left.eof() && right.eof() && !left.bad() && !right.bad();
}
void saveFiles(Editor &e, const Json &params) {
  namespace fs = std::filesystem;
  const auto pending = recoveryPath();
  require(!recoveryNeeded && !fs::exists(pending), "recovery_required");
  auto scene = e.m_scene->GetPath();
  auto tiles = collectTiles(e, true);
  std::vector<std::string> files;
  for (auto &[key, t] : tiles) {
    files.push_back(t.path);
    files.push_back(t.path + ".meta");
  }
  files.push_back(scene);
  if (!tiles.empty())
    require(params.at("files") == files, "review_save_files");
  auto check = [&](const std::string &path) {
    fs::path file(path);
    auto relative =
        fs::weakly_canonical(file).lexically_relative(fs::canonical("assets"));
    require(!relative.empty() && *relative.begin() != ".." &&
                !fs::is_symlink(file) &&
                (path == scene ? file.extension() == ".scene"
                               : (file.extension() == ".terrain" ||
                                  path.ends_with(".terrain.meta"))),
            "invalid_save_path");
    if (newPaths.contains(path))
      require(!fs::exists(path), "new_asset_conflict");
    else
      require(diskTimes.contains(path) && fs::is_regular_file(path) &&
                  diskTimes.at(path) == fs::last_write_time(path),
              "disk_conflict");
  };
  for (auto &path : files)
    check(path);
  // Only publish a complete backup set. Orphan staging directories have
  // never touched the destination files and can be discarded offline.
  auto root = pending.parent_path() / ("staging-" + Mcp::nonce());
  const auto retired = pending.parent_path() / ("finished-" + Mcp::nonce());
  require(fs::create_directories(root), "recovery_required");
  auto replace = [&](const fs::path &source, const fs::path &destination) {
    auto temporary = root / "replacement";
    fs::copy_file(source, temporary, fs::copy_options::overwrite_existing);
    fs::rename(temporary, destination);
  };
  auto stage = [&](int n) { return root / (std::to_string(n) + ".next"); };
  auto old = [&](int n) { return root / (std::to_string(n) + ".old"); };
  int count = 0;
  try {
    Json journal = Json::array();
    for (int i = 0; i < int(files.size()); ++i) {
      auto path = files[i];
      if (fs::exists(path))
        fs::copy_file(path, old(i));
      journal.push_back({{"file", path}, {"existing", fs::exists(path)}});
    }
    int index = 0;
    for (auto &[key, t] : tiles) {
      auto *asset = AssetManager::GetTerrain(t.path);
      require(asset && asset->Save(stage(index).string()),
              "terrain_stage_failed");
      auto *meta = AssetManager::GetMetaFile(t.path);
      require(meta && meta->type == MetaFileAsset::TERRAIN,
              "invalid_terrain_meta");
      YAML::Node node;
      if (fs::exists(t.path + ".meta"))
        node = YAML::LoadFile(t.path + ".meta");
      node["FileType"] = "TERRAIN";
      node["UUID"] = uint64_t(meta->uuid);
      node["name"] = fs::path(t.path).stem().string();
      node["extension"] = "terrain";
      node["size"] = fs::file_size(stage(index));
      node["modified"] = 0;
      writeFile(stage(index + 1), YAML::Dump(node));
      index += 2;
    }
    auto snapshot = e.CaptureSceneHistoryState();
    require(e.SceneHistoryContentEquals(snapshot, e.m_sceneHistoryCurrentState),
            "stale_history");
    writeFile(stage(index), snapshot.sceneYaml);
    writeFile(root / "journal.json", journal.dump(2));
    auto published = pending;
    fs::rename(root, published);
    root.swap(published);
    for (int i = 0; i < int(files.size()); ++i) {
      check(files[i]);
      if (fs::exists(old(i)))
        require(identical(old(i), files[i]), "disk_conflict");
      replace(stage(i), files[i]);
      ++count;
#ifdef CANIS_MCP_TESTING
      if (count == 2 && std::getenv("CANIS_MCP_TEST_INTERRUPT"))
        std::_Exit(86);
      static int failAfter = 1;
      if (!tiles.empty() && std::getenv("CANIS_MCP_FAULTS") &&
          count == failAfter) {
        ++failAfter;
        throw std::runtime_error("injected_save_failure");
      }
#endif
      require(identical(files[i], stage(i)), "incomplete_write");
    }
    e.StoreActiveSceneTab();
    auto &active = e.m_sceneTabs.at(tab);
    auto saved = active.workingState;
    auto timestamps = diskTimes;
    for (auto &path : files)
      timestamps[path] = fs::last_write_time(path);
    // Removing the published journal is the commit point.
    fs::rename(root, retired);
    active.savedState = std::move(saved);
    diskTimes.swap(timestamps);
    for (auto &path : files)
      newPaths.erase(path);
  } catch (...) {
    try {
      while (count > 0) {
        int i = --count;
        require(!fs::is_symlink(files[i]) && identical(files[i], stage(i)),
                "disk_conflict");
        if (fs::exists(old(i))) {
          replace(old(i), files[i]);
          require(identical(old(i), files[i]), "restore_failed");
          diskTimes[files[i]] = fs::last_write_time(files[i]);
        } else
          fs::remove(files[i]);
      }
      fs::rename(root, retired);
      std::error_code ignored;
      fs::remove_all(retired, ignored);
    } catch (...) {
      recoveryNeeded = true;
      save = edit = false;
      Debug::Error("MCP save failed. Preserve user_settings/mcp/recovery for "
                   "restoration.");
      throw std::runtime_error("recovery_required");
    }
    throw;
  }
  std::error_code ignored;
  fs::remove_all(retired, ignored);
}
