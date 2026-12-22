#pragma once
#include <Canis/ShaderGraph.hpp>
#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>

namespace Canis::GraphLinks
{
namespace fs = std::filesystem;
using Dependencies = std::map<std::string, fs::file_time_type>;

inline fs::file_time_type stamp(const std::string &path)
{
    std::error_code ec;
    return fs::last_write_time(path, ec);
}

inline std::array<int, 4> inputs(const ShaderGraphDocument &source)
{
    std::array<int, 4> result{-1, -1, -1, -1};
    size_t i = 0;
    for (const auto &p : source.properties)
        if (p.exposed && p.type != ShaderGraphPropertyType::TEXTURE && i < result.size())
            result[i++] = p.id;
    return result;
}

inline void refreshInputs(ShaderGraphNode &node, const ShaderGraphDocument &source)
{
    const auto bindings = inputs(source);
    const std::array old{node.inputA, node.inputB, node.inputT, node.inputUV};
    const std::array wires{&node.inputA, &node.inputB, &node.inputT, &node.inputUV};
    for (size_t i = 0; i < 4; ++i)
    {
        *wires[i] = {};
        for (size_t j = 0; j < 4; ++j)
            if (bindings[i] >= 0 && bindings[i] == node.subgraphInputs[j])
                *wires[i] = old[j];
    }
    node.subgraphInputs = bindings;
}

inline std::string pathFor(const ShaderGraphNode &node)
{
    auto path = fs::path(node.subgraphPath).lexically_normal();
    if (path.is_absolute() || path.extension() != ".shadergraph" || *path.begin() != "assets")
        throw std::runtime_error("Expected a project .shadergraph under assets/");
    return path.generic_string();
}

// Each call site gets private node IDs. Only parent wires cross the boundary.
// Bind by property ID so moving or renaming a source row never swaps two inputs.
class Resolver
{
    ShaderGraphDocument &out;
    std::map<std::string, ShaderGraphDocument> sources;
    std::set<std::string> stack;
    Dependencies *dependencies;

    void expand(size_t index)
    {
        const auto call = out.nodes[index];
        const auto path = pathFor(call);
        if (stack.size() >= 24 || !stack.insert(path).second)
            throw std::runtime_error("Circular or too deeply nested subgraph: " + path);
        auto [it, fresh] = sources.try_emplace(path);
        auto &source = it->second;
        if (fresh)
        {
            if (dependencies)
                (*dependencies)[path] = stamp(path);
            if (!LoadShaderGraphDocument(path, source) || !source.outputColor.IsValid())
                throw std::runtime_error("Missing subgraph or Color output: " + path);
        }
        if (out.nodes.size() + source.nodes.size() > 16384)
            throw std::runtime_error("Linked graph exceeds 16384 expanded nodes");
        std::map<int, int> ids;
        for (const auto &node : source.nodes)
            ids[node.id] = out.nextNodeId++;
        auto remap = [&](ShaderGraphLink &link) {
            if (!link.IsValid())
                return;
            if (!ids.contains(link.nodeId))
                throw std::runtime_error("Broken link in " + path);
            link.nodeId = ids.at(link.nodeId);
        };
        const std::array wires{call.inputA, call.inputB, call.inputT, call.inputUV};
        for (size_t i = 0; i < wires.size(); ++i)
        {
            if (!wires[i].IsValid())
                continue;
            auto property = FindShaderGraphProperty(source, call.subgraphInputs[i]);
            if (!property || !property->exposed || property->type == ShaderGraphPropertyType::TEXTURE)
                throw std::runtime_error("Input " + std::string(1, char('A' + i)) + " changed in " + path +
                                         ". Disconnect it and refresh inputs.");
        }
        for (auto node : source.nodes)
        {
            node.id = ids.at(node.id);
            for (auto link : {&node.inputA, &node.inputB, &node.inputT, &node.inputUV})
                remap(*link);
            if (node.type == "Property")
            {
                const auto *p = FindShaderGraphProperty(source, node.propertyId);
                if (!p)
                    throw std::runtime_error("Missing property in " + path);
                switch (p->type)
                {
                case ShaderGraphPropertyType::FLOAT:
                    node.type = "Float";
                    node.floatValue = p->floatValue;
                    break;
                case ShaderGraphPropertyType::VEC2:
                    node.type = "Vector2";
                    node.vec2Value = p->vec2Value;
                    break;
                case ShaderGraphPropertyType::VEC3:
                    node.type = "Vector3";
                    node.vec3Value = p->vec3Value;
                    break;
                case ShaderGraphPropertyType::VEC4:
                    node.type = "Vector4";
                    node.vec4Value = p->vec4Value;
                    break;
                case ShaderGraphPropertyType::COLOR:
                    node.type = "Color";
                    node.colorValue = p->colorValue;
                    break;
                case ShaderGraphPropertyType::TEXTURE:
                    node.type = "Texture2D";
                    node.texturePath = p->texturePath;
                    break;
                }
                for (size_t i = 0; i < wires.size(); ++i)
                    if (call.subgraphInputs[i] == p->id && wires[i].IsValid())
                    {
                        node.type = "Reroute";
                        node.inputA = wires[i];
                    }
            }
            out.nodes.push_back(std::move(node));
            if (out.nodes.back().type == "Subgraph")
                expand(out.nodes.size() - 1);
        }
        auto &result = out.nodes[index];
        result.type = "Reroute";
        result.inputA = source.outputColor;
        remap(result.inputA);
        result.inputB = result.inputT = result.inputUV = {};
        stack.erase(path);
    }

  public:
    Resolver(ShaderGraphDocument &doc, Dependencies *deps) : out(doc), dependencies(deps)
    {
    }
    void run()
    {
        for (const auto &node : out.nodes)
            out.nextNodeId = std::max(out.nextNodeId, node.id + 1);
        const size_t count = out.nodes.size();
        for (size_t i = 0; i < count; ++i)
            if (out.nodes[i].type == "Subgraph")
                try
                {
                    expand(i);
                }
                catch (const std::exception &e)
                {
                    throw std::runtime_error("Node #" + std::to_string(out.nodes[i].id) + " " + e.what());
                }
    }
};

inline const ShaderGraphDocument &resolve(const ShaderGraphDocument &doc, ShaderGraphDocument &storage,
                                          Dependencies *deps = nullptr)
{
    if (std::none_of(doc.nodes.begin(), doc.nodes.end(), [](const auto &n) { return n.type == "Subgraph"; }))
        return doc;
    storage = doc;
    Resolver(storage, deps).run();
    return storage;
}
} // namespace Canis::GraphLinks
