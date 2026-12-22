#pragma once
#include <Canis/ShaderGraph.hpp>
#include <functional>
namespace Canis {
// Both hosts bind their own selection, project browser and navigation.
class EditorPanelMaximizer;
struct ShaderGraphPanel {
    std::string &active;
    int &selectedNode;
    std::vector<std::string> &assets;
    bool &visible;
    std::function<void(const std::string &)> reveal;
    std::function<void(const std::string &)> select;
    void Window(EditorPanelMaximizer& panels, unsigned int dock, const std::string& path,
                const std::function<void()>& browse, const std::function<void()>& commands = {});
    void Canvas(const std::string &path);
    bool Inspector(const std::string &path);
    void Replace(const std::string& path, ShaderGraphDocument document);
    static bool Snapshot(const std::string &path, ShaderGraphDocument &document, int &revision);
};
void FlushPendingShaderGraphEdits();
void ReleaseShaderGraphPreviews();
} // namespace Canis
