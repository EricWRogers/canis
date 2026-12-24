#include "Bridge.hpp"
#include <Canis/EditorGraphics.hpp>
#include "../../src/SceneGrid.hpp"
#include "Transport.hpp"
#include <Canis/App.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/Debug.hpp>
#include <Canis/Editor.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/RenderMetrics.hpp>
#include <Canis/Scene.hpp>
#include <Canis/Scripting/ManagedComponents.hpp>
#include <Canis/Terrain.hpp>
#include <Canis/Window.hpp>
#include <Canis/VR/VRSystem.hpp>
#include "../../src/VR/WebGPUXR.hpp"
#include <imgui.h>
#include <optional>
#include <set>

namespace Canis {
void ApplyTerrainBrushSample(TerrainAsset &tileAsset, const Matrix4 &model,
                             Vector3 worldPoint, float radius, float strength,
                             int selectedTool, int selectedLayer,
                             float flattenHeight, bool shift,
                             bool &changedTileHeights, bool &changedTilePaint,
                             float exponent);
using Mcp::Json;
namespace Mcp {
static unsigned int gameOutput = 0, sceneOutput = 0;
void BeginFrame() { gameOutput = sceneOutput = 0; }
void GamePresented(unsigned int framebuffer) { gameOutput = framebuffer; }
void ScenePresented(unsigned int framebuffer) { sceneOutput = framebuffer; }
} // namespace Mcp
namespace {
std::string id(Entity &e) { return std::to_string(uint64_t(e.GetUUID())); }
Json vec(Vector3 v) { return {v.x, v.y, v.z}; }
Json vec(Vector2 v) { return {v.x, v.y}; }
void require(bool ok, const char *message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace
class McpBridge {
  Mcp::Transport transport;
  std::string session, token, operation, action;
  uint32_t owner = 0;
  Mcp::Clock::time_point checkOwner{};
  void discardPreview() {
    approved = false;
    preview.clear();
    previewState = {};
    changes = nullptr;
    terrainPaths.clear();
  }
  void releaseSession() {
    session.clear();
    owner = 0;
    discardPreview();
    results.clear();
    operation.clear();
    readers = Json::object();
  }
  void approvePreview() {
    if (preview.empty() || Mcp::Clock::now() >= expiry)
      return;
    approved = true;
  }
  uint64_t epoch = 0, revision = 0, frame = 0;
  int tab = -1;
  bool playing = false;
  size_t history = 0;
  std::string mode(Editor &e) {
    return e.IsPlayPending()                 ? "compiling"
           : e.GetMode() == EditorMode::PLAY ? "playing"
                                             : "edit";
  }
  uint64_t assemblyRevision = 0;
  void refresh(Editor &e) {
#if CANIS_CSHARP
    const auto current = e.m_csharp ? e.m_csharp->AssemblyRevision() : 0;
    if (current != assemblyRevision) {
      assemblyRevision = current;
      discardPreview();
      ++revision;
    }
#endif
    auto &scene = *e.m_scene;
    rememberFiles(e);
    if (!diskTimes.contains(scene.GetPath()) &&
        std::filesystem::is_regular_file(scene.GetPath()))
      diskTimes[scene.GetPath()] =
          std::filesystem::last_write_time(scene.GetPath());
    bool now = e.GetMode() == EditorMode::PLAY;
    if (token.empty() || epoch != scene.ScriptingEpoch() ||
        tab != e.m_activeSceneTab || now != playing) {
      token = Mcp::nonce();
      epoch = scene.ScriptingEpoch();
      tab = e.m_activeSceneTab;
      playing = now;
      ++revision;
    }
    auto hash =
        std::hash<std::string>{}(e.m_sceneHistoryCurrentState.sceneYaml);
    hash = hash * 31 + scene.GetEntities().size();
    for (auto &t : e.m_sceneHistoryCurrentState.terrainAssets) {
      auto mix = [&](const void *data, size_t length) {
        if (length)
          hash = hash * 31 + std::hash<std::string_view>{}(std::string_view(
                                 static_cast<const char *>(data), length));
      };
      mix(t.heights.data(), t.heights.size() * sizeof(float));
      mix(t.splatmap.data(), t.splatmap.size());
      for (auto &layer : t.layers)
        hash = hash * 31 + uint64_t(layer.textureUUID);
    }
    if (hash != history) {
      history = hash;
      ++revision;
    }
  }
  Json state(Editor &e) {
    Json scripts = nullptr;
#if CANIS_CSHARP
    if (auto *runtime = e.m_csharp.get()) {
      scripts = {{"revision", assemblyRevision},
                 {"ready", runtime->ReadyToPlay()},
                 {"busy", runtime->Busy()},
                 {"failed", runtime->HasBuildError()}};
      if (runtime->HasBuildError()) {
        const auto &output = runtime->BuildOutput();
        const auto at = output.find("error CS");
        if (at != std::string::npos) {
          const auto code = output.substr(at + 6, 6);
          if (code.size() == 6 &&
              code.find_first_not_of("0123456789", 2) == std::string::npos)
            scripts["errorCode"] = code;
        }
      }
    }
#endif
    return {{"scripts", scripts},
            {"scene", e.m_scene->GetPath()},
            {"sceneToken", token},
            {"revision", revision},
            {"tab", tab},
            {"dirty", tab >= 0 && e.IsSceneTabDirty(tab)},
            {"mode", mode(e)},
            {"frame", frame},
            {"status", e.m_playStatus},
            {"control", control},
            {"edit", edit},
            {"save", save},
            {"undoDepth", e.m_sceneUndoStack.size()},
            {"redoDepth", e.m_sceneRedoStack.size()}};
  }
  Json summary(Editor &e, Entity &entity, bool detail) {
    Json components = Json::array();
    for (auto &c : e.m_app->GetScriptRegistry())
      if (c.Has && c.Has(entity))
        components.push_back(c.name);
    Json out = {{"uuid", id(entity)},
                {"name", entity.GetName()},
                {"components", components},
                {"parent", nullptr}};
    if (auto *t = entity.TryGetComponent<Transform>()) {
      if (t->parent)
        out["parent"] = id(t->parent);
      if (detail)
        out["Transform"] = {
            {"localPosition", vec(t->position)},
            {"localScale", vec(t->scale)},
            {"localRotation",
             {t->rotation.x, t->rotation.y, t->rotation.z, t->rotation.w}}};
    }
    if (!detail)
      return out;
    out["fields"] = registeredData(e, entity);
    out["managed"] = Scripting::EncodeAttachments(entity);
    if (auto *r = entity.TryGetComponent<RectLayout>())
      out["RectLayout"] = {{"size", vec(r->size)},
                           {"pivot", vec(r->pivot)},
                           {"anchorMin", vec(r->anchorMin)},
                           {"anchorMax", vec(r->anchorMax)}};
    if (auto *t = entity.TryGetComponent<Text>())
      out["Text"] = t->text.substr(0, 4096);
    if (auto *b = entity.TryGetComponent<BlockoutShape>())
      out["BlockoutShape"] = {{"type", b->type},
                              {"size", vec(b->size)},
                              {"revision", b->revision},
                              {"collision", b->generateCollision},
                              {"edited", b->meshEdited}};
    if (auto *t = entity.TryGetComponent<Terrain>()) {
      auto path = AssetManager::ResolvePath(t->terrain);
      out["Terrain"] = {{"path", path}, {"revision", t->runtimeRevision}};
      if (auto *asset = AssetManager::GetTerrain(path)) {
        out["Terrain"]["size"] = vec(asset->size);
        out["Terrain"]["cellSize"] = asset->cellSize;
      }
    }
    return out;
  }
  Json capture(Editor &e, const Json &p, Mcp::Request &request) {
    auto source = p.at("source").get<std::string>();
    unsigned int target = 0;
    uint64_t image = 0;
    const auto *views = e.m_scene ? e.m_scene->GetRegistry().ctx().find<SceneGrid>() : nullptr;
    int w = e.m_window->GetWindowWidth(), h = e.m_window->GetWindowHeight();
    if (source == "game") {
      // In XR the Game panel displays the stereo mirror, not the last desktop camera.
      if (auto *vr = e.m_app->GetVR()) {
        target = vr->MirrorFramebuffer();
        image = VR::GPU::mirror;
        w = vr->MirrorWidth();
        h = vr->MirrorHeight();
      } else {
        target = Mcp::gameOutput;
        image = views ? views->gameImage : 0;
        w = e.m_playTextureWidth;
        h = e.m_playTextureHeight;
      }
      require((target || image) && e.m_showGamePanel, "game_view_unavailable");
    } else if (source == "scene") {
      target = Mcp::sceneOutput;
      image = views ? views->sceneImage : 0;
      w = e.m_gameTextureWidth;
      h = e.m_gameTextureHeight;
      require((target || image) && e.m_showScenePanel, "scene_view_unavailable");
    } else
      require(source == "editor", "unknown_source");
    require(w > 0 && h > 0 && int64_t(w) * h <= 16777216, "invalid_size");
    request.pixels.resize(size_t(w) * h * 4);
    if (image || (source == "editor" && EditorGraphics::UsesWebGPU())) {
      if (!EditorGraphics::Capture(image, w, h, request.pixels.data())) {
        request.pixels.clear();
        throw std::runtime_error("capture_unavailable");
      }
      return {{"width", w}, {"height", h}, {"source", source}, {"frame", frame}};
    }
    GLint previous, buffer, pack;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous);
    glGetIntegerv(GL_READ_BUFFER, &buffer);
    glGetIntegerv(GL_PACK_ALIGNMENT, &pack);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, target);
    glReadBuffer(target ? GL_COLOR_ATTACHMENT0 : GL_BACK);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, request.pixels.data());
    glPixelStorei(GL_PACK_ALIGNMENT, pack);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, previous);
    glReadBuffer(buffer);
    return {{"width", w}, {"height", h}, {"source", source}, {"frame", frame}};
  }
#include "Authoring.inl"
#include "Inspection.inl"
  Json dispatch(Editor &e, Mcp::Request &request) {
    auto &msg = request.message;
    auto method = msg.at("method").get<std::string>();
    auto &p = msg.at("params");
    if (method == "attach") {
      require(session.empty(), "already_attached");
      readers = p.value("readers", Json::object());
      require(readers.is_object() && readers.size() <= 32, "invalid_readers");
      for (auto &[k, v] : readers.items())
        require(v.is_array() && v.size() <= 32, "invalid_fields");
      owner = request.clientPid;
      session = Mcp::nonce();
      auto result = state(e);
      result["session"] = session;
      result["version"] = 1;
      result["capabilities"] = {
          {"inspect", true},    {"listComponents", true}, {"play", control},
          {"capture", control}, {"edit", edit},
          {"save", save},       {"managed", bool(CANIS_CSHARP)}};
      return result;
    }
    require(!session.empty() && request.clientPid == owner &&
                p.at("session") == session,
            "invalid_session");
    if (method == "detach") {
      releaseSession();
      return {{"detached", true}};
    }
    if (method == "get_scene" || method == "status")
      return state(e);
    if (method == "list_components") {
      // Discover names without invoking getters or expanding the profile's readers.
      const auto &registry = e.m_app->GetComponentRegistry();
      size_t offset = p.value("offset", size_t(0));
      require(offset <= registry.size(), "invalid_offset");
      const auto limit = std::clamp(p.value("limit", 50), 1, 100);
      const auto end = std::min(registry.size(), offset + size_t(limit));
      Json page = Json::array();
      for (size_t i = offset; i < end; ++i) {
        const auto &entry = registry[i];
        std::set<std::string> fields;
        for (const auto &[name, getter] : entry.registry.getters)
          fields.insert(name);
        page.push_back({{"name", entry.name},
                        {"kind", entry.kind == RegistryEntryKind::Script
                                     ? "script" : "component"},
                        {"fields", fields}});
      }
      return {{"components", page},
              {"next", end < registry.size() ? Json(end) : Json(nullptr)}};
    }
    if (method == "get_logs") {
      auto after = p.at("after").get<uint64_t>();
      auto limit = std::clamp(p.at("limit").get<int>(), 1, 100);
      auto severity = p.value("severity", "");
      require(severity.empty() || severity == "Log" || severity == "Warning" ||
                  severity == "Error" || severity == "Fatal",
              "invalid_severity");
      auto entries = Debug::GetEntries();
      Json page = Json::array();
      bool reset = after && (entries.empty() || entries.back().id < after);
      if (reset)
        after = 0;
      bool gap = reset || (!entries.empty() && entries.front().id > after + 1);
      for (auto &item : entries)
        if (item.id > after) {
          after = item.id;
          if (!severity.empty() && severity != Debug::LogLevelName(item.level))
            continue;
          page.push_back({{"id", item.id},
                          {"level", Debug::LogLevelName(item.level)},
                          {"message", item.message.substr(0, 4096)}});
          if (int(page.size()) == limit)
            break;
        }
      return {{"entries", page},    {"nextCursor", after},
              {"truncated", gap},   {"frame", frame},
              {"source", "editor"}, {"operation", operation}};
    }
    if (method == "get_operation" &&
        results.contains(p.at("operation").get<std::string>())) {
      auto response = results.at(p.at("operation").get<std::string>()).second;
      response["state"] = "applied";
      return response;
    }
    if (method == "get_operation") {
      require(!operation.empty() && operation == p.at("operation"),
              "unknown_operation");
      auto result = state(e);
      result["operation"] = operation;
      result["state"] = action == "stop" ? (playing ? "stopping" : "restored")
                                         : (playing             ? "playing"
                                            : e.IsPlayPending() ? "compiling"
                                                                : "failed");
      return result;
    }
    require(p.at("sceneToken") == token, "stale_scene");
    if (method == "get_terrain" || method == "sample_terrain")
      return terrainRead(e, p);
    if (method == "list_entities" || method == "validate_scene") {
      if (p.value("offset", 0) > 0)
        require(p.contains("expectedRevision") &&
                    p.at("expectedRevision") == revision,
                "stale_cursor");
      if (method == "validate_scene")
        return validatePage(e, p);
    }
    if (method == "list_entities") {
      auto &entities = e.m_scene->GetEntities();
      size_t offset = p.at("offset").get<size_t>();
      require(offset <= entities.size(), "invalid_offset");
      int limit = std::clamp(p.at("limit").get<int>(), 1, 100);
      auto name = p.value("name", ""), component = p.value("component", "");
      Json page = Json::array();
      size_t end = std::min(entities.size(), offset + 256);
      // Include revision checks in the page budget. Reserve time for building
      // the response and always visit at least one entity to advance the
      // cursor.
      auto budget = request.dispatchStart + std::chrono::microseconds(850);
      size_t first = offset;
      while (offset < end && int(page.size()) < limit) {
        if (offset != first && Mcp::Clock::now() >= budget)
          break;
        auto *ent = entities[offset++];
        if (!ent || !ent->IsValid() ||
            ent->GetName().find(name) == std::string::npos)
          continue;
        auto item = summary(e, *ent, false);
        auto &types = item["components"];
        if (component.empty() ||
            std::find(types.begin(), types.end(), component) != types.end())
          page.push_back(item);
      }
      return {
          {"entities", page},
          {"frame", frame},
          {"revision", revision},
          {"next", offset < entities.size() ? Json(offset) : Json(nullptr)}};
    }
    if (method == "preview_viewport")
      return previewImage(e, p, request);
    if (method == "raycast")
      return raycast(e, p);
    if (method == "get_blockout")
      return blockout(e, p);
    if (method == "get_metrics")
      return metrics(p);
    if (method == "get_managed_types") {
      auto &entity = resolve(*e.m_scene, p.at("uuid").get<std::string>());
      Json types = Json::array();
      for (auto &option : Scripting::GetAvailableManagedComponents(entity))
        types.push_back({{"type", option.type}, {"name", option.name}});
      return {{"types", types}};
    }
    if (method == "get_entity") {
      auto *entity = e.m_scene->GetEntityWithUUID(
          UUID(std::stoull(p.at("uuid").get<std::string>())));
      require(entity && entity->IsValid(), "missing_entity");
      auto result = summary(e, *entity, true);
      result["frame"] = frame;
      return result;
    }
    if (method == "preview_edits" || method == "apply_edits" ||
        method == "undo" || method == "redo" || method == "save_scene")
      return author(e, method, p);
    require(control, "control_denied");
    if (method == "capture_viewport")
      return capture(e, p, request);
    if (method == "play" || method == "stop") {
      if (method == "play") {
        require(!ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId |
                                                 ImGuiPopupFlags_AnyPopupLevel),
                "busy");
        require(!playing && !e.IsPlayPending() &&
                    e.m_pendingSceneTabClose < 0 &&
                    !e.IsSceneHistoryEditInProgress(),
                "busy");
        e.StartPlayModeAt(nullptr);
      } else {
        require(playing, "not_playing");
        e.RequestStopPlayMode();
      }
      operation = Mcp::nonce();
      action = method;
      return {{"operation", operation}, {"state", "requested"}};
    }
    throw std::runtime_error("unknown_method");
  }

public:
  bool control = false, edit = false, save = false, unattended = false;
  McpBridge() { transport.start(); }
#ifdef CANIS_MCP_TESTING
#include "../../tests/McpEditorChecks.inl"
#endif
  void menu() {
    ImGui::TextDisabled("%s",
                        session.empty() ? "MCP listening" : "MCP connected");
    ImGui::MenuItem("Allow MCP Play and capture", nullptr, &control);
    ImGui::MenuItem("Allow MCP scene edits", nullptr, &edit);
    if (edit)
      ImGui::MenuItem("Allow MCP save", nullptr, &save);
    else {
      save = false;
      discardPreview();
    }
    if (edit && !preview.empty() && !approved &&
        ImGui::BeginMenu("Review MCP changes")) {
      auto text = changes.dump(2);
      ImGui::BeginChild("MCP preview", ImVec2(520, 320), true,
                        ImGuiWindowFlags_HorizontalScrollbar);
      ImGui::TextUnformatted(text.c_str());
      ImGui::EndChild();
      if (ImGui::MenuItem("Approve this preview", nullptr, false,
                          Mcp::Clock::now() < expiry))
        approvePreview();
#ifdef CANIS_MCP_TESTING
      approvePoint = itemCenter();
#endif
      if (ImGui::MenuItem("Reject"))
        discardPreview();
#ifdef CANIS_MCP_TESTING
      rejectPoint = itemCenter();
#endif
      ImGui::EndMenu();
    }
#ifdef CANIS_MCP_TESTING
    if (edit && !preview.empty() && !approved)
      reviewPoint = itemCenter();
#endif
    if (!session.empty() && ImGui::MenuItem("Disconnect MCP")) {
      releaseSession();
      control = edit = save = unattended = false;
    }
  }
  void tick(Editor &editor, uint64_t current) {
    frame = current;
    auto request = transport.take();
    const auto now = Mcp::Clock::now();
    if (!preview.empty() && now >= expiry)
      discardPreview();
    if (owner &&
        (now >= checkOwner || (request && request->clientPid != owner))) {
      checkOwner = now + std::chrono::seconds(1);
      if (!Mcp::Transport::alive(owner)) {
        releaseSession();
        if (!unattended)
          control = edit = save = false;
      }
    }
    if (!request || Mcp::Clock::now() >= request->expires)
      return;
    try {
      request->dispatchStart = now;
      refresh(editor);
      request->response["result"] = dispatch(editor, *request);
    } catch (const std::exception &ex) {
      request->response["error"] = ex.what();
    }
    request->dispatchMs =
        std::chrono::duration<double, std::milli>(Mcp::Clock::now() - now)
            .count();
    request->complete = true;
  }
};
#ifdef CANIS_MCP_TESTING
void RunMcpEditorChecks(Editor &editor) { McpBridge().checkEditor(editor); }
#endif
namespace Mcp {
static std::unique_ptr<McpBridge> bridge;
static bool enabled = false, initialized = false;
void Menu() {
  ImGui::MenuItem("Enable local MCP", nullptr, &enabled);
  if (bridge && enabled)
    bridge->menu();
}
void Tick(Editor &e, uint64_t frame) {
  if (!initialized) {
    initialized = true;
    auto *env = std::getenv("CANIS_MCP");
    enabled =
        env && (std::string(env) == "inspect" ||
                std::string(env) == "control" || std::string(env) == "author");
  }
  if (!enabled) {
    bridge.reset();
    return;
  }
  if (!bridge) {
    try {
      bridge = std::make_unique<McpBridge>();
      auto *env = std::getenv("CANIS_MCP");
      bridge->unattended = bridge->edit = bridge->save =
          env && std::string(env) == "author";
      bridge->control = bridge->edit || (env && std::string(env) == "control");
    } catch (const std::exception &ex) {
      enabled = false;
      Debug::Error("MCP unavailable: %s", ex.what());
      return;
    }
  }
  bridge->tick(e, frame);
}
void Shutdown() {
  bridge.reset();
  enabled = false;
  initialized = false;
}
} // namespace Mcp
} // namespace Canis
