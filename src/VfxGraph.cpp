#include <Canis/External/tinygltf/json.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/VfxGraph.hpp>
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
    {"gravity", {{"x", 0, -50, 50}, {"y", -4, -50, 50}, {"z", 0, -50, 50}}},
    {"drag", {{"amount", .4f, 0, 20}}},
    {"vortex", {{"strength", 5, -40, 40}, {"lift", 1, -10, 10}}},
    {"turbulence", {{"strength", 3, 0, 30}, {"frequency", 2, .01f, 20}, {"speed", 1, -10, 10}}},
    {"attractor", {{"x", 0, -10, 10}, {"y", 1, -10, 10}, {"z", 0, -10, 10}, {"strength", 3, -30, 30}}},
    {"bounce", {{"floor", 0, -10, 10}, {"restitution", .55f, 0, 1}, {"friction", .1f, 0, 1}}},
    {"killBelow", {{"floor", -1, -20, 20}}},
    {"wind", {{"x", 2, -20, 20}, {"y", 0, -20, 20}, {"z", 0, -20, 20}, {"response", 1, 0, 10}}}};
const Specs fields = {{"rate", 85, 0, 5000},     {"burst", 0, 0, 512},         {"delay", 0, 0, 20},
                      {"duration", 3, .05f, 60}, {"lifetime", 1.8f, .03f, 20}, {"radius", .12f, 0, 10},
                      {"speed", 3, 0, 40},       {"spread", .42f, 0, 3.142f},  {"size", .09f, .001f, 3},
                      {"endSize", .005f, 0, 3},  {"midSize", .058f, 0, 3},     {"inherit", 0, -2, 2},
                      {"stretch", .06f, 0, 1},   {"eventCount", 4, 1, 64},     {"softness", .8f, 0, 1}};
enum Op { Gravity, Drag, Vortex, Turbulence, Attractor, Bounce, Kill, Wind };
const std::map<std::string, Op> opcodes = {
    {"gravity", Gravity},     {"drag", Drag},     {"vortex", Vortex},  {"turbulence", Turbulence},
    {"attractor", Attractor}, {"bounce", Bounce}, {"killBelow", Kill}, {"wind", Wind}};
struct Block {
    Op op;
    float p[4]{};
};
struct Emitter {
    std::string name, shape, renderer, event, source;
    float rate, delay, duration, life, radius, speed, spread, size, end, mid, inherit, stretch, softness;
    int burst, count;
    bool loop, enabled;
    V offset, direction;
    C startColor, midColor, endColor;
    std::vector<Block> blocks;
    float carry = 0;
};
struct Particle {
    V p, v;
    float age, life;
    int emitter;
    std::array<V, 10> history;
    int samples = 1;
};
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
                   {"fields", controls(fields)},
                   {"shapes", {"point", "sphere", "ring", "box"}},
                   {"renderers", {"glow", "streak", "ribbon", "quad"}},
                   {"events", {"birth", "death", "collision", "manual"}},
                   {"presets", {"Aurora", "Fireworks", "Rain", "Orbit"}},
                   {"capacity", {1, 32768}},
                   {"emitters", {1, 16}},
                   {"maxModules", 24}};
    for (auto &[name, specs] : modules)
        schema["modules"][name] = controls(specs);
    return schema.dump();
}
std::string VfxPreset(const std::string &name) {
    auto j =
        Json::parse(R"({"version":1,"seed":71,"capacity":6000,"parameters":{"Swirl":6.0},"emitters":[
 {"name":"Spiral","rate":180,"shape":"ring","radius":0.54,"renderer":"ribbon","speed":2.3,"lifetime":2.2,"spread":0.18,"size":0.043,"midSize":0.033,"endSize":0.003,"startColor":[0.14,1,0.84,1],"midColor":[0.12,0.43,1,0.84],"endColor":[0.64,0.21,1,0],"modules":[{"op":"vortex","strength":"$Swirl","lift":0.5},{"op":"attractor","y":1.6,"strength":7},{"op":"turbulence","strength":1.2},{"op":"drag","amount":0.65}]},
 {"name":"Stars","shape":"sphere","radius":0.4,"renderer":"glow","rate":56,"size":0.085,"midSize":0.055,"lifetime":1.8,"startColor":[1,0.94,0.6,1],"midColor":[0.45,0.93,1,0.9],"endColor":[0.3,0.4,1,0],"modules":[{"op":"turbulence"},{"op":"drag"}]}]})");
    auto &a = j["emitters"][0];
    auto &b = j["emitters"][1];
    if (name == "Fireworks") {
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
    std::vector<Emitter> emitters;
    std::vector<Particle> particles;
    int capacity = 0;
    uint32_t seed = 1, rng = 1;
    unsigned long long ticks = 0, spawned = 0, dropped = 0, events = 0;
    double remainder = 0;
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
    void send(int from, const char *event, V p, V v) {
        for (int i = from + 1; i < int(emitters.size()); ++i) {
            auto &target = emitters[i];
            if (target.source == emitters[from].name && target.event == event && target.enabled) {
                ++events;
                spawn(i, target.count, p, v);
            }
        }
    }
    void spawn(int i, int count, V pos = V(0), V velocity = V(0)) {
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
            if (e.shape == "ring") {
                float a = unit() * 6.283185f;
                p += V(std::cos(a), 0, std::sin(a)) * e.radius;
            }
            if (e.shape == "box")
                p += V{unit() * 2 - 1, unit() * 2 - 1, unit() * 2 - 1} * e.radius;
            V dir = direction(e.spread, e.direction);
            V v = velocity * e.inherit + dir * (e.speed * (.72f + .28f * unit()));
            Particle particle{p, v, 0, e.life, i, {}};
            particle.history.fill(p);
            particles.push_back(particle);
            ++spawned;
            send(i, "birth", p, v);
        }
    }
    void step() {
        constexpr float dt = 1.f / 60;
        double now = ticks / 60.;
        ++ticks;
        for (int i = 0; i < int(emitters.size()); ++i) {
            auto &e = emitters[i];
            double t = now - e.delay;
            if (!e.enabled || !e.source.empty() || e.event == "manual" || t < 0 ||
                (!e.loop && t >= e.duration))
                continue;
            e.carry += e.rate * dt;
            int n = int(e.carry);
            e.carry -= n;
            if (std::floor((t + 1e-7) / e.duration) > std::floor((t - 1. / 60 + 1e-7) / e.duration))
                n += e.burst;
            spawn(i, n);
        }
        for (int i = int(particles.size()) - 1; i >= 0; --i) {
            auto &p = particles[i];
            auto &e = emitters[p.emitter];
            p.age += dt;
            for (int j = 9; j > 0; --j)
                p.history[j] = p.history[j - 1];
            p.history[0] = p.p;
            p.samples = std::min(10, p.samples + 1);
            for (auto &b : e.blocks) {
                auto q = b.p;
                V point(q[0], q[1], q[2]);
                switch (b.op) {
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
                    }
                    break;
                case Kill:
                    if (p.p.y < q[0])
                        p.age = p.life;
                    break;
                }
            }
            p.p += p.v * dt;
            if (p.age >= p.life) {
                send(p.emitter, "death", p.p, p.v);
                p = particles.back();
                particles.pop_back();
            }
        }
    }
};
VfxSystem::VfxSystem() : data(std::make_unique<State>()) {}
VfxSystem::~VfxSystem() = default;
void VfxSystem::Load(const std::string &text) {
    auto doc = Json::parse(text);
    auto next = std::make_unique<State>();
    auto &s = *next;
    checkFields(doc, {"version", "capacity", "seed", "parameters", "emitters"});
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
    require(list.is_array() && !list.empty() && list.size() <= 16, "Expected 1 to 16 emitters");
    std::set<std::string> names;
    for (auto &j : list) {
        checkFields(j,
                    {"name", "source", "event", "enabled", "loop", "shape", "renderer", "offset",
                     "direction", "startColor", "midColor", "endColor", "modules", "editorPosition"},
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
                     (e.event == "birth" || e.event == "collision" || e.event == "death")),
                "Events must reference an earlier emitter");
        names.insert(e.name);
        e.enabled = j.value("enabled", true);
        e.loop = j.value("loop", true);
        e.shape = j.value("shape", "point");
        e.renderer = j.value("renderer", "glow");
        require(e.shape == "sphere" || e.shape == "box" || e.shape == "ring" || e.shape == "point",
                "Invalid shape");
        require(e.renderer == "glow" || e.renderer == "quad" || e.renderer == "ribbon" ||
                    e.renderer == "streak",
                "Invalid renderer");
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
            if (mod.value("enabled", true))
                e.blocks.push_back(b);
        }
        s.emitters.push_back(e);
    }
    data.swap(next);
}
void VfxSystem::Advance(float dt) {
    if (!std::isfinite(dt) || dt < 0)
        return;
    data->remainder += std::min(30.f, dt) * 60.;
    while (data->remainder >= .999999) {
        data->step();
        data->remainder -= 1.;
    }
}
void VfxSystem::Restart() {
    auto &s = *data;
    s.particles.clear();
    s.rng = s.seed;
    s.remainder = 0;
    s.ticks = s.spawned = s.dropped = s.events = 0;
    for (auto &e : s.emitters)
        e.carry = 0;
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
    for (auto &e : s.emitters)
        live[e.name] = 0;
    for (auto &p : s.particles)
        live[s.emitters[p.emitter].name] = live[s.emitters[p.emitter].name].get<int>() + 1;
    return Json{
        {"live", s.particles.size()}, {"capacity", s.capacity}, {"emitters", live}, {"events", s.events},
        {"dropped", s.dropped},       {"spawned", s.spawned},   {"ticks", s.ticks}}
        .dump();
}
namespace {
struct Batch {
    GLuint program = 0, vao = 0, buffer = 0;
    void init() {
        if (program && glIsProgram(program))
            return;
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
void main(){float d=dot(coord,coord);float a=softness<0.?1.:1.-smoothstep(1.-max(.001,softness),1.,d);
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
void VfxSystem::Draw(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model) const {
    if (data->particles.empty())
        return;
    static thread_local Batch gpu;
    static thread_local std::vector<VfxVertex> batch;
    batch.clear();
    auto mv = view * model;
    auto project = [&](V p) { return V(mv * C(p, 1)); };
    auto quad = [&](V a, V b, V left, V right, C color, float soft) {
        VfxVertex l{a - left, {-1, -1}, color, soft}, r{a + left, {1, -1}, color, soft},
            u{b + right, {1, 1}, color, soft}, v{b - right, {-1, 1}, color, soft};
        batch.insert(batch.end(), {l, r, u, l, u, v});
    };
    for (auto &p : data->particles) {
        auto &e = data->emitters[p.emitter];
        float t = p.age / p.life;
        C c = t < .5f ? glm::mix(e.startColor, e.midColor, 2 * t)
                      : glm::mix(e.midColor, e.endColor, 2 * t - 1);
        float r = (t < .5f ? glm::mix(e.size, e.mid, 2 * t) : glm::mix(e.mid, e.end, 2 * t - 1)) *
                  glm::length(V(model[0])) * .5f;
        auto q = project(p.p);
        if (e.renderer == "ribbon" || e.renderer == "streak") {
            int n = e.renderer == "ribbon" ? p.samples : 1;
            for (int j = 0; j < n; j++) {
                V next = project(e.renderer == "ribbon" ? p.history[j] : p.p - p.v * e.stretch);
                V d = next - q, side(-d.y, d.x, 0);
                side *= r / std::max(.00001f, glm::length(side));
                float f = 1.f - float(j) / n;
                quad(q, next, side * f, side * (1.f - float(j + 1) / n), c * C(1, 1, 1, f), -1);
                q = next;
            }
        } else {
            auto dot = [&](float w, C tint, float softness) {
                V side(w, 0, 0), up(0, w, 0);
                quad(q - up, q + up, side, side, tint, softness);
            };
            if (e.renderer == "glow")
                dot(r * 3, c * C(1, 1, 1, .12f), 1);
            dot(r, c, e.renderer == "quad" ? -1 : e.softness);
        }
    }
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
    glBindVertexArray(gpu.vao);
    glBindBuffer(GL_ARRAY_BUFFER, gpu.buffer);
    glBufferData(GL_ARRAY_BUFFER, batch.size() * sizeof(VfxVertex), batch.data(), GL_STREAM_DRAW);
    glUniformMatrix4fv(glGetUniformLocation(gpu.program, "projection"), 1, GL_FALSE,
                       glm::value_ptr(projection));
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glDrawArrays(GL_TRIANGLES, 0, GLsizei(batch.size()));
    glDepthMask(mask);
    glBlendFuncSeparate(src, dst, sa, da);
    if (!blend)
        glDisable(GL_BLEND);
    if (cull)
        glEnable(GL_CULL_FACE);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glUseProgram(program);
}
} // namespace Canis
