#include "GraphicsBackend.hpp"
#include <Canis/EditorPanelMaximizer.hpp>
#include <Canis/VfxGraph.hpp>
#if CANIS_EDITOR
#ifdef CANIS_WEBGPU_PREVIEW
#include "ParticlePreview.hpp"
#endif
#include <Canis/External/tinygltf/json.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/ShaderGraphGraphEditor.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <imgui_stdlib.h>

namespace Canis {
namespace GE = CanisGraphEditor;
namespace ui = ImGui;
using J = nlohmann::json;
using std::string;
struct VfxEditor::State : GE::Delegate {
    J clipboard = J::array();
    J doc, schema = J::parse(VfxControls());
    VfxSystem sim;
    GE::ViewState view;
    GE::FitOnScreen fit = GE::Fit_AllNodes;
    std::vector<GE::Link> links;
    std::vector<J> undo, redo;
    size_t selected = 0;
    string error, param;
    bool playing = true;
    float yaw = .3f, pitch = .12f, distance = 7, speed = 1;
    VfxPreview target;
#ifdef CANIS_WEBGPU_PREVIEW
    WebGPU::ParticlePreview gpu;
    bool useWebGPU = WebGPU::editorActive(), renderedWebGPU = false;
    string previewError;
#endif
    float sun = -.8f;
    bool warmup = true;
    string uniqueName() {
        for (int i = 1;; i++) {
            string name = "Layer " + std::to_string(i);
            if (std::none_of(nodes().begin(), nodes().end(),
                             [&](const J &n) { return n.at("name") == name; }))
                return name;
        }
    }
    J &nodes() { return doc["emitters"]; }
    // The final canvas node represents the system clock and manual triggers.
    // It is never serialized as an emitter or included in simulation indices.
    std::vector<ImVec2> positions;
    bool systemSelected = false;
    J live;
    string tooltip;
    bool AllowedLink(size_t to, size_t from) override {
        return to < nodes().size() && (from == nodes().size() || from < to);
    }
    void SelectNode(size_t i, bool on) override {
        if (on) {
            systemSelected = i == nodes().size();
            if (!systemSelected)
                selected = i;
        }
    }
    void MoveSelectedNodes(ImVec2 delta) override {
        if (systemSelected)
            return;
        auto p = positions[selected];
        nodes()[selected]["editorPosition"] = {p.x + delta.x, p.y + delta.y};
    }
    const char *outputs[5] = {"birth", "death", "collision", "trail", "arrival"};
    const char *inputs[1] = {"spawn"};
    const char *triggers[2] = {"Timeline", "Manual"};
    void AddLink(size_t a, size_t slot, size_t b, size_t) override {
        if (!AllowedLink(b, a))
            return;
        if (a == nodes().size()) {
            disconnect(nodes()[b]);
            if (slot == 1)
                nodes()[b]["event"] = "manual";
        } else if (slot < 5) {
            nodes()[b]["source"] = nodes()[a]["name"];
            nodes()[b]["event"] = outputs[slot];
        }
        fit = GE::Fit_AllNodes;
        selected = b;
        systemSelected = false;
    }
    void disconnect(J &n) {
        fit = GE::Fit_AllNodes;
        n.erase("source");
        n.erase("event");
    }
    // Every layer has exactly one trigger. Keep its old trigger during a
    // drag so cancelling does not restart playback or move the target.
    void DelLink(size_t) override {}
    void RightClick(size_t i, size_t, size_t) override {
        if (i <= nodes().size())
            SelectNode(i, true);
    }
    void SelectLink(size_t i) override { SelectNode(links.at(i).mOutputNodeIndex, true); }
    bool IsLinkSelected(size_t i) const override {
        return !systemSelected && links.at(i).mOutputNodeIndex == selected;
    }
    const size_t GetTemplateCount() override { return 2; }
    const GE::Template GetTemplate(size_t i) override {
        if (i == 1)
            return {IM_COL32(39, 139, 119, 255),
                    0xff39291e,
                    0xff473425,
                    0,
                    nullptr,
                    nullptr,
                    2,
                    triggers,
                    nullptr};
        return {IM_COL32(44, 104, 153, 255), 0xff39291e, 0xff473425, 1, inputs, nullptr, 5, outputs, nullptr};
    }
    const size_t GetNodeCount() override { return nodes().size() + 1; }
    const GE::Node GetNode(size_t i) override {
        auto p = positions[i];
        if (i == nodes().size())
            return {"System", 1, {p, {p.x + 141, p.y + 115}}, systemSelected};
        return {nodes()[i]["name"].get_ref<const string &>().c_str(),
                0,
                {p, {p.x + 245, p.y + 131}},
                !systemSelected && selected == i};
    }
    const char *GetNodeTitleTooltip(size_t i) override {
        if (i == nodes().size())
            return "Timeline runs automatically. Manual waits for Trigger.";
        auto &n = nodes()[i];
        tooltip = triggerLabel(n) + "  >  " + n.at("name").get<string>() + "\n";
        tooltip += n.value("shape", "point");
        if (n.contains("modules"))
            for (auto &m : n["modules"])
                if (m.value("enabled", true))
                    tooltip += "  >  " + m.at("op").get<string>();
        tooltip += "  >  " + n.value("renderer", "glow");
        return tooltip.c_str();
    }
    const size_t GetLinkCount() override { return links.size(); }
    const GE::Link GetLink(size_t i) override { return links.at(i); }
    void CustomDraw(ImDrawList *d, ImRect r, size_t i, float z) override {
        if (i == nodes().size() || z < .3f)
            return;
        auto &n = nodes()[i];
        float y = r.Min.y + 8 * z;
        auto line = [&](string text, ImU32 color) {
            d->AddText(ui::GetFont(), 16 * z, {r.Min.x + 10 * z, y}, color, text.c_str());
            y += 24 * z;
        };
        line(n.value("shape", "point"), 0xffefe6db);
        line(n.value("renderer", "glow"), 0xffdaa6ed);
        line(n.value("enabled", true) ? std::to_string(live.value(n["name"].get<string>(), 0)) + " live"
                                      : "Disabled",
             0xffb3e583);
    }
    string triggerLabel(const J &n) {
        string event = n.value("event", "");
        if (event.empty())
            return "Timeline";
        if (event == "manual")
            return "Manual";
        return n.value("source", "") + " / " + event;
    }
    void canvas() {
        links.clear();
        const auto count = nodes().size();
        positions.resize(count + 1);
        std::vector<size_t> depth(count), rows(count), heights(count);
        for (size_t i = 0; i < count; ++i) {
            auto &n = nodes()[i];
            size_t from = count, slot = n.value("event", "") == "manual" ? 1 : 0;
            for (size_t k = 0; k < i; ++k)
                if (n.value("source", "") == nodes()[k]["name"]) {
                    from = k;
                    depth[i] = depth[k] + 1;
                    for (size_t j = 0; j < 5; ++j)
                        if (n.value("event", "") == outputs[j])
                            slot = j;
                    break;
                }
            rows[i] = heights[depth[i]]++;
            links.push_back({from, slot, i, 0});
        }
        float left = 0;
        for (size_t i = 0; i < count; ++i) {
            auto &n = nodes()[i];
            positions[i] = {float(depth[i]) * 351, (float(rows[i]) - .5f * (heights[depth[i]] - 1)) * 169};
            if (n.contains("editorPosition"))
                positions[i] = {n["editorPosition"][0].get<float>(), n["editorPosition"][1].get<float>()};
            left = std::min(left, positions[i].x);
        }
        positions[count] = {left - 245, 8};
        GE::Options options;
        options.mAllowQuadSelection = false;
        options.mDrawIONameInsideNode = true;
        options.mDrawIONameOnHover = false;
        options.mLinksSelectable = true;
        options.mDrawLinkArrows = true;
        if (count <= 5)
            options.mMinimap = {{0, 0}, {0, 0}};
        options.mLineThickness = 2.25f;
        options.mBackgroundColor = IM_COL32(23, 31, 44, 255);
        options.mSelectedNodeBorderColor = IM_COL32(84, 222, 198, 255);
        options.mDefaultSlotColor = IM_COL32(144, 195, 220, 255);
        GE::Show(*this, options, view, true, &fit);
    }
    void preview(ImVec2 size) {
#ifdef CANIS_WEBGPU_PREVIEW
        renderedWebGPU = false;
#endif
        int w = int(size.x), h = int(size.y);
        if (w < 2 || h < 2)
            return;
        Vector3 focus(0, sim.NeedsDepth() ? 1.08f : 1.5f, 0);
        focus *= sim.PreviewScale();
        auto eye = focus + distance * sim.PreviewScale() * Vector3(sin(yaw) * cos(pitch), sin(pitch), cos(yaw) * cos(pitch));
        auto projection = glm::perspective(.75f, float(w) / h, .03f, 200.f);
        auto camera = glm::lookAt(eye, focus, Vector3(0, 1, 0));
        uintptr_t texture = 0;
#ifdef CANIS_WEBGPU_PREVIEW
        if (useWebGPU && previewError.empty()) {
            try {
                texture = gpu.render(sim, projection, camera, sun, 1.f, w, h);
                renderedWebGPU = texture != 0;
                if (!texture)
                    previewError = "WebGPU preview unavailable";
            } catch (const std::exception &e) {
                previewError = e.what();
            }
        }
#endif
        if (texture)
            ui::Image((ImTextureID)(uintptr_t)texture, size);
#ifdef CANIS_WEBGPU_PREVIEW
        else if (GraphicsBackend::webGPUOnly) {
            ui::TextWrapped("%s", previewError.c_str());
        }
#endif
        else {
            texture = target.Render(sim, w, h, projection, camera, sun);
            ui::Image((ImTextureID)(uintptr_t)texture, size, {0, 1}, {1, 0});
        }
        if (ui::IsItemHovered()) {
            auto &io = ui::GetIO();
            if (ui::IsMouseDown(0)) {
                yaw -= io.MouseDelta.x * .01f;
                pitch = std::clamp(pitch + io.MouseDelta.y * .01f, -1.5f, 1.5f);
            }
            distance = std::clamp(distance * expf(-.13f * io.MouseWheel), .25f, 120.f);
        }
    }
    void scalar(J &n, string key, const J &spec) {
        ui::PushID(key.c_str());
        auto v = n.value(key, J(spec.at("default")));
        float lo = spec["min"], hi = spec["max"];
        if (v.is_string()) {
            if (ui::Button(v.get<string>().c_str()))
                n[key] = doc["parameters"].at(v.get<string>().substr(1));
            ui::SameLine();
            ui::TextUnformatted(key.c_str());
        } else {
            float f = v;
            if (ui::DragFloat(key.c_str(), &f, std::min(.2f, (hi - lo) * .003f), lo, hi, "%.3f",
                              ImGuiSliderFlags_AlwaysClamp))
                n[key] = f;
            if (ui::BeginPopupContextItem()) {
                ui::TextDisabled("Bind parameter");
                for (auto &[k, val] : doc["parameters"].items())
                    if (val >= lo && val <= hi && ui::MenuItem(k.c_str()))
                        n[key] = "$" + k;
                ui::EndPopup();
            }
        }
        ui::PopID();
    }
    void curve(J &n, bool color) {
        string key = color ? "gradient" : "sizeCurve";
        ui::PushID(key.c_str());
        if (!n.contains(key)) {
            if (ui::Button(color ? "Add gradient" : "Add size curve")) {
                n[key] = J::array();
                for (int i = 0; i < 3; ++i) {
                    J point = J::array({.5 * i});
                    if (color) {
                        const char *names[] = {"startColor", "midColor", "endColor"};
                        J defaults = J::parse("[[1,0.9,0.32,1],[1,0.27,0.05,0.86],[0.7,0.04,0.01,0]]");
                        for (auto &x : n.value(names[i], J(defaults[i])))
                            point.push_back(x);
                    } else {
                        const char *names[] = {"size", "midSize", "endSize"};
                        auto v = n.value(names[i], J(schema["fields"][names[i]]["default"]));
                        if (v.is_string())
                            v = doc["parameters"][v.get<string>().substr(1)];
                        point.push_back(v);
                    }
                    n[key].push_back(point);
                }
            }
            ui::PopID();
            return;
        }
        auto &keys = n[key];
        ui::SeparatorText(color ? "Color over life" : "Size over life");
        auto dl = ui::GetWindowDrawList();
        auto p = ui::GetCursorScreenPos();
        float w = std::max(1.f, ui::GetContentRegionAvail().x), h = color ? 28 : 68;
        float peak = .001f;
        if (!color)
            for (auto &k : keys)
                peak = std::max(peak, k[1].get<float>());
        dl->AddRectFilled(p, {p.x + w, p.y + h}, 0xff19120d);
        for (size_t i = 1; i < keys.size(); ++i) {
            auto &a = keys[i - 1];
            auto &b = keys[i];
            float x = p.x + w * a[0].get<float>(), y = p.x + w * b[0].get<float>();
            if (color) {
                auto col = [](const J &k) {
                    return ui::ColorConvertFloat4ToU32({k[1], k[2], k[3], k[4]});
                };
                dl->AddRectFilledMultiColor({x, p.y}, {y, p.y + h}, col(a), col(b), col(b), col(a));
            } else
                dl->AddLine({x, p.y + h - h * a[1].get<float>() / peak},
                            {y, p.y + h - h * b[1].get<float>() / peak}, 0xffffc276, 2);
        }
        ui::Dummy({w, h});
        for (size_t i = 0; i < keys.size(); ++i) {
            auto &k = keys[i];
            ui::PushID(int(i));
            if (i && i + 1 < keys.size()) {
                float t = k[0];
                ui::SetNextItemWidth(60);
                if (ui::DragFloat("##t", &t, .002f, 0, 1, "%.3f") && t > keys[i - 1][0].get<float>() &&
                    t < keys[i + 1][0].get<float>())
                    k[0] = t;
            } else
                ui::Text("%.2f   ", k[0].get<float>());
            ui::SameLine();
            ui::SetNextItemWidth(-66);
            if (color) {
                float v[] = {k[1], k[2], k[3], k[4]};
                if (ui::ColorEdit4("##rgba", v,
                                   ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_AlphaBar))
                    for (int j = 0; j < 4; ++j)
                        k[j + 1] = v[j];
            } else {
                float v = k[1];
                if (ui::DragFloat("##size", &v, .001f, 0, 5))
                    k[1] = v;
            }
            bool add = false, remove = false;
            if (i + 1 < keys.size() && keys.size() < 16) {
                ui::SameLine();
                add = ui::SmallButton("+");
            }
            if (i && i + 1 < keys.size()) {
                ui::SameLine();
                remove = ui::SmallButton("X");
            }
            ui::PopID();
            if (add) {
                J mid = k;
                for (size_t j = 0; j < k.size(); ++j)
                    mid[j] = (k[j].get<float>() + keys[i + 1][j].get<float>()) * .5f;
                keys.insert(keys.begin() + i + 1, mid);
                break;
            }
            if (remove) {
                keys.erase(keys.begin() + i);
                break;
            }
        }
        if (ui::SmallButton("Use three defaults"))
            n.erase(key);
        ui::PopID();
    }
    void inspector() {
        if (systemSelected) {
            ui::SeparatorText("System triggers");
            ui::TextWrapped("Timeline starts layers automatically using their rate, "
                            "burst and delay. Manual layers wait for Trigger.");
            ui::TextWrapped("Drag a trigger to a spawn pin, or pick a layer below to "
                            "edit its settings.");
            for (size_t i = 0; i < nodes().size(); ++i) {
                auto &item = nodes()[i];
                if (ui::Selectable(item.at("name").get_ref<const string &>().c_str()))
                    SelectNode(i, true);
                ui::TextDisabled("  %s", triggerLabel(item).c_str());
            }
            return;
        }
        auto &a = nodes();
        auto &n = a[selected];
        ui::PushItemWidth(-125);
        if (ui::CollapsingHeader("System parameters")) {
            bool compute = doc.value("compute", false);
            if (ui::Checkbox("GPU motion", &compute))
                doc["compute"] = compute;
            ui::SetItemTooltip("OpenGL 4.3, one emitter, no ribbon, flock, collision or kill modules. Other "
                               "graphs run on CPU.");
            float framing = doc.value("previewScale", 1.f);
            if (ui::DragFloat("Preview scale", &framing, .02f, .25f, 8.f))
                doc["previewScale"] = framing;
            for (auto k : {"seed", "capacity"}) {
                int v = doc[k];
                if (ui::DragInt(k, &v, 1, 1, k == string("seed") ? 10000000 : 32768, "%d",
                                ImGuiSliderFlags_AlwaysClamp))
                    doc[k] = v;
            }
            for (auto &[k, v] : doc["parameters"].items()) {
                float f = v;
                if (ui::DragFloat(k.c_str(), &f, .02f))
                    v = f;
            }
            ui::InputTextWithHint("##param", "Parameter name", &param);
            ui::SameLine();
            if (ui::Button("Add") && !param.empty() && !doc["parameters"].contains(param)) {
                doc["parameters"][param] = 1.;
                param.clear();
            }
            ui::TextWrapped("Right-click a number to bind. Click a binding to detach.");
        }
        string name = n["name"];
        if (ui::InputText("Emitter", &name, ImGuiInputTextFlags_EnterReturnsTrue) && !name.empty()) {
            for (auto &other : a)
                if (other.value("source", "") == n["name"])
                    other["source"] = name;
            n["name"] = name;
        }
        auto flag = [](J &j, const char *k) {
            bool on = j.value(k, true);
            if (ui::Checkbox(k, &on))
                j[k] = on;
        };
        flag(n, "enabled");
        ui::SameLine();
        flag(n, "loop");
        ui::SameLine();
        if (ui::Button("Trigger"))
            sim.Trigger(n["name"]);
        if (ui::Button("Duplicate") && a.size() < 32) {
            J copy = n;
            copy.erase("editorPosition");
            copy["name"] = uniqueName();
            a.push_back(copy);
            selected = a.size() - 1;
            fit = GE::Fit_AllNodes;
            ui::PopItemWidth();
            return;
        }
        ui::SameLine();
        if (ui::Button("Remove") && a.size() > 1) {
            for (auto &other : a)
                if (other.value("source", "") == n["name"])
                    disconnect(other);
            a.erase(a.begin() + selected);
            selected = 0;
            fit = GE::Fit_AllNodes;
            ui::PopItemWidth();
            return;
        }
        auto combo = [&](const char *k, const char *def, const char *list) {
            if (ui::BeginCombo(k, n.value(k, def).c_str())) {
                for (string s : schema[list])
                    if (ui::Selectable(s.c_str()))
                        n[k] = s;
                ui::EndCombo();
            }
        };
        auto fields = [&](std::initializer_list<const char *> keys) {
            for (auto k : keys)
                scalar(n, k, schema["fields"][k]);
        };
        if (ui::CollapsingHeader("Spawn", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ui::BeginCombo("Trigger", triggerLabel(n).c_str())) {
                if (ui::Selectable("Timeline"))
                    disconnect(n);
                if (ui::Selectable("Manual")) {
                    disconnect(n);
                    n["event"] = "manual";
                }
                for (size_t i = 0; i < selected; i++)
                    for (size_t k = 0; k < 5; k++)
                        if (ui::Selectable((a[i]["name"].get<string>() + " / " + outputs[k]).c_str()))
                            AddLink(i, k, selected, 0);
                ui::EndCombo();
            }
            if (n.value("event", "").empty())
                fields({"rate", "burst", "delay", "duration"});
            fields({"eventCount", "inherit", "eventDelay"});
            if (n.value("event", "") == "trail") fields({"trailEvery"});
        }
        if (ui::CollapsingHeader("Initialize", ImGuiTreeNodeFlags_DefaultOpen)) {
            combo("shape", "point", "shapes");
            if (n.value("shape", "") == "surface") {
                if (!n.contains("surface"))
                    n["surface"] = J::parse("[[-1,0,-1],[1,0,-1],[1,0,1],[-1,0,-1],[1,0,1],[-1,0,1]]");
                ui::Text("%zu surface triangles", n["surface"].size() / 3);
            }
            for (auto k : {"offset", "direction"}) {
                auto v = n.value(k, std::vector<float>{0, k == string("offset") ? 0.f : 1.f, 0});
                if (ui::DragFloat3(k, v.data(), .01f))
                    n[k] = v;
            }
            fields({"radius", "speed", "spread", "lifetime"});
            if (n.value("shape", "") == "ring")
                fields({"ringTilt", "ringStep", "phase", "radialSpeed", "tangentSpeed"});
        }
        if (ui::CollapsingHeader("Update stack", ImGuiTreeNodeFlags_DefaultOpen)) {
            if (!n.contains("modules"))
                n["modules"] = J::array();
            auto &stack = n["modules"];
            if (ui::SmallButton("Copy stack"))
                clipboard = stack;
            if (!clipboard.empty()) {
                ui::SameLine();
                if (ui::SmallButton("Paste stack"))
                    stack = clipboard;
            }
            for (size_t i = 0; i < stack.size(); i++) {
                auto &m = stack[i];
                ui::PushID(int(i));
                string op = m["op"];
                bool open = ui::TreeNode(op.c_str());
                ui::SameLine();
                flag(m, "enabled");
                ui::SameLine();
                int move = 0;
                if (ui::SmallButton("^") && i)
                    move = -1;
                ui::SameLine();
                if (ui::SmallButton("v") && i + 1 < stack.size())
                    move = 1;
                ui::SameLine();
                bool remove = ui::SmallButton("X");
                if (open) {
                    if (op == "debris")
                        ui::TextWrapped("Collide with debris and moving basalt in this system. Add bounce for a floor.");
                    for (auto &[k, s] : schema["modules"][op].items())
                        scalar(m, k, s);
                    ui::TreePop();
                }
                ui::PopID();
                if (remove) {
                    stack.erase(stack.begin() + i);
                    break;
                }
                if (move) {
                    std::swap(stack[i], stack[i + move]);
                    break;
                }
            }
            if (stack.size() < 24 && ui::BeginCombo("##add", "Add module")) {
                for (auto &[k, s] : schema["modules"].items())
                    if (ui::Selectable(k.c_str()))
                        stack.push_back({{"op", k}});
                ui::EndCombo();
            }
        }
        if (ui::CollapsingHeader("Output", ImGuiTreeNodeFlags_DefaultOpen)) {
            combo("renderer", "glow", "renderers");
            string renderer = n.value("renderer", "glow");
            if (renderer == "beam") {
                combo("blend", "additive", "blends");
                fields({"beamLength", "activation", "riseTime", "fallTime", "tipRatio",
                        "coreWidth", "corePower", "fringeWidth", "fringePower", "sweepTime", "sweepOpacity"});
                ui::TextWrapped("Direction aims the beam. Size sets diameter. Activation extends along its "
                                "axis. Rise and fall are seconds from birth and before death. Core and "
                                "fringe widths are fractions or multiples of the diameter. Sweep time "
                                "retains both moving endpoints in world space for up to 150 ms.");
            } else if (renderer == "bolt") {
                fields({"boltLength", "jaggedness", "forks", "flow", "rotation", "spin", "ringAlignment"});
                ui::TextWrapped("Direction aims the strike. Flow sets flashes per second. Size controls thickness.");
            } else if (renderer == "ice") {
                fields({"aspect", "lean", "rotation", "ringAlignment", "transmission", "ior", "shadow"});
            } else if (renderer == "gel" || renderer == "wave") {
                fields({"aspect", "wobble", "flow", "transmission", "ior", "shadow"});
                ui::TextWrapped("Transmission lets the background show through. IOR controls bending. Set it to 1 for a straight view.");
            } else if (renderer == "basalt") {
                fields({"aspect", "lean", "heat", "flow", "spill", "shadow", "distortion"});
                ui::TextWrapped("Distortion bends the view above hot rock. Shadow follows the directional light.");
            } else if (renderer == "volume") {
                fields({"density", "noiseScale", "steps", "anisotropy"});
                ui::TextWrapped("Light scatters inside the particle. More steps improve quality and cost more GPU time.");
            } else if (renderer == "decal") {
                fields({"projectionDepth", "normalCutoff", "aspect", "rotation", "spin", "dripLength", "dripSpeed"});
                ui::TextWrapped("Projects down local Y or onto the struck room wall. Drip length and speed apply to wall hits.");
            } else
                combo("blend", "additive", "blends");
            if (n.value("renderer", "") == "ribbon")
                fields({"trailSamples"});
            if (n.contains("sprite")) {
                ui::TextDisabled("Embedded sprite   64 x 64");
                if (ui::Button("Remove sprite"))
                    n.erase("sprite");
            }
            if (renderer != "decal" && renderer != "volume" && renderer != "gel" && renderer != "basalt" &&
                renderer != "wave" && renderer != "ice" && renderer != "bolt" && renderer != "beam")
                fields({"softness", "stretch"});
            if (n.value("renderer", "") == "quad")
                fields({"rotation", "spin", "pivotX", "pivotY", "aspect", "ringAlignment"});
            curve(n, false);
            if (!n.contains("sizeCurve"))
                fields({"size", "midSize", "endSize"});
            curve(n, true);
            if (!n.contains("gradient"))
                for (auto k : {"startColor", "midColor", "endColor"}) {
                    auto v = n.value(k, k == string("startColor") ? std::vector<float>{1, .9, .32, 1}
                                        : k == string("midColor") ? std::vector<float>{1, .27, .05, .86}
                                                                  : std::vector<float>{.7, .04, .01, 0});
                    if (ui::ColorEdit4(k, v.data(), ImGuiColorEditFlags_Float))
                        n[k] = v;
                }
        }
        ui::PopItemWidth();
    }
};
struct VfxPreview::Native {
#ifdef CANIS_WEBGPU_PREVIEW
    WebGPU::ParticlePreview gpu;
#endif
};
uintptr_t VfxPreview::RenderNative(const VfxSystem &sim, int w, int h, const Matrix4 &projection,
                                   const Matrix4 &view, float angle, float intensity) {
#ifdef CANIS_WEBGPU_PREVIEW
    if (!WebGPU::editorActive() || w<1 || h<1 || w>8192 || h>8192) return 0;
    if (!native) native=std::make_shared<Native>();
    return native->gpu.render(sim,projection,view,angle,intensity,w,h);
#else
    return 0;
#endif
}

VfxEditor::VfxEditor() : data(std::make_unique<State>()) { Open(VfxPreset("Aurora")); }
VfxEditor::~VfxEditor() = default;
bool VfxEditor::SetWebGPUPreview(bool enabled) {
#ifdef CANIS_WEBGPU_PREVIEW
    data->useWebGPU = enabled;
    data->previewError.clear();
    return true;
#else
    return !enabled;
#endif
}
bool VfxEditor::LastPreviewUsedWebGPU() const {
#ifdef CANIS_WEBGPU_PREVIEW
    return data->renderedWebGPU;
#else
    return false;
#endif
}
void VfxEditor::Open(const string &text) {
#ifdef CANIS_WEBGPU_PREVIEW
    data->previewError.clear();
#endif
    auto &s = *data;
    s.sim.Load(text);
    s.warmup = true;
    s.playing = true;
    s.sun = -.8f;
    s.pitch = s.sim.NeedsDepth() ? .44f : .12f;
    s.yaw = .3f;
    s.distance = 7;
    s.doc = J::parse(text);
    if (!s.doc.contains("parameters"))
        s.doc["parameters"] = J::object();
    s.systemSelected = false;
    s.selected = 0;
    s.fit = GE::Fit_AllNodes;
    s.undo.clear();
    s.redo.clear();
    s.error.clear();
}
void VfxEditor::Replace(const string &text) {
    auto &s = *data;
    auto next = J::parse(text);
    if (!next.contains("parameters"))
        next["parameters"] = J::object();
    s.sim.Load(next.dump());
    if (s.undo.size() >= 100)
        s.undo.erase(s.undo.begin());
    s.undo.push_back(s.doc);
    s.redo.clear();
    s.doc = std::move(next);
    s.systemSelected = false;
    s.selected = 0;
    s.fit = GE::Fit_AllNodes;
    s.error.clear();
}
string VfxEditor::Document() const { return data->doc.dump(2); }
void VfxEditor::InspectorPreview(float size) {
    auto &s = *data;
    if (s.warmup) {
        // Preserve the wind-up on first selection of a traveling attack.
        bool attack = false;
        for (const auto &e : s.nodes())
            if (e.contains("modules"))
                for (const auto &block : e["modules"])
                    attack |= block.value("op", "") == "travel" && block.value("enabled", true);
        if (!attack) s.sim.Advance(.85f);
        s.warmup = false;
    }
    if (s.playing)
        s.sim.Advance(std::min(.1f, ui::GetIO().DeltaTime));
    s.preview({size, size});
    ui::SetItemTooltip("Drag to orbit, scroll to zoom");
    if (ui::Button(s.playing ? "Pause" : "Play"))
        s.playing = !s.playing;
    ui::SameLine();
    if (ui::Button("Restart")) {
        s.sim.Restart();
        s.playing = true;
    }
    ui::SameLine();
    ui::TextDisabled("%d live", J::parse(s.sim.Stats()).at("live").get<int>());
    if (s.sim.NeedsDepth()) {
        ui::SetNextItemWidth(-1);
        ui::SliderAngle("##sun", &s.sun, -180, 180, "Light %.0f deg");
    }
}
void VfxEditor::Draw() {
    auto &s = *data;
    J before = s.doc;
    bool history = false;
    if (ui::Button("Presets"))
        ui::OpenPopup("Templates");
    if (ui::BeginPopup("Templates")) {
        for (string k : s.schema["presets"])
            if (ui::Selectable(k.c_str())) {
                s.doc = J::parse(VfxPreset(k));
                s.systemSelected = false;
                s.selected = 0;
                s.fit = GE::Fit_AllNodes;
            }
        ui::EndPopup();
    }
    auto restore = [&](const char *label, auto &a, auto &b) {
        ui::SameLine();
        ui::BeginDisabled(a.empty());
        if (ui::Button(label)) {
            b.push_back(s.doc);
            s.doc = a.back();
            a.pop_back();
            s.systemSelected = false;
            s.selected = 0;
            s.fit = GE::Fit_AllNodes;
            history = true;
        }
        ui::EndDisabled();
    };
    restore("Undo", s.undo, s.redo);
    restore("Redo", s.redo, s.undo);
    ui::SameLine();
    if (ui::Button("Frame all"))
        s.fit = GE::Fit_AllNodes;
    ui::SameLine();
    if (ui::Button(s.playing ? "Pause" : "Play"))
        s.playing = !s.playing;
    ui::SameLine();
    if (ui::Button("Restart"))
        s.sim.Restart();
    ui::SameLine();
    if (ui::Button("Step")) {
        s.playing = false;
        s.sim.Advance(1.f / 60);
    }
    ui::SameLine();
    ui::SetNextItemWidth(90);
    ui::SliderFloat("##speed", &s.speed, .05, 3, "%.2fx");
    double start = SDL_GetTicksNS();
    if (s.playing)
        s.sim.Advance(std::min(.1f, ui::GetIO().DeltaTime) * s.speed);
    double ms = (SDL_GetTicksNS() - start) * 1e-6;
    auto stats = J::parse(s.sim.Stats());
    ui::SameLine();
    ui::Text("%d live   %d events   %d dropped", stats["live"].get<int>(), stats["events"].get<int>(),
             stats["dropped"].get<int>());
    ui::SameLine();
    ui::TextDisabled("%.2f ms %s", ms, stats["backend"].get<string>().c_str());
    if (ui::IsItemHovered()) {
        ui::BeginTooltip();
        for (auto &[name, count] : stats["emitters"].items())
            ui::Text("%s   %d", name.c_str(), count.get<int>());
        ui::EndTooltip();
    }
    if (!s.error.empty())
        ui::TextWrapped("%s", s.error.c_str());
    auto size = ui::GetContentRegionAvail();
    ui::BeginChild("stage", {size.x * .34f, 0}, ImGuiChildFlags_Borders,
                   ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
#ifdef CANIS_WEBGPU_PREVIEW
    if (GraphicsBackend::webGPUOnly)
        s.useWebGPU = true;
    else if (ui::Checkbox("WebGPU preview", &s.useWebGPU))
        s.previewError.clear();
    if (!GraphicsBackend::webGPUOnly && s.useWebGPU && !s.previewError.empty())
        ui::TextWrapped("OpenGL active. %s", s.previewError.c_str());
#endif
    ui::TextDisabled("LIVE   /   Drag to orbit, scroll to zoom");
    float seconds = stats["ticks"].get<float>() / 60;
    ui::SetNextItemWidth(-1);
    if (ui::SliderFloat("##seek", &seconds, 0, 10, "%.2f s")) {
        s.playing = false;
        s.sim.Restart();
        s.sim.Advance(seconds);
    }
    if (s.sim.NeedsDepth()) {
        ui::SetNextItemWidth(-1);
        ui::SliderAngle("##sun", &s.sun, -180, 180, "Light %.0f deg");
    }
    s.preview(ui::GetContentRegionAvail());
    ui::EndChild();
    ui::SameLine();
    ui::BeginChild("network", {size.x * .37f, 0}, ImGuiChildFlags_Borders);
    ui::TextWrapped("Connect birth, death or collision to a later spawn pin. "
                    "Travel emits trail and arrival. Spiral uses a horizontal ring and emits trail.");
    if (ui::Button("+ Emitter") && s.nodes().size() < 32) {
        s.nodes().push_back({{"name", s.uniqueName()}, {"modules", J::array()}});
        s.systemSelected = false;
        s.selected = s.nodes().size() - 1;
        s.fit = GE::Fit_AllNodes;
    }
    ui::SameLine();
    if (ui::Button("Arrange")) {
        for (auto &n : s.nodes())
            n.erase("editorPosition");
        s.fit = GE::Fit_AllNodes;
    }
    if (!s.systemSelected) {
        auto &n = s.nodes()[s.selected];
        ui::TextWrapped("%s  >  %s", s.triggerLabel(n).c_str(),
                        n.at("name").get_ref<const string &>().c_str());
    } else {
        if (s.doc.contains("program"))
            ui::TextWrapped("This effect was made in Canis Assets and plays as its editor shows it. Changing an emitter here switches to the simpler emitters. Undo brings it back.");
        ui::TextUnformatted("System triggers");
    }
    s.live = std::move(stats["emitters"]);
    s.canvas();
    ui::EndChild();
    ui::SameLine();
    ui::BeginChild("properties", {}, ImGuiChildFlags_Borders);
    s.inspector();
    ui::EndChild();
    if (before != s.doc) {
        auto isLayout = [](J a, J b) {
            for (auto *j : {&a, &b})
                for (auto &n : (*j)["emitters"])
                    n.erase("editorPosition");
            return a == b;
        };

        try {
            if (!isLayout(before, s.doc)) {
                // A changed emitter would not show while the program plays.
                if (before.contains("program") && s.doc.contains("program") && before["program"] == s.doc["program"])
                    s.doc.erase("program");
                s.sim.Load(s.doc.dump());
                s.sim.Advance(std::min(1.25f, stats["ticks"].get<float>() / 60));
            }
            s.error.clear();
            if (!history) {
                if (s.undo.size() >= 100)
                    s.undo.erase(s.undo.begin());
                s.undo.push_back(before);
                s.redo.clear();
            }
        } catch (std::exception &e) {
            s.error = e.what();
            s.doc = before;
            s.systemSelected = false;
            s.selected = 0;
        }
    }
}
namespace {
bool visible = false;
VfxEditor &editor() {
    static VfxEditor v;
    return v;
}
string file, message;
} // namespace
void VfxGraphMenu() { ui::MenuItem("VFX Graph", nullptr, &visible); }
void OpenVfxGraph(const string &path) {
    visible = true;
    try {
        std::ifstream in(path);
        editor().Open(string(std::istreambuf_iterator<char>(in), {}));
        file = path;
        message.clear();
    } catch (std::exception &e) {
        message = e.what();
    }
}
void DrawVfxGraphWindow(EditorPanelMaximizer &panels) {
    static bool first = true;
    if (first) {
        first = false;
        if (const char *path = std::getenv("CANIS_VFX_OPEN"))
            OpenVfxGraph(path);
    }
    if (!visible)
        return;
    editor().Window(panels, visible, [] {
        static string name = "Effect";
        ui::SetNextItemWidth(180);
        ui::InputText("##name", &name);
        ui::SameLine();
        bool create = ui::Button("Save copy");
        ui::SameLine();
        if (create || (!file.empty() && ui::Button("Save"))) {
            try {
                string target = file;
                if (create) {
                    if (name.empty() ||
                        name.find_first_not_of(
                            "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
                            string::npos)
                        throw std::runtime_error("Use a name with letters, digits, _ or -");
                    std::filesystem::create_directories("assets/VFX");
                    target = "assets/VFX/" + name + ".vfxgraph";
                    if (std::filesystem::exists(target))
                        throw std::runtime_error("Name already exists");
                }
                auto tmp = target + ".tmp";
                if (std::filesystem::exists(tmp))
                    throw std::runtime_error("Temporary file exists");
                std::ofstream out(tmp);
                out << editor().Document();
                out.close();
                if (!out)
                    throw std::runtime_error("Write failed");
                std::filesystem::rename(tmp, target);
                file = target;
                message = "Saved";
            } catch (std::exception &e) {
                message = e.what();
            }
        }
        ui::SameLine();
        ui::Text("%s  %s", file.c_str(), message.c_str());
    });
}

void VfxEditor::Window(EditorPanelMaximizer &panels, bool &open, const std::function<void()> &commands) {
    ui::SetNextWindowSize({std::min(1180.f, ui::GetIO().DisplaySize.x - 30),
                           std::min(710.f, ui::GetIO().DisplaySize.y - 50)},
                          ImGuiCond_FirstUseEver);
    if (panels.Begin("VFX Graph", &open)) {
        if (commands)
            commands();
        Draw();
    }
    ui::End();
}
} // namespace Canis
#endif
