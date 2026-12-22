#pragma once
#include <Canis/ShaderGraph.hpp>
#include <algorithm>
#include <set>
#include <map>
#include <functional>

namespace Canis::GraphEditing
{
using Selection = std::set<int>;
struct History
{
    std::vector<ShaderGraphDocument> undo, redo;
    void remember(const ShaderGraphDocument &doc)
    {
        if (undo.size() >= 48) undo.erase(undo.begin());
        undo.push_back(doc);
        redo.clear();
    }
    bool restore(ShaderGraphDocument &doc, bool forward)
    {
        auto &src = forward ? redo : undo;
        auto &dst = forward ? undo : redo;
        if (src.empty()) return false;
        dst.push_back(std::move(doc));
        doc = std::move(src.back());
        src.pop_back();
        return true;
    }
};

inline std::vector<ShaderGraphNode> copy(const ShaderGraphDocument &doc, const Selection &ids)
{
    std::vector<ShaderGraphNode> nodes;
    for (auto &node : doc.nodes)
        if (ids.contains(node.id)) nodes.push_back(node);
    return nodes;
}
inline Selection paste(ShaderGraphDocument &doc, std::vector<ShaderGraphNode> nodes, Vector2 offset)
{
    std::map<int, int> remap;
    Selection result;
    for (auto &node : nodes)
    {
        remap[node.id] = doc.nextNodeId++;
        result.insert(remap.at(node.id));
    }
    for (auto &node : nodes)
    {
        node.id = remap.at(node.id);
        node.position += offset;
        for (auto *link : {&node.inputA, &node.inputB, &node.inputT, &node.inputUV})
        {
            if (remap.contains(link->nodeId))
                link->nodeId = remap.at(link->nodeId);
            else if (link->IsValid() && !FindShaderGraphNode(doc, link->nodeId))
                *link = {};
        }
        doc.nodes.push_back(std::move(node));
    }
    return result;
}
// A saved selection is self-contained. External wires become open inputs.
inline ShaderGraphDocument extract(const ShaderGraphDocument &doc, const Selection &ids)
{
    ShaderGraphDocument part;
    part.nodes = copy(doc, ids);
    Selection used;
    for (auto &n : part.nodes)
    {
        part.nextNodeId = std::max(part.nextNodeId, n.id+1);
        if (n.type == "Property") used.insert(n.propertyId);
        for (auto *link : {&n.inputA, &n.inputB, &n.inputT, &n.inputUV})
            if (!ids.contains(link->nodeId)) *link = {};
    }
    for (const auto &p : doc.properties)
        if (used.contains(p.id))
        {
            part.properties.push_back(p);
            part.nextPropertyId = std::max(part.nextPropertyId, p.id+1);
        }
    return part;
}

inline Selection insert(ShaderGraphDocument &doc, ShaderGraphDocument part, Vector2 position)
{
    if (part.nodes.empty()) return {};
    std::map<int,int> params;
    for (auto &p : part.properties)
    {
        params[p.id] = doc.nextPropertyId++;
        p.id = doc.nextPropertyId-1;
        doc.properties.push_back(std::move(p));
    }
    for (auto &n : part.nodes)
        if (n.type == "Property") n.propertyId = params.contains(n.propertyId) ? params.at(n.propertyId) : -1;
    const auto delta = position - part.nodes.front().position;
    return paste(doc, std::move(part.nodes), delta);
}

inline ShaderGraphDocument previewBranch(const ShaderGraphDocument &doc)
{
    Selection reachable;
    std::vector<ShaderGraphLink> todo{doc.outputColor, doc.outputAlpha, doc.vertexPosition, doc.vertexNormal};
    while (!todo.empty())
    {
        auto link = todo.back();
        todo.pop_back();
        if (!link.IsValid() || !reachable.insert(link.nodeId).second) continue;
        if (auto n = FindShaderGraphNode(doc, link.nodeId))
            todo.insert(todo.end(), {n->inputA, n->inputB, n->inputT, n->inputUV});
    }
    auto branch = extract(doc, reachable);
    branch.outputColor = doc.outputColor;
    branch.outputAlpha = doc.outputAlpha;
    branch.vertexPosition = doc.vertexPosition;
    branch.vertexNormal = doc.vertexNormal;
    return branch;
}

// Push only the stack below a newly opened tile. Work top to bottom so a
// displaced node can make room for its successor without reordering the stack.
template<class Size>
void makePreviewRoom(ShaderGraphDocument &doc, const Selection &expanded, Size measure)
{
    if (expanded.empty()) return;
    std::vector<ShaderGraphNode *> order;
    for (auto &node : doc.nodes) order.push_back(&node);
    std::stable_sort(order.begin(), order.end(), [](auto a, auto b) {
        return a->position.y < b->position.y;
    });
    struct Obstacle { float left, right, bottom; };
    std::vector<Obstacle> obstacles;
    for (auto node : order)
    {
        const auto size = measure(*node);
        const float x = node->position.x;
        const float y = node->position.y;
        for (const auto &above : obstacles)
            if (x < above.right && x + size.x > above.left && y < above.bottom)
                node->position.y = std::max(node->position.y, above.bottom + 24.f);
        if (node->position.y != y || expanded.contains(node->id))
            obstacles.push_back({x, x + size.x, node->position.y + size.y});
    }
}

// Resolve depths before editing positions so a cyclic graph is left untouched.
inline bool arrange(ShaderGraphDocument &doc, const std::function<float(const ShaderGraphNode &)> &height = {})
{
    std::map<int, int> depths;
    std::function<int(const ShaderGraphNode &)> visit = [&](const ShaderGraphNode &node) {
        if (depths.contains(node.id)) return depths.at(node.id);
        depths[node.id] = -1;
        int depth = 0;
        for (auto &pin : GetShaderGraphNodeInputPins(node))
        {
            auto link = GetShaderGraphNodeInputLink(node, pin.name);
            if (auto *src = FindShaderGraphNode(doc, link.nodeId))
            {
                int level = visit(*src);
                if (level < 0) return -1;
                depth = std::max(depth, level + 1);
            }
        }
        return depths[node.id] = depth;
    };
    for (auto &node : doc.nodes)
        if (visit(node) < 0) return false;
    std::map<int, float> y;
    for (auto &node : doc.nodes)
    {
        int level = depths[node.id];
        node.position = {48.f + level * 400.f, 48.f + y[level]};
        y[level] += height ? height(node) + 64.f : (node.type == "Preview" || node.previewExpanded ? 420.f : 160.f);
    }
    return true;
}
} // namespace Canis::GraphEditing
