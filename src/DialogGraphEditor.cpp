#if CANIS_EDITOR
#include "DialogGraphEditor.hpp"
#include <Canis/DialogGraph.hpp>
#include <Canis/EditorPanelMaximizer.hpp>
#include <cstdlib>
#include <filesystem>
#include <imgui.h>
#include <imgui_stdlib.h>

namespace Canis {
namespace {
namespace ui = ImGui;
using std::string;
DialogGraph graph;
DialogSession preview;
bool open = false, dirty = false;
string path = "assets/conversation.dialoggraph", selected, message, loadedPath;
ImVec2 pan{12, 24};
void SelectNew() {
    unsigned i = 1;
    do {
        selected = "line_" + std::to_string(i++);
    } while (graph.nodes.count(selected));
    auto& node = graph.nodes[selected];
    node = {"Speaker", "New line", {}, 40 - pan.x + float(i % 4) * 25, 60 - pan.y + float(i % 4) * 20};
    if (graph.start.empty()) graph.start = selected;
    dirty = true;
}
void Canvas() {
    auto p = ui::GetCursorScreenPos();
    auto* dl = ui::GetWindowDrawList();
    auto pos = [&](const DialogNode& n) { return ImVec2(p.x + pan.x + n.x, p.y + pan.y + n.y); };
    if (ui::IsWindowHovered() && ui::IsMouseDragging(2)) {
        pan.x += ui::GetIO().MouseDelta.x;
        pan.y += ui::GetIO().MouseDelta.y;
    }
    for (auto& [id, n] : graph.nodes) {
        auto a = pos(n);
        int i = 0;
        for (const auto& c : n.choices) {
            float y = a.y + 67 + 22 * i++;
            if (!graph.nodes.count(c.target)) continue;
            auto b = pos(graph.nodes.at(c.target));
            ImU32 color = c.require.empty() && c.exclude.empty() ? IM_COL32(95, 196, 176, 245)
                                                                 : IM_COL32(244, 183, 92, 255);
            dl->AddBezierCubic({a.x + 216, y}, {a.x + 278, y}, {b.x - 62, b.y + 15}, {b.x, b.y + 15}, color,
                               2.5f);
            dl->AddTriangleFilled({b.x, b.y + 15}, {b.x - 9, b.y + 10}, {b.x - 9, b.y + 20}, color);
        }
    }
    for (auto& [id, n] : graph.nodes) {
        auto a = pos(n);
        float h = 61 + 22 * n.choices.size();
        ui::SetCursorScreenPos(a);
        ui::PushID(id.c_str());
        ui::InvisibleButton("node", {216, h});
        if (ui::IsItemClicked()) selected = id;
        if (ui::IsItemActive() && ui::IsMouseDragging(0)) {
            n.x += ui::GetIO().MouseDelta.x;
            n.y += ui::GetIO().MouseDelta.y;
            dirty = true;
        }
        ImVec2 end{a.x + 216, a.y + h};
        dl->AddRectFilled(a, end, IM_COL32(33, 43, 57, 255), 6);
        dl->AddRect(a, end, id == selected ? IM_COL32(109, 224, 195, 255) : IM_COL32(78, 97, 121, 255), 6);
        dl->PushClipRect(a, {end.x - 5, end.y}, true);
        dl->AddText({a.x + 8, a.y + 7}, IM_COL32(133, 222, 208, 255),
                    ((id == graph.start ? "START  " : "") + id + "   " + n.speaker).c_str());
        dl->AddText({a.x + 8, a.y + 32}, IM_COL32(220, 225, 230, 255), n.text.c_str());
        for (unsigned i = 0; i < n.choices.size(); i++)
            dl->AddText({a.x + 8, a.y + 58 + i * 22}, IM_COL32(246, 201, 131, 255),
                        n.choices[i].label.c_str());
        dl->PopClipRect();
        ui::PopID();
    }
}
void Inspector() {
    if (!graph.nodes.count(selected)) return;
    auto& n = graph.nodes.at(selected);
    ui::SeparatorText(selected.c_str());
    if (ui::Button("Set start")) {
        graph.start = selected;
        dirty = true;
    }
    ui::SameLine();
    if (ui::Button("Delete node")) ui::OpenPopup("Delete this node?");
    if (ui::BeginPopup("Delete this node?")) {
        ui::TextUnformatted("Also removes all incoming choices.");
        if (ui::Button("Confirm delete")) {
            ui::CloseCurrentPopup();
            ui::EndPopup();
            for (auto& [id, other] : graph.nodes)
                std::erase_if(other.choices, [](const auto& c) { return c.target == selected; });
            graph.nodes.erase(selected);
            selected = graph.nodes.empty() ? "" : graph.nodes.begin()->first;
            if (!graph.nodes.count(graph.start)) graph.start = selected;
            dirty = true;
            return;
        }
        ui::EndPopup();
    }
    dirty |= ui::InputText("Speaker", &n.speaker);
    dirty |= ui::InputTextMultiline("##line", &n.text, {-1, 74});
    if (ui::Button("+ Choice")) {
        n.choices.push_back({"Continue", graph.start, {}, {}, {}, {}});
        dirty = true;
    }
    for (unsigned i = 0; i < n.choices.size(); i++) {
        auto& c = n.choices[i];
        ui::PushID(int(i));
        ui::Separator();
        dirty |= ui::InputText("Label", &c.label);
        if (ui::BeginCombo("Target", c.target.c_str())) {
            for (auto& [id, node] : graph.nodes)
                if (ui::Selectable(id.c_str(), c.target == id)) {
                    c.target = id;
                    dirty = true;
                }
            ui::EndCombo();
        }
        if (ui::TreeNode("Conditions and events")) {
            dirty |= ui::InputText("Require", &c.require);
            dirty |= ui::InputText("Exclude", &c.exclude);
            dirty |= ui::InputText("Grant", &c.grant);
            dirty |= ui::InputText("Event", &c.event);
            ui::TreePop();
        }
        bool remove = ui::SmallButton("Remove choice");
        ui::PopID();
        if (remove) {
            n.choices.erase(n.choices.begin() + i);
            dirty = true;
            break;
        }
    }
}
} // namespace
void DialogGraphMenu() { ImGui::MenuItem("Dialog Graph", nullptr, &open); }
void OpenDialogGraph(const string& file) {
    open = true;
    if (dirty) {
        message = "Save or discard your edits before opening another graph.";
        return;
    }
    try {
        graph = DialogGraph::Load(file);
        path = file;
        loadedPath = file;
        selected = graph.start;
        preview = {};
        pan = {12, 24};
        message.clear();
    } catch (const std::exception& e) {
        message = e.what();
    }
}
void DrawDialogGraph(EditorPanelMaximizer& panels) {
    static bool first = true;
    if (first) {
        first = false;
        if (auto file = std::getenv("CANIS_DIALOG_OPEN")) OpenDialogGraph(file);
    }
    if (!open) return;

    ui::SetNextWindowSize({1160, 620}, ImGuiCond_FirstUseEver);
    if (panels.Begin("Dialog Graph", &open)) {
        ui::SetNextItemWidth(310);
        ui::InputText("##path", &path);
        ui::SameLine();
        if (ui::Button("Load")) OpenDialogGraph(path);
        ui::SameLine();
        if (ui::Button("+ Node")) SelectNew();
        ui::SameLine();
        try {
            if (ui::Button(dirty ? "Save *" : "Save")) {
                if (std::filesystem::exists(path) && path != loadedPath)
                    throw std::runtime_error(
                        "Load the existing file before editing it, or choose a new filename.");
                graph.Save(path);
                loadedPath = path;
                dirty = false;
                message = "Saved";
            }
            ui::SameLine();
            if (ui::Button("Play from start")) {
                preview.Start(graph);
                message.clear();
            }
        } catch (const std::exception& e) {
            message = e.what();
        }
        if (dirty) {
            ui::SameLine();
            if (ui::Button("Discard edits")) {
                try {
                    auto loaded = DialogGraph::Load(path);
                    graph = std::move(loaded);
                    selected = graph.start;
                    loadedPath = path;
                    preview = {};
                    dirty = false;
                    message.clear();
                } catch (const std::exception& e) {
                    message = e.what();
                }
            }
        }
        ui::TextDisabled("%s", message.empty()
                                   ? "Drag nodes to move. Middle-drag to pan. Gold links have conditions."
                                   : message.c_str());
        if (!preview.Finished()) {
            preview.Tick(ui::GetIO().DeltaTime);
            ui::TextWrapped("%s   %s", preview.Node().speaker.c_str(), preview.VisibleText().c_str());
            auto choices = preview.Choices();
            if (choices.empty() && ui::Button("Continue")) preview.Continue();
            for (unsigned i = 0; i < choices.size(); i++) {
                ui::PushID(int(i));
                if (ui::Button(choices[i].label.c_str())) message = preview.Choose(i);
                ui::PopID();
            }
        }
        float width = std::max(100.f, ui::GetContentRegionAvail().x - 318);
        if (ui::BeginChild("Nodes", {width, 0}, ImGuiChildFlags_Borders,
                           ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
            Canvas();
        ui::EndChild();
        ui::SameLine();
        if (ui::BeginChild("Line")) Inspector();
        ui::EndChild();
    }
    ui::End();
}
} // namespace Canis
#endif
