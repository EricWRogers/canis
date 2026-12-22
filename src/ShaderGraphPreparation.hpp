#pragma once
#include <Canis/ShaderGraph.hpp>
#include <functional>
namespace Canis
{
    namespace AssetManager { void ReloadGraphMaterials(const std::string &path); }
    // Preparation is pure. Publishing touches asset metadata and belongs on the editor thread.
    struct PreparedGraph
    {
        std::string vertex, fragment;
        std::function<bool(const std::string &, const std::string &, std::string *)> publish;
        double milliseconds = 0;
    };
    PreparedGraph PrepareGraphSources(const std::string &, const ShaderGraphDocument &);
    YAML::Node ResolveGraphInspector(const YAML::Node &, ShaderGraphDocument &);
}
