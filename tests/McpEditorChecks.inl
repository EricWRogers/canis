// Compiled only into a test build. Run requests against real editor history
// while changing tabs and editing locally between client operations.
ImVec2 reviewPoint, approvePoint, rejectPoint;
static ImVec2 itemCenter() {
  auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
  return {(a.x + b.x) / 2, (a.y + b.y) / 2};
}
void reviewInMenu(bool accept) {
  auto frame = [&](ImVec2 mouse, bool down, bool open = false) {
    auto &io = ImGui::GetIO();
    io.AddMousePosEvent(mouse.x, mouse.y);
    io.AddMouseButtonEvent(0, down);
    ImGui::NewFrame();
    ImGui::Begin("Test editor");
    if (open)
      ImGui::OpenPopup("Windows");
    ImGui::SetNextWindowPos({10, 10});
    if (ImGui::BeginPopup("Windows")) {
      menu();
      ImGui::EndPopup();
    }
    ImGui::End();
    ImGui::Render();
  };
  approvePoint = rejectPoint = {0, 0};
  frame({0, 0}, false, true);
  frame({0, 0}, false);
  auto parent = reviewPoint;
  frame(parent, false);
  frame(parent, true);
  frame(parent, false);
  frame(parent, false);
  auto choice = accept ? approvePoint : rejectPoint;
  require(choice.x > 0 && choice.y > 0, "review_menu_closed");
  frame(choice, false);
  frame(choice, true);
  frame(choice, false);
  frame({0, 0}, false);
  require(accept ? approved : preview.empty(), "menu_decision_failed");
}
void checkEditor(Editor &e) {
  auto call = [&](const std::string &method, Json params = Json::object()) {
    refresh(e);
    Mcp::Request request;
    params["session"] = session;
    if (!params.contains("sceneToken"))
      params["sceneToken"] = token;
    if (!params.contains("expectedRevision"))
      params["expectedRevision"] = revision;
    request.message = {{"method", method}, {"params", params}};
    return dispatch(e, request);
  };
  auto rejected = [&](const char *code, const std::string &method,
                      Json params) {
    try {
      call(method, params);
    } catch (const std::runtime_error &err) {
      if (std::string(err.what()) == code)
        return;
      throw;
    }
    throw std::runtime_error(std::string("unexpected success: ") + method);
  };
  auto initial = call("attach");
  require(!initial.at("dirty").get<bool>() && !edit && !control && !save,
          "unsafe_defaults");
  rejected("edit_denied", "undo", Json::object());
  auto oldToken = token;
  for (int i = 0; i < 40; ++i) {
    e.SwitchSceneTab(1 - e.m_activeSceneTab);
    rejected("stale_scene", "get_entity",
             {{"sceneToken", oldToken}, {"uuid", "101"}});
    require(token != oldToken, "tab_token_reused");
    oldToken = token;
  }
  auto current = call("get_scene");
  require(current.at("dirty") == initial.at("dirty") &&
              current.at("undoDepth") == initial.at("undoDepth"),
          "read_mutated_scene");
  Debug::Log("MCP log cursor");
  auto index = Debug::GetEntries().back().id;
  Debug::ClearEntries();
  auto cleared = call("get_logs", {{"after", index}, {"limit", 5}});
  require(cleared.at("truncated") == true && cleared.at("nextCursor") == 0,
          "lost_log_reset");
  Debug::Log("New entry");
  require(call("get_logs", {{"after", 0}, {"limit", 5}}).at("entries").size() ==
              1,
          "missing_log");
  Debug::Warning("Visible warning");
  Debug::Log("Skipped");
  auto warnings =
      call("get_logs", {{"after", 0}, {"limit", 5}, {"severity", "Warning"}});
  require(warnings.at("entries").size() == 1 &&
              warnings.at("nextCursor") == Debug::GetEntries().back().id,
          "severity_cursor");
  edit = true;
  Json rename = {{"operations", Json::array({{{"op", "rename"},
                                              {"target", "101"},
                                              {"name", "Client"}}})}};
  auto review = call("preview_edits", rename);
  require(review.at("approvalRequired") == true, "bypassed_approval");
  Json apply = {{"preview", review.at("preview")}, {"operationKey", "rename"}};
  rejected("local_approval_required", "apply_edits", apply);
  require(call("get_scene").at("dirty") == false, "preview_mutated_scene");
  reviewInMenu(false);
  rejected("expired_preview", "apply_edits", apply);
  review = call("preview_edits", rename);
  apply["preview"] = review.at("preview");
  reviewInMenu(true);
  auto before = e.CaptureSceneHistoryState();
  auto *first = e.m_scene->GetEntities().at(0);
  first->SetName("Local");
  e.CommitSceneHistoryImmediateChange(before);
  rejected("expired_preview", "apply_edits", apply);
  rejected("stale_revision", "undo",
           {{"expectedRevision", current.at("revision")}});
  require(first->GetName() == "Local" && e.m_sceneUndoStack.size() == 1,
          "local_edit_lost");
  review = call("preview_edits", rename);
  apply["preview"] = review.at("preview");
  reviewInMenu(true);
  call("apply_edits", apply);
  require(first->GetName() == "Client", "approval_failed");
  rejected("save_denied", "save_scene", Json::object());
  before = e.CaptureSceneHistoryState();
  Entity *second = e.m_scene->CreateEntity("Client");
  auto uuid = id(*second);
  e.CommitSceneHistoryImmediateChange(before);
  auto page =
      call("list_entities", {{"offset", 0}, {"limit", 10}, {"name", "Client"}});
  require(page.at("entities").size() == 2, "duplicate_name_filter");
  for (auto key : {std::string("101"), uuid})
    require(call("get_entity", {{"uuid", key}}).at("uuid") == key,
            "duplicate_name_resolution");
  e.m_scene->Destroy(*second);
  rejected("missing_entity", "get_entity", {{"uuid", uuid}});
  // A second open scene can reference the same terrain file. Simulate
  // local authoring on each tab and ensure MCP cannot modify either copy.
  const std::string path = "assets/shared.terrain";
  TerrainAsset stock;
  stock.EnsureDefaults();
  require(stock.Save(path), "terrain_fixture_failed");
  auto attachTile = [&] {
    auto prior = e.CaptureSceneHistoryState();
    auto *entity = e.m_scene->GetEntities().at(0);
    entity->GetOrAddComponent<Transform>();
    entity->GetOrAddComponent<Terrain>().terrain = {UUID(0), path};
    e.CommitSceneHistoryImmediateChange(prior);
  };
  attachTile();
  const int previous = e.m_activeSceneTab;
  e.SwitchSceneTab(1 - previous);
  attachTile();
  auto tile = call("get_terrain").at("tiles").at(0);
  require(tile.at("sharedTabs") == Json::array({previous}),
          "missing_shared_tab");
  auto terrainBefore = e.CaptureSceneHistoryState();
  Json sculpt = {{"op", "terrain.sculpt"},
                 {"tool", "raise"},
                 {"radius", 1},
                 {"path", {{0, 0, 0}}}};
  rejected("shared_terrain_tab", "preview_edits",
           {{"operations", Json::array({sculpt})}});
  save = true;
  rejected("shared_terrain_tab", "save_scene", Json::object());
  require(
      e.SceneHistoryContentEquals(terrainBefore, e.CaptureSceneHistoryState()),
      "changed_shared_tile");
  call("detach");
  require(session.empty() && preview.empty() && results.empty(),
          "session_leak");
}
