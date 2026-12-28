#include <Canis/External/tinygltf/json.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/VfxGraph.hpp>
#include "TextureSamplerBinding.hpp"
#include "Effects/VfxProgram.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/type_ptr.hpp>
#include <map>
#include <set>
#include <stdexcept>

namespace Canis {
using Json = nlohmann::json;
namespace {
using V = Vector3;
using C = Color;
struct Spec {
    const char *key;
    float def, min, max;
};
using Specs = std::vector<Spec>;
const std::map<std::string, Specs> modules = {
    {"spiral", {{"turns", 1, -10, 10}, {"endRadius", 0, 0, 20}, {"rise", 1, -20, 20},
                {"bulge", 0, -10, 10}, {"power", 1, .25f, 5}}},
    {"travel", {{"x", 3, -50, 50}, {"y", 0, -50, 50}, {"z", 0, -50, 50},
                {"arc", 0, -20, 20}, {"bend", 0, -20, 20}, {"sweep", 0, -20, 20}}},
    {"gravity", {{"x", 0, -50, 50}, {"y", -4, -50, 50}, {"z", 0, -50, 50}}},
    {"curl",
     {{"strength", 4, -60, 60},
      {"frequency", 1.5f, .01f, 20},
      {"speed", 1, -8, 8},
      {"octaves", 3, 1, 5}}},
    {"roomCollider", {{"halfWidth", 2.4f, .05f, 50}, {"height", 4, .05f, 50},
                      {"halfDepth", 2.4f, .05f, 50}, {"restitution", .45f, 0, 1}, {"killOnImpact", 0, 0, 1}}},
    {"sphereCollider",
     {{"x", 0, -20, 20},
      {"y", 1, -20, 20},
      {"z", 0, -20, 20},
      {"radius", 1, .001, 20},
      {"restitution", .6f, 0, 1}}},
    {"flock", {{"radius", .6f, .02f, 10}, {"cohesion", 3, 0, 30},
               {"alignment", 2, 0, 30}, {"separation", 2, 0, 30}}},
    {"debris", {{"contactRadius", .06f, .005f, 2}, {"mass", 1, .01f, 100},
                {"restitution", .42f, 0, 1}, {"friction", .15f, 0, 1}}},
    {"speedLimit", {{"speed", 5, .01f, 100}}},
    {"drag", {{"amount", .4f, 0, 20}}},
    {"vortex", {{"strength", 5, -40, 40}, {"lift", 1, -10, 10}}},
    {"turbulence", {{"strength", 3, 0, 30}, {"frequency", 2, .01f, 20}, {"speed", 1, -10, 10}}},
    {"attractor", {{"x", 0, -10, 10}, {"y", 1, -10, 10}, {"z", 0, -10, 10}, {"strength", 3, -30, 30}}},
    {"bounce", {{"floor", 0, -10, 10}, {"restitution", .55f, 0, 1}, {"friction", .1f, 0, 1}, {"killOnImpact", 0, 0, 1}}},
    {"killBelow", {{"floor", -1, -20, 20}}},
    {"wind", {{"x", 2, -20, 20}, {"y", 0, -20, 20}, {"z", 0, -20, 20}, {"response", 1, 0, 10}}}};
const Specs fields = {{"rate", 85, 0, 5000},     {"burst", 0, 0, 512},         {"delay", 0, 0, 20},
                      {"duration", 3, .05f, 60}, {"lifetime", 1.8f, .03f, 20}, {"radius", .12f, 0, 10},
                      {"speed", 3, 0, 40},       {"spread", .42f, 0, 3.142f},  {"size", .09f, .001f, 3},
                      {"endSize", .005f, 0, 3},  {"midSize", .058f, 0, 3},     {"inherit", 0, -2, 2},
                      {"stretch", .06f, 0, 1},   {"eventCount", 4, 1, 256},
                      {"eventDelay", 0, 0, 20}, {"trailEvery", 1, 1, 120},     {"softness", .8f, 0, 1},
                      {"ringTilt", 0, -180, 180}, {"ringStep", 0, -360, 360}, {"phase", 0, -360, 360},
                      {"radialSpeed", 0, -40, 40}, {"tangentSpeed", 0, -40, 40},
                      {"rotation", 0, -360, 360}, {"spin", 0, -1440, 1440},
                      {"pivotX", 0, -1, 1}, {"pivotY", 0, -1, 1}, {"aspect", 1, .05f, 8},
                      {"ringAlignment", 0, 0, 1}, {"trailSamples", 10, 2, 32},
                      {"density", 3, .01f, 24}, {"noiseScale", 3, .1f, 16}, {"steps", 12, 4, 32},
                      {"anisotropy", .16f, -.75f, .75f}, {"projectionDepth", .45f, .005f, 10},
                      {"normalCutoff", .3f, 0, 1}, {"wobble", .2f, 0, .5f},
                      {"lean", 1, -5, 5}, {"heat", 1, 0, 10}, {"flow", 2, 0, 12},
                      {"boltLength", 3, .01f, 30}, {"jaggedness", .15f, 0, 2}, {"forks", 3, 0, 8},
                      {"beamLength", 3, .001f, 100}, {"tipRatio", .58f, .01f, 1},
                      {"coreWidth", .58f, 0, 1}, {"fringeWidth", 3.5f, 1, 12},
                      {"corePower", 1, 0, 16}, {"fringePower", .32f, 0, 5},
                      {"activation", 1, 0, 1}, {"riseTime", 0, 0, 20}, {"fallTime", 0, 0, 20},
                      {"sweepTime", 0, 0, .15f}, {"sweepOpacity", .3f, 0, 1},
                      {"transmission", 0, 0, 1}, {"ior", 1.36f, 1, 2.5f},
                      {"shadow", 0, 0, 1}, {"distortion", 0, 0, 3},
                      {"spill", 0, 0, 5}, {"dripLength", 0, 0, 8}, {"dripSpeed", 1, 0, 8}};
enum Op { Gravity, Drag, Vortex, Turbulence, Attractor, Bounce, Kill, Wind, Curl, Sphere, Limit, Flock, Room, Debris, Travel, Spiral };
const std::map<std::string, Op> opcodes = {
    {"spiral", Spiral}, {"travel", Travel}, {"gravity", Gravity},       {"drag", Drag},           {"vortex", Vortex},
    {"turbulence", Turbulence}, {"attractor", Attractor}, {"bounce", Bounce},
    {"killBelow", Kill},        {"wind", Wind},           {"curl", Curl},
    {"sphereCollider", Sphere}, {"speedLimit", Limit}, {"flock", Flock}, {"roomCollider", Room}, {"debris", Debris}};
struct Block {
    Op op;
    float p[6]{};
};
struct Emitter {
    std::string name, shape, renderer, event, source;
    float rate, delay, duration, life, radius, speed, spread, size, end, mid, inherit, stretch, softness;
    float ringTilt, ringStep, phase, radialSpeed, tangentSpeed, rotation, spin;
    float pivotX, pivotY, aspect, ringAlignment;
    int trailSamples;
    float density, noiseScale, steps, anisotropy, projectionDepth, normalCutoff;
    float wobble, lean, heat, flow, spill, dripLength, dripSpeed;
    float boltLength, jaggedness;
    float beamLength, tipRatio, coreWidth, fringeWidth, corePower, fringePower;
    float activation, riseTime, fallTime, sweepTime, sweepOpacity;
    int forks;
    bool liquid() const { return renderer == "gel" || renderer == "ice" || renderer == "wave"; }
    C effects{0};
    bool alpha;
    float flockRadius = 0;
    unsigned int sequence = 0;
    int burst, count, eventDelay, trailEvery;
    bool travel = false, spiral = false;
    bool loop, enabled;
    V offset, direction;
    C startColor, midColor, endColor;
    std::vector<Block> blocks;
    std::vector<std::pair<float, float>> sizes;
    std::vector<std::pair<float, C>> colors;
    std::vector<V> surface;
    std::vector<float> weights;
    int sprite = -1;
    float carry = 0;
    C body{0}; // Contact radius, mass, restitution and tangential friction.
    float radiusAt(float t) const {
        if (sizes.empty())
            return .5f * (t < .5f ? glm::mix(size, mid, t * 2) : glm::mix(mid, end, t * 2 - 1));
        size_t k = 1;
        while (k + 1 < sizes.size() && sizes[k].first < t)
            ++k;
        auto &a = sizes[k - 1];
        auto &b = sizes[k];
        return .5f * glm::mix(a.second, b.second, (t - a.first) / (b.first - a.first));
    }
};
struct Particle {
    V p, v;
    float age, life;
    int emitter;
    std::array<V, 32> history;
    float angle = 0;
    int wall = 0; // Signed inward normal, 1 for X and 2 for Z.
    int head = 0;
    int samples = 1, pending = 0;
    V origin{0};
    int flightTicks = 0;
    float azimuth = 0;
};
#include "VfxCompute.inl"
void require(bool ok, const std::string &error) {
    if (!ok)
        throw std::runtime_error(error);
}
float numeric(const Json &val, float lo, float hi, std::string key) {
    require(val.is_number(), key + " must be numeric");
    float v = val.get<float>();
    require(std::isfinite(v) && v >= lo && v <= hi, key + " outside range");
    return v;
}
template <class T> T vec(const Json &j, const std::string &key, T fallback) {
    if (!j.contains(key))
        return fallback;
    const auto &a = j.at(key);
    require(a.is_array() && a.size() == fallback.length(), "Wrong vector size: " + key);
    for (int i = 0; i < fallback.length(); ++i)
        fallback[i] = numeric(a[i], -100, 100, key);
    return fallback;
}
void checkFields(const Json &j, std::set<std::string> keys, const Specs &specs = {}) {
    require(j.is_object(), "Expected an object");
    for (auto &spec : specs)
        keys.insert(spec.key);
    for (auto it = j.begin(); it != j.end(); ++it)
        require(keys.count(it.key()), "Unknown field: " + it.key());
}
Json controls(const Specs &specs) {
    Json out = Json::object();
    for (auto &s : specs)
        out[s.key] = {{"default", s.def}, {"min", s.min}, {"max", s.max}};
    return out;
}
} // namespace
std::string VfxControls() {
    Json schema = {{"version", 1},
                   {"compute", "Optional bool. One emitter without ribbons, flock, collision or kill modules. "
                               "CPU fallback on unsupported graphs or hardware."},
                   {"fields", controls(fields)},
                   {"shapes", {"point", "sphere", "ring", "box", "surface"}},
                   {"renderers", {"glow", "streak", "ribbon", "quad", "crystal", "volume", "decal", "gel", "basalt", "ice", "wave", "bolt", "beam"}},
                   {"blends", {"additive", "alpha"}},
                   {"events", {"birth", "death", "collision", "manual", "trail", "arrival"}},
                   {"presets", {"Aurora", "Fireworks", "Rain", "Orbit", "Cascade", "Plasma", "Beam"}},
                   {"capacity", {1, 32768}},
                   {"previewScale", {.25, 8}},
                   {"emitters", {1, 32}},
                   {"sprite", "Optional 64x64 RGBA8 image as hex, top row first. Used by quad and decal outputs."},
                   {"sizeCurve", "2..16 sorted [normalizedAge,size] keys, endpoints 0 and 1"},
                   {"gradient", "2..16 sorted [normalizedAge,r,g,b,a] keys, endpoints 0 and 1"},
                   {"surface", "Array of 3..12288 XYZ positions grouped by triangles. Sampled by area."},
                   {"maxModules", 24},
                   {"program", "Optional. An effect of Canis Assets, which plays instead of the emitters. Web builds play the emitters."}};
    for (auto &[name, specs] : modules)
        schema["modules"][name] = controls(specs);
    return schema.dump();
}
std::string VfxPreset(const std::string &name) {
    if (name == "Beam")
        return R"({"version":1,"capacity":32,"seed":7,"parameters":{"Length":3,"Extend":1},
            "emitters":[{"name":"Column","renderer":"beam","shape":"point","direction":[0,1,0],
            "rate":0,"burst":1,"speed":0,"duration":4,"lifetime":4,"beamLength":"$Length",
            "activation":"$Extend","riseTime":0.2,"fallTime":0.2,"sizeCurve":[[0,0.1],[1,0.1]],
            "gradient":[[0,1,0.09,0.38,1],[1,1,0.09,0.38,1]],"modules":[]}]})";
    auto j =
        Json::parse(R"({"version":1,"seed":71,"capacity":6000,"parameters":{"Swirl":6.0},"emitters":[
 {"name":"Spiral","rate":180,"shape":"ring","radius":0.54,"renderer":"ribbon","speed":2.3,"lifetime":2.2,"spread":0.18,"size":0.043,"midSize":0.033,"endSize":0.003,"startColor":[0.14,1,0.84,1],"midColor":[0.12,0.43,1,0.84],"endColor":[0.64,0.21,1,0],"modules":[{"op":"vortex","strength":"$Swirl","lift":0.5},{"op":"attractor","y":1.6,"strength":7},{"op":"turbulence","strength":1.2},{"op":"drag","amount":0.65}]},
 {"name":"Stars","shape":"sphere","radius":0.4,"renderer":"glow","rate":56,"size":0.085,"midSize":0.055,"lifetime":1.8,"startColor":[1,0.94,0.6,1],"midColor":[0.45,0.93,1,0.9],"endColor":[0.3,0.4,1,0],"modules":[{"op":"turbulence"},{"op":"drag"}]}]})");
    auto &a = j["emitters"][0];
    auto &b = j["emitters"][1];
    if (name == "Plasma") {
        a["renderer"] = "streak";
        a["rate"] = 2800;
        a["lifetime"] = 2.5;
        a["size"] = .022;
        a["midSize"] = .012;
        a["stretch"] = .028;
        a["modules"][2] = {{"op", "curl"}, {"strength", 4}};
        j["compute"] = true;
        j["capacity"] = 10000;
        j["emitters"].erase(j["emitters"].begin() + 1);
    } else if (name == "Fireworks") {
        a = {
            {"name", "Rocket"}, {"renderer", "streak"}, {"rate", 0},
            {"burst", 4},       {"duration", 1.4},      {"spread", .22},
            {"speed", 5},       {"lifetime", .92},      {"modules", Json::array({{{"op", "gravity"}}})}};
        b = {{"name", "Bloom"},
             {"source", "Rocket"},
             {"event", "death"},
             {"eventCount", 56},
             {"spread", 3.14},
             {"speed", 3.4},
             {"lifetime", 1.35},
             {"renderer", "ribbon"},
             {"modules", Json::array({{{"op", "gravity"}}, {{"op", "drag"}}})}};
    } else if (name == "Rain") {
        a = {{"name", "Rain"},
             {"offset", {0, 4, 0}},
             {"direction", {0, -1, 0}},
             {"shape", "box"},
             {"radius", 2.5},
             {"spread", .06},
             {"speed", 6},
             {"rate", 210},
             {"size", .022},
             {"midSize", .017},
             {"renderer", "streak"},
             {"startColor", {.3, .7, 1, 1}},
             {"midColor", {.15, .55, 1, .75}},
             {"modules", Json::array({{{"op", "gravity"}},
                                      {{"op", "bounce"}, {"restitution", .05}},
                                      {{"op", "killBelow"}, {"floor", .001}}})}};
        b["source"] = "Rain";
        b["event"] = "collision";
        b["eventCount"] = 3;
        b["speed"] = 1.5;
        b["spread"] = 1.35;
        b["lifetime"] = .32;
        b["radius"] = 0;
        b["modules"] = Json::array({{{"op", "gravity"}, {"y", -9}}});
    } else if (name == "Cascade") {
        a["name"] = "Cascade";
        a["shape"] = "box";
        a["renderer"] = "crystal";
        a["radius"] = .48;
        a["rate"] = 340;
        a["direction"] = {0, -1, 0};
        a["offset"] = {0, 3.9, 0};
        a["lifetime"] = 2.8;
        a["modules"] = Json::parse(
            R"([{"op":"curl","strength":4},{"op":"gravity"},{"op":"sphereCollider","radius":1.1,"y":1.65},{"op":"killBelow","floor":-0.6}])");
        a["sizeCurve"] = {{0., .01}, {.24, .09}, {.52, .065}, {1., 0.}};
        a["gradient"] = {
            {0., .2, .9, 1., 1.}, {.32, .05, .3, 1., .85}, {.68, .9, .2, 1., .8}, {1., 1., .3, .8, 0.}};
        b["source"] = "Cascade";
        b["event"] = "collision";
        b["radius"] = 0;
        b["eventCount"] = 3;
        b["spread"] = 3.14;
        b["speed"] = 1.2;
        b["lifetime"] = .42;
    } else if (name == "Orbit") {
        a["shape"] = "sphere";
        a["direction"] = {1, 0, 0};
        a["speed"] = 1.;
        a["radius"] = 1.;
        a["renderer"] = "streak";
        a["offset"] = {0, 1.5, 0};
        a["lifetime"] = 3.;
        b["source"] = "Spiral";
        b["event"] = "death";
        b["eventCount"] = 2;
        b["lifetime"] = .5;
    } else
        require(name == "Aurora", "Unknown VFX preset");
    return j.dump();
}
struct VfxSystem::State {
    std::vector<unsigned char> atlas;
    std::vector<Emitter> emitters;
    std::vector<Particle> particles;
    V room{0};
    float previewScale = 1;
    unsigned long long wallHits = 0, debrisHits = 0, rockHits = 0;
    float contactCell = 0;
    bool spatial = false;
    bool compute = false, gpu = false, hasFlock = false;
    int capacity = 0;
    uint32_t seed = 1, rng = 1;
    unsigned long long ticks = 0, spawned = 0, dropped = 0, events = 0;
    struct Pending { int target, wall; V position, velocity; };
    std::multimap<unsigned long long, Pending> pending;
    unsigned long long arrivals = 0;
    V lastArrival{0};
    double remainder = 0;
#ifdef CANIS_VFX_PROGRAM
    std::unique_ptr<VfxProgram> program; // plays instead of the emitters
#endif
    float unit() {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return (rng >> 8) / 16777216.f;
    }
    V direction(float angle, V axis) {
        float y = 1 - unit() * (1 - std::cos(angle)), a = unit() * 6.2831853f,
              r = std::sqrt(std::max(0.f, 1 - y * y));
        auto u = glm::normalize(glm::cross(axis, std::abs(axis.y) < .95f ? V(0, 1, 0) : V(1, 0, 0)));
        return axis * y + (u * std::cos(a) + glm::cross(axis, u) * std::sin(a)) * r;
    }
    void send(int from, const char *event, V p, V v, int wall = 0, int trailTick = 0) {
        for (int i = from + 1; i < int(emitters.size()); ++i) {
            auto &target = emitters[i];
            if (target.source == emitters[from].name && target.event == event && target.enabled) {
                if (trailTick % target.trailEvery) continue;
                ++events;
                if (!target.eventDelay)
                    spawn(i, target.count, p, v, wall);
                else if (pending.size() < size_t(capacity))
                    pending.emplace(ticks + target.eventDelay, Pending{i, wall, p, v});
                else
                    dropped += target.count;
            }
        }
    }
    void spawn(int i, int count, V pos = V(0), V velocity = V(0), int wall = 0) {
        auto &e = emitters[i];
        if (!e.enabled)
            return;
        for (int k = 0; k < count; k++) {
            if (int(particles.size()) >= capacity) {
                dropped += count - k;
                break;
            }
            V p = pos + e.offset;
            if (e.shape == "sphere")
                p += direction(3.141593f, V(0, 1, 0)) * e.radius * std::cbrt(unit());
            V launch(0);
            float angle = 0, azimuth = 0;
            if (e.shape == "ring") {
                // Step zero preserves the original random sampling and RNG sequence.
                float a = e.phase + (e.ringStep == 0 ? unit() * 6.283185f : e.sequence++ * e.ringStep);
                azimuth = std::remainder(a, 6.2831853f);
                angle = azimuth * e.ringAlignment;
                V axis(0, std::sin(e.ringTilt), std::cos(e.ringTilt));
                V radial = V(std::cos(a), 0, 0) + axis * std::sin(a);
                V tangent = V(-std::sin(a), 0, 0) + axis * std::cos(a);
                p += radial * e.radius;
                launch = radial * e.radialSpeed + tangent * e.tangentSpeed;
            }
            if (e.shape == "surface") {
                size_t k =
                    std::lower_bound(e.weights.begin(), e.weights.end(), unit() * e.weights.back()) -
                    e.weights.begin();
                float r = std::sqrt(unit()), s = unit();
                p += e.surface[k * 3] * (1 - r) + e.surface[k * 3 + 1] * (r * (1 - s)) +
                     e.surface[k * 3 + 2] * (r * s);
            }
            if (e.shape == "box")
                p += V{unit() * 2 - 1, unit() * 2 - 1, unit() * 2 - 1} * e.radius;
            V dir = direction(e.spread, e.direction);
            V v = launch + velocity * e.inherit + dir * (e.speed * (.72f + .28f * unit()));
            Particle particle{p, v, 0, e.life, i, {}};
            particle.origin = e.spiral ? pos + e.offset : p;
            particle.azimuth = azimuth;
            particle.angle = angle;
            particle.wall = wall;
            particle.history[0] = p;
            if (e.renderer == "beam")
                particle.samples = 0;
            particles.push_back(particle);
            ++spawned;
            send(i, "birth", p, v);
        }
    }
    // Snapshot position and velocity before integrating. Each particle reads
    // the same neighborhood even when earlier updates remove particles.
    using Cell = std::array<int, 4>;
    struct Neighbor { V p, v; };
    std::map<Cell, std::vector<Neighbor>> grid;
    static Cell cell(const Particle &p, float radius) {
        auto index = [radius](float x) {
            return int(std::clamp(std::floor(x / radius), -1.e8f, 1.e8f));
        };
        return {p.emitter, index(p.p.x), index(p.p.y), index(p.p.z)};
    }
    V steer(const Particle &p, const float *q) const {
        auto key = cell(p, q[0]);
        V force(0);
        int count = 0;
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y)
                for (int z = -1; z <= 1; ++z) {
                    auto it = grid.find({key[0], key[1]+x, key[2]+y, key[3]+z});
                    if (it == grid.end())
                        continue;
                    for (auto &other : it->second) {
                        V d = other.p - p.p;
                        float r = glm::length(d);
                        if (r < .00001f || r >= q[0])
                            continue;
                        float repel = std::max(0.f, 1 - 2 * r / q[0]);
                        force += d * q[1] + (other.v - p.v) * q[2] - d * (q[3] * repel / r);
                        ++count;
                    }
                }
        return force / float(std::max(1, count));
    }
    // Debris contacts are resolved once per unordered pair. Dynamic bodies use
    // spheres, while rising basalt uses a moving, tapered capsule along its lean.
    void contacts(float dt) {
        std::map<Cell, std::vector<size_t>> buckets;
        struct Column {
            size_t index;
            V axis;
            float radius, growth;
        };
        // Build a conservative broad phase from this tick's animated geometry.
        // A column fits inside a cell of the largest bound, so 27 cells suffice.
        std::vector<Column> columns;
        float span = contactCell;
        const size_t count = particles.size();
        for (size_t i = 0; i < count; ++i) {
            auto &rock = particles[i];
            auto &e = emitters[rock.emitter];
            if (e.renderer != "basalt") continue;
            float r = e.radiusAt(rock.age / rock.life);
            if (r < .001f) continue;
            float seed = 12.73f * rock.p.x + 5.21f * rock.p.z;
            V axis(e.lean, 2 * e.aspect, .28f * sinf(seed));
            float growth = (r - e.radiusAt(std::max(0.f, rock.age - dt) / rock.life)) / dt;
            span = std::max(span, r * (glm::length(axis) + 1) + contactCell);
            columns.push_back({i, axis, r, growth});
        }
        std::map<Cell, std::vector<Column>> obstacles;
        for (auto &col : columns) {
            auto key = cell(particles[col.index], span);
            key[0] = 0;
            auto &bucket = obstacles[key];
            if (bucket.size() < 64) bucket.push_back(col);
        }
        for (size_t i = 0; i < count; ++i) {
            auto &p = particles[i];
            C a = emitters[p.emitter].body;
            if (a.x <= 0) continue;
            auto collide = [&](const Column &col) {
                auto &[index, axis, r, growth] = col;
                if (i == index) return;
                auto &rock = particles[index];
                V delta = p.p - rock.p;
                float u = std::clamp(glm::dot(delta, axis) / (r * glm::dot(axis, axis)), 0.f, 1.f);
                V separation = delta - r * u * axis;
                float width = .83f * (1 - .42f * u - .58f * std::pow(u, 8.f));
                float distance = glm::length(separation);
                float penetration = a.x + width * r - distance;
                if (penetration <= 0) return;
                V n = distance > 1.e-6f ? separation / distance : V(0,1,0);
                p.p += n * penetration;
                V surface = rock.v + growth * (axis * u + width * n);
                V relative = p.v - surface;
                float speed = glm::dot(relative, n);
                if (speed >= 0) return;
                p.v -= (1 + a.z) * speed * n + a.w * (relative - speed * n);
                ++rockHits;
                send(p.emitter, "collision", p.p, p.v);
            };
            if (!columns.empty()) {
                auto base = cell(p, span);
                for (int x = -1; x <= 1; ++x)
                    for (int y = -1; y <= 1; ++y)
                        for (int z = -1; z <= 1; ++z) {
                            auto it = obstacles.find({0, base[1] + x, base[2] + y, base[3] + z});
                            if (it != obstacles.end())
                                for (auto &col : it->second) collide(col);
                        }
            }
            auto key = cell(p, contactCell);
            key[0] = 0;
            for (int x = -1; x <= 1; ++x)
                for (int y = -1; y <= 1; ++y)
                    for (int z = -1; z <= 1; ++z) {
                        auto it = buckets.find({0,key[1]+x,key[2]+y,key[3]+z});
                        if (it == buckets.end()) continue;
                        for (auto j : it->second) {
                            auto &q = particles[j];
                            C b = emitters[q.emitter].body;
                            V d = p.p - q.p;
                            float distance = glm::length(d);
                            float overlap = a.x + b.x - distance;
                            if (overlap <= 0) continue;
                            V n = distance > 1.e-6f ? d / distance : V(1,0,0);
                            float share = b.y / (a.y + b.y);
                            p.p += n * (overlap * share);
                            q.p -= n * (overlap * (1 - share));
                            V relative = p.v - q.v;
                            float speed = glm::dot(relative, n);
                            if (speed >= 0) continue;
                            V impulse = (1 + std::min(a.z,b.z)) * speed * n +
                                        std::min(a.w,b.w) * (relative - speed * n);
                            p.v -= share * impulse;
                            q.v += (1 - share) * impulse;
                            ++debrisHits;
                            send(p.emitter, "collision", p.p, p.v);
                            send(q.emitter, "collision", q.p, q.v);
                        }
                    }
            auto &bucket = buckets[key];
            if (bucket.size() < 64) bucket.push_back(i);
        }
    }
    void step() {
        constexpr float dt = 1.f / 60;
        double now = ticks / 60.;
        ++ticks;
        while (!pending.empty() && pending.begin()->first <= ticks) {
            auto hit = pending.begin()->second;
            pending.erase(pending.begin());
            spawn(hit.target, emitters[hit.target].count, hit.position, hit.velocity, hit.wall);
        }
        for (int i = 0; i < int(emitters.size()); ++i) {
            auto &e = emitters[i];
            // Use the same tolerance for eligibility and boundary crossings.
            // A float delay such as 0.85 can otherwise skip its first burst.
            double t = now - e.delay + 1.e-6;
            if (!e.enabled || !e.source.empty() || e.event == "manual" || t < 0 ||
                (!e.loop && t >= e.duration))
                continue;
            e.carry += e.rate * dt;
            int n = int(e.carry);
            e.carry -= n;
            if (std::floor(t / e.duration) > std::floor((t - 1. / 60) / e.duration))
                n += e.burst;
            spawn(i, n);
        }
        if (hasFlock) {
            grid.clear();
            for (auto &p : particles) {
                float radius = emitters[p.emitter].flockRadius;
                if (radius > 0) {
                    auto &bucket = grid[cell(p, radius)];
                    if (bucket.size() < 32)
                        bucket.push_back({p.p, p.v});
                }
            }
        }
        for (int i = int(particles.size()) - 1; i >= 0; --i) {
            auto &p = particles[i];
            auto &e = emitters[p.emitter];
            p.age += dt;
            if (gpu) {
                ++p.pending;
                if (p.age >= p.life) {
                    p = particles.back();
                    particles.pop_back();
                }
                continue;
            }
            if (e.renderer == "ribbon") {
                p.head = (p.head + e.trailSamples - 1) % e.trailSamples;
                p.history[p.head] = p.p;
                p.samples = std::min(e.trailSamples, p.samples + 1);
            }
            for (auto &b : e.blocks) {
                auto q = b.p;
                V point(q[0], q[1], q[2]);
                switch (b.op) {
                case Spiral: {
                    // Sweep the original horizontal ring around its spawn point.
                    float t = std::min(1.f, ++p.flightTicks / (60.f * p.life));
                    float u = std::pow(t, q[4]);
                    float a = p.azimuth + 6.2831853f * q[0] * u;
                    float r = glm::mix(e.radius, q[1], u) + 4 * u * (1 - u) * q[3];
                    V next = p.origin + V(r * std::cos(a), q[2] * u, r * std::sin(a));
                    p.v = (next - p.p) / dt;
                    p.p = next;
                    p.age = t * p.life;
                    send(p.emitter, "trail", next, p.v, 0, p.flightTicks);
                    break;
                }
                case Travel: {
                  // Sample the authored curve in absolute time, without
                  // integrating drift.
                  float t = std::min(1.f, ++p.flightTicks / (60.f * p.life));
                  if (t > .999999f)
                    t = 1.f;
                  p.age = t * p.life;
                  V next = p.origin + t * point +
                           (4.f * t * (1.f - t)) * V(0, q[3], q[4]);
                  // Antisymmetric arc with stationary endpoints for water whips.
                  if (q[5] != 0) next.y += q[5] * 4.f * t * (1.f - t) * sinf(6.2831853f * t);
                  p.v = (next - p.p) / dt;
                  p.p = next;
                  send(p.emitter, "trail", next, p.v, 0, p.flightTicks);
                  if (t >= 1.f) {
                    ++arrivals;
                    lastArrival = next;
                    send(p.emitter, "arrival", next, p.v);
                  }
                  break;
                }
                case Debris: // Resolve contacts after all particles have
                             // advanced.
                  break;
                case Curl: {
                    // Curl of a periodic vector potential. Each component omits its own axis.
                    auto x = p.p * q[1] + V(1, .73, .47) * float(now) * q[2];
                    float amp = q[0] * dt;
                    for (int octave = 0; octave < int(q[3]); ++octave) {
                        p.v +=
                            V(cosf(x.y) - sinf(x.z), cosf(x.z) - sinf(x.x), cosf(x.x) - sinf(x.y)) * amp;
                        amp *= .5f;
                        x = x * 2.03f + V(.27, 1.1, 3.7);
                    }
                    break;
                }
                case Flock:
                    p.v += steer(p, q) * dt;
                    break;
                case Limit: {
                    float speed = glm::length(p.v);
                    if (speed > q[0])
                        p.v *= q[0] / speed;
                    break;
                }
                case Room: {
                    if (p.age >= p.life) break;
                    // Sweep the next integration step against the four local room planes.
                    float first = dt;
                    int wall = 0;
                    for (int axis : {0, 2}) {
                        float speed = p.v[axis];
                        if (std::abs(speed) < 1.e-7f) continue;
                        float time = (std::copysign(q[axis], speed) - p.p[axis]) / speed;
                        float y = p.p.y + time * p.v.y;
                        if (time >= 0 && time <= first && y >= 0 && y <= q[1]) {
                            first = time;
                            wall = (speed > 0 ? -1 : 1) * (axis == 0 ? 1 : 2);
                        }
                    }
                    if (wall) {
                        V contact = p.p + first * p.v;
                        int axis = std::abs(wall) == 1 ? 0 : 2;
                        p.v[axis] *= -q[3];
                        ++wallHits;
                        send(p.emitter, "collision", contact, p.v, wall);
                        if (q[4] >= .5f) {
                            p.age = p.life;
                            p.v = V(0);
                        }
                        p.p = contact - first * p.v;
                    }
                    break;
                }
                case Sphere: {
                    V d = p.p - point;
                    float len = glm::length(d);
                    if (len < q[3]) {
                        V normal = len > 1e-6f ? d / len : V(0, 1, 0);
                        p.p = point + normal * q[3];
                        float vn = glm::dot(normal, p.v);
                        if (vn < 0) {
                            p.v -= normal * ((1 + q[4]) * vn);
                            send(p.emitter, "collision", p.p, p.v);
                        }
                    }
                    break;
                }
                case Gravity:
                    p.v += point * dt;
                    break;
                case Drag:
                    p.v *= std::exp(-q[0] * dt);
                    break;
                case Wind:
                    p.v = glm::mix(p.v, point, 1 - std::exp(-q[3] * dt));
                    break;
                case Attractor: {
                    auto d = point - p.p;
                    p.v += d * (q[3] * dt / std::max(.25f, glm::length(d)));
                    break;
                }
                case Vortex: {
                    V d = p.p - e.offset;
                    p.v += V(-d.z * q[0], q[1], d.x * q[0]) * dt / std::max(1.f, glm::length(d));
                    break;
                }
                case Turbulence: {
                    auto x = p.p * q[1] + V(float(now) * q[2]);
                    p.v += V(std::sin(x.y) + std::cos(x.z), std::sin(x.z) + std::cos(x.x),
                             std::sin(x.x) + std::cos(x.y)) *
                           q[0] * dt;
                    break;
                }
                case Bounce:
                    if (p.p.y <= q[0] && p.v.y < 0) {
                        p.p.y = q[0];
                        p.v.y *= -q[1];
                        p.v.x *= 1 - q[2];
                        p.v.z *= 1 - q[2];
                        send(p.emitter, "collision", p.p, p.v);
                        if (q[3] >= .5f)
                            p.age = p.life;
                    }
                    break;
                case Kill:
                    if (p.p.y < q[0])
                        p.age = p.life;
                    break;
                }
            }
            if (!e.travel && !e.spiral) p.p += p.v * dt;
            if (p.age >= p.life) {
                send(p.emitter, "death", p.p, p.v);
                p = particles.back();
                particles.pop_back();
            }
        }
        if (contactCell > 0) contacts(dt);
    }
};
VfxSystem::VfxSystem() : data(std::make_unique<State>()) {}
VfxSystem::~VfxSystem() = default;
void VfxSystem::Load(const std::string &text) {
    auto doc = Json::parse(text);
    auto next = std::make_unique<State>();
    auto &s = *next;
    checkFields(doc, {"version", "capacity", "seed", "parameters", "emitters", "compute", "previewScale", "program"});
    s.previewScale = numeric(doc.value("previewScale", 1.), .25, 8, "previewScale");
    require(doc.at("seed").is_number_integer() && doc.at("capacity").is_number_integer(),
            "Use integer seed and capacity");
    require(doc.at("version") == 1, "Expected VFX version 1");
    s.capacity = int(numeric(doc.at("capacity"), 1, 32768, "capacity"));
    s.rng = s.seed = uint32_t(numeric(doc.at("seed"), 1, 10000000, "seed"));
    s.particles.reserve(s.capacity);
    auto params = doc.value("parameters", Json::object());
    require(params.is_object(), "Invalid parameters");
    for (auto it = params.begin(); it != params.end(); ++it)
        numeric(it.value(), -10000, 10000, it.key());
    auto read = [&](const Json &j, const Spec &spec) {
        if (!j.contains(spec.key))
            return spec.def;
        auto v = j.at(spec.key);
        if (v.is_string() && v.get<std::string>().starts_with("$"))
            v = params.at(v.get<std::string>().substr(1));
        return numeric(v, spec.min, spec.max, spec.key);
    };
    auto &list = doc.at("emitters");
    require(list.is_array() && !list.empty() && list.size() <= 32, "Expected 1 to 32 emitters");
    std::set<std::string> names;
    for (auto &j : list) {
        checkFields(j,
                    {"name", "source", "event", "enabled", "loop", "shape", "renderer", "offset",
                     "direction", "startColor", "midColor", "endColor", "modules", "editorPosition",
                     "sizeCurve", "gradient", "surface", "sprite", "blend"},
                    fields);
        if (j.contains("editorPosition")) {
            auto &pos = j["editorPosition"];
            require(pos.is_array() && pos.size() == 2, "Expected editorPosition [x,y]");
            for (auto &f : pos)
                numeric(f, -100000, 100000, "editorPosition");
        }
        Emitter e;
        e.name = j.at("name");
        e.source = j.value("source", "");
        e.event = j.value("event", "");
        require(!e.name.empty() && e.name.size() < 96 && !names.count(e.name),
                "Invalid or duplicate emitter");
        require((e.source.empty() && (e.event.empty() || e.event == "manual")) ||
                    (names.count(e.source) &&
                     (e.event == "birth" || e.event == "collision" || e.event == "death" ||
                      e.event == "trail" || e.event == "arrival")),
                "Events must reference an earlier emitter");
        names.insert(e.name);
        e.enabled = j.value("enabled", true);
        e.loop = j.value("loop", true);
        e.shape = j.value("shape", "point");
        e.renderer = j.value("renderer", "glow");
        require(e.shape == "sphere" || e.shape == "box" || e.shape == "ring" || e.shape == "point" ||
                    e.shape == "surface",
                "Invalid shape");
        require(e.renderer == "glow" || e.renderer == "quad" || e.renderer == "ribbon" ||
                    e.renderer == "streak" || e.renderer == "crystal" || e.renderer == "bolt" || e.renderer == "beam" ||
                    e.liquid() || e.renderer == "basalt" || e.renderer == "volume" || e.renderer == "decal",
                "Invalid renderer");
        if (j.contains("sprite")) {
            auto &hex = j.at("sprite").get_ref<const std::string &>();
            require(hex.size() == 64 * 64 * 8, "Expected 64x64 RGBA sprite");
            auto digit = [](char c) -> int {
                if (c >= '0' && c <= '9')
                    return c - '0';
                if (c >= 'a' && c <= 'f')
                    return c - 'a' + 10;
                if (c >= 'A' && c <= 'F')
                    return c - 'A' + 10;
                throw std::runtime_error("Invalid sprite hex");
            };
            e.sprite = int(s.atlas.size() / (64 * 64 * 4));
            for (size_t k = 0; k < hex.size(); k += 2)
                s.atlas.push_back(digit(hex[k]) * 16 + digit(hex[k + 1]));
        }
        if (e.shape == "surface") {
            const auto &tris = j.at("surface");
            require(tris.is_array() && tris.size() >= 3 && tris.size() <= 12288 && tris.size() % 3 == 0,
                    "Expected 1..4096 triangles");
            float area = 0;
            for (const auto &pt : tris) {
                require(pt.is_array() && pt.size() == 3, "Expected XYZ");
                e.surface.emplace_back(numeric(pt[0], -10000, 10000, "x"),
                                       numeric(pt[1], -10000, 10000, "y"),
                                       numeric(pt[2], -10000, 10000, "z"));
                size_t n = e.surface.size();
                if (n % 3 == 0) {
                    area += glm::length(glm::cross(e.surface[n - 2] - e.surface[n - 3],
                                                   e.surface[n - 1] - e.surface[n - 3]));
                    e.weights.push_back(area);
                }
            }
            require(area > 0, "Empty triangle surface");
        }
        for (std::string key : {"sizeCurve", "gradient"})
            if (j.contains(key)) {
                const auto &curve = j[key];
                bool size = key == "sizeCurve";
                require(curve.is_array() && curve.size() >= 2 && curve.size() <= 16,
                        "Expected 2..16 curve keys");
                float prev = -1;
                for (auto &v : curve) {
                    require(v.is_array() && v.size() == (size ? 2 : 5), "Invalid " + key + " key");
                    float age = numeric(v[0], 0, 1, key);
                    require(age > prev, "Curve times must increase");
                    prev = age;
                    if (size)
                        e.sizes.emplace_back(age, numeric(v[1], 0, 5, key));
                    else
                        e.colors.emplace_back(age,
                                              C(numeric(v[1], 0, 16, key), numeric(v[2], 0, 16, key),
                                                numeric(v[3], 0, 16, key), numeric(v[4], 0, 1, key)));
                }
                require(curve[0][0] == 0 && prev == 1, "Curve endpoints must be 0 and 1");
            }
        e.offset = vec(j, "offset", V(0));
        e.direction = vec(j, "direction", V(0, 1, 0));
        require(glm::length(e.direction) > .0001f, "Zero direction");
        e.direction = glm::normalize(e.direction);
        e.startColor = vec(j, "startColor", C(1, .9, .32, 1));
        e.midColor = vec(j, "midColor", C(1, .27, .05, .86));
        e.endColor = vec(j, "endColor", C(.7, .04, .01, 0));
        std::map<std::string, float> f;
        for (auto &spec : fields)
            f[spec.key] = read(j, spec);
        e.ringTilt = glm::radians(f["ringTilt"]);
        e.ringStep = glm::radians(f["ringStep"]);
        e.phase = glm::radians(f["phase"]);
        e.radialSpeed = f["radialSpeed"];
        e.tangentSpeed = f["tangentSpeed"];
        e.rotation = glm::radians(f["rotation"]);
        e.spin = glm::radians(f["spin"]);
        e.pivotX = f["pivotX"];
        e.pivotY = f["pivotY"];
        e.aspect = f["aspect"];
        e.ringAlignment = f["ringAlignment"];
        e.trailSamples = int(f["trailSamples"]);
        e.density = f["density"];
        e.noiseScale = f["noiseScale"];
        e.steps = std::round(f["steps"]);
        e.anisotropy = f["anisotropy"];
        e.projectionDepth = f["projectionDepth"];
        e.dripLength = f["dripLength"];
        e.dripSpeed = f["dripSpeed"];
        e.boltLength = f["boltLength"];
        e.beamLength = f["beamLength"];
        e.tipRatio = f["tipRatio"];
        e.activation = f["activation"];
        e.riseTime = f["riseTime"];
        e.fallTime = f["fallTime"];
        e.sweepTime = f["sweepTime"];
        e.sweepOpacity = f["sweepOpacity"];
        e.coreWidth = f["coreWidth"];
        e.fringeWidth = f["fringeWidth"];
        e.corePower = f["corePower"];
        e.fringePower = f["fringePower"];
        e.jaggedness = f["jaggedness"];
        e.forks = int(f["forks"]);
        e.effects = C(f["transmission"], f["ior"], f["shadow"], f["distortion"]);
        e.spill = f["spill"];
        e.wobble = f["wobble"];
        e.lean = f["lean"];
        e.heat = f["heat"];
        e.flow = f["flow"];
        e.normalCutoff = f["normalCutoff"];
        s.spatial |= e.enabled && (e.liquid() || e.renderer == "basalt" || e.renderer == "volume" || e.renderer == "decal");
        auto blend = j.value("blend", "additive");
        require(blend == "alpha" || blend == "additive", "Invalid VFX blend mode");
        e.alpha = blend == "alpha" || e.liquid() || e.renderer == "basalt" || e.renderer == "volume" || e.renderer == "decal";
        e.rate = f["rate"];
        e.burst = int(f["burst"]);
        e.delay = f["delay"];
        e.duration = f["duration"];
        e.life = f["lifetime"];
        e.radius = f["radius"];
        e.speed = f["speed"];
        e.spread = f["spread"];
        e.size = f["size"];
        e.mid = f["midSize"];
        e.end = f["endSize"];
        e.inherit = f["inherit"];
        e.stretch = f["stretch"];
        e.count = int(f["eventCount"]);
        e.trailEvery = int(f["trailEvery"]);
        e.eventDelay = int(std::round(f["eventDelay"] * 60));
        e.softness = f["softness"];
        auto blocks = j.value("modules", Json::array());
        require(blocks.is_array() && blocks.size() <= 24, "Invalid module stack");
        for (auto &mod : blocks) {
            std::string op = mod.at("op");
            require(modules.count(op), "Unknown module " + op);
            Block b{opcodes.at(op)};
            checkFields(mod, {"op", "enabled"}, modules.at(op));
            int k = 0;
            for (auto &spec : modules.at(op))
                b.p[k++] = read(mod, spec);
            if (mod.value("enabled", true)) {
                if (b.op == Travel) e.travel = true;
                if (b.op == Spiral) e.spiral = true;
                if (b.op == Debris) {
                    require(!e.body.x, "Only one active debris module per emitter");
                    e.body = C(b.p[0], b.p[1], b.p[2], b.p[3]);
                    s.contactCell = std::max(s.contactCell, 2 * b.p[0]);
                }
                if (b.op == Room && e.enabled) {
                    s.room = V(b.p[0], b.p[1], b.p[2]);
                    s.spatial = true;
                }
                if (b.op == Flock) {
                    require(!e.flockRadius, "Only one active flock module per emitter");
                    e.flockRadius = b.p[0];
                    s.hasFlock = true;
                }
                e.blocks.push_back(b);
            }
        }
        require(!e.spiral || (e.shape == "ring" && e.ringTilt == 0), "Spiral requires a horizontal ring");
        require(!(e.travel || e.spiral) || e.blocks.size() == 1, "Path motion replaces the force stack. Apply forces to trail or arrival children.");
        s.emitters.push_back(e);
    }
    auto &layer = s.emitters.front();
    s.compute = !s.contactCell && !s.hasFlock && doc.value("compute", false) && s.emitters.size() == 1 && layer.renderer != "ribbon" &&
                std::none_of(layer.blocks.begin(), layer.blocks.end(),
                             [](auto &b) { return b.op == Spiral || b.op == Travel || b.op == Sphere || b.op == Kill || b.op == Bounce || b.op == Room; });
#ifdef CANIS_VFX_PROGRAM
    if (doc.contains("program")) {
        const auto &program = doc.at("program");
        checkFields(program, {"data", "images"});
        try {
            s.program = std::make_unique<VfxProgram>(program.at("data").get_ref<const std::string &>(),
                                                     program.value("images", std::map<std::string, std::string>()));
        } catch (const std::exception &e) { // such as one from a later Canis Assets
            SDL_Log("The effect plays its simpler emitters: %s", e.what());
        }
    }
#endif
    data.swap(next);
}
void VfxSystem::Advance(float dt) {
    if (!std::isfinite(dt) || dt < 0)
        return;
    data->remainder += std::min(30.f, dt) * 60.;
    if (data->remainder < .999999)
        return;
#ifdef CANIS_VFX_PROGRAM
    if (data->program) {
        for (; data->remainder >= .999999; data->remainder -= 1., ++data->ticks)
            data->program->tick();
        return;
    }
#endif
#if !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
    static thread_local ComputeMotion motion;
    data->gpu = data->compute && motion.init();
#endif
    while (data->remainder >= .999999) {
        data->step();
        data->remainder -= 1.;
    }
#if !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
    if (data->gpu)
        motion.advance(data->particles, data->emitters.front(), float(data->ticks / 60.));
#endif
}
void VfxSystem::SetTransform(const Matrix4 &model) {
#ifdef CANIS_VFX_PROGRAM
    if (data->program)
        data->program->place(model);
#endif
}
std::vector<VfxLighting::Point> VfxSystem::Lights(const Matrix4 &model) const {
#ifdef CANIS_VFX_PROGRAM
    if (data->program)
        return data->program->lights(model);
#endif
    return {};
}
const VfxProgram *VfxSystem::Program() const {
#ifdef CANIS_VFX_PROGRAM
    return data->program.get();
#else
    return nullptr;
#endif
}
void VfxSystem::Restart() {
    auto &s = *data;
#ifdef CANIS_VFX_PROGRAM
    if (s.program)
        s.program->restart();
#endif
    s.particles.clear();
    s.rng = s.seed;
    s.remainder = 0;
    s.pending.clear();
    s.arrivals = 0;
    s.lastArrival = V(0);
    s.ticks = s.spawned = s.dropped = s.events = s.wallHits = s.debrisHits = s.rockHits = 0;
    for (auto &e : s.emitters) {
        e.carry = 0;
        e.sequence = 0;
    }
}
void VfxSystem::Trigger(const std::string &name, V p) {
    for (int i = 0; i < int(data->emitters.size()); ++i)
        if (data->emitters[i].name == name) {
            data->spawn(i, data->emitters[i].count, p);
            return;
        }
    throw std::runtime_error("Unknown emitter " + name);
}
std::string VfxSystem::Stats() const {
    auto &s = *data;
    Json live = Json::object();
#ifdef CANIS_VFX_PROGRAM
    if (s.program) {
        const auto &sim = s.program->simulation();
        const auto stats = sim.stats();
        size_t capacity = 0;
        for (size_t i = 0; i < sim.clouds().size(); ++i) {
            const auto &layer = sim.effect().layers[i];
            size_t count = 0;
            for (size_t k = 0; k < sim.clouds()[i].size(); ++k) count += sim.clouds()[i].alive(k);
            std::string name = layer.name.empty() ? "Layer " + std::to_string(i + 1) : layer.name;
            if (live.contains(name)) name += " " + std::to_string(i + 1);
            live[name] = count;
            capacity += size_t(layer.birth.capacity);
        }
        return Json{{"backend", "program"}, {"live", stats.live}, {"capacity", capacity}, {"emitters", live}, {"events", stats.events},
                    {"impacts", stats.impacts}, {"dropped", stats.dropped}, {"spawned", stats.born}, {"ticks", s.ticks}}.dump();
    }
#endif
    for (auto &e : s.emitters)
        live[e.name] = 0;
    for (auto &p : s.particles)
        live[s.emitters[p.emitter].name] = live[s.emitters[p.emitter].name].get<int>() + 1;
    return Json{{"backend", s.gpu ? "compute" : "cpu"},
                {"live", s.particles.size()},
                {"capacity", s.capacity},
                {"emitters", live},
                {"events", s.events},
                {"arrivals", s.arrivals},
                {"lastArrival", {s.lastArrival.x, s.lastArrival.y, s.lastArrival.z}},
                {"wallHits", s.wallHits},
                {"debrisHits", s.debrisHits},
                {"rockHits", s.rockHits},
                {"dropped", s.dropped},
                {"spawned", s.spawned},
                {"ticks", s.ticks}}
        .dump();
}
namespace {
#include "VfxLighting.inl"
#include "VfxSurfaces.inl"
#include "VfxOptics.inl"
struct Batch {
    GLuint program = 0, vao = 0, buffer = 0, texture = 0;
    std::vector<unsigned char> uploaded;
    void init() {
        if (program && glIsProgram(program))
            return;
        glGenTextures(1, &texture);
        uploaded.clear();
        program = glCreateProgram();
        auto stage = [&](GLenum type, const char *text) {
            GLuint sh = glCreateShader(type);
#ifdef __EMSCRIPTEN__
            const char *header = "#version 300 es\nprecision highp float;\n";
#else
            const char *header = "#version 330 core\n";
#endif
            const char *src[] = {header, text};
            glShaderSource(sh, 2, src, nullptr);
            glCompileShader(sh);
            glAttachShader(program, sh);
            glDeleteShader(sh);
        };
        stage(GL_VERTEX_SHADER, R"(
layout(location=0) in vec3 position; layout(location=1) in vec2 uv; layout(location=2) in vec4 tint; layout(location=3) in float edge;
uniform mat4 projection; out vec2 coord;out vec4 c;out float softness;
void main(){gl_Position=projection*vec4(position,1); coord=uv;c=tint;softness=edge;})");
        stage(GL_FRAGMENT_SHADER, R"(
in vec2 coord;in vec4 c;in float softness;out vec4 result;
uniform sampler2D sprites;
void main(){
 // Beam passes carry a transverse distance and an interpolated radius.
 // Divide after interpolation so a tapered quad has no diagonal seam.
 if(softness>1.5){
    float pass=softness>=6.?6.:softness>=4.?4.:2.;
    float d=length(coord)/max(.00001,softness-pass);
    float fade=pass==2.?exp(-4.*d*d)*(1.-smoothstep(.72,1.,d))
               :1.-smoothstep(pass==4.?.52:.78,1.,d);
    result=vec4(c.rgb,c.a*fade);return;
 }
 if(softness < -1.5){
    float row=floor(-softness-1.5);
    vec2 uv=vec2(.5+coord.x*.5,.5-coord.y*.5)*63.+.5;
    uv.y+=row*64.;
    result=c*texture(sprites,uv/vec2(textureSize(sprites,0)));return;
 }
 float d=dot(coord,coord);float a=softness<0.?1.:1.-smoothstep(1.-max(.001,softness),1.,d);
result=vec4(c.rgb,c.a*a);})");
        glLinkProgram(program);
        GLint ok;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) {
            char log[1024] = {};
            glGetProgramInfoLog(program, sizeof log, nullptr, log);
            throw std::runtime_error(log);
        }
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &buffer);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        auto attr = [](int i, int n, size_t offset) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, n, GL_FLOAT, GL_FALSE, sizeof(VfxVertex),
                                  reinterpret_cast<void *>(offset));
        };
        attr(0, 3, 0);
        attr(1, 2, offsetof(VfxVertex, corner));
        attr(2, 4, offsetof(VfxVertex, tint));
        attr(3, 1, offsetof(VfxVertex, softness));
    }
};
} // namespace
float VfxSystem::PreviewScale() const { return data->previewScale; }
Vector3 VfxSystem::PreviewRoom() const { return data->room; }
float VfxSystem::ElapsedSeconds() const { return float(data->ticks / 60.); }
bool VfxSystem::NeedsDepth() const { return data->spatial || Program(); }
void VfxSystem::Draw(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model,
                     const VfxLighting &lighting) const {
#ifdef CANIS_VFX_PROGRAM
    if (data->program)
        return data->program->draw(projection, view, model, lighting);
#endif
    DrawInternal(projection, view, model, lighting, nullptr);
}
bool VfxSystem::VisitParticleBatch(const Matrix4 &view, const ParticleVisitor &visitor) const {
    return visitor && !NeedsDepth() && DrawInternal(Matrix4(1), view, Matrix4(1), {}, &visitor);
}
bool VfxSystem::VisitPreview(const Matrix4 &view, const SpatialVisitor &stage,
                             const ParticleVisitor &particles, const Matrix4 &model, const VfxLighting &lighting) const {
    return stage && particles && DrawInternal(Matrix4(1), view, model, lighting, &particles, &stage);
}
bool VfxSystem::DrawInternal(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model,
                             const VfxLighting &lighting, const ParticleVisitor *visitor, const SpatialVisitor *stage) const {
    if (!visitor && data->particles.empty())
        return true;
    static thread_local std::vector<VfxVertex> batch;
    batch.clear();
    static thread_local std::vector<SpatialParticle> spatial;
    spatial.clear();
    static thread_local std::vector<SpatialParticle> gels, drops, rocks;
    gels.clear();
    drops.clear();
    rocks.clear();
    auto mv = view * model;
    auto project = [&](V p) { return V(mv * C(p, 1)); };
    auto quad = [&](V a, V b, V left, V right, C color, float soft) {
        VfxVertex l{a - left, {-1, -1}, color, soft}, r{a + left, {1, -1}, color, soft},
            u{b + right, {1, 1}, color, soft}, v{b - right, {-1, 1}, color, soft};
        batch.insert(batch.end(), {l, r, u, l, u, v});
    };
    const V eye = lighting.fog ? V(glm::inverse(view)[3]) : V(0);
    auto emit = [&](Particle &p) {
        auto &e = data->emitters[p.emitter];
        float t = p.age / p.life;
        C c = t < .5f ? glm::mix(e.startColor, e.midColor, 2 * t)
                      : glm::mix(e.midColor, e.endColor, 2 * t - 1);
        float r = e.radiusAt(t) * glm::length(V(model[0]));
        auto sample = [&](const auto &keys) {
            size_t k = 1;
            while (k + 1 < keys.size() && keys[k].first < t)
                ++k;
            auto &a = keys[k - 1];
            auto &b = keys[k];
            return glm::mix(a.second, b.second, (t - a.first) / (b.first - a.first));
        };
        if (!e.colors.empty())
            c = sample(e.colors);
        float seen = 1; // through the haze before it, which light without cover does not take the colour of
        if (lighting.fog) {
            const float hidden = lighting.fog.at(eye, V(model * C(p.p, 1)));
            seen -= hidden;
            c = C(V(c) * seen + (e.alpha ? lighting.fog.color * hidden : V(0)), c.a);
        }
        if (e.renderer == "decal" || e.renderer == "volume" || e.liquid() || e.renderer == "basalt") {
            float localRadius = r / std::max(1.e-7f, glm::length(V(model[0])));
            if (localRadius <= .0001f || c.a <= 0.f) return;
            if (e.liquid() || e.renderer == "basalt") {
                bool rock = e.renderer == "basalt";
                bool ice = e.renderer == "ice", wave = e.renderer == "wave";
                C shape(e.aspect, rock || ice ? e.lean : e.wobble,
                        rock ? e.heat : (ice ? 1.f : wave ? 2.f : 0.f), p.age * e.flow + p.angle);
                C motion = ice ? C(e.rotation + p.angle, 0, 0, 0) : C(p.v, e.spill);
                (rock ? rocks : (localRadius < .22f && !ice && !wave ? drops : gels))
                    .push_back({C(p.p, localRadius), c, shape, motion, e.effects});
                if (rock && e.spill > 0 && (lighting.depth || stage)) {
                    // Ground spill uses the same depth reconstruction as projected decals.
                    C light = C(V(c) * e.heat * e.spill, c.a);
                    spatial.push_back({C(p.p, localRadius * 4.f), light,
                        C(localRadius * 1.6f, 1, 0, -2), C(.1f, 0, 0, 0)});
                }
            } else if (e.renderer == "decal") {
                if (lighting.depth || stage)
                    spatial.push_back({C(p.p, localRadius), c,
                        C(e.projectionDepth, e.aspect, e.rotation + p.age * e.spin + p.angle, float(e.sprite)),
                        C(e.normalCutoff, float(p.wall), std::min(e.dripLength, p.age * e.dripSpeed), 0)});
            } else {
                spatial.push_back({C(p.p, localRadius), c, C(0, 0, 0, p.age * .12f + p.angle),
                                   C(e.density, e.noiseScale, e.steps, e.anisotropy)});
            }
            return;
        }
        auto q = project(p.p);
        if (e.renderer == "beam") {
            float extension = e.activation;
            if (e.riseTime > 0)
                extension *= glm::smoothstep(0.f, e.riseTime, p.age);
            if (e.fallTime > 0)
                extension *= glm::smoothstep(0.f, e.fallTime, p.life - p.age);
            if (extension <= 0 || r <= 0 || c.a <= 0) {
                p.samples = 0;
                return;
            }
            V tip = p.p + e.direction * (extension * e.beamLength);
            if (e.sweepTime > 0 && e.sweepOpacity > 0) {
                // Each sample is a world-space pair plus its simulation time.
                // Reuse the ribbon buffer. Ten samples span 150 ms at 60 Hz.
                auto &h = p.history;
                V rootWorld(model * C(p.p, 1)), tipWorld(model * C(tip, 1));
                float reach = glm::length(V(model * C(e.direction * e.beamLength, 0)));
                if (p.samples && (p.age < h[2].x || p.age - h[2].x > e.sweepTime ||
                                  glm::length(rootWorld - h[0]) > reach ||
                                  glm::length(tipWorld - h[1]) > 1.5f * reach))
                    p.samples = 0;
                if (!p.samples || p.age != h[2].x) {
                    p.samples = std::min(10, p.samples + 1);
                    std::move_backward(h.begin(), h.begin() + (p.samples - 1) * 3,
                                       h.begin() + p.samples * 3);
                }
                h[0] = rootWorld;
                h[1] = tipWorld;
                h[2] = V(p.age, 0, 0);
                auto endpoint = [&](int i, int end) {
                    float fade = 1 - glm::smoothstep(0.f, e.sweepTime, p.age - h[i + 2].x);
                    C tint = c * C(1, 1, 1, fade * e.sweepOpacity);
                    return VfxVertex{V(view * C(h[i + end], 1)), {}, tint, -1};
                };
                for (int i = 3; i < 3 * p.samples; i += 3) {
                    if (p.age - h[i - 1].x >= e.sweepTime)
                        break;
                    auto root = endpoint(i - 3, 0), head = endpoint(i - 3, 1);
                    auto oldRoot = endpoint(i, 0), oldHead = endpoint(i, 1);
                    batch.insert(batch.end(), {root, head, oldHead, root, oldHead, oldRoot});
                }
            }
            V a = q, b = project(tip);
            float ra = r, rb = r * e.tipRatio;
            // Both editor backends use perspective. VisitParticleBatch can
            // also supply an identity view for inspection at the origin.
            bool perspective = visitor ? a.z < 0 || b.z < 0 : projection[3][3] == 0;
            if (perspective) {
                constexpr float nearZ = -.0001f;
                if (a.z >= nearZ && b.z >= nearZ)
                    return;
                auto clip = [&](V &start, float &radius, V stop, float endRadius) {
                    if (start.z > nearZ) {
                        float u = (nearZ - start.z) / (stop.z - start.z);
                        start = glm::mix(start, stop, u);
                        radius = glm::mix(radius, endRadius, u);
                    }
                };
                clip(a, ra, b, rb);
                clip(b, rb, a, ra);
            }
            // Compare the two end disks on a common plane. As one hides
            // behind the other, converge continuously to the larger disk.
            float scale = perspective ? a.z / b.z : 1.f;
            V along = b * scale - a;
            along.z = 0;
            float span = glm::length(along);
            along = span > 1.e-7f ? along / span : V(0, 1, 0);
            V across(-along.y, along.x, 0);
            float maxRadius = std::max(ra, rb * scale);
            ra = std::max(ra, maxRadius - span * .5f);
            rb = std::max(rb, (maxRadius - span * .5f) / scale);
            // One body and two half-disks per pass. Shared boundaries
            // prevent additive overlap even at an exactly axial view.
            auto layer = [&](float width, C tint, float pass) {
                if (width <= 0 || tint.a <= 0)
                    return;
                auto row = [&](V center, float radius, float cap) {
                    float w = radius / std::max(ra, rb);
                    V mid = center + along * (radius * width * cap);
                    V side = across * (radius * width);
                    return std::array<VfxVertex, 2>{
                        VfxVertex{mid - side, {-w, w * cap}, tint, pass + w},
                        VfxVertex{mid + side, {w, w * cap}, tint, pass + w}};
                };
                auto strip = [&](const auto &lo, const auto &hi) {
                    batch.insert(batch.end(), {lo[0], lo[1], hi[1], lo[0], hi[1], hi[0]});
                };
                auto start = row(a, ra, 0), stop = row(b, rb, 0);
                strip(row(a, ra, -1), start);
                strip(start, stop);
                strip(stop, row(b, rb, 1));
            };
            if (e.fringePower > 0)
                layer(e.fringeWidth, c * C(1, 1, 1, e.fringePower), 2);
            layer(1, c, 4);
            if (e.corePower > 0)
                layer(e.coreWidth, C(V(e.corePower * seen), c.a), 6);
            return;
        }
        if (e.renderer == "bolt") {
          // Hash the flash tick separately from simulation RNG. Pausing or
          // orbiting keeps the exact same strike and branch locations.
          if (r < .00001f || batch.size() > 2000000)
            return;
          float angle = p.angle + e.rotation + p.age * e.spin;
          V axis = e.direction;
          axis = V(axis.x * cosf(angle) - axis.z * sinf(angle), axis.y,
                   axis.x * sinf(angle) + axis.z * cosf(angle));
          V across = glm::normalize(glm::cross(
              axis, std::abs(axis.y) > .9f ? V(1, 0, 0) : V(0, 1, 0)));
          V up = glm::cross(axis, across);
          uint32_t seed = data->seed + 7919u * (p.emitter + 1) +
                          2617u * uint32_t(p.age * e.flow) +
                          uint32_t((p.angle + 4) * 131.f);
          auto noise = [&]() {
            seed = 1664525u * seed + 1013904223u;
            return float(seed >> 8) / 8388608.f - 1.f;
          };
          auto segment = [&](V a, V b, float width) {
            V start = project(a), stop = project(b), d = stop - start;
            V side(-d.y, d.x, 0);
            side *= width / std::max(.00001f, glm::length(side));
            quad(start, stop, side * 5.f, side * 5.f, c * C(1, 1, 1, .23f), 1);
            quad(start, stop, side, side, c * C(1.65f, 1.65f, 1.65f, 1), -1);
          };
          V last = p.p;
          for (int k = 1; k <= 20; k++) {
            float u = k * .05f;
            V point = p.p + axis * (e.boltLength * u);
            if (k < 20)
              point += (across * noise() + up * noise()) * e.jaggedness *
                       (.4f + sinf(u * 3.14159f));
            segment(last, point, r * (1 - .42f * u));
            if (k * (e.forks + 1) / 20 != (k - 1) * (e.forks + 1) / 20 &&
                k < 20) {
              V path = axis * .26f + across * (noise() > .0f ? .38f : -.38f) +
                       up * (noise() * .27f);
              V tip = point;
              for (int j = 1; j <= 6; ++j) {
                V next =
                    point + path * (e.boltLength * j * .09f) +
                    (across * noise() + up * noise()) * e.jaggedness * .63f;
                segment(tip, next, r * (7 - j) * .098f);
                tip = next;
              }
            }
            last = point;
          }
          return;
        }
        if (e.renderer == "crystal") {
          // An octahedral mesh oriented along the velocity.
          V axis = V(mv * C(p.v, 0));
          axis = glm::length(axis) > .001f ? glm::normalize(axis) : V(0, 1, 0);
          V x = glm::normalize(glm::cross(
                    axis, fabs(axis.y) > .9 ? V(1, 0, 0) : V(0, 1, 0))) *
                r;
          V y = glm::cross(axis, x);
          V ring[] = {x, y, -x, -y, x};
          for (int k = 0; k < 4; ++k)
            for (int sign : {-1, 1}) {
              V top = axis * (r * 2.3f * float(sign));
              auto normal = glm::cross(ring[k] - top, ring[k + 1] - top);
              float light = .25f + .75f *
                                       fabs(glm::dot(normal, V(.4, .8, .44))) /
                                       std::max(.000001f, glm::length(normal));
              for (V point : {top, ring[k], ring[k + 1]})
                batch.push_back(
                    {q + point, {}, c * C(light, light, light, 1), -1});
            }
          return;
        }
        if (e.renderer == "ribbon" || e.renderer == "streak") {
            int n = e.renderer == "ribbon" ? p.samples : 1;
            for (int j = 0; j < n; j++) {
                V next = project(e.renderer == "ribbon" ? p.history[(p.head + j) % e.trailSamples] : p.p - p.v * e.stretch);
                V d = next - q, side(-d.y, d.x, 0);
                side *= r / std::max(.00001f, glm::length(side));
                float f = 1.f - float(j) / n;
                quad(q, next, side * f, side * (1.f - float(j + 1) / n), c * C(1, 1, 1, f), -1);
                q = next;
            }
        } else {
            auto dot = [&](float w, C tint, float softness) {
                float a = e.rotation + p.age * e.spin + p.angle;
                V side(w * std::cos(a), w * std::sin(a), 0), up(-side.y, side.x, 0);
                V center = q;
                if (e.renderer == "quad") {
                    side *= e.aspect;
                    center -= e.pivotX * side + e.pivotY * up;
                }
                quad(center - up, center + up, side, side, tint, softness);
            };
            if (e.renderer == "glow")
                dot(r * 3, c * C(1, 1, 1, .12f), 1);
            // Smooth edges use 0..1, solid faces -1, textured quads encode their atlas row below -1.
            dot(r, c,
                e.renderer == "quad" ? (e.sprite < 0 ? -1.f : -2.f - float(e.sprite)) : e.softness);
        }
    };
    // Composite smoke and other translucent particles back to front, then
    // draw luminous details. Keep additive-only effects on the single draw path.
    static thread_local std::vector<std::pair<float, size_t>> sorted;
    sorted.clear();
    if (std::any_of(data->emitters.begin(), data->emitters.end(), [](auto &e) { return e.alpha; })) {
        for (size_t i = 0; i < data->particles.size(); ++i) {
            auto &p = data->particles[i];
            if (data->emitters[p.emitter].alpha)
                sorted.emplace_back(data->emitters[p.emitter].renderer == "decal" ? -1.e30f : project(p.p).z, i);
        }
        std::sort(sorted.begin(), sorted.end());
        for (auto &entry : sorted)
            emit(data->particles[entry.second]);
    }
    GLsizei translucent = GLsizei(batch.size());
    for (auto &rock : rocks) {
        if (rock.optical.w <= 0) continue;
        float radius = rock.centerRadius.w;
        V q = project(V(rock.centerRadius) + V(0, radius * .96f, 0));
        float w = radius * glm::length(V(model[0])) * 2.9f;
        q.z += w * .54f;
        C tint = rock.tint * C(1, .85f, .57f, rock.shape.z * rock.optical.w * .095f);
        V side(w, 0, 0), up(0, w * .87f, 0);
        quad(q - up, q + up, side, side, tint, 1);
    }
    for (auto &p : data->particles)
        if (!data->emitters[p.emitter].alpha)
            emit(p);
    if (visitor) {
        if (stage)
            (*stage)({spatial, rocks, gels, drops});
        else if (!rocks.empty() || !gels.empty() || !drops.empty() || !spatial.empty())
            return false;
        (*visitor)(batch, translucent, data->atlas);
        return true;
    }
    static thread_local Batch gpu;
    GLint program, vao, vbo, src, dst, sa, da;
    GLboolean mask;
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &vbo);
    glGetIntegerv(GL_BLEND_SRC_RGB, &src);
    glGetIntegerv(GL_BLEND_DST_RGB, &dst);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &sa);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &da);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &mask);
    bool blend = glIsEnabled(GL_BLEND), cull = glIsEnabled(GL_CULL_FACE);
    gpu.init();
    glUseProgram(gpu.program);
    GLint active = 0, previousTexture = 0;
    GLint sampler0 = TextureSamplerBinding(0);
    glBindSampler(0, 0);
    if (!data->atlas.empty()) {
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
        glBindTexture(GL_TEXTURE_2D, gpu.texture);
        if (gpu.uploaded != data->atlas) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, data->atlas.size() / (64 * 4), 0, GL_RGBA,
                         GL_UNSIGNED_BYTE, data->atlas.data());
            gpu.uploaded = data->atlas;
        }
    }
    glBindVertexArray(gpu.vao);
    glBindBuffer(GL_ARRAY_BUFFER, gpu.buffer);
    glBufferData(GL_ARRAY_BUFFER, batch.size() * sizeof(VfxVertex), batch.data(), GL_STREAM_DRAW);
    glUniformMatrix4fv(glGetUniformLocation(gpu.program, "projection"), 1, GL_FALSE,
                       glm::value_ptr(projection));
    glEnable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    static thread_local SurfaceBatch surfaces;
    static thread_local Optics optics;
    bool refract = false, cast = false, haze = false;
    for (auto &e : data->emitters) {
        if (!e.enabled) continue;
        refract |= e.liquid() && e.effects.x > 0;
        cast |= (e.liquid() || e.renderer == "basalt") && e.effects.z > 0;
        haze |= e.renderer == "basalt" && e.effects.w > 0;
    }
    if (cast)
        optics.shadows(surfaces, rocks, gels, drops, projection * view, model, lighting);
    if (!spatial.empty()) {
        static thread_local SpatialRenderer renderer;
        renderer.draw(spatial, projection * mv, model, lighting);
    }
    if (!rocks.empty() || !gels.empty() || !drops.empty()) {
        surfaces.draw(rocks, true, projection, view, model, lighting);
        if (!gels.empty() || !drops.empty()) {
            OpticsBindings state;
            bool captured = refract && optics.capture(state, lighting.depth);
            surfaces.draw(gels, false, projection, view, model, lighting, false, false, captured);
            surfaces.draw(drops, false, projection, view, model, lighting, true, false, captured);
        }
    }
    if (!rocks.empty() || !gels.empty() || !drops.empty() || !spatial.empty()) {
        glBindVertexArray(gpu.vao);
        glUseProgram(gpu.program);
    }
    if (translucent) {
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArrays(GL_TRIANGLES, 0, translucent);
    }
    if (GLsizei(batch.size()) > translucent) {
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArrays(GL_TRIANGLES, translucent, GLsizei(batch.size()) - translucent);
    }
    if (haze && !rocks.empty() && lighting.depth)
        optics.distort(surfaces, rocks, projection * mv, lighting.depth, float(data->ticks / 60.));
    if (!data->atlas.empty()) {
        glBindTexture(GL_TEXTURE_2D, previousTexture);
        glActiveTexture(active);
    }
    glBindSampler(0, sampler0);
    glDepthMask(mask);
    glBlendFuncSeparate(src, dst, sa, da);
    if (!blend)
        glDisable(GL_BLEND);
    if (cull)
        glEnable(GL_CULL_FACE);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glUseProgram(program);
    return true;
}
#include "VfxPreview.inl"
} // namespace Canis
