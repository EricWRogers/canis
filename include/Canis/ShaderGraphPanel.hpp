#pragma once
#include <Canis/ShaderGraph.hpp>
#include <functional>
namespace Canis {
// Both hosts bind their own selection, project browser and navigation.
struct ShaderGraphPanel {
    std::string &active;
    int &selectedNode;
    std::vector<std::string> &assets;
    bool &visible;
    std::function<void(const std::string &)> reveal;
    std::function<void(const std::string &)> select;
    void Canvas(const std::string &path);
    bool Inspector(const std::string &path);
    static bool Snapshot(const std::string &path, ShaderGraphDocument &document, int &revision);
};
void FlushPendingShaderGraphEdits();
void ReleaseShaderGraphPreviews();
} // namespace Canis
