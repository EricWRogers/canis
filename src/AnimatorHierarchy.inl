                if (ImGui::BeginCombo(AnimationPropertyLabel("Machine").c_str(),
                                      state.parentMachine.empty() ? "Root" : state.parentMachine.c_str()))
                {
                    auto moveTo = [&](const std::string &name) {
                        if (name == state.parentMachine)
                            return;
                        for (auto &machine : controller->states)
                            if (machine.childEntry == state.name)
                                machine.childEntry.clear();
                        if (controller->entryState == state.name)
                            controller->entryState.clear();
                        state.parentMachine = name;
                        state.editorPosition = GetNextAnimatorStatePosition(*controller, name);
                        view.machine = name;
                        view.connect = -1;
                        view.fitted = false;
                        dirty = true;
                        for (auto &candidate : controller->states)
                        {
                            if (candidate.parentMachine.empty() && controller->entryState.empty())
                                controller->entryState = candidate.name;
                            if (candidate.isMachine && candidate.childEntry.empty())
                                for (auto &child : controller->states)
                                    if (child.parentMachine == candidate.name)
                                    {
                                        candidate.childEntry = child.name;
                                        break;
                                    }
                        }
                    };
                    if (ImGui::Selectable("Root", state.parentMachine.empty()))
                        moveTo("");
                    for (auto &machine : controller->states)
                        if (machine.isMachine && !AnimatorMotion::Inside(*controller, machine, state.name) &&
                            ImGui::Selectable(machine.name.c_str(), machine.name == state.parentMachine))
                            moveTo(machine.name);
                    ImGui::EndCombo();
                }
                if (state.isMachine)
                {
                    if (ImGui::Button("Open Machine"))
                    {
                        view.machine = state.name;
                        view.fitted = false;
                        view.connect = -1;
                    }
                    if (ImGui::BeginCombo(AnimationPropertyLabel("Entry").c_str(),
                                          state.childEntry.empty() ? "First child" : state.childEntry.c_str()))
                    {
                        for (auto &child : controller->states)
                            if (child.parentMachine == state.name &&
                                ImGui::Selectable(child.name.c_str(), child.name == state.childEntry))
                            {
                                state.childEntry = child.name;
                                dirty = true;
                            }
                        ImGui::EndCombo();
                    }
                    if (!AnimatorMotion::Enter(*controller, &state))
                        ImGui::TextWrapped("Open the machine and add an entry state before playback.");
                    ImGui::TextDisabled("Transitions here apply to all children.");
                }
