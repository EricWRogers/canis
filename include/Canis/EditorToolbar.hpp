#pragma once
#include <imgui.h>
#include <algorithm>
#include <initializer_list>

namespace Canis::EditorUI
{
    enum class Icon
    {
        Undo,
        Redo,
        Save,
        Play,
        Stop,
        Pause,
        Launch,
        Package,
        Reload,
        Windows,
        Grid,
        Snap,
        Vertex,
        Box,
        Clear,
        Stats
    };

    // Draw into a normal ImGui button so focus, shortcuts, context menus and
    // disabled states all use the same hit area as text controls.
    inline bool Tool(Icon icon, const char *label, const char *hint = nullptr, bool compact = false,
                     bool selected = false)
    {
        const auto &style = ImGui::GetStyle();
        const float size = ImGui::GetFontSize();
        const float gap = style.ItemInnerSpacing.x;
        const float width = size + 2 * style.FramePadding.x + (compact ? 0 : gap + ImGui::CalcTextSize(label).x);
        if (selected)
            ImGui::PushStyleColor(ImGuiCol_Button, style.Colors[ImGuiCol_HeaderActive]);
        ImGui::PushID(static_cast<int>(icon));
        const bool clicked = ImGui::Button("##tool", ImVec2(width, ImGui::GetFrameHeight()));
        ImGui::PopID();
        if (selected)
            ImGui::PopStyleColor();

        auto *draw = ImGui::GetWindowDrawList();
        const auto min = ImGui::GetItemRectMin();
        const ImVec2 origin(min.x + style.FramePadding.x, min.y + style.FramePadding.y);
        const auto color = ImGui::GetColorU32(ImGuiCol_Text);
        const float stroke = std::max(1.3f, size * .09f);
        auto p = [&](float x, float y) { return ImVec2(origin.x + x * size / 16, origin.y + y * size / 16); };
        auto line = [&](float x, float y, float a, float b) { draw->AddLine(p(x, y), p(a, b), color, stroke); };
        auto box = [&](float x, float y, float a, float b) { draw->AddRect(p(x, y), p(a, b), color, 1, 0, stroke); };
        switch (icon)
        {
        case Icon::Undo:
        case Icon::Redo: {
            const bool redo = icon == Icon::Redo;
            auto x = [redo](float v) { return redo ? 16 - v : v; };
            line(x(6), 2, x(2), 6);
            line(x(2), 6, x(6), 10);
            draw->AddBezierCubic(p(x(2), 6), p(x(10), 6), p(x(14), 5), p(x(14), 13), color, stroke);
            break;
        }
        case Icon::Save:
            box(2, 2, 14, 14);
            box(5, 9, 11, 14);
            line(5, 2, 5, 6);
            line(5, 6, 11, 6);
            line(11, 6, 11, 2);
            break;
        case Icon::Play:
            draw->AddTriangleFilled(p(4, 2), p(14, 8), p(4, 14), color);
            break;
        case Icon::Stop:
            draw->AddRectFilled(p(3, 3), p(13, 13), color, 1);
            break;
        case Icon::Pause:
            draw->AddRectFilled(p(3, 2), p(6, 14), color);
            draw->AddRectFilled(p(10, 2), p(13, 14), color);
            break;
        case Icon::Launch:
            line(7, 3, 2, 3);
            line(2, 3, 2, 14);
            line(2, 14, 13, 14);
            line(13, 14, 13, 9);
            line(7, 9, 14, 2);
            line(9, 2, 14, 2);
            line(14, 2, 14, 7);
            break;
        case Icon::Box:
        case Icon::Package:
            line(2, 5, 8, 2);
            line(8, 2, 14, 5);
            line(14, 5, 8, 8);
            line(8, 8, 2, 5);
            line(2, 5, 2, 12);
            line(2, 12, 8, 15);
            line(8, 15, 14, 12);
            line(14, 12, 14, 5);
            line(8, 8, 8, 15);
            if (icon == Icon::Package)
                line(5, 3.5f, 11, 6.5f);
            break;
        case Icon::Reload:
            draw->PathArcTo(p(8, 8), size * .35f, .18f, 5.71f, 32);
            draw->PathStroke(color, 0, stroke);
            line(9, 5.5f, 13.5f, 5.5f);
            line(13.5f, 5.5f, 13.5f, 1);
            break;
        case Icon::Windows:
            box(1, 2, 15, 14);
            line(9, 2, 9, 14);
            line(9, 8, 15, 8);
            break;
        case Icon::Grid:
            box(2, 2, 14, 14);
            for (float v : {6.f, 10.f})
            {
                line(v, 2, v, 14);
                line(2, v, 14, v);
            }
            break;
        case Icon::Vertex:
            box(4, 4, 12, 12);
            for (float x : {4.f, 12.f})
                for (float y : {4.f, 12.f})
                    draw->AddCircleFilled(p(x, y), size * .12f, color);
            break;
        case Icon::Snap:
            draw->PathArcTo(p(8, 9), size * .31f, 0, 3.141593f);
            draw->PathStroke(color, 0, stroke);
            for (float x : {3.f, 13.f})
            {
                line(x, 2, x, 9);
                line(x - 1, 5, x + 1, 5);
            }
            break;
        case Icon::Clear:
            line(4, 4, 12, 12);
            line(12, 4, 4, 12);
            break;
        case Icon::Stats:
            line(2, 13, 2, 8);
            line(6, 13, 6, 3);
            line(10, 13, 10, 6);
            line(14, 13, 14, 1);
            break;
        }
        if (!compact)
            draw->AddText(ImVec2(origin.x + size + gap, origin.y), color, label);
        if ((compact || hint) &&
            ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", hint ? hint : label);
        return clicked;
    }

    inline void ToolDivider()
    {
        ImGui::SameLine();
        const auto pos = ImGui::GetCursorScreenPos();
        const float height = ImGui::GetFrameHeight();
        ImGui::GetWindowDrawList()->AddLine({pos.x, pos.y + 3}, {pos.x, pos.y + height - 3},
                                            ImGui::GetColorU32(ImGuiCol_Separator));
        ImGui::Dummy(ImVec2(1, height));
        ImGui::SameLine();
    }
} // namespace Canis::EditorUI
