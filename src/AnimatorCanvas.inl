            GraphEditor::LinkIndex DrawTransitions(ImDrawList *draw, ImVec2 origin, float zoom, bool hovered) override
            {
                using namespace AnimatorConnections;
                const Vector2 half(kAnimatorGraphNodeWidth * .5f, kAnimatorGraphNodeHeight * .5f);
                const auto screen = [&](Vector2 p) { return ImVec2(origin.x + p.x * zoom, origin.y + p.y * zoom); };
                const auto center = [&](size_t i) { return m_controller.states[i].editorPosition + half; };
                auto &io = ImGui::GetIO();
                const Vector2 mouse((io.MousePos.x - origin.x) / zoom, (io.MousePos.y - origin.y) / zoom);
                int target = -1;
                if (hovered)
                    for (auto i : m_visible)
                    {
                        auto d = glm::abs(mouse - center(i));
                        if (d.x <= half.x && d.y <= half.y)
                            target = int(i);
                    }
                if (target >= 0 && io.KeyShift && ImGui::IsMouseClicked(0))
                {
                    m_view.connect = target;
                    m_view.dragging = true;
                }
                if (m_view.connect >= int(m_controller.states.size()) || ImGui::IsKeyPressed(ImGuiKey_Escape) ||
                    ImGui::IsMouseClicked(1))
                    m_view.connect = -1;

                auto arrow = [&](Vector2 a, Vector2 b, ImU32 ink) {
                    if (glm::length(b - a) < .01f)
                        return;
                    Vector2 dir = glm::normalize(b - a), perp(-dir.y, dir.x);
                    const float size = std::min(glm::length(b - a) * .4f, std::clamp(8.f * zoom, 5.f, 11.f) / zoom);
                    Vector2 mid = (a + b) * .5f;
                    draw->AddTriangleFilled(screen(mid + dir * size), screen(mid - dir * size + perp * (size * .73f)),
                                            screen(mid - dir * size - perp * (size * .73f)), ink);
                };
                const auto &links = Links();
                std::vector<Path> paths;
                paths.reserve(links.size());
                std::map<std::pair<size_t, size_t>, int> counts, ordinals;
                for (const auto &info : links)
                    ++counts[{info.graphLink.mInputNodeIndex, info.graphLink.mOutputNodeIndex}];
                GraphEditor::LinkIndex hot = GraphEditor::LinkIndex(-1);
                float best = 7.f;
                for (size_t i = 0; i < links.size(); ++i)
                {
                    const auto &wire = links[i].graphLink;
                    auto a = wire.mInputNodeIndex, b = wire.mOutputNodeIndex;
                    const int number = ordinals[{a, b}]++;
                    const float spacing = std::clamp(13.f / zoom, 12.f, 22.f);
                    const float lane = a == b                    ? number * spacing
                                       : counts.contains({b, a}) ? (number + .5f) * spacing
                                                                 : (number - (counts.at({a, b}) - 1) * .5f) * spacing;
                    auto path = route(center(a), center(b), half, lane, a == b);
                    // Bypass intervening states in a row or column instead of hiding the arrow under them.
                    if (path.count == 2 && (std::abs(center(a).y - center(b).y) < 1 || std::abs(center(a).x - center(b).x) < 1))
                    {
                        const auto dir = glm::normalize(center(b) - center(a));
                        const Vector2 normal(-dir.y, dir.x);
                        const float clearance = glm::dot(glm::abs(normal), half);
                        for (auto k : m_visible)
                        {
                            if (k == a || k == b || path.distance(center(k)) > clearance)
                                continue;
                            const auto gap = glm::dot(path.points[1] - path.points[0], dir);
                            if (gap < 90)
                                break;
                            const auto side = normal * (clearance + 30.f + std::abs(lane));
                            path.points[3] = path.points[1];
                            path.points[1] = path.points[0] + dir * 36.f + side;
                            path.points[2] = path.points[3] - dir * 36.f + side;
                            path.count = 4;
                            path.arrow = 1;
                            break;
                        }
                    }
                    paths.push_back(path);
                    if (hovered && target < 0 && m_view.connect < 0)
                    {
                        const float distance = path.distance(mouse) * zoom;
                        if (distance < best)
                        {
                            best = distance;
                            hot = i;
                        }
                    }
                }
                for (int pass = 0; pass < 2; ++pass)
                    for (size_t i = 0; i < paths.size(); ++i)
                    {
                        const auto &path = paths[i];
                        const bool selected = IsLinkSelected(i), over = i == hot;
                        if (path.count < 2 || (selected || over) != (pass == 1))
                            continue;
                        auto ink = selected ? IM_COL32(81, 187, 255, 255) : over ? IM_COL32_WHITE : IM_COL32(174, 186, 202, 255);
                        for (int j = 1; j < path.count; ++j)
                        {
                            const auto p = screen(path.points[j - 1]), q = screen(path.points[j]);
                            draw->AddLine(p, q, IM_COL32(15, 18, 24, 240), selected || over ? 6.f : 4.f);
                            draw->AddLine(p, q, ink, selected || over ? 2.8f : 1.65f);
                        }
                        arrow(path.points[path.arrow], path.points[path.arrow + 1], ink);
                        if (m_runtime && m_runtime->transitionDuration > m_runtime->transitionElapsed &&
                            m_runtime->transitionFrom == m_controller.states[links[i].fromStateIndex].name &&
                            m_runtime->transitionIndex == links[i].transitionIndex &&
                            m_runtime->transitionTo == m_controller.states[links[i].graphLink.mOutputNodeIndex].name)
                        {
                            float remaining = 0;
                            for (int j = 1; j < path.count; ++j)
                                remaining += glm::length(path.points[j] - path.points[j - 1]);
                            remaining *= m_runtime->transitionElapsed / m_runtime->transitionDuration;
                            for (int j = 1; j < path.count; ++j)
                            {
                                auto start = path.points[j - 1], delta = path.points[j] - start;
                                float length = std::max(.001f, glm::length(delta));
                                auto end = screen(start + delta * std::min(remaining / length, 1.f));
                                draw->AddLine(screen(start), end, IM_COL32(76, 224, 171, 255), 3);
                                if (remaining <= length)
                                {
                                    draw->AddCircleFilled(end, 5, IM_COL32(126, 255, 196, 255));
                                    break;
                                }
                                remaining -= length;
                            }
                        }
                        if (over)
                        {
                            const auto &source = m_controller.states[links[i].fromStateIndex];
                            const auto &t = source.transitions[links[i].transitionIndex];
                            ImGui::BeginTooltip();
                            ImGui::Text("%s  ->  %s", source.name.c_str(), t.toState.c_str());
                            ImGui::TextDisabled("%.2f s blend   %zu condition%s", t.duration, t.conditions.size(),
                                                t.conditions.size() == 1 ? "" : "s");
                            if (t.hasExitTime)
                                ImGui::Text("Exit at %.0f%%", t.exitTimeNormalized * 100);
                            for (const auto &c : t.conditions)
                                ImGui::TextUnformatted(AnimatorConditionLabel(c).c_str());
                            ImGui::EndTooltip();
                        }
                    }
                if (m_view.connect >= 0)
                {
                    auto from = center(m_view.connect);
                    const bool valid = target >= 0 && target != m_view.connect;
                    const auto to = valid ? center(target) : mouse;
                    const auto ink = IM_COL32(93, 201, 255, 255);
                    draw->AddLine(screen(from), screen(to), ink, 2.4f);
                    arrow(from, to, ink);
                    m_view.target = valid ? target : -1;
                    if ((m_view.dragging && ImGui::IsMouseReleased(0)) || (!m_view.dragging && hovered && ImGui::IsMouseClicked(0)))
                    {
                        if (valid)
                            m_view.finish = true;
                        else
                            m_view.connect = -1;
                    }
                }
                return hot;
            }

            void FinishConnection()
            {
                if (!m_view.finish)
                    return;
                m_view.finish = false;
                AddLink(m_view.connect, 0, m_view.target, 0);
                m_view.connect = -1;
            }

            void CustomDraw(ImDrawList *draw, ImRect rect, GraphEditor::NodeIndex index, float zoom) override
            {
                index = m_visible.at(index);
                const auto &state = m_controller.states[index];
                const auto parent = AnimatorMotion::Find(m_controller, m_view.machine);
                auto current = AnimatorMotion::Find(m_controller, m_activeStateName);
                const bool entry = (parent ? parent->childEntry : m_controller.entryState) == state.name,
                           live = current && AnimatorMotion::Inside(m_controller, *current, state.name);
                const bool hover = ImGui::IsItemHovered(),
                           selected = int(index) == m_selectedStateIndex && m_selectedTransitionIndex < 0;
                const bool target = m_view.connect >= 0 && int(index) == m_view.target;
                const ImU32 accent = live    ? IM_COL32(76, 224, 171, 255)
                                     : entry ? IM_COL32(255, 179, 78, 255)
                                             : IM_COL32(138, 163, 196, 255);
                const ImU32 bg = live    ? IM_COL32(31, 69, 62, 255)
                                 : entry ? IM_COL32(78, 59, 36, 255)
                                 : hover ? IM_COL32(59, 69, 84, 255)
                                         : IM_COL32(48, 56, 69, 255);
                const ImU32 outline = selected || target ? IM_COL32(86, 187, 255, 255)
                                      : live || entry    ? accent
                                      : hover            ? IM_COL32(157, 173, 198, 255)
                                                         : IM_COL32(84, 96, 116, 255);
                const float radius = std::clamp(6 * zoom, 2.f, 8.f);
                draw->AddRectFilled(ImVec2(rect.Min.x + 2, rect.Min.y + 4), ImVec2(rect.Max.x + 2, rect.Max.y + 4),
                                    IM_COL32(0, 0, 0, 70), radius);
                draw->AddRectFilled(rect.Min, rect.Max, bg, radius);
                draw->AddRect(rect.Min, rect.Max, outline, radius, 0, selected || target ? 2.5f : 1.3f);
                auto point = [&](float x, float y) { return ImVec2(rect.Min.x + x * zoom, rect.Min.y + y * zoom); };
                if (hover && m_view.connect < 0 && !ImGui::IsMouseDown(0) && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%s\nShift-drag to another state to create a transition", GetNodeTitleTooltip(index));
                if (state.isMachine && hover && ImGui::IsMouseDoubleClicked(0))
                {
                    m_view.machine = state.name;
                    m_view.fitted = false;
                    m_view.connect = -1;
                }
                if (live && m_runtime)
                    draw->AddRectFilled(point(4, 74), point(4 + 212 * m_runtime->normalizedTime, 78), accent, 2);
                if (zoom < .22f)
                    return;
                const float title = std::clamp(18.f * zoom, 11.f, 29.f);
                const char *badge = live ? "LIVE" : entry ? "ENTRY" : "";
                const bool showBadge = (entry || live) && zoom >= .67f;
                const float right = rect.Max.x - (showBadge ? 65.f : 10.f) * zoom;
                ImVec4 clip(rect.Min.x + 3, rect.Min.y + 2, right, rect.Max.y - 2);
                const float top = zoom < .67f ? rect.GetCenter().y - title * .5f : rect.Min.y + 12 * zoom;
                draw->AddText(ImGui::GetFont(), title, ImVec2(rect.Min.x + 14 * zoom, top), IM_COL32(243, 246, 250, 255),
                              state.name.c_str(), nullptr, 0, &clip);
                if (showBadge)
                {
                    draw->AddRectFilled(point(157, 11), point(207, 32), accent, 4 * zoom);
                    auto textSize = ImGui::GetFont()->CalcTextSizeA(12 * zoom, FLT_MAX, 0, badge);
                    draw->AddText(ImGui::GetFont(), 12 * zoom, point(182 - textSize.x / (2 * zoom), 15), IM_COL32(30, 34, 41, 255),
                                  badge);
                }
                if (zoom < .67f)
                    return;
                const auto motion = state.modelPath.empty() ? AssetManager::ResolvePath(state.clip) : state.modelPath;
                const auto label = state.isMachine                 ? std::string("Sub-machine  >")
                                   : !state.blendParameter.empty() ? (state.blendParameterY.empty() ? "1D / " : "2D / ") + state.blendParameter
                                   : motion.empty()                ? std::string("No motion")
                                                                   : std::filesystem::path(motion).stem().string();
                draw->AddLine(point(13, 41), point(207, 41), IM_COL32(255, 255, 255, 28));
                clip.z = rect.Max.x - 75 * zoom;
                draw->AddText(ImGui::GetFont(), 14 * zoom, point(14, 51), IM_COL32(190, 202, 218, 255), label.c_str(), nullptr, 0,
                              &clip);
                if (state.isMachine)
                    return;
                char speed[24];
                std::snprintf(speed, sizeof(speed), "%.2gx", state.speed);
                draw->AddText(ImGui::GetFont(), 14 * zoom, point(177, 51), IM_COL32(207, 217, 230, 255), speed);
                const auto ink = IM_COL32(177, 193, 215, 255);
                if (state.loop)
                {
                    draw->PathArcTo(point(158, 58), 6 * zoom, .1f, 5.1f, 18);
                    draw->PathStroke(ink, 0, 1.5f);
                    draw->AddTriangleFilled(point(157, 49), point(164, 52), point(158, 56), ink);
                }
                else
                    draw->AddTriangleFilled(point(153, 52), point(163, 58), point(153, 64), ink);
            }
