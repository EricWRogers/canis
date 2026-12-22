// Shared graph commands use the same edit transaction as the canvas and Inspector.
auto &state = viewState;
auto &io = ImGui::GetIO();
auto &selection = state.selected;
bool inspectSource = false;
auto &options = state.options;
options.mMinZoom = .025f;
options.mMaxZoom = 2.f;
options.mGridSize = 48.f;
options.mLineThickness = 2.8f;
options.mBorderThickness = 1.5f;
options.mBorderSelectionThickness = 2.5f;
options.mSelectedNodeBorderColor = IM_COL32(91, 185, 255, 255);
options.mBackgroundColor = IM_COL32(27, 31, 38, 255);
options.mGridColor = IM_COL32(255, 255, 255, 10);
options.mGridColor2 = IM_COL32(255, 255, 255, 25);
options.mQuadSelection = IM_COL32(66, 160, 255, 45);
options.mQuadSelectionBorder = options.mSelectedNodeBorderColor;
const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput &&
                     !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
auto key = [&](ImGuiKey k) { return focused && ImGui::IsKeyPressed(k, false); };
if (key(ImGuiKey_B) && !io.KeyCtrl && !io.KeyAlt && !io.KeySuper) state.blackboard = !state.blackboard;
auto selectOne = [&](int id) {
    selection = {id};
    m_shaderGraphSelectedNodeId = id;
};
auto eraseSelected = [&]() {
    for (int id : selection)
        if (RemoveShaderGraphNode(document, id)) documentChanged = semanticChanged = true;
    selection.clear();
    m_shaderGraphSelectedNodeId = -1;
};
auto paste = [&](const std::vector<ShaderGraphNode> &nodes, Vector2 delta) {
    if (nodes.empty()) return;
    selection = GraphEditing::paste(document, nodes, delta);
    m_shaderGraphSelectedNodeId = *selection.begin();
    documentChanged = semanticChanged = true;
};
auto duplicate = [&] { paste(GraphEditing::copy(document, selection), {36, 36}); };
auto restore = [&](bool redo) {
    if (!state.history.restore(document, redo)) return;
    state.restoring = documentChanged = semanticChanged = true;
    selection.clear();
    m_shaderGraphSelectedNodeId = -1;
};
if (key(ImGuiKey_Delete) || key(ImGuiKey_Backspace)) eraseSelected();
if (io.KeyCtrl)
{
    if (key(ImGuiKey_A))
    {
        for (auto &n : document.nodes)
            selection.insert(n.id);
        if (!selection.empty()) m_shaderGraphSelectedNodeId = *selection.begin();
    }
    if (key(ImGuiKey_C)) state.clipboard = GraphEditing::copy(document, selection);
    if (key(ImGuiKey_D)) duplicate();
    if (key(ImGuiKey_S)) manualGenerate = true;
}
if (key(ImGuiKey_Home))
{
    fitRequest = GraphEditor::Fit_AllNodes;
}
if (!io.KeyCtrl && key(ImGuiKey_F)) fitRequest = GraphEditor::Fit_SelectedNodes;
const float width = ImGui::GetContentRegionAvail().x;
const bool compact = width < 760;
bool addRequested = key(ImGuiKey_Space);
bool findRequested = io.KeyCtrl && key(ImGuiKey_F);
using namespace EditorUI;
if (width > 620)
{
    auto name = meta->name;
    if (ImGui::CalcTextSize(name.c_str()).x > width * .19f) name = "Graph";
    if (ImGui::Button(name.c_str())) RevealAsset(activeShaderGraphPath);
    ImGui::SetItemTooltip("Show in Assets\n%s", activeShaderGraphPath.c_str());
    ImGui::SameLine();
}
if (ImGui::Button("+ Node")) addRequested = true;
ImGui::SetItemTooltip("Add node  (Space)");
ImGui::SameLine();
ImGui::BeginDisabled(state.history.undo.empty());
if (Tool(Icon::Undo, "Undo graph edit", "Ctrl+Z", true)) restore(false);
ImGui::EndDisabled();
ImGui::SameLine();
ImGui::BeginDisabled(state.history.redo.empty());
if (Tool(Icon::Redo, "Redo graph edit", "Ctrl+Y", true)) restore(true);
ImGui::EndDisabled();
if (io.KeyCtrl && key(ImGuiKey_Z)) restore(io.KeyShift);
if (io.KeyCtrl && key(ImGuiKey_Y)) restore(true);
ImGui::SameLine();
if (Tool(Icon::Reload, "Rebuild", "Save and regenerate shader assets (Ctrl+S)", compact)) manualGenerate = true;
ImGui::SameLine();
if (ImGui::Button("Find")) findRequested = true;
ImGui::SetItemTooltip("Find a node by name, property or ID  (Ctrl+F)");
if (findRequested)
{
    state.find.clear();
    ImGui::OpenPopup("Find node");
}
if (ImGui::BeginPopup("Find node"))
{
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(270);
    ImGui::InputTextWithHint("##find", "Name or ID", &state.find);
    ImGui::BeginChild("##matches", ImVec2(270, 225));
    bool first = true;
    for (auto &n : document.nodes)
    {
        std::string label = NodeLabel(document, n) + "  #" + std::to_string(n.id);
        if (!MatchesGraphQuery(label, state.find)) continue;
        if (ImGui::Selectable(label.c_str()) || (first && ImGui::IsKeyPressed(ImGuiKey_Enter)))
        {
            selectOne(n.id);
            fitRequest = GraphEditor::Fit_SelectedNodes;
            ImGui::CloseCurrentPopup();
        }
        first = false;
    }
    if (first) ImGui::TextDisabled("No matching nodes");
    ImGui::EndChild();
    ImGui::EndPopup();
}
if (width >= 410) ImGui::SameLine();
if (ImGui::Button("Fit")) fitRequest = GraphEditor::Fit_AllNodes;
ImGui::SetItemTooltip("Fit graph (Home)   •   Frame selection (F)");
ImGui::SameLine();
if (ImGui::Button("View")) ImGui::OpenPopup("Graph view");
if (ImGui::BeginPopup("Graph view"))
{
    ImGui::MenuItem("Parameters", "B", &state.blackboard);
    ImGui::MenuItem("Minimap", nullptr, &state.minimap);
    ImGui::MenuItem("Grid", nullptr, &options.mRenderGrid);
    ImGui::MenuItem("Snap on release", nullptr, &state.snap);
    ImGui::MenuItem("Curved wires", nullptr, &options.mDisplayLinksAsCurves);
    ImGui::MenuItem("Direction arrows", nullptr, &options.mDrawLinkArrows);
    ImGui::MenuItem("Live previews", nullptr, &state.live);
    for (bool expand : {true, false})
        if (ImGui::MenuItem(expand ? "Expand node previews" : "Collapse node previews"))
            for (auto &node : document.nodes)
                if (HasInlinePreview(node) && node.previewExpanded != expand)
                {
                    node.previewExpanded = expand;
                    documentChanged = true;
                }
    ImGui::Separator();
    if (ImGui::MenuItem("Frame selection", "F", false, m_shaderGraphSelectedNodeId != -1))
        fitRequest = GraphEditor::Fit_SelectedNodes;
    if (ImGui::MenuItem("Arrange by dependency"))
    {
        if (GraphEditing::arrange(document, [](const auto &node) { return GetShaderGraphNodeSize(node).y; }))
        {
            documentChanged = true;
            fitRequest = GraphEditor::Fit_AllNodes;
        }
        else
        {
            state.error = true;
            state.status = "Cannot arrange a graph with a cycle.";
        }
    }
    if (ImGui::MenuItem("Show in Assets")) RevealAsset(activeShaderGraphPath);
    if (ImGui::BeginMenu("Subgraph library"))
    {
        namespace fs = std::filesystem;
        const fs::path folder = "user_settings/subgraphs";
        std::error_code ec;
        ImGui::SetNextItemWidth(190);
        ImGui::InputTextWithHint("##name", "Selection name", &state.snippet);
        auto file = folder / (state.snippet + ".canispart");
        bool valid = !selection.empty() && !state.snippet.empty() &&
                     state.snippet.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 _-") ==
                         std::string::npos;
        auto projectFile = fs::path("assets/Shaders/Subgraphs") / (state.snippet + ".shadergraph");
        auto *active = FindShaderGraphNode(document,m_shaderGraphSelectedNodeId);
        bool canLink = valid && active && !GetShaderGraphNodeOutputPins(*active).empty() &&
                       !fs::exists(projectFile,ec) && !fs::exists(projectFile.string()+".meta",ec);
        if (ImGui::MenuItem("Create linked graph asset", nullptr, false, canLink))
        {
            auto source = GraphEditing::extract(document,selection);
            source.outputColor = {active->id,GetShaderGraphNodeOutputPins(*active).front().name};
            auto path = projectFile.generic_string();
            if (SaveShaderGraphDocument(path,source))
            {
                (void)AssetManager::GetMetaFile(path);
                if (std::find(m_assetPaths.begin(),m_assetPaths.end(),path)==m_assetPaths.end())
                    m_assetPaths.push_back(path);
                state.snippet.clear();
                state.status = "Created " + path + ". Find it under + Node.";
            }
            else state.status = "Could not create linked graph";
        }
        ImGui::SetItemTooltip("Save a project graph using the active node's first output. Insert it from + Node.");
        valid &= !fs::exists(file,ec);
        if (ImGui::MenuItem("Save independent copy", nullptr, false, valid))
        {
            fs::create_directories(folder,ec);
            if (ec || !SaveShaderGraphDocument(file.string(),GraphEditing::extract(document,selection)))
                state.status = "Could not save selection";
            else state.snippet.clear();
        }
        ImGui::SetItemTooltip("Select nodes and enter a unique name using letters, digits, spaces, - or _");
        ImGui::SeparatorText("Insert independent copy");
        std::vector<fs::path> files;
        for (auto it = fs::directory_iterator(folder,ec); !ec && it != fs::directory_iterator(); it.increment(ec))
            if (it->path().extension() == ".canispart") files.push_back(it->path());
        std::sort(files.begin(),files.end());
        if (files.empty()) ImGui::TextDisabled("No saved selections");
        for (const auto &path : files)
            if (ImGui::MenuItem(path.stem().string().c_str()))
            {
                try
                {
                    ShaderGraphDocument part;
                    if (!LoadShaderGraphDocument(path.string(),part) || part.nodes.empty())
                        throw std::runtime_error("Invalid subgraph");
                    const auto base = path.stem().string();
                    auto name = base;
                    int suffix = 1;
                    while (std::any_of(document.nodes.begin(), document.nodes.end(),
                                       [&](const auto &node) { return node.group == name; }))
                        name = base + " " + std::to_string(++suffix);
                    auto min = part.nodes.front().position;
                    for (auto &n : part.nodes)
                    {
                        n.group = name;
                        min = glm::min(min, n.position);
                    }
                    // Frame the new island just below the current graph.
                    float bottom = 0;
                    for (auto &n : document.nodes)
                        bottom = std::max(bottom, n.position.y + GetShaderGraphNodeSize(n).y);
                    const auto anchor = part.nodes.front().position - min +
                                        Vector2(-state.viewState.mPosition.x + 100, bottom + 90);
                    selection = GraphEditing::insert(document, std::move(part), anchor);
                    m_shaderGraphSelectedNodeId = *selection.begin();
                    fitRequest = GraphEditor::Fit_SelectedNodes;
                    documentChanged = semanticChanged = true;
                }
                catch (const std::exception &e) { state.status = e.what(); }
            }
        ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Inspect generated GLSL")) inspectSource = true;
    if (ImGui::MenuItem("Copy material path"))
        ImGui::SetClipboardText(GetShaderGraphGeneratedMaterialPath(activeShaderGraphPath).c_str());
    if (state.dirty && ImGui::MenuItem("Save a recovery copy"))
    {
        auto path = std::filesystem::path(activeShaderGraphPath);
        int n = 0;
        auto sibling = path;
        do
        {
            sibling =
                path.parent_path() / (path.stem().string() + "_recovery_" + std::to_string(++n) + ".shadergraph");
        } while (std::filesystem::exists(sibling) || std::filesystem::exists(sibling.string() + ".meta"));
        if (SaveShaderGraphDocument(sibling.generic_string(), document))
        {
            (void)AssetManager::GetMetaFile(sibling.generic_string());
            state.status = "Recovery copy saved to " + sibling.generic_string();
        }
    }
    if (state.error && ImGui::MenuItem("Discard edits and reload"))
    {
        state.loaded = false;
        state.dirty = false;
        state.generate = false;
    }
    ImGui::EndPopup();
}
if (inspectSource)
{
    state.sourceError.clear();
    try
    {
        BuildShaderGraphSources(document, state.vertex, state.fragment);
    }
    catch (const std::exception &e)
    {
        state.sourceError = e.what();
    }
    ImGui::OpenPopup("Generated GLSL");
}
ImGui::SetNextWindowSize(ImVec2(std::min(820.f, io.DisplaySize.x * .75f),
                                std::min(590.f, io.DisplaySize.y * .75f)),
                         ImGuiCond_Appearing);
if (ImGui::BeginPopupModal("Generated GLSL", nullptr, ImGuiWindowFlags_NoSavedSettings))
{
    if (ImGui::Button("Close") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
    if (!state.sourceError.empty())
        ImGui::TextWrapped("%s", state.sourceError.c_str());
    else if (ImGui::BeginTabBar("Stages"))
    {
        auto stage = [](const char *name, const std::string &text) {
            if (ImGui::BeginTabItem(name))
            {
                if (ImGui::Button("Copy source")) ImGui::SetClipboardText(text.c_str());
                ImGui::BeginChild("##source", ImVec2(0, 0), ImGuiChildFlags_Borders,
                                  ImGuiWindowFlags_HorizontalScrollbar);
                ImGui::PushFont(ImGui::GetIO().Fonts->Fonts.back(), ImGui::GetStyle().FontSizeBase);
                ImGui::TextUnformatted(text.c_str());
                ImGui::PopFont();
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
        };
        stage("Vertex", state.vertex);
        stage("Fragment", state.fragment);
        ImGui::EndTabBar();
    }
    ImGui::EndPopup();
}
if (width > 500)
{
    ImGui::SameLine();
    if (Tool(Icon::Windows, "Parameters", "Toggle parameters  (B)", state.blackboard || width < 600, state.blackboard))
        state.blackboard = !state.blackboard;
    ImGui::SameLine();
    if (Tool(Icon::Grid, "Grid", "Toggle canvas grid", true, options.mRenderGrid))
        options.mRenderGrid = !options.mRenderGrid;
    ImGui::SameLine();
    if (Tool(Icon::Snap, "Snap", "Snap moved nodes to grid", true, state.snap)) state.snap = !state.snap;
}
if (width > 570)
{
    ImGui::SameLine();
    ImGui::TextDisabled("%.0f%%", state.viewState.mFactor * 100);
    ImGui::SetItemTooltip("%zu nodes   %zu properties   %zu selected\nMiddle drag to pan. Wheel to zoom. "
                          "Shift-click to extend selection.",
                          document.nodes.size(), document.properties.size(), selection.size());
}
if (width > 790 && !state.error)
{
    ImGui::SameLine();
    ImGui::TextDisabled("%s", state.dirty ? "Editing" : state.status.empty() ? "Ready" : state.status.c_str());
}
if (state.error) ImGui::TextWrapped("%s", state.status.c_str());
ImGui::Separator();
const auto available = ImGui::GetContentRegionAvail();
const bool showBoard = state.blackboard && available.x >= 510;
const float boardWidth = std::clamp(available.x * .29f, 226.f, 295.f);
if (showBoard)
{
    ImVec2 graphAreaSize(available.x - boardWidth - ImGui::GetStyle().ItemSpacing.x, available.y);
    ImGui::BeginChild("##shader_graph_blackboard", ImVec2(boardWidth, 0), true);
    DrawShaderGraphBlackboard(document, graphAreaSize, state.viewState, m_shaderGraphSelectedNodeId,
                              documentChanged, semanticChanged, state.filter, state.blackboard);
    ImGui::EndChild();
    ImGui::SameLine();
}
options.mMinimap = state.minimap ? ImRect(.76f, .79f, .985f, .98f) : ImRect(0, 0, 0, 0);
