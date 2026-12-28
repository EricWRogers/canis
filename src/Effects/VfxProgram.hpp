// Plays the program of a saved effect: the simulation and the drawing of Canis Assets. Effects of one
// file share their pictures and models, so many of them cost little more than their particles.
#pragma once
#include <Canis/OpenGL.hpp>
#include <Canis/VfxGraph.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>
// Needs threads that join by themselves and desktop shaders. Elsewhere the emitters of the file play.
#if defined(__cpp_lib_jthread) && !defined(__EMSCRIPTEN__)
#define CANIS_VFX_PROGRAM 1
#include "Names.hpp"
#include "effect_view.hpp"

namespace Canis {
class VfxProgram {
  public:
    using Painter = EffectView::Painter;
    struct Shared; // what effects of one file have in common
    // `images` are PNG files as base64, by name.
    VfxProgram(const std::string &data, const std::map<std::string, std::string> &images);
    ~VfxProgram();
    VfxProgram(const VfxProgram &) = delete;
    void restart();
    void tick();
    void place(const Matrix4 &model); // where the effect stands at the next tick
    std::vector<VfxLighting::Point> lights(const Matrix4 &model) const;
    void draw(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model, const VfxLighting &lighting) const;

    // Everything one picture shows, for a renderer. Distances in metres are b / (depth * 2 - 1 + a) with
    // OpenGL's depth.
    struct Scene {
        Painter::Frame frame;
        canis::graph::Daylight day;
        float away = 0; // metres that the eye was moved back, for an orthographic view
    };
    Scene scene(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model, const VfxLighting &lighting, int width, int height) const;
    const Painter &painter() const;
    const std::shared_ptr<Shared> &shared() const { return common; }
    const canis::graph::Simulation &simulation() const { return *sim; }

  private:
    std::shared_ptr<Shared> common;
    std::unique_ptr<canis::graph::Simulation> sim;
    std::optional<Matrix4> start, before, now; // when it began, at the last tick and at the next one
    bool leaves = false;
    void arrange(const Matrix4 &model) const;
    Matrix4 rest() const;
};
} // namespace Canis
#endif
