// Particle effects. A wire carries the program of an effect: its layers of particles with
// their forces, looks and events. Simulation plays that program to any time.
//
// The engine plays saved effects with a copy of this file, effect_simulation.cpp, effect_archive.hpp,
// ../parallel.hpp, ../spatial.hpp, effect_view.hpp and effect_gl.hpp. After changing one of them run
// scripts/engine-effects.sh, which the test effect-engine-sources checks.
#pragma once
#include "value.hpp"
#include "../spatial.hpp"
#include <functional>
#include <stop_token>

namespace canis::graph {
using FVec = std::array<float, 3>;
inline FVec narrow(const DVec &p) { return {float(p[0]), float(p[1]), float(p[2])}; }

// Loudness or any other signal at 60 values per second. It repeats after its end.
struct Envelope {
    std::vector<float> level;
    float at(int64_t tick) const { return level.empty() ? 1 : level[size_t(tick) % level.size()]; }
};
// Triangles to emit from, or to bounce on.
struct Skin {
    std::vector<double> triangles; // nine numbers each
    std::vector<float> area;       // running sum, weighted by the density field
    std::vector<FVec> normal;
    size_t size() const { return normal.size(); }
};
struct Collider {
    Skin skin;
    std::unique_ptr<spatial::RayTree> tree;
    DVec low{}, high{};
    // Free distance around each cell, so most particles never test a triangle.
    std::array<int, 3> cells{};
    double cell = 1;
    std::vector<uint8_t> gap;
    explicit Collider(Skin s);
    // Whether a move of this length could touch the mesh.
    bool near(const FVec &p, float length) const;
};

struct Burst {
    int count = 0;
    float at = 0, every = 0; // seconds, once when `every` is 0
};
struct Birth {
    enum Shape { point, sphere, shell, box, ring, disc, mesh, points } shape = point;
    FVec offset{}, size{}; // half extents for a box, otherwise radius in x
    std::shared_ptr<const Skin> skin;
    std::shared_ptr<const Points> places;
    float rate = 0, start = 0, stop = 0; // particles and seconds. 0 never stops
    std::vector<Burst> bursts;
    float life = 2, lifeSpread = .3f;
    FVec direction{0, 1, 0};
    float speed = 0, speedSpread = .3f, spread = 0; // spread in radians
    float outward = 0, around = 0;                  // along the surface normal, and around the Y axis
    int capacity = 20000;
    uint32_t seed = 0;
};
struct Force {
    enum Kind { gravity, drag, wind, vortex, attract, curl, field, plane, mesh } kind;
    enum Impact { bounce, stop, die };
    float p[7]{};
    Impact impact = bounce;
    std::shared_ptr<const Field> samples;
    std::shared_ptr<const Collider> collider;
};
// Settings that follow a level: 1 is as authored, 0 is off. Each response says how strongly.
struct Drive {
    std::shared_ptr<const Envelope> signal;
    float level = 1, rate = 1, speed = 0, size = 0, light = 0, life = 0;
    float now(int64_t tick) const { return level * (signal ? signal->at(tick) : 1); }
    static float follow(float response, float level) { return std::max(0.f, 1 + response * (level - 1)); }
};
struct Look {
    enum Kind { sprite, trail, mesh, light } kind = sprite;
    enum Blend { glow, smoke, fire } blend = glow; // added, layered, or light over smoke
    std::shared_ptr<const Image> image;
    std::shared_ptr<const Parts> parts;
    float stretch = 0;       // seconds of travel
    float soft = .8f;        // edge of the plain dot
    float lit = 0;           // share of the colour that needs light
    float relief = 0;        // how much thick and thin parts of the picture turn to and from the sun
    float loops = 1;         // times a flipbook plays over a life
    float scale = 1;         // of the particle's size
    float seconds = .2f, taper = 1; // trail
    float range = 3, power = 1;     // light
    int most = 8;
    bool align = false, variants = false;
    float tumble = 0; // radians per second
};
enum class Event { none, birth, death, impact, travel };
constexpr int curveSteps = 64;
struct Layer {
    std::string name;
    Birth birth;
    std::vector<Force> forces;
    std::vector<Drive> drives;
    std::vector<Look> looks; // a soft dot when empty
    std::array<float, curveSteps + 1> size; // metres across
    std::array<std::array<float, 4>, curveSteps + 1> color; // linear light, opacity last
    float sizeSpread = .3f;
    float turn = 0, spin = 0, spinSpread = 0; // radians, random start and speed
    int parent = -1; // layer whose events make these particles
    Event event = Event::none;
    int count = 1;         // per event
    float travelRate = 20; // events per second for Event::travel
    float inherit = 0, chance = 1;
    Matrix place;
    bool leave = false; // on something that moves, particles stay where they were born
    Layer();
    float trailSeconds() const;
    float sizeAt(float t) const;
    std::array<float, 4> colorAt(float t) const;
};
// A sun and an open sky, in linear light.
struct Daylight {
    FVec sun{.48f, .74f, .47f}; // towards it
    FVec light{}, sky{}, ground{};
    float shade = 1; // how much smoke darkens what lies behind it from the sun
};
struct Effect {
    std::vector<Layer> layers;
    std::shared_ptr<const Parts> scene; // shown around the effect, not simulated
    double seconds = 4, prewarm = 0;
    std::shared_ptr<const Daylight> day; // a dark studio when empty
};

// The particles of one layer. Positions are in the layer's own space.
struct Cloud {
    std::vector<float> x, y, z, vx, vy, vz, age, life, scale, held;
    std::vector<uint32_t> id;
    std::vector<float> history; // trail positions, `samples` per particle
    int samples = 0;
    uint32_t born = 0;
    float carry = 0;
    size_t size() const { return id.size(); }
    size_t bytes() const { return size() * (11 * 4) + history.size() * 4; }
    bool alive(size_t i) const { return age[i] < life[i]; }
};
struct SimulationStats {
    size_t live = 0, dropped = 0;
    uint64_t born = 0, impacts = 0, events = 0;
};
// The same effect always gives the same particles at a time, whichever way it was reached
// and however many threads ran.
class Simulation {
  public:
    static constexpr int rate = 60;
    explicit Simulation(std::shared_ptr<const Effect> effect, size_t budget = size_t(256) << 20);
    // Where a layer stands at a time in seconds after the prewarm, for effects on something that
    // moves. It must depend on nothing else, so that seeking and playing agree. Particles of
    // layers that leave them behind are then held in the space the layer has at rest.
    std::function<Matrix(int layer, double seconds)> path;
    // Moves to a time in seconds after the prewarm. Going back restarts from a checkpoint.
    void seek(double seconds, std::stop_token stop = {});
    void step();
    double seconds() const;
    int64_t tick() const { return now.tick; }
    const Effect &effect() const { return *program; }
    std::shared_ptr<const Effect> shared() const { return program; }
    const std::vector<Cloud> &clouds() const { return now.clouds; }
    SimulationStats stats() const;
    // Fingerprint of every particle. Equal states are bit for bit the same.
    uint64_t digest() const;
    size_t checkpoints() const { return saved.size(); }
    // Slot of a trail's newest sample, and how far it is towards the next.
    static int trailEvery(const Layer &l, int samples);

  private:
    struct Hit { // something that makes particles in another layer
        Event event;
        FVec p, v, n;
    };
    struct State {
        int64_t tick = 0;
        std::vector<Cloud> clouds;
        SimulationStats stats;
        size_t bytes() const;
    };
    std::shared_ptr<const Effect> program;
    size_t budget, held = 0;
    int64_t spacing = 30;
    State now;
    std::map<int64_t, State> saved;
    std::vector<std::vector<int>> children;
    std::vector<Matrix> away; // parent space to this layer's space
    void update(int layer, std::vector<Hit> &hits);
    void compact(Cloud &c) const;
    void spawn(int layer, int count, float early, const Hit *from, std::vector<Hit> *births);
    Matrix moved(int layer, int64_t tick) const; // from where a layer is at rest to where it is then
    void keep();
};
// Colors written as stops, such as 0 #fff3b8, 1 #4a1208, in linear light.
struct ColorStop {
    float at;
    std::array<float, 3> color;
};
std::vector<ColorStop> colorStops(const std::string &text);
std::array<float, 3> colorAt(const std::vector<ColorStop> &stops, float t);
// Random number in 0..1 that depends only on its arguments.
float chance(uint32_t seed, uint32_t id, uint32_t slot);
Skin skin(const Parts &parts, const Field *density = nullptr);
// Moves an effect. Wind marked as steady keeps its sideways speed in metres a second.
void placeEffect(Effect &e, const Matrix &m);
// Adds an effect that has already run for `start` seconds.
void addEffect(Effect &all, Effect e, double start);
} // namespace canis::graph
