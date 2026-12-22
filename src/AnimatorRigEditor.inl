                    auto editRig = [&](ModelAsset &target, ModelAsset &source) {
                        const bool pair = &source != &target;
                        if (ImGui::SmallButton(pair ? "Bone mapping" : "Foot contacts"))
                        {
                            view.rigFilter.clear();
                            ImGui::OpenPopup("Rig settings");
                        }
                        ImGui::SetNextWindowSizeConstraints(ImVec2(400, 0), ImVec2(660, ImGui::GetIO().DisplaySize.y * .86f));
                        if (!ImGui::BeginPopup("Rig settings"))
                            return;
                        const auto targetPath = target.GetPath(), sourcePath = source.GetPath();
                        const auto label = fs::path(targetPath).stem().string();
                        ImGui::Text("%s  ->  %s", fs::path(sourcePath).stem().string().c_str(), label.c_str());
                        ImGui::SetItemTooltip("Saved in this controller for this model pair");
                        auto &profiles = controller->rigProfiles;
                        auto profile = std::find_if(profiles.begin(), profiles.end(), [&](const auto &item) {
                            return item.targetPath == targetPath && item.sourcePath == sourcePath;
                        });
                        auto overrides = profile == profiles.end() ? std::map<std::string, std::string>{} : profile->overrides;
                        auto config = controller->contacts.find(targetPath);
                        auto settings = config == controller->contacts.end() ? AnimatorContactSettings{} : config->second;
                        bool changed = false;
                        auto mapping = AnimatorMotion::Mapping(target, source, controller);
                        auto match = AnimatorMotion::Match(target, source, controller);
                        if (pair)
                        {
                            ImGui::TextDisabled("%d / %d joints     %d by shape     %zu overrides", match.mapped, match.joints,
                                                match.structural, overrides.size());
                            if (!match.compatible)
                                ImGui::TextColored(ImVec4(1, .66f, .36f, 1), "%s",
                                                   match.conflict ? "Check duplicate sources, missing bones and parent order."
                                                                  : "No reliable match. Assign source bones below.");
                        }
                        ImGui::SeparatorText("Foot contacts");
                        changed |= ImGui::Checkbox("Plant feet", &settings.enabled);
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(110);
                        changed |= ImGui::SliderFloat("Strength", &settings.strength, 0, 1, "%.2f");
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(95);
                        changed |= ImGui::DragFloat("Floor offset", &settings.groundOffset, .005f, 0, 0, "%.3f");
                        ImGui::SetItemTooltip("Offset from each foot's rest height in model units");
                        ImGui::SetNextItemWidth(270);
                        ImGui::InputTextWithHint("##filter", "Filter target joints...", &view.rigFilter);
                        ImGui::SameLine();
                        if (pair && ImGui::Button("Reset mapping"))
                        {
                            overrides.clear();
                            changed = true;
                        }
                        ImGui::SameLine();
                        if (ImGui::Button("Reset feet"))
                        {
                            settings = {};
                            changed = true;
                        }
                        if (ImGui::BeginTable("##rig", pair ? 3 : 2,
                                              ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable |
                                                  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoSavedSettings |
                                                  ImGuiTableFlags_BordersInnerV,
                                              ImVec2(510, 280)))
                        {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Target", ImGuiTableColumnFlags_WidthStretch, 1.f);
                            if (pair)
                                ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthStretch, 1.25f);
                            ImGui::TableSetupColumn("Foot", ImGuiTableColumnFlags_WidthFixed, 80);
                            ImGui::TableHeadersRow();
                            for (int i = 0; i < target.GetNodeCount(); ++i)
                            {
                                auto key = AnimatorMotion::JointKey(target, i);
                                if (!view.rigFilter.empty() && !ImStristr(key.c_str(), nullptr, view.rigFilter.c_str(), nullptr))
                                    continue;
                                ImGui::PushID(i);
                                ImGui::TableNextRow();
                                ImGui::TableNextColumn();
                                ImGui::TextUnformatted(key.c_str());
                                ImGui::SetItemTooltip("%s", key.c_str());
                                if (pair)
                                {
                                    ImGui::TableNextColumn();
                                    auto it = overrides.find(key);
                                    const int index = i < int(mapping.size()) ? mapping[i] : -1;
                                    std::string selected = it != overrides.end() ? (it->second.empty() ? "Rest pose" : it->second)
                                                           : index >= 0          ? "Auto / " + AnimatorMotion::JointKey(source, index)
                                                                                 : "Auto / Unmapped";
                                    ImGui::SetNextItemWidth(-1);
                                    if (ImGui::BeginCombo("##sourceJoint", selected.c_str(), ImGuiComboFlags_HeightLarge))
                                    {
                                        if (ImGui::IsWindowAppearing())
                                            view.sourceFilter.clear();
                                        ImGui::SetNextItemWidth(-1);
                                        ImGui::InputTextWithHint("##findSource", "Find source...", &view.sourceFilter);
                                        if (ImGui::Selectable("Automatic"))
                                        {
                                            overrides.erase(key);
                                            changed = true;
                                        }
                                        if (ImGui::Selectable("Rest pose"))
                                        {
                                            overrides[key] = "";
                                            changed = true;
                                        }
                                        for (int j = 0; j < source.GetNodeCount(); ++j)
                                        {
                                            auto name = AnimatorMotion::JointKey(source, j);
                                            if (!view.sourceFilter.empty() &&
                                                !ImStristr(name.c_str(), nullptr, view.sourceFilter.c_str(), nullptr))
                                                continue;
                                            if (ImGui::Selectable(name.c_str(), index == j))
                                            {
                                                for (auto old = overrides.begin(); old != overrides.end();)
                                                    if (old->second == name)
                                                        old = overrides.erase(old);
                                                    else
                                                        ++old;
                                                overrides[key] = name;
                                                changed = true;
                                            }
                                        }
                                        ImGui::EndCombo();
                                    }
                                    ImGui::SetItemTooltip("%s", selected.c_str());
                                }
                                ImGui::TableNextColumn();
                                auto foot = settings.feet.find(key);
                                bool automatic = AnimatorMotion::AutomaticFoot(target, i);
                                bool enabled = foot == settings.feet.end() ? automatic : foot->second;
                                if (ImGui::Checkbox("##plant", &enabled))
                                {
                                    if (enabled == automatic)
                                        settings.feet.erase(key);
                                    else
                                        settings.feet[key] = enabled;
                                    changed = true;
                                }
                                ImGui::SetItemTooltip("Select the end of a leg with a knee and hip parent.");
                                if (automatic && enabled)
                                {
                                    ImGui::SameLine();
                                    ImGui::TextDisabled("Auto");
                                }
                                ImGui::PopID();
                            }
                            ImGui::EndTable();
                        }
                        if (changed)
                        {
                            if (profile != profiles.end())
                                profile->overrides = overrides;
                            else if (!overrides.empty())
                                profiles.push_back({targetPath, sourcePath, overrides});
                            controller->contacts[targetPath] = settings;
                            view.previewContacts = {};
                            dirty = true;
                        }
                        if (ImGui::Button("Done"))
                            ImGui::CloseCurrentPopup();
                        ImGui::EndPopup();
                    };
