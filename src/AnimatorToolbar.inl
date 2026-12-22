        if (viewState.shown < ImGui::GetFrameCount() - 1)
            viewState.connect = -1;
        viewState.shown = ImGui::GetFrameCount();
        const float width = ImGui::GetContentRegionAvail().x;
        const bool compact = width < 670;
        const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ImGui::GetIO().WantTextInput &&
                             !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
        bool fitGraphRequested = focused && ImGui::IsKeyPressed(ImGuiKey_Home);
        bool frameState = focused && ImGui::IsKeyPressed(ImGuiKey_F) && !ImGui::GetIO().KeyCtrl;
        if (focused && ImGui::IsKeyPressed(ImGuiKey_P))
            viewState.parameters = !viewState.parameters;
        if (focused && ImGui::IsKeyPressed(ImGuiKey_T) && m_animatorSelectedState >= 0)
        {
            viewState.connect = m_animatorSelectedState;
            viewState.dragging = false;
        }
        ImGui::SetNextItemWidth(std::clamp(width * .22f, 90.f, 198.f));
        if (ImGui::BeginCombo("##controller", controllerLabel.c_str()))
        {
            for (const auto &path : m_assetPaths)
                if (path.ends_with(".animator") && ImGui::Selectable(path.c_str(), controllerPath == path))
                    SelectAsset(path, false, false);
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", controllerPath.c_str());
        ImGui::SameLine();
        bool addState = ImGui::Button("+ State");
        if (width > 720)
            ImGui::SameLine();
        bool addMachine = ImGui::Button("+ Machine");
        if (addState || addMachine)
        {
            AnimatorState state{};
            state.isMachine = addMachine;
            state.parentMachine = viewState.machine;
            state.name = MakeUniqueAnimatorStateName(*controller, addMachine ? "Machine" : "State");
            state.editorPosition = GetNextAnimatorStatePosition(*controller, viewState.machine);
            controller->states.push_back(state);
            if (entry().empty())
                entry() = state.name;
            m_animatorSelectedState = int(controller->states.size()) - 1;
            m_animatorSelectedTransition = -1;
            viewState.overview = false;
            dirty = fitGraphRequested = true;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(m_animatorSelectedState < 0 || controller->states.size() < 2);
        if (ImGui::Button(viewState.connect >= 0 ? "Cancel" : "+ Transition"))
        {
            viewState.connect = viewState.connect >= 0 ? -1 : m_animatorSelectedState;
            viewState.dragging = false;
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Choose a destination (T), or Shift-drag between states");
        if (width > 460)
            ImGui::SameLine();
        bool find = ImGui::Button("Find") || (focused && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_F));
        ImGui::SetItemTooltip("Find state  (Ctrl+F)");
        if (find)
        {
            viewState.filter.clear();
            ImGui::OpenPopup("Find state");
        }
        if (ImGui::BeginPopup("Find state"))
        {
            if (ImGui::IsWindowAppearing())
                ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(230);
            ImGui::InputTextWithHint("##name", "Search states...", &viewState.filter);
            ImGui::BeginChild("##results", ImVec2(230, 190));
            bool first = true;
            for (size_t i = 0; i < controller->states.size(); ++i)
            {
                auto &name = controller->states[i].name;
                if (!viewState.filter.empty() && !ImStristr(name.c_str(), nullptr, viewState.filter.c_str(), nullptr))
                    continue;
                if (ImGui::Selectable(name.c_str()) || (first && ImGui::IsKeyPressed(ImGuiKey_Enter)))
                {
                    navigate(controller->states[i].parentMachine);
                    m_animatorSelectedState = int(i);
                    m_animatorSelectedTransition = -1;
                    viewState.overview = false;
                    frameState = true;
                    ImGui::CloseCurrentPopup();
                }
                first = false;
            }
            if (first)
                ImGui::TextDisabled("No matching states");
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Fit"))
            fitGraphRequested = true;
        ImGui::SetItemTooltip("Fit graph (Home)   Frame state (F)");
        ImGui::SameLine();
        if (ImGui::Button("View"))
            ImGui::OpenPopup("Animator view");
        if (ImGui::BeginPopup("Animator view"))
        {
            ImGui::MenuItem("Parameters", "P", &viewState.parameters);
            ImGui::MenuItem("Local inspector", nullptr, &viewState.details);
            ImGui::MenuItem("Grid", nullptr, &viewState.options.mRenderGrid);
            ImGui::MenuItem("Minimap", nullptr, &viewState.map);
            if (ImGui::MenuItem("Frame state", "F", false, m_animatorSelectedState >= 0))
                frameState = true;
            if (ImGui::MenuItem("Show controller in Assets"))
                RevealAsset(controllerPath);
            if (selectedEntity && ImGui::MenuItem("Assign to selected entity"))
            {
                if (!selectedEntity->HasComponent<Animator>())
                    selectedEntity->AddComponent<Animator>();
                auto &animator = selectedEntity->GetComponent<Animator>();
                animator.controller = MakeAnimatorControllerAssetHandleFromPath(controllerPath);
                animator.playing = true;
                boundAnimator = &animator;
                NotifySceneChanged();
            }
            ImGui::EndPopup();
        }
        if (width > 550)
        {
            ImGui::SameLine();
            if (EditorUI::Tool(EditorUI::Icon::Windows, "Parameters", "Toggle parameters (P)", compact,
                               viewState.parameters))
                viewState.parameters = !viewState.parameters;
        }
        if (ImGui::GetContentRegionAvail().x > 0 && width > 730)
        {
            ImGui::SameLine();
            ImGui::TextDisabled("%.0f%%", viewState.viewState.mFactor * 100);
        }
        if (boundAnimator)
        {
            const bool fading = boundAnimator->transitionDuration > boundAnimator->transitionElapsed;
            auto label = selectedEntity->GetName() + std::string("    ") +
                         (fading ? boundAnimator->transitionFrom + "  ->  " + boundAnimator->transitionTo
                                 : boundAnimator->currentState);
            ImGui::PushStyleColor(ImGuiCol_PlotHistogram, IM_COL32(38, 126, 104, 255));
            ImGui::ProgressBar(fading ? boundAnimator->transitionElapsed / boundAnimator->transitionDuration
                                      : boundAnimator->normalizedTime,
                               ImVec2(-1, 18), label.c_str());
            ImGui::PopStyleColor();
        }
        if (!viewState.machine.empty())
        {
            if (ImGui::SmallButton("Root"))
                navigate("");
            if (auto machine = AnimatorMotion::Find(*controller, viewState.machine))
            {
                if (!machine->parentMachine.empty())
                {
                    ImGui::SameLine();
                    if (ImGui::SmallButton(("< " + machine->parentMachine).c_str()))
                        navigate(machine->parentMachine);
                }
                ImGui::SameLine();
                ImGui::TextDisabled("/  %s", viewState.machine.c_str());
            }
        }
        ImGui::Separator();

        const bool external = m_showInspectorPanel && m_selectedAssetPath == controllerPath;
        const bool sidebar = viewState.parameters || viewState.details || !external;
        if (sidebar != viewState.hadSidebar)
            fitGraphRequested = true;
        viewState.hadSidebar = sidebar;
        const auto avail = ImGui::GetContentRegionAvail();
        const float panelWidth = std::clamp(avail.x * .34f, 248.f, 330.f);
        const bool split = sidebar && avail.x >= 525;
        const ImVec2 graphAreaSize(split ? avail.x - panelWidth - ImGui::GetStyle().ItemSpacing.x : avail.x,
                                   sidebar && !split ? std::max(100.f, avail.y * .53f) : avail.y);
        if (viewState.lastSize.x != graphAreaSize.x || viewState.lastSize.y != graphAreaSize.y)
        {
            if (viewState.fitted)
            {
                viewState.viewState.mPosition.x +=
                    (graphAreaSize.x - viewState.lastSize.x) * .5f / viewState.viewState.mFactor;
                viewState.viewState.mPosition.y +=
                    (graphAreaSize.y - viewState.lastSize.y) * .5f / viewState.viewState.mFactor;
            }
            viewState.lastSize = graphAreaSize;
        }
        auto &options = viewState.options;
        options.mStateGraph = true;
        options.mLinksSelectable = true;
        options.mAllowQuadSelection = false;
        options.mGridSize = 40;
        options.mMinZoom = .1f;
        options.mMaxZoom = 2.f;
        options.mBackgroundColor = IM_COL32(27, 31, 38, 255);
        options.mGridColor = IM_COL32(255, 255, 255, 10);
        options.mGridColor2 = IM_COL32(255, 255, 255, 25);
        options.mMinimap = viewState.map ? ImRect(.76f, .79f, .985f, .98f) : ImRect(0, 0, 0, 0);
        GraphEditor::FitOnScreen fitRequest = frameState                               ? GraphEditor::Fit_SelectedNodes
                                              : fitGraphRequested || !viewState.fitted ? GraphEditor::Fit_AllNodes
                                                                                       : GraphEditor::Fit_None;
        viewState.fitted = true;
