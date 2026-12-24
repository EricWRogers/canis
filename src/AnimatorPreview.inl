#include "AnimatorRigEditor.inl"
                    if (view.previewState != state.name)
                    {
                        view.previewState = state.name;
                        view.previewContacts={};
                        view.previewTime = 0;
                        view.previewTrack = 0;
                        view.previewPlaying = false;
                        view.previewBlend = view.previewY = 0;
                    }
                    auto *model = state.modelPath.empty() ? nullptr : AssetManager::GetModel(AssetManager::LoadModel(state.modelPath));
                    auto *clip =
                        state.modelPath.empty() && !stateClipPath.empty() ? AssetManager::GetAnimationClip(stateClipPath) : nullptr;
                    const int count = model ? model->GetAnimationCount() : 0;
                    const float length = count ? model->GetAnimationDuration(state.modelAnimationIndex) : clip ? clip->length : 0;
                    if (count && ImGui::CollapsingHeader("Blend Tree", ImGuiTreeNodeFlags_DefaultOpen))
                    {
                        if (ImGui::BeginCombo(AnimationPropertyLabel("X parameter").c_str(),
                                              state.blendParameter.empty() ? "Single motion" : state.blendParameter.c_str()))
                        {
                            if (ImGui::Selectable("Single motion"))
                            {
                                state.blendParameter.clear();
                                state.blendParameterY.clear();
                                dirty = true;
                            }
                            for (auto &param : controller->parameters)
                                if (param.type == AnimatorParameterType::FLOAT && ImGui::Selectable(param.name.c_str()))
                                {
                                    state.blendParameter = param.name;
                                    if (state.blendParameterY == param.name)
                                        state.blendParameterY.clear();
                                    if (state.motions.empty())
                                        state.motions = {{0, state.modelAnimationIndex}, {1, (state.modelAnimationIndex + 1) % count}};
                                    dirty = true;
                                }
                            ImGui::EndCombo();
                        }
                        if (!state.blendParameter.empty())
                        {
                            if (ImGui::BeginCombo(AnimationPropertyLabel("Y parameter").c_str(),
                                                  state.blendParameterY.empty() ? "Off  /  1D" : state.blendParameterY.c_str()))
                            {
                                if (ImGui::Selectable("Off  /  1D"))
                                {
                                    state.blendParameterY.clear();
                                    dirty = true;
                                }
                                for (auto &param : controller->parameters)
                                    if (param.type == AnimatorParameterType::FLOAT && param.name != state.blendParameter &&
                                        ImGui::Selectable(param.name.c_str(), param.name == state.blendParameterY))
                                    {
                                        state.blendParameterY = param.name;
                                        dirty = true;
                                    }
                                ImGui::EndCombo();
                            }
                            const bool planar = !state.blendParameterY.empty();
                            auto rows = AnimatorMotion::Evaluate(state, *model, {view.previewBlend, view.previewY},controller);
                            float lo = FLT_MAX, hi = -FLT_MAX;
                            for (auto &motion : state.motions)
                            {
                                lo = std::min(lo, motion.threshold);
                                hi = std::max(hi, motion.threshold);
                            }
                            const ImU32 colors[] = {IM_COL32(88, 187, 255, 255), IM_COL32(100, 223, 176, 255),
                                                    IM_COL32(255, 180, 96, 255), IM_COL32(200, 154, 255, 255)};
                            if (planar)
                            {
                                Vector2 low(-1), high(1);
                                for (auto &row : rows)
                                    if (row.valid)
                                    {
                                        low = glm::min(low, row.point);
                                        high = glm::max(high, row.point);
                                    }
                                auto draw = ImGui::GetWindowDrawList();
                                auto origin = ImGui::GetCursorScreenPos();
                                float width = std::max(40.f, ImGui::GetContentRegionAvail().x);
                                ImGui::InvisibleButton("##plane", ImVec2(width, 146));
                                auto point = [&](Vector2 v) {
                                    auto t = (v - low) / (high - low);
                                    return ImVec2(origin.x + 12 + (width - 24) * t.x, origin.y + 134 - 122 * t.y);
                                };
                                if (ImGui::IsItemActive())
                                {
                                    auto m = ImGui::GetIO().MousePos;
                                    auto t = glm::clamp(Vector2((m.x - origin.x - 12) / (width - 24), (origin.y + 134 - m.y) / 122),
                                                        Vector2(0), Vector2(1));
                                    auto v = low + t * (high - low);
                                    view.previewBlend = v.x;
                                    view.previewY = v.y;
                                }
                                draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + 146), IM_COL32(23, 28, 35, 255), 4);
                                for (int i = 0; i <= 4; ++i)
                                {
                                    auto p = low + (high - low) * (i * .25f);
                                    draw->AddLine(point({low.x, p.y}), point({high.x, p.y}), IM_COL32(53, 65, 81, 255));
                                    draw->AddLine(point({p.x, low.y}), point({p.x, high.y}), IM_COL32(53, 65, 81, 255));
                                }
                                view.previewBlend = std::clamp(view.previewBlend, low.x, high.x);
                                view.previewY = std::clamp(view.previewY, low.y, high.y);
                                auto cursor = point({view.previewBlend, view.previewY});
                                for (size_t i = 0; i < rows.size(); ++i)
                                    if (rows[i].valid)
                                    {
                                        auto p = point(rows[i].point);
                                        if (rows[i].sample.weight > 0)
                                            draw->AddLine(cursor, p, colors[i % 4], 1 + rows[i].sample.weight * 3);
                                        draw->AddCircleFilled(p, 4 + rows[i].sample.weight * 4, colors[i % 4]);
                                    }
                                draw->AddCircle(cursor, 7, IM_COL32_WHITE, 20, 2);
                                ImGui::TextDisabled("X   %.2f      Y   %.2f", view.previewBlend, view.previewY);
                            }
                            else if (hi > lo && std::isfinite(hi - lo))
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
                                    if (rows[i].valid)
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

                            for (int i = 0; i < int(state.motions.size()); ++i)
                            {
                                auto &motion = state.motions[i];
                                ImGui::PushID(i);
                                auto &row = rows[i];
                                auto *source = row.source;
                                const int clips = source ? source->GetAnimationCount() : 0;
                                if (DrawAnimatorModelMotionField(*this, "Source", "##source", motion.modelPath, "State model"))
                                {
                                    motion.animationIndex = 0;
                                    dirty = true;
                                }
                                if (source && source!=model) editRig(*model,*source);
                                if (row.valid && row.rig.retarget)
                                {
                                    ImGui::TextColored(ImVec4(.4f, .85f, .7f, 1), "Retargeted   %d / %d joints", row.rig.mapped,
                                                       row.rig.joints);
                                    ImGui::SetItemTooltip("Root motion scale %.2fx. Unmapped joints keep their rest pose.",
                                                          row.rig.motionScale);
                                }
                                if (!row.valid)
                                    ImGui::TextColored(ImVec4(1, .65f, .35f, 1), "%s",
                                                       !source           ? "Missing model"
                                                       : !row.compatible ? "Incompatible skeleton"
                                                       : row.duplicate   ? "Duplicate position"
                                                                         : "Select a valid clip");
                                float weight = row.sample.weight;
                                ImGui::PushStyleColor(ImGuiCol_PlotHistogram, colors[i % 4]);
                                ImGui::ProgressBar(weight, ImVec2(44, ImGui::GetFrameHeight()));
                                ImGui::PopStyleColor();
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(std::max(45.f, ImGui::GetContentRegionAvail().x - (planar ? 37 : 106)));
                                auto title = [&](int n) {
                                    return n >= 0 && n < clips ? std::to_string(n + 1) + "  " + source->GetAnimationName(n) : "Missing";
                                };
                                if (ImGui::BeginCombo("##motion", title(motion.animationIndex).c_str()))
                                {
                                    for (int k = 0; k < clips; ++k)
                                        if (ImGui::Selectable(title(k).c_str()))
                                        {
                                            motion.animationIndex = k;
                                            dirty = true;
                                        }
                                    ImGui::EndCombo();
                                }
                                ImGui::SameLine();
                                if (!planar)
                                {
                                    ImGui::SetNextItemWidth(62);
                                    dirty |= ImGui::DragFloat("##threshold", &motion.threshold, .01f, 0, 0, "%.2f");
                                    ImGui::SetItemTooltip("Motion threshold");
                                    ImGui::SameLine();
                                }
                                bool remove = ImGui::Button("x");
                                if (planar)
                                {
                                    float xy[] = {motion.threshold, motion.thresholdY};
                                    ImGui::SetNextItemWidth(-1);
                                    if (ImGui::DragFloat2("##xy", xy, .01f, 0, 0, "%.2f"))
                                    {
                                        motion.threshold = xy[0];
                                        motion.thresholdY = xy[1];
                                        dirty = true;
                                    }
                                    ImGui::SetItemTooltip("X and Y position");
                                }
                                ImGui::Separator();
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
                        if (view.previewPlaying && view.previewFrame != ImGui::GetFrameCount())
                        {
                            view.previewFrame = ImGui::GetFrameCount();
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
                        auto *previewModel = model;
                        if (count)
                        {
                            auto *bound = view.boundModel >= 0 ? AssetManager::GetModel(view.boundModel) : nullptr;
                            DrawAnimatorModelMotionField(*this, "Preview target", "##previewRig", view.previewTarget,
                                                         bound && bound != model ? "Selected entity" : "State model");
                            auto *target = view.previewTarget.empty() ? bound : AssetManager::GetModel(view.previewTarget);
                            ImGui::PushID("targetRig");
                            editRig(target ? *target : *model,*model);
                            ImGui::PopID();
                            if (target && target != model)
                            {
                                auto match = AnimatorMotion::Match(*target, *model,controller);
                                if (match.compatible)
                                {
                                    previewModel = target;
                                    ImGui::TextColored(ImVec4(.4f, .85f, .7f, 1), "%s   %d / %d joints",
                                                       match.retarget ? "Retargeted" : "Compatible", match.mapped, match.joints);
                                    ImGui::SetItemTooltip("Preview only. The runtime uses the entity's model.");
                                }
                                else
                                    ImGui::TextWrapped("No reliable joint match. Showing the source model.");
                            }
                            ImGui::Checkbox("Skeleton", &view.skeleton);
                            ImGui::SameLine();
                            if (ImGui::SmallButton("Reset view"))
                            {
                                view.zoom = 1;
                                view.pitch = -.12f;
                                view.previewAngle = .4f;
                            }
                            if (!view.skeleton)
                            {
                                ImGui::SameLine();
                                ImGui::SetNextItemWidth(-1);
                                ImGui::SliderFloat("##scale", &view.zoom, .4f, 3.f, "%.1fx");
                            }
                        }
                        auto draw = ImGui::GetWindowDrawList();
                        auto pos = ImGui::GetCursorScreenPos();
                        float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
                        float height = count ? 220.f : 160.f;
                        ImGui::InvisibleButton("##motionPreview", ImVec2(width, height));
                        draw->AddRectFilled(pos, ImVec2(pos.x + width, pos.y + height), IM_COL32(23, 28, 35, 255), 5);
                        draw->PushClipRect(pos, ImVec2(pos.x + width, pos.y + height), true);
                        if (count && ImGui::IsItemVisible())
                        {
                            if (ImGui::IsItemActive())
                            {
                                view.previewAngle += ImGui::GetIO().MouseDelta.x * .014f;
                                view.pitch = std::clamp(view.pitch + ImGui::GetIO().MouseDelta.y * .014f, -1.5f, 1.5f);
                            }
                            ImGui::SetItemTooltip("Drag to orbit");
                            std::vector<AnimatorMotionSample> samples;
                            if (!state.blendParameter.empty())
                                AnimatorMotion::Samples(AnimatorMotion::Evaluate(state, *model, {view.previewBlend, view.previewY},controller),
                                                        view.previewTime, samples);
                            auto &pose = view.previewPose;
                            ModelAsset::Pose3D sourcePose;
                            bool sampled =
                                AnimatorMotion::Sample(*model, previewModel == model ? pose : sourcePose, state.modelAnimationIndex,
                                                       view.previewTime * length, state.rootMotionMask, samples,controller);
                            if (sampled && previewModel != model)
                                sampled = AnimatorMotion::Transfer(*previewModel, pose, *model, sourcePose,controller);
                            if (sampled)
                            {
                                auto &history=view.previewContacts;
                                if (!view.previewPlaying || view.previewTime<history.time ||
                                    history.state!=previewModel->GetPath()) history.anchors.clear();
                                history.time=view.previewTime;
                                history.state=previewModel->GetPath();
                                auto found=controller->contacts.find(history.state);
                                static const AnimatorContactSettings defaults;
                                AnimatorMotion::CorrectContacts(*previewModel,pose,Matrix4(1),
                                    found==controller->contacts.end()?defaults:found->second,history);
                                uint64_t nativePose = 0;
#ifdef CANIS_WEBGPU_PREVIEW
                                if (!view.skeleton && EditorGraphics::UsesWebGPU())
                                    nativePose = Studio::render(Studio::Animator, *previewModel, &pose, nullptr,
                                                               view.previewAngle, view.pitch, view.zoom, width / height);
#endif
                                auto texture = nativePose ? nativePose : view.skeleton ? 0u
                                                             : RenderAnimatorPreview(*previewModel, pose, view.previewAngle, view.pitch,
                                                                                     view.zoom, width / height);
                                if (texture)
                                    draw->AddImage((ImTextureID)(intptr_t)texture, pos, ImVec2(pos.x + width, pos.y + height),
                                                   ImVec2(0, nativePose ? 0 : 1), ImVec2(1, nativePose ? 1 : 0));
                                else
                                {
                                    if (!view.skeleton)
                                        draw->AddText(ImVec2(pos.x + 8, pos.y + 4), IM_COL32(176, 191, 210, 255), "Skeleton only");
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
                                    float scale = std::min((width - 26) / std::max(.001f, hi.x - lo.x),
                                                           (height - 48) / std::max(.001f, hi.y - lo.y));
                                    auto point = [&](int i) {
                                        auto p = (project(Vector3(pose.globalNodeMatrices[i][3])) - (hi + lo) * .5f) * scale;
                                        return ImVec2(pos.x + width * .5f + p.x, pos.y + height * .5f + p.y);
                                    };
                                    for (int i = 0; i < int(pose.globalNodeMatrices.size()); ++i)
                                    {
                                        auto node = previewModel->GetNode(i);
                                        if (node && node->parent >= 0 && node->parent < int(pose.globalNodeMatrices.size()))
                                            draw->AddLine(point(node->parent), point(i), IM_COL32(114, 187, 246, 255), 2);
                                        draw->AddCircleFilled(point(i), 2.5f, IM_COL32(199, 226, 248, 255));
                                    }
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
