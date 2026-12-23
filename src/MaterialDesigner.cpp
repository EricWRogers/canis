#include <Canis/MaterialDesigner.hpp>
#if CANIS_EDITOR
#include <Canis/EditorPanelMaximizer.hpp>
#include <Canis/External/tinygltf/json.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/ShaderGraphGraphEditor.hpp>
#include <SDL3/SDL.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <future>
#include <imgui.h>
#include <imgui_stdlib.h>
#include <set>
#include <stb_image.h>
#include <vector>

namespace Canis {
namespace GE = CanisGraphEditor;
namespace ui = ImGui;
namespace fs = std::filesystem;
using J = nlohmann::json;
using std::string;
namespace {
const char *pins[] = {"a", "b", "mask"};
const char *channels[] = {"basecolor", "normal", "height",  "roughness",
                          "metallic",  "ao",     "opacity", "emissive"};
const char *titles[] = {"Lit sphere", "Base color", "Normal",   "Height",     "Roughness",    "Metallic",
                        "Occlusion",  "Opacity",    "Emission", "Packed ORM", "Selected node"};
string title(string s) {
    bool capital = true;
    for (auto &c : s) {
        if (c == '_')
            c = ' ';
        if (capital)
            c = char(std::toupper((unsigned char)c));
        capital = c == ' ';
    }
    return s;
}
// The worker exchanges one JSON request for either a preview atlas, a schema or a bake result.
// It runs outside the render thread, using the same environment and graph code as MCP.
string requestMaterial(J request) {
    const char *root = std::getenv("CANIS_DESIGNER_ROOT");
    const char *home = std::getenv("HOME");
    fs::path dir = root ? fs::path(root) : fs::path(home ? home : "") / "Git/CanisAssets";
    string python = (dir / ".venv/bin/python").string(), script = (dir / "material_worker.py").string();
    if (!fs::exists(script) || !fs::exists(python))
        throw std::runtime_error(
            "Set CANIS_DESIGNER_ROOT to the CanisAssets checkout and run uv sync --frozen there.");
    const char *args[] = {python.c_str(), script.c_str(), nullptr};
    auto bytes = request.dump();
    auto proc = SDL_CreateProcess(args, true);
    if (!proc)
        throw std::runtime_error(SDL_GetError());
    auto stream = SDL_GetProcessInput(proc);
    size_t sent = 0;
    auto end = SDL_GetTicks() + 15000;
    while (stream && sent < bytes.size() && SDL_GetTicks() < end) {
        auto count = SDL_WriteIO(stream, bytes.data() + sent, bytes.size() - sent);
        if (!count && SDL_GetIOStatus(stream) != SDL_IO_STATUS_NOT_READY)
            break;
        if (!count)
            SDL_Delay(2);
        sent += count;
    }
    if (stream)
        SDL_CloseIO(stream);
    if (sent != bytes.size())
        SDL_KillProcess(proc, true);
    int status = -1;
    size_t length = 0;
    auto data = static_cast<char *>(SDL_ReadProcess(proc, &length, &status));
    string result = data ? string(data, length) : "";
    SDL_free(data);
    SDL_DestroyProcess(proc);
    if (status || result.empty())
        throw std::runtime_error(result.empty() ? "Material worker failed. Check the Python environment."
                                                : result);
    return result;
}
J defaultGraph() {
    return J::parse(
        R"({"nodes":[{"op":"brick","scale":5},{"op":"noise","scale":32},{"op":"blend","a":0,"b":1,"amount":0.32}]})");
}
} // namespace
struct MaterialDesigner::State : GE::Delegate {
    J doc = defaultGraph(), schema, rendered, submitted;
    string name = "Terracotta", filter, error, notice, jobKind, parameter;
    std::vector<J> undo, redo;
    std::vector<GE::Link> links;
    std::vector<ImVec2> layout;
    std::vector<string> names;
    std::future<string> job;
    GLuint atlas = 0;
    int selected = 0, channel = 0, res = 1, repeats = 2;
    int repetitions = 1;
    float turn = 0, light = 35;
    bool showAdd = false, dragging = false;
    Uint64 due = 0;
    GE::ViewState view;
    GE::FitOnScreen fit = GE::Fit_AllNodes;
    ImVec2 finalPos{};
    bool customPos = false;
    ~State() {
        if (atlas && SDL_GL_GetCurrentContext())
            glDeleteTextures(1, &atlas);
    }
    J &nodes() { return doc.at("nodes"); }
    int count() { return int(nodes().size()); }
    J &meta(size_t i) { return schema.at("operators").at(nodes().at(i).at("op").get<string>()); }
    int inputs(size_t i) { return i == nodes().size() ? 8 : int(meta(i)["inputs"].size()); }
    int source(size_t i, int j) {
        if (i == nodes().size()) {
            if (doc.contains("outputs") && doc.at("outputs").contains(channels[j]))
                return doc.at("outputs").at(channels[j]).get<int>();
            return j == 2 ? count() - 1 : -1;
        }
        return nodes().at(i).value(pins[j], j);
    }
    bool AllowedLink(size_t to, size_t from) override {
        if (from >= nodes().size() || to > nodes().size())
            return false;
        std::set<size_t> seen;
        auto visit = [&](auto &&self, size_t k) -> bool {
            if (k == to)
                return false;
            if (k >= nodes().size() || !seen.insert(k).second)
                return true;
            for (int j = 0; j < inputs(k); j++)
                if (!self(self, source(k, j)))
                    return false;
            return true;
        };
        return visit(visit, from);
    }
    void SelectNode(size_t i, bool on) override {
        if (on && i <= nodes().size())
            selected = int(i);
    }
    void MoveSelectedNodes(ImVec2 delta) override {
        if (selected >= int(layout.size()))
            return;
        auto p = layout[selected];
        p.x += delta.x;
        p.y += delta.y;
        if (selected == count()) {
            customPos = true;
            finalPos = p;
        } else
            nodes()[selected]["position"] = {p.x, p.y};
    }
    void AddLink(size_t from, size_t, size_t to, size_t pin) override {
        if (!AllowedLink(to, from) || pin >= size_t(inputs(to)))
            return;
        if (to == nodes().size())
            doc["outputs"][channels[pin]] = from;
        else
            nodes()[to][pins[pin]] = from;
    }
    void DelLink(size_t i) override {
        auto l = links.at(i);
        if (l.mOutputNodeIndex == nodes().size()) {
            if (doc.contains("outputs"))
                doc["outputs"].erase(channels[l.mOutputSlotIndex]);
        } else
            nodes()[l.mOutputNodeIndex][pins[l.mOutputSlotIndex]] = -1;
    }
    void RightClick(size_t i, size_t, size_t) override {
        if (i <= nodes().size())
            selected = int(i);
        else
            showAdd = true;
    }
    const size_t GetTemplateCount() override { return nodes().size() + 1; }
    const GE::Template GetTemplate(size_t i) override {
        static const char *out[] = {"Result"};
        static const char *in[] = {"A", "B", "Mask"};
        static const char *deformed[] = {"Source", "Map"};
        static const char *pack[] = {"R", "G", "B"};
        static const char *outputs[] = {"Base color", "Normal", "Height",  "Roughness",
                                        "Metallic",   "AO",     "Opacity", "Emission"};
        if (i == nodes().size())
            return {0xff356f45, 0xff302a22, 0xff413a2e, 8, outputs, nullptr, 0, nullptr, nullptr};
        auto cat = meta(i).at("category").get<string>();
        ImU32 header = cat == "Noise"                   ? 0xff805838
                       : cat == "Patterns"              ? 0xff76602b
                       : cat == "Blend"                 ? 0xff855b83
                       : cat == "Filter"                ? 0xff406a89
                       : cat == "UV" || cat == "Deform" ? 0xff685f9f
                                                        : 0xff786947;
        return {header,
                0xff362c23,
                0xff49392e,
                ImU8(inputs(i)),
                cat == "Deform"     ? deformed
                : cat == "Channels" ? pack
                                    : in,
                nullptr,
                1,
                out,
                nullptr};
    }
    const size_t GetNodeCount() override { return nodes().size() + 1; }
    const GE::Node GetNode(size_t i) override {
        auto p = layout.at(i);
        return {names.at(i).c_str(),
                i,
                {p, {p.x + 172, p.y + (i == nodes().size() ? 270.f : 142.f)}},
                selected == int(i)};
    }
    const size_t GetLinkCount() override { return links.size(); }
    const GE::Link GetLink(size_t i) override { return links.at(i); }
    void image(ImDrawList *d, ImVec2 p, float side, int map, int id = 0) {
        if (!atlas || side < 1)
            return;
        float u = map < 10 ? (map % 4) * .25f : .5f + (id % 10) * .05f;
        float v = map < 10 ? (map / 4) * .25f : .5f + (id / 10) * .05f;
        float s = map < 10 ? .25f : .05f;
        if (map == 11) {
            u = 0;
            v = .75f;
            s = .25f;
        }
        d->AddImage((ImTextureID)atlas, p, {p.x + side, p.y + side}, {u + .0004f, v + .0004f},
                    {u + s - .0004f, v + s - .0004f});
    }
    void CustomDraw(ImDrawList *d, ImRect r, size_t i, float z) override {
        if (i == nodes().size()) {
            for (int k = 0; k < 8; k++) {
                ImVec2 p{r.Min.x + 11 * z, r.Min.y + (5 + k * 28) * z};
                image(d, p, 23 * z, k + 1);
                d->AddText(ui::GetFont(), 14 * z, {p.x + 32 * z, p.y + 3 * z}, 0xffe9e3da,
                           titles[k + 1]);
            }
        } else {
            image(d, {r.Min.x + 38 * z, r.Min.y + 5 * z}, 92 * z, 10, int(i));
        }
    }
    void canvas() {
        names.clear();
        links.clear();
        layout.resize(count() + 1);
        std::vector<int> depth(count(), -1), rows(count() + 1);
        auto layer = [&](auto &&self, int i) -> int {
            if (i < 0 || i >= count())
                return -1;
            if (depth[i] >= 0)
                return depth[i];
            depth[i] = 0;
            for (int j = 0; j < inputs(i); j++)
                depth[i] = std::max(depth[i], 1 + self(self, source(i, j)));
            return depth[i];
        };
        float right = 0;
        for (int i = 0; i <= count(); i++) {
            if (i == count()) {
                names.push_back("Material outputs");
                layout[i] = customPos ? finalPos : ImVec2(right + 235, 0);
            } else {
                auto &n = nodes()[i];
                int col = std::min(layer(layer, i), count());
                layout[i] = {float(col * 235), float(185 * rows[col]++)};
                if (n.contains("position") && n["position"].is_array())
                    layout[i] = {n["position"].at(0).get<float>(), n["position"].at(1).get<float>()};
                right = std::max(right, layout[i].x);
                names.push_back(
                    std::to_string(i) + "   " +
                    (n.value("label", "").empty() ? title(n.at("op")) : n["label"].get<string>()));
            }
            for (int j = 0; j < inputs(i); j++) {
                int k = source(i, j);
                if (k >= 0 && k < count())
                    links.push_back({size_t(k), 0, size_t(i), size_t(j)});
            }
        }
        GE::Options options;
        options.mAllowQuadSelection = false;
        options.mDrawLinkArrows = true;
        options.mLineThickness = 3;
        options.mBackgroundColor = IM_COL32(21, 28, 39, 255);
        options.mDefaultSlotColor = IM_COL32(160, 202, 236, 255);
        options.mSelectedNodeBorderColor = IM_COL32(102, 220, 199, 255);
        options.mMinZoom = .09f;
        GE::Show(*this, options, view, true, &fit);
    }
    void push(J old) {
        if (undo.size() >= (old.dump().size() > 200000 ? 12u : 80u))
            undo.erase(undo.begin());
        undo.push_back(std::move(old));
        redo.clear();
    }
    void reset() {
        selected = 0;
        fit = GE::Fit_AllNodes;
        customPos = false;
        error.clear();
        notice.clear();
        dragging = false;
    }
    void start(J req) {
        if (job.valid())
            return;
        jobKind = req["op"];
        job = std::async(std::launch::async, requestMaterial, std::move(req));
    }
    J preview() {
        auto data = doc;
        for (auto &n : data["nodes"]) {
            n.erase("position");
            n.erase("label");
        }
        return {{"op", "preview"},
                {"graph", data},
                {"options",
                 {{"selected", channel == 10 ? std::min(selected, count() - 1) : -1},
                  {"turn", turn},
                  {"repeats", repeats},
                  {"light", light}}}};
    }
    void poll() {
        if (job.valid() && job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            try {
                auto data = job.get();
                error.clear();
                if (jobKind == "schema")
                    schema = J::parse(data);
                else if (jobKind == "resources")
                    sources = J::parse(data);
                else if (jobKind == "insert") {
                    if (pendingGraph != doc)
                        throw std::runtime_error("Graph changed. Select the resource again.");
                    auto next = J::parse(data);
                    push(doc);
                    doc = next;
                    reset();
                    selected = count() - 1;
                    pendingGraph = J();
                } else if (jobKind == "project")
                    notice = "Saved " + data;
                else if (jobKind == "validate") {
                    doc = J::parse(data);
                    undo.clear();
                    redo.clear();
                    reset();
                } else if (submitted == preview()) {
                    int w, h;
                    auto pixels = stbi_load_from_memory((const stbi_uc *)data.data(), data.size(), &w,
                                                        &h, nullptr, 4);
                    if (!pixels)
                        throw std::runtime_error("Invalid preview atlas");
                    GLint prior;
                    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prior);
                    if (!atlas)
                        glGenTextures(1, &atlas);
                    glBindTexture(GL_TEXTURE_2D, atlas);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
                    glBindTexture(GL_TEXTURE_2D, prior);
                    stbi_image_free(pixels);
                    rendered = submitted;
                }
            } catch (std::exception &e) {
                error = e.what();
            }
        }
        if (schema.is_null()) {
            if (!job.valid() && error.empty())
                start({{"op", "schema"}});
            return;
        }
        auto current = preview();
        if (!job.valid() && current != submitted) {
            submitted = current;
            due = SDL_GetTicks() + 145;
            error.clear();
        }
        if (!job.valid() && due && SDL_GetTicks() >= due) {
            due = 0;
            if (rendered != submitted)
                start(submitted);
        }
    }
    void control(J &obj, string key, const J &spec, string display = "") {
        if (display.empty())
            display = title(key);
        ui::PushID(key.c_str());
        if (spec.is_string()) {
            auto hex = obj.value(key, spec.get<string>());
            float rgb[3];
            for (int i = 0; i < 3; i++)
                rgb[i] = std::stoi(hex.substr(1 + 2 * i, 2), nullptr, 16) / 255.f;
            if (ui::ColorEdit3(display.c_str(), rgb, ImGuiColorEditFlags_NoInputs)) {
                char out[8];
                snprintf(out, sizeof out, "#%02x%02x%02x", int(rgb[0] * 255 + .5),
                         int(rgb[1] * 255 + .5), int(rgb[2] * 255 + .5));
                obj[key] = out;
            }
        } else if (spec[0].is_number_integer()) {
            int x = obj.value(key, spec[0].get<int>());
            if (key == "seed") {
                if (ui::InputInt(display.c_str(), &x))
                    obj[key] = std::clamp(x, 0, 999999);
            } else if (ui::SliderInt(display.c_str(), &x, spec[1], spec[2], "%d",
                                     ImGuiSliderFlags_AlwaysClamp))
                obj[key] = x;
        } else {
            float x = obj.value(key, spec[0].get<float>());
            if (ui::SliderFloat(display.c_str(), &x, spec[1], spec[2], "%.3f",
                                ImGuiSliderFlags_AlwaysClamp))
                obj[key] = x;
        }
        ui::PopID();
    }
    void wires(int i) {
        for (int j = 0; j < inputs(i); j++) {
            string label = i == count() ? titles[j + 1] : meta(i)["inputs"][j].get<string>();
            int k = source(i, j);
            string current = k >= 0 && k < count() ? names[k] : "Automatic";
            if (k < 0 && i < count())
                current = "Disconnected";
            ui::PushID(j);
            if (ui::BeginCombo(label.c_str(), current.c_str())) {
                if (i == count() && ui::Selectable("Automatic")) {
                    if (doc.contains("outputs"))
                        doc["outputs"].erase(channels[j]);
                }
                for (int q = 0; q < count(); q++)
                    if (AllowedLink(i, q) && ui::Selectable(names[q].c_str(), q == k))
                        AddLink(q, 0, i, j);
                ui::EndCombo();
            }
            ui::PopID();
        }
    }
    void remove() {
        int old = selected;
        nodes().erase(nodes().begin() + old);
        for (int i = 0; i < count(); i++)
            for (int j = 0; j < inputs(i); j++) {
                int v = source(i, j);
                if (v >= old)
                    nodes()[i][pins[j]] = v == old ? -1 : v - 1;
            }
        if (doc.contains("outputs"))
            for (auto k : channels)
                if (doc["outputs"].contains(k)) {
                    int v = doc["outputs"][k];
                    if (v == old)
                        doc["outputs"].erase(k);
                    else if (v > old)
                        doc["outputs"][k] = v - 1;
                }
        selected = std::min(old, count() - 1);
    }
    void gradient(J &n) {
        auto &stops = n["stops"];
        if (stops.empty())
            stops = J::parse(R"([[0,"#121b33"],[0.5,"#ba6541"],[1,"#ffe7a1"]])");
        ImVec2 p = ui::GetCursorScreenPos();
        float width = ui::GetContentRegionAvail().x;
        auto col = [](const J &stop) {
            auto hex = stop.at(1).get<string>();
            return IM_COL32(std::stoi(hex.substr(1, 2), nullptr, 16),
                            std::stoi(hex.substr(3, 2), nullptr, 16),
                            std::stoi(hex.substr(5, 2), nullptr, 16), 255);
        };
        for (size_t i = 1; i < stops.size(); ++i) {
            auto &a = stops[i - 1], &b = stops[i];
            ui::GetWindowDrawList()->AddRectFilledMultiColor({p.x + a[0].get<float>() * width, p.y},
                                                             {p.x + b[0].get<float>() * width, p.y + 20},
                                                             col(a), col(b), col(b), col(a));
        }
        ui::Dummy({width, 20});
        int remove = -1, split = -1;
        for (int i = 0; i < int(stops.size()); ++i) {
            ui::PushID(i);
            J key = {{"color", stops[i][1]}};
            control(key, "color", "#ffffff", "##stop");
            stops[i][1] = key["color"];
            ui::SameLine();
            float t = stops[i][0];
            bool inner = i > 0 && i + 1 < int(stops.size());
            if (inner) {
                float lo = stops[i - 1][0].get<float>() + .0001f,
                      hi = stops[i + 1][0].get<float>() - .0001f;
                if (lo < hi &&
                    ui::SliderFloat("##location", &t, lo, hi, "%.3f", ImGuiSliderFlags_AlwaysClamp))
                    stops[i][0] = t;
                ui::SameLine();
                if (ui::SmallButton("-"))
                    remove = i;
            } else
                ui::TextDisabled("%.1f", t);
            if (i + 1 < int(stops.size()) && stops.size() < 16 &&
                stops[i + 1][0].get<float>() - t > .001f) {
                ui::SameLine();
                if (ui::SmallButton("+"))
                    split = i;
            }
            ui::PopID();
        }
        if (remove >= 0)
            stops.erase(stops.begin() + remove);
        if (split >= 0) {
            float t = (stops[split][0].get<float>() + stops[split + 1][0].get<float>()) * .5f;
            J key = J::array({t, stops[split][1]});
            stops.insert(stops.begin() + split + 1, key);
        }
    }
    void inspector() {
        ui::PushItemWidth(ui::GetContentRegionAvail().x * .53f);
        if (selected < count()) {
            auto &n = nodes()[selected];
            auto &m = meta(selected);
            ui::SeparatorText(title(n["op"]).c_str());
            string label = n.value("label", "");
            if (ui::InputText("Label", &label) && label.size() <= 64)
                n["label"] = label;
            wires(selected);
            if (n["op"] == "color_ramp")
                gradient(n);
            for (string key : m["fields"]) {
                auto &spec = schema["fields"][key];
                string binding = n.contains("bindings") ? n["bindings"].value(key, "") : "";
                if (binding.empty())
                    control(n, key, spec);
                else
                    control(doc["parameters"], binding, spec, title(key) + " *");
                if (ui::BeginPopupContextItem(key.c_str())) {
                    if (!binding.empty()) {
                        if (ui::MenuItem("Detach parameter")) {
                            n[key] = doc["parameters"][binding];
                            n["bindings"].erase(key);
                        }
                    } else {
                        ui::InputTextWithHint("##name", "Parameter name", &parameter);
                        if (ui::Button("Expose") && !parameter.empty() &&
                            !doc["parameters"].contains(parameter)) {
                            doc["parameters"][parameter] = n.contains(key)    ? n[key]
                                                           : spec.is_string() ? spec
                                                                              : spec[0];
                            n["bindings"][key] = parameter;
                            parameter.clear();
                            ui::CloseCurrentPopup();
                        }
                        if (doc.contains("parameters"))
                            for (auto &[name, value] : doc["parameters"].items())
                                if (value.is_string() == spec.is_string() && ui::MenuItem(name.c_str()))
                                    n["bindings"][key] = name;
                    }
                    ui::EndPopup();
                }
            }
            ui::TextWrapped("Right-click a control to expose it");
            ui::BeginDisabled(count() >= 96);
            if (ui::Button("Duplicate")) {
                auto copy = n;
                copy.erase("position");
                nodes().push_back(copy);
                selected = count() - 1;
                fit = GE::Fit_AllNodes;
            }
            ui::EndDisabled();
            ui::SameLine();
            if (count() > 1 && ui::Button("Delete"))
                remove();
        }
        if (selected == count())
            ui::SetNextItemOpen(true);
        if (ui::CollapsingHeader("Material outputs",
                                 selected == count() ? ImGuiTreeNodeFlags_DefaultOpen : 0))
            wires(count());
        if (ui::CollapsingHeader("Surface defaults", ImGuiTreeNodeFlags_DefaultOpen)) {
            control(doc, "dark", "#37201c");
            ui::SameLine();
            control(doc, "light", "#e09766");
            control(doc, "strength", J::array({3., 0., 12.}), "Normal");
            control(doc, "roughness", J::array({.75, 0., 1.}));
            control(doc, "metallic", J::array({0., 0., 1.}));
            bool high = doc.value("height_16bit", false);
            if (ui::Checkbox("16-bit height", &high))
                doc["height_16bit"] = high;
            bool dx = doc.value("normal_format", "OpenGL") == "DirectX";
            if (ui::Checkbox("DirectX normal (-Y)", &dx))
                doc["normal_format"] = dx ? "DirectX" : "OpenGL";
        }
        if (doc.contains("parameters") && !doc["parameters"].empty()) {
            ui::SeparatorText("Exposed parameters");
            std::set<string> displayed;
            for (auto &n : nodes())
                if (n.contains("bindings"))
                    for (auto &[key, p] : n["bindings"].items()) {
                        string id = p;
                        if (displayed.insert(id).second) {
                            ui::PushID("global");
                            ui::TextWrapped("%s", id.c_str());
                            ui::SetNextItemWidth(-1);
                            control(doc["parameters"], id, schema["fields"][key], "##value");
                            ui::PopID();
                        }
                    }
        }
        ui::PopItemWidth();
    }
    void add(string op) {
        auto &m = schema["operators"].at(op);
        J n = {{"op", op}};
        if (op == "color_ramp")
            n["stops"] = J::parse(R"([[0,"#121b33"],[0.5,"#ba6541"],[1,"#ffe7a1"]])");
        if (op == "transform")
            n["scale"] = 1;
        if (op == "mask_blend")
            n["amount"] = 1.;
        for (int j = 0; j < int(m["inputs"].size()); j++)
            n[pins[j]] = (std::min(selected, count() - 1) + count() - j) % count();
        nodes().push_back(n);
        selected = count() - 1;
        fit = GE::Fit_AllNodes;
    }
    void palette() {
        ui::BeginDisabled(count() >= 96);
        if (ui::Button("+ Add node") || showAdd ||
            (ui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !ui::GetIO().WantTextInput &&
             ui::IsKeyPressed(ImGuiKey_Space))) {
            filter.clear();
            ui::OpenPopup("Operators");
            showAdd = false;
        }
        if (ui::BeginPopup("Operators")) {
            if (ui::IsWindowAppearing())
                ui::SetKeyboardFocusHere();
            ui::SetNextItemWidth(270);
            ui::InputTextWithHint("##filter", "Search nodes", &filter);
            auto query = filter;
            std::transform(query.begin(), query.end(), query.begin(),
                           [](unsigned char c) { return char(c == ' ' ? '_' : std::tolower(c)); });
            ui::BeginChild("list", {280, 315});
            for (string group :
                 {"Patterns", "Noise", "Remap", "Filter", "Blend", "UV", "Deform", "Channels"}) {
                bool heading = false;
                for (auto &[op, m] : schema["operators"].items()) {
                    if (m["category"] != group || op.find(query) == string::npos)
                        continue;
                    if (!heading) {
                        ui::SeparatorText(group.c_str());
                        heading = true;
                    }
                    if (ui::Selectable(title(op).c_str())) {
                        add(op);
                        ui::CloseCurrentPopup();
                    }
                }
            }
            ui::EndChild();
            ui::EndPopup();
        }
        ui::EndDisabled();
        ui::SameLine();
        if (ui::Button("Frame"))
            fit = GE::Fit_AllNodes;
        ui::SameLine();
        if (ui::Button("Arrange")) {
            for (auto &n : nodes())
                n.erase("position");
            customPos = false;
            fit = GE::Fit_AllNodes;
        }
        ui::SameLine();
        ui::TextDisabled("%d nodes", count());
    }
    void previewPanel() {
        ui::SetNextItemWidth(-1);
        ui::Combo("##channel", &channel, titles, 11);
        auto p = ui::GetCursorScreenPos();
        float w = std::max(1.f, ui::GetContentRegionAvail().x);
        auto show = [&](ImVec2 where, float side) {
            int grid = channel == 0 ? 1 : repetitions;
            for (int i = 0; i < grid; i++)
                for (int j = 0; j < grid; j++)
                    image(ui::GetWindowDrawList(),
                          {where.x + i * side / grid, where.y + j * side / grid}, side / grid,
                          channel == 10 ? 11 : channel);
        };
        show(p, w);
        ui::InvisibleButton("stage", {w, w});
        if (ui::IsItemHovered() && ui::IsMouseDoubleClicked(0))
            ui::OpenPopup("Map inspection");
        ui::SetItemTooltip("Double-click to enlarge");
        if (ui::BeginPopup("Map inspection")) {
            float side =
                std::min(770.f, std::min(ui::GetIO().DisplaySize.x, ui::GetIO().DisplaySize.y) - 120);
            ui::TextUnformatted(titles[channel]);
            ui::SameLine();
            if (ui::Button("Close"))
                ui::CloseCurrentPopup();
            show(ui::GetCursorScreenPos(), side);
            ui::Dummy({side, side});
            ui::EndPopup();
        }
        if (channel != 0) {
            ui::SetNextItemWidth(-70);
            ui::SliderInt("Tiles", &repetitions, 1, 5);
        }
        if (channel == 0) {
            if (ui::IsItemActive() && ui::IsMouseDragging(0))
                turn += ui::GetIO().MouseDelta.x * .018f;
            ui::SetNextItemWidth(-68);
            ui::SliderFloat("Light", &light, -180, 180, "%.0f deg");
            ui::SetNextItemWidth(-68);
            ui::SliderInt("Repeat", &repeats, 1, 6);
        }
        ui::SeparatorText("Texture maps");
        float d = (w - 2 * ui::GetStyle().ItemSpacing.x) / 3;
        for (int i = 1; i <= 9; i++) {
            ui::PushID(i);
            ui::BeginGroup();
            auto pos = ui::GetCursorScreenPos();
            image(ui::GetWindowDrawList(), pos, d, i);
            if (ui::InvisibleButton("map", {d, d}))
                channel = i;
            ui::SetItemTooltip("%s", titles[i]);
            if (channel == i)
                ui::GetWindowDrawList()->AddRect(pos, {pos.x + d, pos.y + d}, 0xff94dbc1, 2, 0, 2);
            ui::TextDisabled("%s", i == 1   ? "Color"
                                   : i == 4 ? "Rough"
                                   : i == 5 ? "Metal"
                                   : i == 6 ? "AO"
                                   : i == 9 ? "ORM"
                                            : titles[i]);
            ui::EndGroup();
            ui::PopID();
            if (i % 3)
                ui::SameLine();
        }
        if (ui::Button("Lit sphere"))
            channel = 0;
        ui::SameLine();
        if (ui::Button("Node"))
            channel = 10;
    }
    J sources = J::array(), pendingGraph;
    string query;
    bool alpha = false;
    void resources(bool project) {
        ui::SameLine();
        ui::BeginDisabled(job.valid());
        if (ui::Button("Layer / image")) {
            start({{"op", "resources"}, {"project", project}});
            ui::OpenPopup("Resources");
            query.clear();
            sources = J::array();
        }
        ui::EndDisabled();
        if (!ui::BeginPopup("Resources"))
            return;
        int mask = std::min(selected, count() - 1);
        ui::Text("Layer mask   /   Node %d", mask);
        ui::TextDisabled("White reveals the added material.");
        ui::Checkbox("Use bitmap alpha", &alpha);
        ui::SetNextItemWidth(340);
        ui::InputTextWithHint("##query", "Filter presets, materials and images", &query);
        ui::BeginChild("results", {370, 315});
        ui::BeginDisabled(job.valid());
        auto item = [&](string label, J resource) {
            string a = label, b = query;
            auto lower = [](unsigned char c) { return char(std::tolower(c)); };
            std::transform(a.begin(), a.end(), a.begin(), lower);
            std::transform(b.begin(), b.end(), b.begin(), lower);
            if (a.find(b) != string::npos && ui::Selectable(label.c_str())) {
                pendingGraph = doc;
                start({{"op", "insert"},
                       {"project", project},
                       {"graph", doc},
                       {"mask", mask},
                       {"resource", resource},
                       {"alpha", alpha}});
                ui::CloseCurrentPopup();
            }
        };
        ui::SeparatorText("Blend preset");
        for (auto &[key, value] : schema["examples"].items())
            item(key, {{"preset", key}});
        for (bool graph : {true, false}) {
            ui::SeparatorText(graph ? "Blend saved material" : "Embed image");
            int index = 0;
            for (auto &r : sources) {
                ui::PushID(index++);
                if (r["graph"] == graph)
                    item(r["label"], r);
                ui::PopID();
            }
        }
        ui::EndDisabled();
        ui::EndChild();
        ui::EndPopup();
    }

    bool draw(bool project) {
        poll();
        if (schema.is_null()) {
            if (error.empty())
                ui::TextDisabled("Loading Material Designer...");
            else {
                ui::TextWrapped("%s", error.c_str());
                if (ui::Button("Retry"))
                    error.clear();
            }
            return false;
        }
        J before = doc;
        bool history = false;
        if (ui::Button("Presets"))
            ui::OpenPopup("Presets");
        if (ui::BeginPopup("Presets")) {
            for (auto &[key, value] : schema["examples"].items())
                if (ui::Selectable(key.c_str())) {
                    doc = value;
                    name = key;
                    reset();
                    channel = 0;
                }
            ui::EndPopup();
        }
        resources(project);
        auto restore = [&](const char *text, auto &from, auto &to) {
            ui::SameLine();
            ui::BeginDisabled(from.empty());
            if (ui::Button(text)) {
                to.push_back(doc);
                doc = from.back();
                from.pop_back();
                history = true;
                reset();
            }
            ui::EndDisabled();
        };
        restore("Undo", undo, redo);
        restore("Redo", redo, undo);
        ui::SameLine();
        ui::SetNextItemWidth(158);
        ui::InputText("##name", &name);
        ui::SameLine();
        ui::SetNextItemWidth(85);
        ui::Combo("##resolution", &res,
                  "256 px\0"
                  "512 px\0"
                  "1024 px\0"
                  "2048 px\0");
        ui::SameLine();
        ui::BeginDisabled(name.empty() || job.valid() || due || !error.empty() || rendered != preview());
        bool bake = ui::Button(project ? "Bake to project" : "Bake to library");
        ui::EndDisabled();
        if (project && bake && !job.valid())
            start({{"op", "project"}, {"name", name}, {"size", 256 << res}, {"graph", doc}});
        if (!error.empty()) {
            ui::TextWrapped("%s", error.c_str());
            if (ui::Button("Retry")) {
                error.clear();
                submitted = J();
            }
        } else if (job.valid() || due) {
            ui::SameLine();
            ui::TextDisabled("%s", jobKind == "project" && job.valid() ? "Baking..." : "Rendering...");
        } else if (!notice.empty())
            ui::TextWrapped("%s", notice.c_str());
        auto avail = ui::GetContentRegionAvail();
        float left = std::clamp(avail.x * .225f, 165.f, 330.f),
              right = std::clamp(avail.x * .236f, 235.f, 345.f);
        ui::BeginChild("preview", {left, 0}, ImGuiChildFlags_Borders);
        previewPanel();
        ui::EndChild();
        ui::SameLine();
        ui::BeginChild(
            "graph", {std::max(120.f, avail.x - left - right - 2 * ui::GetStyle().ItemSpacing.x), 0},
            ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoScrollbar);
        palette();
        canvas();
        ui::EndChild();
        ui::SameLine();
        ui::BeginChild("properties", {}, ImGuiChildFlags_Borders);
        inspector();
        ui::EndChild();
        if (!history && before != doc) {
            notice.clear();
            if (!dragging)
                push(before);
            dragging = ui::IsMouseDown(0);
        }
        if (!ui::IsMouseDown(0))
            dragging = false;
        return bake && !project;
    }
};
MaterialDesigner::MaterialDesigner() : state(std::make_unique<State>()) {}
MaterialDesigner::~MaterialDesigner() = default;
void MaterialDesigner::Open(const string &graph, const string &name, int size) {
    auto &s = *state;
    auto data = J::parse(graph);
    if (!data.at("nodes").is_array() || data["nodes"].empty() || data["nodes"].size() > 96)
        throw std::runtime_error("Invalid material nodes");
    s.doc = data;
    s.name = name;
    s.res = 0;
    while (s.res < 3 && (256 << s.res) < size)
        s.res++;
    s.undo.clear();
    s.redo.clear();
    s.reset();
}
void MaterialDesigner::Replace(const string &graph) {
    auto &s = *state;
    auto old = s.doc;
    auto next = J::parse(graph);
    s.push(old);
    s.doc = next;
    s.reset();
}
string MaterialDesigner::Document() const { return state->doc.dump(); }
string MaterialDesigner::Name() const { return state->name; }
int MaterialDesigner::Size() const { return 256 << state->res; }
bool MaterialDesigner::Ready() const { return state->atlas && state->rendered == state->preview(); }
bool MaterialDesigner::Draw(bool project) {
    try {
        return state->draw(project);
    } catch (std::exception &e) {
        state->error = e.what();
        state->doc = defaultGraph();
        state->selected = 0;
        return false;
    }
}
namespace {
bool materialOpen = false;
MaterialDesigner &designer() {
    static MaterialDesigner editor;
    return editor;
}
string materialError;
} // namespace
void MaterialDesignerMenu() { ui::MenuItem("Material Designer", nullptr, &materialOpen); }
void OpenMaterialDesigner(const string &path) {
    materialOpen = true;
    try {
        std::ifstream file(path);
        J recipe = J::parse(file);
        J graph = recipe.at("graph");
        auto validated = requestMaterial({{"op", "validate"}, {"graph", graph}});
        designer().Open(validated, fs::path(path).parent_path().filename().string(),
                        recipe.value("size", 512));
        materialError.clear();
    } catch (std::exception &e) {
        materialError = e.what();
    }
}
void DrawMaterialDesigner(EditorPanelMaximizer &panels) {
    static bool first = true;
    if (first) {
        first = false;
        if (auto path = std::getenv("CANIS_MATERIAL_OPEN")) {
            if (*path)
                OpenMaterialDesigner(path);
            else
                materialOpen = true;
        }
    }
    if (!materialOpen)
        return;
    ui::SetNextWindowSize({std::min(1250.f, ui::GetIO().DisplaySize.x - 30),
                           std::min(740.f, ui::GetIO().DisplaySize.y - 50)},
                          ImGuiCond_FirstUseEver);
    if (panels.Begin("Material Designer", &materialOpen)) {
        if (!materialError.empty())
            ui::TextWrapped("%s", materialError.c_str());
        designer().Draw(true);
    }
    ui::End();
}
} // namespace Canis
#endif
