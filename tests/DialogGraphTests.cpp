#include <Canis/DialogGraph.hpp>
#include <filesystem>
#include <iostream>
#include <stdexcept>
using namespace Canis;
void check(bool ok) {
    if (!ok) throw std::runtime_error("Dialog assertion failed");
}
template <class F> void rejects(F f) {
    try {
        f();
    } catch (const std::exception&) {
        return;
    }
    check(false);
}
int main(int argc, char** argv) {
    DialogGraph g;
    g.start = "start";
    g.nodes["start"] = {
        "Pip",
        "Héllo",
        {{"Ask", "loop", "", "key", "key", "found"}, {"Unlock", "end", "key"}, {"Leave", "end"}}};
    g.nodes["loop"] = {"Pip", "Again?", {{"Return", "start"}}};
    g.nodes["end"] = {"Pip", "Bye"};
    auto file = (std::filesystem::current_path() / "roundtrip.dialoggraph").string();
    g.Save(file);
    DialogSession s;
    s.Start(DialogGraph::Load(file));
    std::filesystem::remove(file);
    check(s.Choices().empty());
    rejects([&] { s.Choose(0); });
    s.Tick(.05f);
    check(s.VisibleText() == "Hé");
    s.Continue();
    check(s.Choices().size() == 2 && s.Choose(0) == "found");
    s.Continue();
    s.Choose(0);
    s.Continue();
    check(s.Choices()[0].label == "Unlock");
    s.Choose(0);
    s.Continue();
    s.Continue();
    check(s.Finished());
    s.Start(g, s.Flags());
    s.Continue();
    check(s.Choices()[0].label == "Unlock");
    auto bad = g;
    bad.nodes["loop"].choices[0].target = "bad";
    rejects([&] { bad.Validate(); });
    bad = g;
    bad.nodes["loop"].choices[0].target = "loop";
    rejects([&] { bad.Validate(); });
    bad = g;
    bad.nodes["loop"].choices[0].require = "x";
    rejects([&] { bad.Validate(); });
    bad = g;
    bad.nodes["orphan"] = g.nodes.at("end");
    rejects([&] { bad.Validate(); });
    if (argc > 1) {
        s.Start(DialogGraph::Load(argv[1]));
        s.Continue();
        s.Choose(0);
        s.Continue();
        s.Choose(0);
        s.Continue();
        check(s.Choose(0) == "learn_frost");
        s.Continue();
        check(s.Choose(0) == "freeze_ford");
        s.Continue();
        s.Continue();
        check(s.Finished());
    }
    std::cout << "Dialog graph passed\n";
}
