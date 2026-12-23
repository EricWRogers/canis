#pragma once
#include <Canis/Dialog.hpp>
#include <map>
#include <set>

namespace Canis {
struct DialogChoice {
    std::string label, target, require, exclude, grant, event;
};

struct DialogNode {
    std::string speaker, text;
    std::vector<DialogChoice> choices;
    float x = 0, y = 0;
};

struct DialogGraph {
    std::string start;
    std::map<std::string, DialogNode> nodes;
    static DialogGraph Load(const std::string& path);
    void Validate() const;
    void Save(const std::string& path) const;
};

// Keep flags between conversations by passing Flags() back to Start.
class DialogSession {
  public:
    using Facts = std::set<std::string>;
    void Start(DialogGraph graph, Facts facts = {});
    void Tick(float dt) { m_line.Tick(dt); }
    bool Finished() const { return m_current.empty(); }
    bool Revealed() const { return m_line.Revealed(); }
    std::string VisibleText() const { return m_line.VisibleText(); }
    const std::string& Current() const { return m_current; }
    const DialogNode& Node() const { return m_graph.nodes.at(m_current); }
    const Facts& Flags() const { return m_facts; }
    std::vector<DialogChoice> Choices() const;
    // Reveal a line, or dismiss a terminal node. Never auto-select a choice.
    void Continue();
    // Returns the chosen gameplay event once, at the transition.
    std::string Choose(std::size_t index);

  private:
    void Enter(const std::string& id);
    DialogGraph m_graph;
    DialogPlayback m_line;
    Facts m_facts;
    std::string m_current;
};
} // namespace Canis
