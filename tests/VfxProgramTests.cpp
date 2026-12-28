// Effects that carry the simulation of Canis Assets, with the fixture made by its editor: smoke that
// stays in the world and a light, after two seconds of prewarm.
#include "../src/Effects/VfxProgram.hpp"
#include <Canis/External/tinygltf/json.hpp>
#include <fstream>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>

using namespace Canis;
using Json = nlohmann::json;

static void check(bool pass, const char *message) {
    if (!pass) throw std::runtime_error(message);
}

int main(int count, char **arguments) {
    check(count > 1, "Give the fixture");
#ifdef CANIS_VFX_PROGRAM
    std::ifstream file(arguments[1]);
    const auto graph = Json::parse(file);
    VfxSystem system;
    system.Load(graph.dump());
    check(system.Program(), "The program was not read");
    const auto sim = [&]() -> const auto & { return system.Program()->simulation(); }; // a restart makes a new one
    const Matrix4 rest(1);
    // It is already running, and the first picture does not depend on a tick.
    const size_t begun = sim().clouds()[0].size();
    check(begun > 80, "The prewarm is missing");
    const auto lamps = system.Lights(rest);
    check(!lamps.empty() && lamps[0].range > 0, "The light is missing");
    // The ship flies along X for a second. Smoke born on the way stays there.
    const auto at = [&](float seconds) { return glm::translate(rest, Vector3(10 * seconds, 0, 0)); };
    system.SetTransform(at(0));
    for (int i = 1; i <= 60; ++i) system.SetTransform(at(i / 60.f)), system.Advance(1.f / 60);
    const auto scene = system.Program()->scene(glm::perspective(1.f, 1.f, .1f, 100.f), glm::lookAt(Vector3(5, 2, 20), Vector3(5, 0, 0), Vector3(0, 1, 0)), at(1), {}, 64, 64);
    check(!scene.frame.items.empty(), "Nothing to draw");
    const auto &cloud = sim().clouds()[0];
    size_t fresh = 0;
    for (size_t i = 0; i < cloud.size(); ++i) {
        if (!cloud.alive(i)) continue;
        const float place = cloud.x[i];
        const float want = std::max(0.f, 1 - cloud.age[i]) * 10;
        check(std::abs(place - want) < .5f, "Smoke does not stay where it was born");
        fresh += cloud.age[i] < 1;
    }
    check(fresh > 20, "No smoke was born on the way");
    check(std::abs(system.Lights(at(1))[0].position.x - 10) < .5f, "The light does not follow");
    // A second start is like the first one.
    system.Restart();
    check(sim().clouds()[0].size() == begun, "Restart does not begin again");
    // Two effects of one file share pictures and models, but not particles.
    VfxSystem other;
    other.Load(graph.dump());
    check(other.Program()->shared() == system.Program()->shared(), "The file was read twice");
    other.Advance(.5f);
    check(sim().tick() != other.Program()->simulation().tick(), "Two effects share their particles");
    // A saved field: particles born around the axis at x = 0..1 are carried round it at one radian a second.
    if (count > 2) {
        std::ifstream more(arguments[2]);
        VfxSystem turning;
        turning.Load(std::string(std::istreambuf_iterator<char>(more), {}));
        check(turning.Program(), "The program with a field was not read");
        turning.Advance(1.5f);
        const auto &c = turning.Program()->simulation().clouds()[0];
        check(c.size() > 50, "The field left no particles");
        for (size_t i = 0; i < c.size(); ++i)
            check(c.age[i] < .5f || std::abs(c.vx[i] + c.y[i]) + std::abs(c.vy[i] - c.x[i]) < .25f, "The field does not turn the particles");
    }
    // Files without a program, and programs from later versions, play their emitters.
    auto old = graph, later = graph;
    old.erase("program");
    later["program"]["data"] = "/////w==";
    for (const auto &g : {old, later}) {
        VfxSystem plain;
        plain.Load(g.dump());
        check(!plain.Program() && plain.Lights(rest).empty(), "The emitters should play");
        plain.Advance(.5f);
        check(Json::parse(plain.Stats()).value("live", 0) > 0, "The emitters are silent");
    }
#endif
    std::cout << "Effect programs passed\n";
}
