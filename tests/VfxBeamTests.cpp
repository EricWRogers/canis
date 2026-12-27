#include <Canis/VfxGraph.hpp>
#include <Canis/External/tinygltf/json.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace Canis;
using Json = nlohmann::json;

static void check(bool pass, const char *message) {
    if (!pass)
        throw std::runtime_error(message);
}

int main() {
    auto graph = Json::parse(VfxPreset("Beam"));
    graph["parameters"]["Length"] = .095;
    auto &beam = graph["emitters"][0];
    beam["sizeCurve"] = {{0, .012}, {1, .012}};
    beam["sweepTime"] = .1;
    beam["riseTime"] = 0;
    VfxSystem system;
    system.Load(graph.dump());
    auto capture = [&](const Matrix4 &model) {
        std::vector<VfxVertex> vertices;
        bool ok = system.VisitPreview(
            glm::translate(Matrix4(1), Vector3(0, 0, -1)), [](const auto &) {},
            [&](const auto &batch, unsigned alpha, const auto &) {
                check(!alpha, "Beam should be additive");
                vertices = batch;
            }, model);
        check(ok, "No preview");
        for (const auto &v : vertices)
            check(std::isfinite(glm::length(v.center)), "Non-finite vertex");
        return vertices;
    };
    Matrix4 rest(1);
    system.Advance(.3f);
    auto base = capture(rest);
    check(!base.empty(), "Missing beam");
    auto model = glm::rotate(glm::translate(rest, Vector3(.01f, 0, 0)), .25f, Vector3(0, 0, 1));
    system.Advance(1.f / 60);
    auto second = capture(model);
    check(second.size() == base.size() + 6, "Expected a swept quad");
    check(std::abs(second[0].center.x - .01f) < .00001f, "Root missed the socket");
    check(std::abs(second[1].center.x - (.01f - .095f * std::sin(.25f))) < .00001f,
          "Tip missed its rotation");
    check(std::abs(second[2].center.y - .095f) < .00001f && second[5].center.x == 0,
          "Both prior endpoints must stay in world space");
    check(second[2].tint.a < second[1].tint.a, "Past sample did not fade");
    check(capture(model).size() == second.size(), "Paused frame created samples");
    system.Advance(1.f / 60);
    check(capture(glm::translate(rest, Vector3(1, 0, 0))).size() == base.size(),
          "Teleport left a trail");
    system.Advance(.2f);
    check(capture(rest).size() == base.size(), "Stale sweep after seek");
    system.Restart();
    system.Advance(.3f);
    check(capture(model).size() == base.size(), "Restart retained history");
    graph["parameters"]["Extend"] = 0;
    system.Load(graph.dump());
    system.Advance(.3f);
    check(capture(model).empty(), "Deactivated beam still visible");
    graph["parameters"]["Extend"] = 1.1;
    try {
        system.Load(graph.dump());
    } catch (const std::runtime_error &) {
        std::cout << "Beam controls, transforms, sweep, reset and validation passed\n";
        return 0;
    }
    throw std::runtime_error("Invalid activation accepted");
}
