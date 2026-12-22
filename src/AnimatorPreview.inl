                    if (view.previewState != state.name)
                    {
                        view.previewState = state.name;
                        view.previewTime = 0;
                        view.previewTrack = 0;
                        view.previewPlaying = false;
                        view.previewBlend = 0;
                    }
                    auto *model = state.modelPath.empty() ? nullptr : AssetManager::GetModel(AssetManager::LoadModel(state.modelPath));
                    auto *clip =
                        state.modelPath.empty() && !stateClipPath.empty() ? AssetManager::GetAnimationClip(stateClipPath) : nullptr;
                    const int count = model ? model->GetAnimationCount() : 0;
                    const float length = count ? model->GetAnimationDuration(state.modelAnimationIndex) : clip ? clip->length : 0;
                    if (count && ImGui::CollapsingHeader("Blend Tree  /  1D", ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        if (ImGui::BeginCombo(AnimationPropertyLabel("Parameter").c_str(),
                                              state.blendParameter.empty() ? "Single motion" : state.blendParameter.c_str()))
                        {
                            if (ImGui::Selectable("Single motion"))
                            {
                                state.blendParameter.clear();
                                dirty = true;
                            }
                            for (auto &param : controller->parameters)
                                if (param.type == AnimatorParameterType::FLOAT && ImGui::Selectable(param.name.c_str()))
                                {
                                    state.blendParameter = param.name;
                                    if (state.motions.empty())
                                        state.motions = {{0, state.modelAnimationIndex}, {1, (state.modelAnimationIndex + 1) % count}};
                                    dirty = true;
                                }
                            ImGui::EndCombo();
                        }
                        if (!state.blendParameter.empty())
                        {
                            float lo = FLT_MAX, hi = -FLT_MAX;
                            for (auto &motion : state.motions)
                            {
                                lo = std::min(lo, motion.threshold);
                                hi = std::max(hi, motion.threshold);
                            }
                            const ImU32 colors[] = {IM_COL32(88, 187, 255, 255), IM_COL32(100, 223, 176, 255),
                                                    IM_COL32(255, 180, 96, 255), IM_COL32(200, 154, 255, 255)};
                            if (hi > lo && std::isfinite(hi - lo))
                            {
                                auto draw = ImGui::GetWindowDrawList();
                                auto origin = ImGui::GetCursorScreenPos();
                                float width = std::max(30.f, ImGui::GetContentRegionAvail().x);
                                ImGui::InvisibleButton("##weights", ImVec2(width, 72));
                                if (ImGui::IsItemActive())
                                    view.previewBlend =
                                        lo +
                                        (hi - lo) * std::clamp((ImGui::GetIO().MousePos.x - origin.x - 8) / (width - 16), 0.f, 1.f);
                                ImGui::SetItemTooltip("Drag to preview weights at a parameter value");
                                draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + 72), IM_COL32(23, 28, 35, 255), 4);
                                auto point = [&](float x, float y) {
                                    return ImVec2(origin.x + 8 + (width - 16) * x, origin.y + 63 - 54 * y);
                                };
                                for (int row = 0; row < 3; ++row)
                                    draw->AddLine(point(0, row * .5f), point(1, row * .5f), IM_COL32(69, 79, 91, 255));
                                std::vector<int> order;
                                for (int i = 0; i < int(state.motions.size()); ++i)
                                    if (state.motions[i].animationIndex >= 0 && state.motions[i].animationIndex < count &&
                                        std::isfinite(state.motions[i].threshold))
                                        order.push_back(i);
                                auto x = [&](int i) { return (state.motions[i].threshold - lo) / (hi - lo); };
                                std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return x(a) < x(b); });
                                order.erase(std::unique(order.begin(), order.end(), [&](int a, int b) { return x(a) == x(b); }),
                                            order.end());
                                for (int k = 0; k < int(order.size()); ++k)
                                {
                                    int i = order[k];
                                    auto peak = point(x(i), 1);
                                    draw->AddLine(k ? point(x(order[k - 1]), 0) : point(0, 1), peak, colors[i % 4], 2);
                                    draw->AddLine(peak, k + 1 < int(order.size()) ? point(x(order[k + 1]), 0) : point(1, 1),
                                                  colors[i % 4], 2);
                                    draw->AddCircleFilled(peak, 3, colors[i % 4]);
                                }
                                view.previewBlend = std::clamp(view.previewBlend, lo, hi);
                                float cursor = (view.previewBlend - lo) / (hi - lo);
                                draw->AddLine(point(cursor, 0), point(cursor, 1), IM_COL32_WHITE, 1.5f);
                                ImGui::SetNextItemWidth(-1);
                                ImGui::SliderFloat("##blendSample", &view.previewBlend, lo, hi, "Preview   %.2f");
                            }
                            auto mix = AnimatorMotion::Evaluate(state, view.previewBlend, count);
                            for (int i = 0; i < int(state.motions.size()); ++i)
                            {
                                auto &motion = state.motions[i];
                                ImGui::PushID(i);
                                float weight = i == mix.low ? 1 - mix.weight : i == mix.high ? mix.weight : 0;
                                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, colors[i % 4]);
                                ImGui::ProgressBar(weight, ImVec2(44, ImGui::GetFrameHeight()));
                                ImGui::PopStyleColor();
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(std::max(45.f, ImGui::GetContentRegionAvail().x - 106));
                                auto title = [&](int n) {
                                    return n >= 0 && n < count ? std::to_string(n + 1) + "  " + model->GetAnimationName(n) : "Missing";
                                };
                                if (ImGui::BeginCombo("##motion", title(motion.animationIndex).c_str()))
                                {
                                    for (int k = 0; k < count; ++k)
                                        if (ImGui::Selectable(title(k).c_str()))
                                        {
                                            motion.animationIndex = k;
                                            dirty = true;
                                        }
                                    ImGui::EndCombo();
                                }
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(62);
                                dirty |= ImGui::DragFloat("##threshold", &motion.threshold, .01f, 0, 0, "%.2f");
                                ImGui::SetItemTooltip("Motion threshold");
                                ImGui::SameLine();
                                bool remove = ImGui::Button("x");
                                ImGui::PopID();
                                if (remove)
                                {
                                    state.motions.erase(state.motions.begin() + i);
                                    dirty = true;
                                    break;
                                }
                            }
                            if (ImGui::SmallButton("+ Motion"))
                            {
                                state.motions.push_back({state.motions.empty() ? 0 : hi + 1, state.modelAnimationIndex});
                                dirty = true;
                            }
                        }
                    }
                    if (length > 0 && std::isfinite(length) &&
                        ImGui::CollapsingHeader("Motion Preview", ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        if (ImGui::Button(view.previewPlaying ? "Pause" : "Play"))
                        {
                            if (view.previewTime >= 1)
                                view.previewTime = 0;
                            view.previewPlaying = !view.previewPlaying;
                        }
                        if (view.previewPlaying)
                        {
                            if (std::isfinite(state.speed))
                                view.previewTime += ImGui::GetIO().DeltaTime * state.speed / length;
                            if (state.loop)
                                view.previewTime -= std::floor(view.previewTime);
                            else if (view.previewTime >= 1 || view.previewTime < 0)
                            {
                                view.previewTime = std::clamp(view.previewTime, 0.f, 1.f);
                                view.previewPlaying = false;
                            }
                        }
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(-1);
                        char timeLabel[64];
                        std::snprintf(timeLabel, sizeof(timeLabel), "%.2f / %.2f s", view.previewTime * length, length);
                        if (ImGui::SliderFloat("##scrub", &view.previewTime, 0, 1, timeLabel))
                            view.previewPlaying = false;
                        auto draw = ImGui::GetWindowDrawList();
                        auto pos = ImGui::GetCursorScreenPos();
                        float width = ImGui::GetContentRegionAvail().x;
                        ImGui::InvisibleButton("##motionPreview", ImVec2(width, 160));
                        draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + 160), IM_COL32(23, 28, 35, 255), 5);
                        draw->PushClipRect(pos, ImVec2(pos.x + width, pos.y + 160), true);
                        if (count)
                        {
                            if (ImGui::IsItemActive())
                                view.previewAngle += ImGui::GetIO().MouseDelta.x * .014f;
                            ImGui::SetItemTooltip("Drag to orbit the skeleton");
                            auto mix = state.blendParameter.empty() ? AnimatorMotion::Blend{}
                                                                    : AnimatorMotion::Evaluate(state, view.previewBlend, count);
                            int a = mix.low < 0 ? state.modelAnimationIndex : state.motions[mix.low].animationIndex;
                            int b = mix.high < 0 ? a : state.motions[mix.high].animationIndex;
                            ModelAsset::Pose3D pose;
                            if (AnimatorMotion::Sample(*model, pose, a, view.previewTime * model->GetAnimationDuration(a),
                                                       state.rootMotionMask, b, view.previewTime * model->GetAnimationDuration(b),
                                                       mix.weight))
                            {
                                auto project = [&](Vector3 p) {
                                    return Vector2(std::cos(view.previewAngle) * p.x + std::sin(view.previewAngle) * p.z, -p.y);
                                };
                                Vector2 lo(FLT_MAX), hi(-FLT_MAX);
                                for (auto &m : pose.globalNodeMatrices)
                                {
                                    Vector2 p = project(Vector3(m[3]));
                                    lo = glm::min(lo, p);
                                    hi = glm::max(hi, p);
                                }
                                float scale = std::min((width - 26) / std::max(.001f, hi.x - lo.x), 134 / std::max(.001f, hi.y - lo.y));
                                auto point = [&](int i) {
                                    auto p = (project(Vector3(pose.globalNodeMatrices[i][3])) - (hi + lo) * .5f) * scale;
                                    return ImVec2(pos.x + width * .5f + p.x, pos.y + 80 + p.y);
                                };
                                for (int i = 0; i < int(pose.globalNodeMatrices.size()); ++i)
                                {
                                    auto node = model->GetNode(i);
                                    if (node && node->parent >= 0 && node->parent < int(pose.globalNodeMatrices.size()))
                                        draw->AddLine(point(node->parent), point(i), IM_COL32(114, 187, 246, 255), 2);
                                    draw->AddCircleFilled(point(i), 2.5f, IM_COL32(199, 226, 248, 255));
                                }
                            }
                        }
                        else if (clip && !clip->tracks.empty())
                        {
                            view.previewTrack = std::clamp(view.previewTrack, 0, int(clip->tracks.size()) - 1);
                            auto &track = clip->tracks[view.previewTrack];
                            float samples[81], lo = FLT_MAX, hi = -FLT_MAX;
                            for (int i = 0; i <= 80; ++i)
                            {
                                auto v = EvaluateAnimationTrack(track, length * i / 80);
                                samples[i] = v.type == AnimationValueType::BOOL ? float(v.boolValue) : v.vector.x;
                                lo = std::min(lo, samples[i]);
                                hi = std::max(hi, samples[i]);
                            }
                            auto pt = [&](int i) {
                                return ImVec2(pos.x + 8 + (width - 16) * i / 80,
                                              pos.y + 144 - 115 * (samples[i] - lo) / std::max(.001f, hi - lo));
                            };
                            for (int i = 1; i <= 80; ++i)
                                draw->AddLine(pt(i - 1), pt(i), IM_COL32(90, 179, 241, 255), 2);
                            draw->AddCircleFilled(pt(int(view.previewTime * 80)), 5, IM_COL32(255, 188, 94, 255));
                            draw->AddText(ImVec2(pos.x + 8, pos.y + 5), IM_COL32_WHITE, track.property.c_str());
                        }
                        draw->PopClipRect();
                        if (clip && clip->tracks.size() > 1)
                            ImGui::SliderInt("Track", &view.previewTrack, 0, int(clip->tracks.size()) - 1);
                    }
