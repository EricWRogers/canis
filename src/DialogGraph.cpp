#include <Canis/DialogGraph.hpp>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <yaml-cpp/yaml.h>

namespace Canis {
DialogGraph DialogGraph::Load(const std::string& path) {
    const auto root = YAML::LoadFile(path);
    DialogGraph graph;
    graph.start = root["start"].as<std::string>();
    if (!root["nodes"].IsMap()) throw std::runtime_error("Expected a map of dialog nodes");
    for (auto entry : root["nodes"]) {
        const auto id = entry.first.as<std::string>();
        const auto data = entry.second;
        DialogNode node;
        node.speaker = data["speaker"].as<std::string>();
        node.text = data["text"].as<std::string>();
        node.x = data["x"].as<float>(0);
        node.y = data["y"].as<float>(0);
        if (data["choices"] && !data["choices"].IsSequence())
            throw std::runtime_error("Expected a choice list at " + id);
        for (const auto& c : data["choices"])
            node.choices.push_back({c["label"].as<std::string>(), c["target"].as<std::string>(),
                                    c["require"].as<std::string>(""), c["exclude"].as<std::string>(""),
                                    c["grant"].as<std::string>(""), c["event"].as<std::string>("")});
        if (!graph.nodes.emplace(id, node).second) throw std::runtime_error("Duplicate node " + id);
    }
    graph.Validate();
    return graph;
}

void DialogGraph::Validate() const {
    if (!nodes.count(start) || start.empty()) throw std::runtime_error("Invalid start node");
    for (const auto& [id, node] : nodes) {
        if (id.empty() || node.speaker.find_first_not_of(" \t\r\n") == std::string::npos ||
            !std::isfinite(node.x) || !std::isfinite(node.y))
            throw std::runtime_error("Invalid node or speaker: " + id);
        DialogDocument{id, true, true, 60, 0, {node.text}}.Validate();
        bool fallback = node.choices.empty();
        for (const auto& choice : node.choices) {
            if (!nodes.count(choice.target) || choice.label.find_first_not_of(" \t\r\n") == std::string::npos)
                throw std::runtime_error("Invalid choice at " + id + " -> " + choice.target);
            if (!choice.require.empty() && choice.require == choice.exclude)
                throw std::runtime_error("Contradictory condition at " + id);
            fallback |= choice.require.empty() && choice.exclude.empty();
        }
        if (!fallback) throw std::runtime_error("Add an unconditional choice at " + id);
    }
    std::set<std::string> seen{start}, exits;
    std::vector<std::string> pending{start};
    std::map<std::string, std::vector<std::string>> incoming;
    while (!pending.empty()) {
        auto id = pending.back();
        pending.pop_back();
        for (const auto& c : nodes.at(id).choices) {
            if (seen.insert(c.target).second) pending.push_back(c.target);
            if (c.require.empty() && c.exclude.empty()) incoming[c.target].push_back(id);
        }
    }
    for (const auto& [id, node] : nodes) {
        if (!seen.count(id)) throw std::runtime_error("Unreachable node: " + id);
        if (node.choices.empty()) {
            exits.insert(id);
            pending.push_back(id);
        }
    }
    while (!pending.empty()) {
        auto id = pending.back();
        pending.pop_back();
        for (const auto& parent : incoming[id])
            if (exits.insert(parent).second) pending.push_back(parent);
    }
    if (exits.size() != nodes.size())
        throw std::runtime_error("Every node needs an unconditional route to an ending");
}

void DialogGraph::Save(const std::string& path) const {
    Validate();
    if (std::filesystem::path(path).extension() != ".dialoggraph")
        throw std::runtime_error("Use a .dialoggraph filename");
    YAML::Node root;
    root["start"] = start;
    for (const auto& [id, node] : nodes) {
        auto n = root["nodes"][id];
        n["speaker"] = node.speaker;
        n["text"] = node.text;
        n["x"] = node.x;
        n["y"] = node.y;
        for (const auto& c : node.choices) {
            YAML::Node edge;
            edge["label"] = c.label;
            edge["target"] = c.target;
            if (!c.require.empty()) edge["require"] = c.require;
            if (!c.exclude.empty()) edge["exclude"] = c.exclude;
            if (!c.grant.empty()) edge["grant"] = c.grant;
            if (!c.event.empty()) edge["event"] = c.event;
            n["choices"].push_back(edge);
        }
    }
    const auto tmp = path + ".tmp";
    std::ofstream file(tmp);
    file << root << '\n';
    file.close();
    if (!file) throw std::runtime_error("Could not write " + tmp);
    std::filesystem::rename(tmp, path);
}

void DialogSession::Start(DialogGraph graph, Facts facts) {
    graph.Validate();
    m_graph = std::move(graph);
    m_facts = std::move(facts);
    Enter(m_graph.start);
}
void DialogSession::Enter(const std::string& id) {
    m_current = id;
    m_line.Start(DialogDocument{id, true, true, 48, 0, {Node().text}});
}
std::vector<DialogChoice> DialogSession::Choices() const {
    std::vector<DialogChoice> result;
    if (!Finished() && Revealed())
        for (const auto& c : Node().choices)
            if ((c.require.empty() || m_facts.count(c.require)) &&
                (c.exclude.empty() || !m_facts.count(c.exclude)))
                result.push_back(c);
    return result;
}
void DialogSession::Continue() {
    if (Finished()) return;
    if (!Revealed())
        m_line.Continue();
    else if (Node().choices.empty()) {
        m_line.Continue();
        m_current.clear();
    }
}
std::string DialogSession::Choose(std::size_t index) {
    const auto choice = Choices().at(index);
    if (!choice.grant.empty()) m_facts.insert(choice.grant);
    Enter(choice.target);
    return choice.event;
}
} // namespace Canis
