// Included in Editor.cpp so file actions share Canis' existing asset and scene helpers.
void Editor::DrawAssetsPanel()
{
    namespace fs = std::filesystem;
    using namespace Browser;
    Profiler::Scope timing("Editor assets", Profiler::Category::Editor);
    auto &b = *m_browser;
    if (m_focusAssetsPanel) ImGui::SetNextWindowFocus();
    if (!m_panelMaximizer.Begin("Assets", &m_showAssetsPanel))
    {
        ImGui::End();
        return;
    }
    m_focusAssetsPanel = false;
    const auto &idx = *b.index;
    auto &io = ImGui::GetIO();
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !io.WantTextInput &&
                         !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    auto key = [&](ImGuiKey k) { return focused && ImGui::IsKeyPressed(k, false); };
    SyncAssetSelection();
    b.visible.clear();
    m_visibleAssetPaths.clear();
    m_pendingAssetSelection.clear();
    auto go = [&](std::string path, bool record = true) {
        if (m_assetRevealTargetPath.empty() && path != b.folder)
        {
            m_selectedAssetPaths.clear();
            m_selectedAssetPath.clear();
            m_assetSelectionAnchor.clear();
        }
        b.navigate(path, record);
        m_assetSearch.clear();
        b.filter.clear();
    };
    if (!m_assetRevealTargetPath.empty() && idx.files.contains(m_assetRevealTargetPath))
    {
        go(fs::path(m_assetRevealTargetPath).parent_path().generic_string());
        m_assetRevealFolders.clear();
    }
    auto switchTab = [&](size_t i) {
        b.tabs[b.active] = {b.folder, m_assetSearch, b.filter, b.collection, b.history, b.cursor};
        b.active = i;
        auto &tab = b.tabs[i];
        go(tab.folder, false);
        m_assetSearch = tab.search;
        b.filter = tab.filter;
        b.collection = tab.collection;
        b.history = tab.history;
        b.cursor = tab.cursor;
    };
    auto newTab = [&](std::string path) {
        b.tabs.emplace_back();
        switchTab(b.tabs.size() - 1);
        go(path);
    };
    if (io.KeyCtrl && key(ImGuiKey_T)) newTab(b.folder);
    if (b.tabs.size() > 1 && ImGui::BeginTabBar("##assetTabs", ImGuiTabBarFlags_FittingPolicyScroll))
    {
        size_t close = b.tabs.size();
        for (size_t i = 0; i < b.tabs.size(); ++i)
        {
            auto &folder = i == b.active ? b.folder : b.tabs[i].folder;
            auto label = fs::path(folder).filename().string() + "###assetTab" + std::to_string(i);
            bool open = true;
            if (ImGui::BeginTabItem(label.c_str(), &open, i == b.active ? ImGuiTabItemFlags_SetSelected : 0))
                ImGui::EndTabItem();
            if (ImGui::IsItemClicked() && i != b.active) switchTab(i);
            if (!open) close = i;
        }
        ImGui::EndTabBar();
        if (close < b.tabs.size())
        {
            if (close == b.active) switchTab(close ? close - 1 : 1);
            b.tabs.erase(b.tabs.begin() + close);
            if (b.active > close) --b.active;
        }
    }
    auto revealFolder = [](const fs::path &folder) {
        std::string url = "file://";
#ifdef _WIN32
        url += "/";
#endif
        for (unsigned char c : fs::absolute(folder).generic_string())
        {
            if (std::isalnum(c) || std::string("/-._~:").find(c) != std::string::npos)
                url += char(c);
            else
            {
                char hex[4];
                std::snprintf(hex, sizeof hex, "%%%02X", c);
                url += hex;
            }
        }
        SDL_OpenURL(url.c_str());
    };
    auto blocked = [&](const std::string &p) {
        for (auto &tab : m_sceneTabs)
            if (inside(tab.path, p))
            {
                b.status = "Close the scene tab first";
                return true;
            }
        for (auto &[path, f] : idx.files)
            if (inside(path, p))
                for (auto &ref : f.usedBy)
                {
                    auto &links = idx.files.at(ref).links;
                    auto base = fs::path(path).replace_extension("").generic_string();
                    if (std::find(links.begin(), links.end(), path) != links.end() ||
                        ((path.ends_with(".vs") || path.ends_with(".fs") || path.ends_with(".wgsl")) &&
                         std::find(links.begin(), links.end(), base) != links.end()))
                    {
                        b.status = "Path used by " + ref + ". Update that reference first.";
                        return true;
                    }
                }
        return false;
    };
    auto rename = [&](const std::string &p) {
        if (p.empty() || blocked(p)) return;
        m_renamingPath = p;
        m_isRenamingAsset = m_focusAssetRenameInput = true;
        auto name = idx.folders.contains(p) ? fs::path(p).filename() : fs::path(p).stem();
        std::snprintf(m_renameBuffer, sizeof m_renameBuffer, "%s", name.string().c_str());
    };
    auto newFolder = [&] {
        auto path = BuildUniqueAssetPath(b.folder, "New Folder", "");
        std::error_code ec;
        if (projectPath(path) && fs::create_directory(path, ec))
        {
            b.nextScan = 0;
            rename(path.generic_string());
        }
        else
            b.status = "Could not create folder";
    };
    auto copyFiles = [&](Paths files, std::string target, bool external = false) {
        size_t count = 0;
        for (auto &p : files)
        {
            std::error_code ec;
            fs::path src = p, dest = target.empty() ? src : fs::path(target) / src.filename();
            if (!fs::is_regular_file(src, ec) || src.extension() == ".meta" || !projectPath(dest) ||
                (!external && !projectPath(src)))
                continue;
            if (fs::exists(dest, ec) || fs::exists(dest.string() + ".meta", ec))
                dest = BuildDuplicateAssetPath(dest);
            if (!fs::copy_file(src, dest, fs::copy_options::none, ec)) continue;
            if (!external && fs::exists(p + ".meta", ec))
            {
                if (!fs::copy_file(p + ".meta", dest.string() + ".meta", fs::copy_options::none, ec))
                {
                    fs::remove(dest, ec);
                    continue;
                }
                if (!RefreshDuplicatedMetaFile(dest.generic_string()))
                {
                    fs::remove(dest, ec);
                    fs::remove(dest.string() + ".meta", ec);
                    continue;
                }
            }
            (void)AssetManager::GetMetaFile(dest.generic_string());
            if (count++ == 0) RevealAsset(dest.generic_string());
        }
        b.status =
            std::to_string(count) + " of " + std::to_string(files.size()) + (external ? " imported" : " copied");
        b.nextScan = 0;
    };
    auto drop = [&](const std::string &folder) {
        if (!ImGui::BeginDragDropTarget()) return;
        AcceptHierarchyPrefabDrop(folder);
        if (auto *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG");
            payload && payload->DataSize == sizeof(AssetDragData))
        {
            std::string src = static_cast<const AssetDragData *>(payload->Data)->path;
            Paths paths = m_selectedAssetPaths;
            if (std::find(paths.begin(), paths.end(), src) == paths.end()) paths = {src};
            for (auto &p : paths)
            {
                auto dest = (fs::path(folder) / fs::path(p).filename()).generic_string();
                if (p == dest || !idx.files.contains(p) || !projectPath(p) || !projectPath(dest) || blocked(p))
                    continue;
                if (!AssetManager::MoveAsset(p, dest))
                {
                    b.status = "Could not move " + p;
                    continue;
                }
                b.remap(p, dest);
                for (auto &s : m_selectedAssetPaths)
                    if (s == p) s = dest;
                for (auto *s : {&m_assetSelectionAnchor, &m_selectedAssetPath, &m_animationClipStatePath,
                                &m_shaderGraphStatePath})
                    if (*s == p) *s = dest;
            }
        }
        ImGui::EndDragDropTarget();
    };
    bool askDelete = false, quick = false, refs = false, tag = false;
    auto duplicate = [&] { copyFiles(m_selectedAssetPaths, {}); };
    if (io.KeyCtrl && key(ImGuiKey_F)) b.focusSearch = true;
    if (io.KeyCtrl && io.KeyShift && key(ImGuiKey_N)) newFolder();
    if (io.KeyCtrl && key(ImGuiKey_C)) b.clipboard = m_selectedAssetPaths;
    if (io.KeyCtrl && key(ImGuiKey_V) && !b.clipboard.empty()) copyFiles(b.clipboard, b.folder);
    if (!m_selectedAssetPaths.empty())
    {
        if (io.KeyCtrl && key(ImGuiKey_D)) duplicate();
        if (key(ImGuiKey_F2)) rename(m_selectedAssetPath);
        askDelete = key(ImGuiKey_Delete);
        quick = key(ImGuiKey_Space);
    }
    const float width = ImGui::GetContentRegionAvail().x;
    const float line = ImGui::GetFrameHeightWithSpacing();
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    auto back = [&](int delta) {
        b.cursor += delta;
        go(b.history[b.cursor], false);
    };
    ImGui::BeginDisabled(!b.cursor);
    if (ImGui::Button("<") || (io.KeyAlt && key(ImGuiKey_LeftArrow) && b.cursor)) back(-1);
    ImGui::SetItemTooltip("Back  (Alt+Left)");
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(b.cursor + 1 >= b.history.size());
    if (ImGui::Button(">") || (io.KeyAlt && key(ImGuiKey_RightArrow) && b.cursor + 1 < b.history.size())) back(1);
    ImGui::SetItemTooltip("Forward  (Alt+Right)");
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("+ Create")) ImGui::OpenPopup("New asset");
    if (ImGui::BeginPopup("New asset"))
    {
        b.createPopup = true;
        DrawAssetCreateMenu(b.folder);
        b.createPopup = false;
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Import"))
    {
        b.destination = b.folder;
        SDL_ShowOpenFileDialog(selectedFiles, new std::shared_ptr<Imports>(b.picker),
                               static_cast<SDL_Window *>(m_window->GetSDLWindow()), nullptr, 0, nullptr, true);
    }
    ImGui::SetItemTooltip("Choose files or drop files from your desktop");
    if (width > 350) ImGui::SameLine();
    if (ImGui::Button(b.filter.empty() ? "Filter" : "Filter *")) ImGui::OpenPopup("Types");
    if (ImGui::BeginPopup("Types"))
    {
        if (ImGui::Selectable("All types", b.filter.empty())) b.filter.clear();
        for (auto &type : idx.types)
            if (ImGui::Selectable(type.c_str(), b.filter == type)) b.filter = type;
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("View")) ImGui::OpenPopup("View menu");
    if (ImGui::BeginPopup("View menu"))
    {
        if (ImGui::MenuItem("New browser tab", "Ctrl+T")) newTab(b.folder);
        if (ImGui::MenuItem("Show folders", nullptr, &b.showTree)) b.dirty = true;
        if (ImGui::MenuItem("Compact list", nullptr, &b.list)) b.dirty = true;
        ImGui::SeparatorText("Sort by");
        const char *modes[] = {"Name", "Type", "Size", "Modified"};
        for (int i = 0; i < 4; ++i)
            if (ImGui::MenuItem(modes[i], nullptr, b.sort == i))
            {
                b.sort = i;
                b.dirty = true;
            }
        if (ImGui::MenuItem("Descending", nullptr, &b.reverse)) b.dirty = true;
        ImGui::Separator();
        if (ImGui::MenuItem("Save current search", nullptr, false, !m_assetSearch.empty()))
        {
            b.searches[m_assetSearch] = b.filter;
            b.dirty = true;
        }
        if (ImGui::MenuItem("Show in file manager")) revealFolder(b.folder);
        if (ImGui::MenuItem("Refresh index")) b.nextScan = 0;
        ImGui::EndPopup();
    }
    if (ImGui::GetContentRegionAvail().x > 0 && (width > 388 || width <= 350))
    {
        ImGui::SameLine();
        if (EditorUI::Tool(EditorUI::Icon::Grid, "Toggle grid / list", nullptr, true, !b.list))
        {
            b.list = !b.list;
            b.dirty = true;
        }
    }
    if (width > 530) ImGui::SameLine();
    if (b.focusSearch)
    {
        ImGui::SetKeyboardFocusHere();
        b.focusSearch = false;
    }
    ImGui::SetNextItemWidth(-line - 4);
    if (ImGui::InputTextWithHint("##AssetSearch", "Search assets and tags...", &m_assetSearch))
        b.resetScroll = true;
    ImGui::SameLine();
    if (EditorUI::Tool(EditorUI::Icon::Clear, "Clear search and filters", nullptr, true))
    {
        m_assetSearch.clear();
        b.filter.clear();
        b.collection.clear();
    }
    fs::path crumb;
    auto current = fs::path(b.folder);
    for (const auto &part : current)
    {
        crumb /= part;
        if (crumb != "assets")
        {
            ImGui::SameLine();
            ImGui::TextDisabled("/");
            ImGui::SameLine();
        }
        ImGui::PushID(crumb.generic_string().c_str());
        if (ImGui::SmallButton(part.string().c_str())) go(crumb.generic_string());
        drop(crumb.generic_string());
        ImGui::PopID();
    }
    if (!b.collection.empty() || !b.filter.empty())
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s %s", b.collection.c_str(), b.filter.c_str());
    }
    const float height = std::max(40.f, ImGui::GetContentRegionAvail().y - line);
    const float treeWidth = std::clamp(width * .30f, 116.f, 240.f);
    if (b.showTree && width >= 310)
    {
        ImGui::BeginChild("##folders", ImVec2(treeWidth, height), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        if (ImGui::Selectable("Recent", b.collection == "Recent"))
        {
            go("assets");
            b.collection = "Recent";
        }
        if (ImGui::Selectable("Issues", b.collection == "Issues"))
        {
            go("assets");
            b.collection = "Issues";
        }
        auto saved = [&](const std::string &label, auto &entries, auto choose) {
            if (entries.empty()) return;
            ImGui::SeparatorText(label.c_str());
            std::string erase;
            for (auto &item : entries)
            {
                auto p = choose(item);
                if (ImGui::BeginPopupContextItem())
                {
                    if (ImGui::MenuItem("Remove")) erase = p;
                    ImGui::EndPopup();
                }
            }
            if (!erase.empty())
            {
                if constexpr (std::is_same_v<std::decay_t<decltype(entries)>, Paths>)
                    std::erase(entries, erase);
                else
                    entries.erase(erase);
                b.dirty = true;
            }
        };
        saved("Favorites", b.favorites, [&](auto &p) {
            if (ImGui::Selectable((fs::path(p).filename().string() + "##fav" + p).c_str())) go(p);
            drop(p);
            return p;
        });
        saved("Searches", b.searches, [&](auto &item) {
            if (ImGui::Selectable((item.first + "##saved").c_str()))
            {
                go("assets");
                m_assetSearch = item.first;
                b.filter = item.second;
            }
            return item.first;
        });
        saved("Collections", b.tags, [&](auto &item) {
            if (ImGui::Selectable((item.first + "##tag").c_str()))
            {
                go("assets");
                b.collection = item.first;
            }
            return item.first;
        });
        ImGui::Separator();
        std::function<void(const std::string &)> tree = [&](const std::string &p) {
            auto &children = idx.folders.at(p);
            auto flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
            if (b.folder == p && b.collection.empty()) flags |= ImGuiTreeNodeFlags_Selected;
            if (p == "assets") flags |= ImGuiTreeNodeFlags_DefaultOpen;
            if (b.resetScroll && inside(b.folder, p)) ImGui::SetNextItemOpen(true);
            const ImU32 colors[] = {ImGui::GetColorU32(ImGuiCol_Text), IM_COL32(83, 160, 223, 255),
                                    IM_COL32(78, 174, 125, 255), IM_COL32(215, 146, 66, 255)};
            int color = b.colors.contains(p) ? std::clamp(b.colors.at(p), 0, 3) : 0;
            ImGui::PushStyleColor(ImGuiCol_Text, colors[color]);
            bool open = ImGui::TreeNodeEx(p.c_str(), flags, "%s", fs::path(p).filename().string().c_str());
            ImGui::PopStyleColor();
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) go(p);
            drop(p);
            if (ImGui::BeginPopupContextItem())
            {
                if (ImGui::MenuItem("Open in new tab")) newTab(p);
                auto &fav = b.favorites;
                bool pinned = std::find(fav.begin(), fav.end(), p) != fav.end();
                if (ImGui::MenuItem(pinned ? "Unpin" : "Pin to favorites"))
                {
                    if (pinned)
                        std::erase(fav, p);
                    else
                        fav.push_back(p);
                    b.dirty = true;
                }
                if (ImGui::BeginMenu("Folder color"))
                {
                    const char *names[] = {"Default", "Blue", "Green", "Gold"};
                    for (int i = 0; i < 4; i++)
                        if (ImGui::MenuItem(names[i], nullptr, color == i))
                        {
                            b.colors[p] = i;
                            b.dirty = true;
                        }
                    ImGui::EndMenu();
                }
                DrawAssetCreateMenu(p);
                if (p != "assets" && ImGui::MenuItem("Rename")) rename(p);
                if (ImGui::MenuItem("Show in file manager")) revealFolder(p);
                ImGui::EndPopup();
            }
            if (open)
            {
                for (auto &child : children) tree(child);
                ImGui::TreePop();
            }
        };
        if (idx.folders.contains("assets")) tree("assets");
        ImGui::EndChild();
        ImGui::SameLine();
    }
    ImGui::BeginChild("##contents", ImVec2(0, height));
    if (b.resetScroll)
    {
        ImGui::SetScrollY(0);
        b.resetScroll = false;
    }
    if (io.KeyCtrl && ImGui::IsWindowHovered() && io.MouseWheel != 0)
    {
        b.zoom = std::clamp(b.zoom + int(io.MouseWheel * 10), 76, 192);
        b.dirty = true;
    }
    std::vector<const File *> rows;
    auto query = NormalizeAssetSearchQuery(m_assetSearch);
    auto contains = [](const Paths &paths, const std::string &p) {
        return std::find(paths.begin(), paths.end(), p) != paths.end();
    };
    bool recursive = !query.empty() || !b.filter.empty() || !b.collection.empty();
    auto issue = [&](const File &f) { return f.invalid || !f.missing.empty() || b.failed.contains(f.path); };
    for (auto &[p, f] : idx.files)
    {
        if (!inside(p, b.folder) || (!recursive && p.find('/', b.folder.size() + 1) != std::string::npos))
            continue;
        if (!b.filter.empty() && b.filter != f.type) continue;
        if (b.collection == "Recent" && !contains(b.recent, p)) continue;
        if (b.collection == "Issues" && !issue(f)) continue;
        if (b.tags.contains(b.collection) && !contains(b.tags.at(b.collection), p)) continue;
        if (!query.empty() && lower(p).find(query) == std::string::npos)
        {
            bool match = false;
            for (auto &[name, paths] : b.tags)
                if (lower(name).find(query) != std::string::npos && contains(paths, p)) match = true;
            if (!match) continue;
        }
        rows.push_back(&f);
    }
    std::sort(rows.begin(), rows.end(), [&](const File *a, const File *c) {
        if (b.collection == "Recent")
            return std::find(b.recent.begin(), b.recent.end(), a->path) <
                   std::find(b.recent.begin(), b.recent.end(), c->path);
        if (b.reverse) std::swap(a, c);
        if (b.sort == 1 && a->type != c->type) return a->type < c->type;
        if (b.sort == 2 && a->size != c->size) return a->size < c->size;
        if (b.sort == 3 && a->time != c->time) return a->time < c->time;
        return std::tie(a->name, a->path) < std::tie(c->name, c->path);
    });
    for (auto *f : rows) m_visibleAssetPaths.push_back(f->path);
    if (io.KeyCtrl && key(ImGuiKey_A) && !rows.empty())
    {
        m_selectedAssetPaths = m_visibleAssetPaths;
        m_selectedAssetPath = rows.front()->path;
    }
    const bool hasFolders = !recursive && idx.folders.contains(b.folder) && !idx.folders.at(b.folder).empty();
    if (hasFolders && (rows.empty() || !b.showTree || width < 310))
    {
        for (auto &p : idx.folders.at(b.folder))
        {
            if (ImGui::Selectable((std::string(">  ") + fs::path(p).filename().string()).c_str())) go(p);
            drop(p);
        }
    }
    if (rows.empty() && !hasFolders)
        ImGui::TextDisabled("%s", idx.folders.empty() ? "Indexing assets..."
                                  : recursive         ? "No matching assets"
                                                      : "Empty folder");
    float avail = std::max(1.f, ImGui::GetContentRegionAvail().x);
    int cols = b.list ? 1 : std::max(1, int((avail + gap) / (b.zoom + gap)));
    float w = std::min((avail + gap) / cols - gap, float(b.zoom) * 1.35f), h = w + 22;
    if (!m_assetRevealTargetPath.empty())
    {
        auto it = std::find(m_visibleAssetPaths.begin(), m_visibleAssetPaths.end(), m_assetRevealTargetPath);
        if (it != m_visibleAssetPaths.end())
        {
            ImGui::SetScrollFromPosY(ImGui::GetCursorPosY() + ((it - m_visibleAssetPaths.begin()) / cols) *
                                                                  (b.list ? ImGui::GetTextLineHeightWithSpacing()
                                                                          : h + ImGui::GetStyle().ItemSpacing.y),
                                     .3f);
            m_assetRevealTargetPath.clear();
        }
    }
    ImGuiListClipper clipper;
    clipper.Begin((int(rows.size()) + cols - 1) / cols,
                  b.list ? ImGui::GetTextLineHeightWithSpacing() : h + ImGui::GetStyle().ItemSpacing.y);
    while (clipper.Step())
        for (int i = clipper.DisplayStart * cols; i < std::min(int(rows.size()), clipper.DisplayEnd * cols); ++i)
        {
            auto &f = *rows[i];
            auto &p = f.path;
            if (i % cols) ImGui::SameLine();
            ImGui::PushID(p.c_str());
            bool selected = contains(m_selectedAssetPaths, p);
            bool clicked = false;
            if (b.list)
            {
                auto start = ImGui::GetCursorScreenPos();
                clicked = ImGui::Selectable("##file", selected);
                auto info = f.type + "  " + std::to_string((f.size + 1023) / 1024) + " KB";
                float infoWidth = avail > 310 ? ImGui::CalcTextSize(info.c_str()).x + 18.f : 0.f;
                auto textWidth = std::max(1.f, avail - infoWidth - 6.f);
                ImVec4 clip(start.x, start.y, start.x + textWidth, start.y + ImGui::GetTextLineHeight());
                ImGui::GetWindowDrawList()->AddText(nullptr, 0, start, ImGui::GetColorU32(ImGuiCol_Text),
                                                    f.name.c_str(), nullptr, 0, &clip);
                if (avail > 310)
                {
                    auto pos = start;
                    pos.x += avail - infoWidth;
                    ImGui::GetWindowDrawList()->AddText(pos, ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                        info.c_str());
                }
            }
            else
                clicked = DrawAssetPreviewCard(p, f.name, f.invalid ? nullptr : AssetManager::GetMetaFile(p),
                                               selected, w, h);
            if (issue(f))
            {
                auto pos = ImGui::GetItemRectMax();
                pos.x -= 9;
                pos.y = ImGui::GetItemRectMin().y + 8;
                ImGui::GetWindowDrawList()->AddCircleFilled(pos, 5, IM_COL32(255, 110, 62, 255));
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s\n%s   %ju bytes%s%s%s", p.c_str(), f.type.c_str(), f.size,
                                  f.invalid ? "\nInvalid or duplicate metadata" : "",
                                  f.missing.empty() ? "" : "\nUnresolved references",
                                  b.failed.contains(p) ? "\nPreview failed" : "");
                if (ImGui::IsMouseDoubleClicked(0) && !io.KeyCtrl && !io.KeyShift)
                {
                    if (f.type == "SCENE" && m_mode == EditorMode::EDIT)
                        OpenSceneTab(p);
                    else if (f.type == "SHADERGRAPH")
                    {
                        m_showShaderGraphPanel = true;
                        ImGui::SetWindowFocus("ShaderGraph");
                    }
                    else if (p.ends_with(".cs"))
                        OpenScriptDocument(p);
                    else if (f.type == "VERTEX" || f.type == "FRAGMENT")
                        OpenInVSCode(fs::absolute(p).string());
                    else
                        quick = true;
                    SelectAsset(p, false, false);
                }
            }
            if (clicked)
            {
                m_pendingAssetSelection = p;
                m_pendingAssetToggle = io.KeyCtrl || io.KeySuper;
                m_pendingAssetRange = io.KeyShift;
                if (f.type == "SHADERGRAPH") RememberLastShaderGraphAssetPath(p);
                if (f.type == "ANIMATIONCLIP")
                {
                    m_animationClipStatePath = p;
                    RememberLastAnimationClipAssetPath(p);
                }
                b.touch(p);
            }
            if (ImGui::BeginPopupContextItem("actions"))
            {
                if (!selected) SelectAsset(p, false, false);
                if (f.type == "SCENE" && ImGui::MenuItem("Open Scene", nullptr, false, m_mode == EditorMode::EDIT))
                    OpenSceneTab(p);
                if (f.type == "MODEL" && IsGltfModelAssetPath(p) &&
                    ImGui::MenuItem("Export Materials/Textures..."))
                    RequestModelMaterialExport(p);
                if (ImGui::MenuItem("Quick preview", "Space"))
                {
                    SelectAsset(p, false, false);
                    quick = true;
                }
                if ((f.type == "MATERIAL" || f.type == "MODEL") && ImGui::MenuItem("Regenerate thumbnail"))
                {
                    for (auto &s : m_selectedAssetPaths)
                        if (idx.files.contains(s) &&
                            (idx.files.at(s).type == "MODEL" || idx.files.at(s).type == "MATERIAL"))
                        {
                            b.force.insert(s);
                            b.queue.push(s);
                        }
                }
                if (ImGui::MenuItem("References and dependencies"))
                {
                    b.reference = p;
                    refs = true;
                }
                if (ImGui::MenuItem("Tag selection...")) tag = true;
                if (ImGui::MenuItem("Show in file manager")) revealFolder(fs::path(p).parent_path());
                if (ImGui::MenuItem("Send to Canis Assets..."))
                {
                    const char* configured = std::getenv("CANIS_ASSETS_BIN");
                    const char* home = std::getenv("HOME");
                    fs::path binary = configured ? fs::path(configured) :
                        fs::path(home ? home : "") / "Git/CanisAssets/build/canis-assets";
                    auto entry = fs::absolute(p).string();
                    auto executable = binary.string();
                    const char* args[] = {executable.c_str(), "--package", entry.c_str(), nullptr};
                    auto props = SDL_CreateProperties();
                    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, args);
                    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);
                    if (auto* process = SDL_CreateProcessWithProperties(props))
                        SDL_DestroyProcess(process);
                    else
                        Debug::Warning("Set CANIS_ASSETS_BIN to the Canis Assets executable: %s", SDL_GetError());
                    SDL_DestroyProperties(props);
                }
                if (ImGui::MenuItem("Copy path")) ImGui::SetClipboardText(p.c_str());
                if (ImGui::MenuItem("Copy UUID", nullptr, false, !f.id.empty()))
                    ImGui::SetClipboardText(f.id.c_str());
                ImGui::Separator();
                if (ImGui::MenuItem("Copy", "Ctrl+C")) b.clipboard = m_selectedAssetPaths;
                if (ImGui::MenuItem("Duplicate", "Ctrl+D")) duplicate();
                if (ImGui::MenuItem("Rename", "F2")) rename(p);
                if (ImGui::MenuItem("Delete...", "Del")) askDelete = true;
                ImGui::EndPopup();
            }
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID))
            {
                if (auto *meta = AssetManager::GetMetaFile(p))
                {
                    AssetDragData data{};
                    data.uuid = meta->uuid;
                    std::snprintf(data.path, sizeof data.path, "%s", p.c_str());
                    ImGui::SetDragDropPayload("ASSET_DRAG", &data, sizeof data);
                    ImGui::TextUnformatted(f.name.c_str());
                }
                ImGui::EndDragDropSource();
            }
            ImGui::PopID();
        }
    if (!m_pendingAssetSelection.empty())
        SelectAsset(m_pendingAssetSelection, m_pendingAssetToggle, m_pendingAssetRange);
    if (ImGui::BeginPopupContextWindow("root", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
    {
        DrawAssetCreateMenu(b.folder);
        if (ImGui::MenuItem("Paste", "Ctrl+V", false, !b.clipboard.empty())) copyFiles(b.clipboard, b.folder);
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    if (!m_prefabDropStatus.empty())
    {
        b.status = std::exchange(m_prefabDropStatus, {});
        b.nextScan = 0;
    }
    if (!b.list && width > 310)
    {
        ImGui::SetNextItemWidth(std::min(108.f, width * .24f));
        if (ImGui::SliderInt("##size", &b.zoom, 76, 192, "%d px")) b.dirty = true;
        ImGui::SameLine();
    }
    if (!b.status.empty())
    {
        if (ImGui::SmallButton("x##dismiss")) b.status.clear();
        ImGui::SameLine();
        ImGui::TextUnformatted(b.status.c_str());
        ImGui::SetItemTooltip("%s", b.status.c_str());
    }
    else if (!b.queue.order.empty() || b.decoding.valid())
        ImGui::TextDisabled("Updating previews  %zu / %zu", b.queue.total - b.queue.order.size(), b.queue.total);
    else
        ImGui::TextDisabled("%zu assets    %zu selected", rows.size(), m_selectedAssetPaths.size());
    if (m_isRenamingAsset && !ImGui::IsPopupOpen("Rename asset")) ImGui::OpenPopup("Rename asset");
    if (ImGui::BeginPopupModal("Rename asset", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        if (m_focusAssetRenameInput)
        {
            ImGui::SetKeyboardFocusHere();
            m_focusAssetRenameInput = false;
        }
        bool enter = ImGui::InputText("##name", m_renameBuffer, sizeof m_renameBuffer,
                                      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ImGui::BeginDisabled(!validName(m_renameBuffer));
        if ((ImGui::Button("Rename") || enter) && validName(m_renameBuffer))
        {
            CommitAssetRename();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            m_isRenamingAsset = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (tag)
    {
        b.tagInput.clear();
        ImGui::OpenPopup("Tag selection");
    }
    if (ImGui::BeginPopupModal("Tag selection", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::InputTextWithHint("##tag", "Collection name", &b.tagInput);
        bool apply = ImGui::Button("Add");
        ImGui::SameLine();
        bool untag = ImGui::Button("Remove");
        ImGui::SameLine();
        if ((apply || untag) && !b.tagInput.empty() && b.tagInput != "Recent" && b.tagInput != "Issues")
        {
            auto &members = b.tags[b.tagInput];
            for (auto &p : m_selectedAssetPaths)
            {
                if (apply)
                    add(members, p);
                else
                    std::erase(members, p);
            }
            if (members.empty()) b.tags.erase(b.tagInput);
            b.dirty = true;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (refs) ImGui::OpenPopup("References");
    if (ImGui::BeginPopup("References"))
    {
        if (idx.files.contains(b.reference))
        {
            auto &f = idx.files.at(b.reference);
            ImGui::TextUnformatted(f.name.c_str());
            auto links = [&](const char *label, const Paths &paths) {
                ImGui::SeparatorText(label);
                if (paths.empty()) ImGui::TextDisabled("None found");
                for (auto &p : paths)
                    if (ImGui::Selectable(p.c_str()) && idx.files.contains(p)) RevealAsset(p);
            };
            ImGui::BeginChild("##links", ImVec2(440, 260), 0, ImGuiWindowFlags_HorizontalScrollbar);
            links("Used by", f.usedBy);
            links("Depends on", f.uses);
            links("Unresolved", f.missing);
            ImGui::EndChild();
        }
        ImGui::EndPopup();
    }
    if (askDelete)
    {
        b.remove = m_selectedAssetPaths;
        ImGui::OpenPopup("Delete assets?");
    }
    if (ImGui::BeginPopupModal("Delete assets?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::Text("Permanently delete %zu files and their metadata?", b.remove.size());
        ImGui::TextDisabled("Only indexed references are shown. Check code and unsaved edits.");
        bool unsafe = false;
        ImGui::BeginChild("##deleteList", ImVec2(480, 175), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        for (auto &p : b.remove)
        {
            ImGui::TextUnformatted(p.c_str());
            if (!idx.files.contains(p))
            {
                unsafe = true;
                continue;
            }
            for (auto &tab : m_sceneTabs)
                if (tab.path == p)
                {
                    unsafe = true;
                    ImGui::TextDisabled("Close the open scene first.");
                }
            for (auto &ref : idx.files.at(p).usedBy)
                if (!contains(b.remove, ref))
                    ImGui::TextColored(ImVec4(1, .54f, .2f, 1), "  Used by %s", ref.c_str());
        }
        ImGui::EndChild();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::SameLine();
        ImGui::BeginDisabled(unsafe);
        if (ImGui::Button("Delete permanently"))
        {
            for (auto &p : b.remove)
            {
                if (!projectPath(p) || !AssetManager::DeleteAsset(p))
                {
                    b.status = "Could not delete " + p;
                    continue;
                }
                ClearRememberedAnimationClipAssetPathIfMatches(p);
                ClearRememberedShaderGraphAssetPathIfMatches(p);
                std::erase(m_selectedAssetPaths, p);
                std::erase(b.recent, p);
                std::erase(b.clipboard, p);
                for (auto &[name, paths] : b.tags) std::erase(paths, p);
                if (m_animationClipStatePath == p) m_animationClipStatePath.clear();
                if (m_shaderGraphStatePath == p)
                {
                    m_shaderGraphStatePath.clear();
                    m_shaderGraphSelectedNodeId = -1;
                }
            }
            m_selectedAssetPath = m_selectedAssetPaths.empty() ? "" : m_selectedAssetPaths.back();
            m_assetSelectionAnchor = m_selectedAssetPath;
            b.dirty = true;
            b.nextScan = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::EndPopup();
    }
    {
        std::lock_guard guard(b.picker->lock);
        if (!b.picker->error.empty()) b.status = std::exchange(b.picker->error, {});
        if (!b.picker->files.empty()) copyFiles(std::exchange(b.picker->files, {}), b.destination, true);
    }
    if (!dropped.empty())
    {
        b.imports = std::exchange(dropped, {});
        b.destination = b.folder;
        ImGui::OpenPopup("Import files");
    }
    if (ImGui::BeginPopupModal("Import files", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::Text("Copy %zu files into %s?", b.imports.size(), b.destination.c_str());
        ImGui::TextDisabled("Existing files are preserved. Folders and metadata are skipped.");
        if (ImGui::Button("Import"))
        {
            copyFiles(b.imports, b.destination, true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (quick && idx.files.contains(m_selectedAssetPath))
    {
        b.preview = m_selectedAssetPath;
        b.waveform.clear();
        ImGui::OpenPopup("Quick preview");
    }
    if (ImGui::BeginPopup("Quick preview"))
    {
        if (idx.files.contains(b.preview))
        {
            auto &f = idx.files.at(b.preview);
            ImGui::TextUnformatted(f.name.c_str());
            ImGui::TextDisabled("%s   %ju bytes", f.type.c_str(), f.size);
            if (f.type == "AUDIO")
            {
                if (auto *clip = AssetManager::GetAudioClip(f.path); clip && clip->IsLoaded())
                {
                    if (b.waveform.empty())
                    {
                        b.waveform.resize(360);
                        auto samples = clip->GetSampleData();
                        for (size_t i = 0; i < samples->size(); ++i)
                        {
                            auto &peak = b.waveform[i * 360 / samples->size()];
                            peak = std::max(peak, std::abs((*samples)[i]));
                        }
                    }
                    ImGui::PlotHistogram("##wave", b.waveform.data(), int(b.waveform.size()), 0, nullptr, 0, 1,
                                         ImVec2(360, 96));
                    if (ImGui::Button("Play"))
                    {
                        Audio::Stop(b.playback);
                        b.playback = Audio::Play(*clip);
                    }
                    ImGui::SameLine();
                    if (ImGui::Button("Stop")) Audio::Stop(b.playback);
                }
                else
                    ImGui::TextDisabled("Audio unavailable");
            }
            else if (f.type == "ANIMATIONCLIP")
            {
                if (auto *clip = AssetManager::GetAnimationClip(f.path))
                {
                    float length = std::max(.001f, clip->length);
                    float t = std::fmod(float(ImGui::GetTime()), length);
                    ImGui::ProgressBar(t / length, ImVec2(340, 0));
                    for (auto &track : clip->tracks)
                    {
                        ImGui::Text("%s / %s", track.component.c_str(), track.property.c_str());
                        auto pos = ImGui::GetCursorScreenPos();
                        for (auto &k : track.keys)
                            ImGui::GetWindowDrawList()->AddCircleFilled(
                                ImVec2(pos.x + 336 * k.time / length, pos.y + 5), 3,
                                ImGui::GetColorU32(ImGuiCol_PlotLines));
                        ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x + 336 * t / length, pos.y),
                                                            ImVec2(pos.x + 336 * t / length, pos.y + 11),
                                                            ImGui::GetColorU32(ImGuiCol_SliderGrabActive), 2);
                        ImGui::Dummy(ImVec2(340, 12));
                    }
                }
            }
            else
            {
                if (f.type == "MODEL")
                {
                    b.spin = true;
                    unsigned int texture = 0;
#ifdef CANIS_WEBGPU_PREVIEW
                    if (!EditorGraphics::UsesWebGPU())
#endif
                        GetModelPreviewTexture(f.path, texture);
                }
                DrawAssetPreviewCard(f.path, f.name, AssetManager::GetMetaFile(f.path), false, 330, 350);
            }
        }
        if (ImGui::Button("Close") || (!quick && ImGui::IsKeyPressed(ImGuiKey_Space))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    else if (!b.preview.empty())
    {
        if (b.spin)
        {
            b.spin = false;
            b.force.insert(b.preview);
            b.queue.push(b.preview);
        }
        if (b.playback.IsValid())
        {
            Audio::Stop(b.playback);
            b.playback = {};
        }
        b.preview.clear();
    }
    b.save();
    ImGui::End();
}
