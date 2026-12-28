// Plays an effect at 60 steps a second. Random numbers depend on the particle, never on the
// order of work, so results do not change with the number of threads.
#include "../parallel.hpp"
#include "effect.hpp"
#include "registry.hpp"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace canis::graph {
using spatial::DVec;
namespace {
constexpr float dt = 1.f / Simulation::rate, tau = 6.28318530718f;
constexpr float eventSpeed = .3f; // slower contacts are resting, not impacts

float length(const FVec &v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
float inner(const FVec &a, const FVec &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
FVec outer(const FVec &a, const FVec &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
FVec unit(const FVec &v, const FVec &otherwise = {0, 1, 0}) {
    const float l = length(v);
    return l > 1e-9f ? FVec{v[0] / l, v[1] / l, v[2] / l} : otherwise;
}
double scaleOf(const Matrix &m) {
    return std::cbrt(std::abs(m.m[0] * (m.m[5] * m.m[10] - m.m[6] * m.m[9]) - m.m[1] * (m.m[4] * m.m[10] - m.m[6] * m.m[8]) +
                              m.m[2] * (m.m[4] * m.m[9] - m.m[5] * m.m[8])));
}
Matrix inverse(const Matrix &a) { // of a rotation, a move and one scale
    const double s = scaleOf(a), k = 1 / std::max(1e-12, s * s);
    Matrix r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i * 4 + j] = a.m[j * 4 + i] * k;
    const auto t = r.linear({a.m[3], a.m[7], a.m[11]});
    for (int i = 0; i < 3; ++i) r.m[i * 4 + 3] = -t[i];
    return r;
}
} // namespace

// Loops the compiler can run eight at a time. Every path gives the same bits.
#if defined(__x86_64__) && defined(__linux__) && defined(__GNUC__)
#define CANIS_WIDE __attribute__((target_clones("avx2", "default")))
#else
#define CANIS_WIDE
#endif
namespace lanes {
inline float sine(float x) { // within 0.0011
    x *= .15915494309f;
    x -= float(int(x + (x < 0 ? -.5f : .5f)));
    const float y = 8 * x - 16 * x * std::fabs(x);
    return .225f * (y * std::fabs(y) - y) + y;
}
inline float cosine(float x) { return sine(x + 1.57079632679f); }

CANIS_WIDE void push(float *__restrict v, float a, int n) {
    for (int i = 0; i < n; ++i) v[i] += a;
}
CANIS_WIDE void slow(float *__restrict v, float k, float to, int n) {
    for (int i = 0; i < n; ++i) v[i] = to + (v[i] - to) * k;
}
CANIS_WIDE void move(float *__restrict p, float *__restrict v, const float *__restrict held, int n) {
    for (int i = 0; i < n; ++i) {
        v[i] *= held[i];
        p[i] += v[i] * dt;
    }
}
CANIS_WIDE void vortex(const float *__restrict x, const float *__restrict z, float *__restrict vx, float *__restrict vy,
                       float *__restrict vz, float cx, float cz, float strength, float lift, float pull, int n) {
    for (int i = 0; i < n; ++i) {
        const float dx = x[i] - cx, dz = z[i] - cz;
        const float r = std::sqrt(dx * dx + dz * dz), k = dt / (r > 1.f ? r : 1.f);
        vx[i] += (-dz * strength - dx * pull) * k;
        vy[i] += lift * k;
        vz[i] += (dx * strength - dz * pull) * k;
    }
}
CANIS_WIDE void attract(const float *__restrict x, const float *__restrict y, const float *__restrict z, float *__restrict vx,
                        float *__restrict vy, float *__restrict vz, float cx, float cy, float cz, float strength, int n) {
    for (int i = 0; i < n; ++i) {
        const float dx = cx - x[i], dy = cy - y[i], dz = cz - z[i];
        const float r = std::sqrt(dx * dx + dy * dy + dz * dz), k = strength * dt / (r > .25f ? r : .25f);
        vx[i] += dx * k;
        vy[i] += dy * k;
        vz[i] += dz * k;
    }
}
CANIS_WIDE void curl(const float *__restrict x, const float *__restrict y, const float *__restrict z, float *__restrict vx,
                     float *__restrict vy, float *__restrict vz, float amount, float frequency, float drift, int octaves, int n) {
    for (int octave = 0; octave < octaves; ++octave) {
        // x = x * 2.03 + offset for every octave, written out
        float f = frequency, ox = drift, oy = .73f * drift, oz = .47f * drift;
        for (int k = 0; k < octave; ++k) f *= 2.03f, ox = ox * 2.03f + .27f, oy = oy * 2.03f + 1.1f, oz = oz * 2.03f + 3.7f;
        const float a = amount * dt / float(1 << octave);
        for (int i = 0; i < n; ++i) {
            const float qx = x[i] * f + ox, qy = y[i] * f + oy, qz = z[i] * f + oz;
            vx[i] += (cosine(qy) - sine(qz)) * a;
            vy[i] += (cosine(qz) - sine(qx)) * a;
            vz[i] += (cosine(qx) - sine(qy)) * a;
        }
    }
}
} // namespace lanes

float chance(uint32_t seed, uint32_t id, uint32_t slot) {
    uint32_t h = seed * 0x9e3779b1u ^ (id + 0x7f4a7c15u) * 0x85ebca77u ^ (slot + 1) * 0xc2b2ae3du;
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12)) * 0x297a2d39u;
    h ^= h >> 15;
    return float(h >> 8) * 0x1p-24f;
}

Layer::Layer() {
    size.fill(.1f);
    color.fill({1, 1, 1, 1});
}
float Layer::trailSeconds() const {
    float s = 0;
    for (const auto &l : looks)
        if (l.kind == Look::trail) s = std::max(s, l.seconds);
    return s;
}
float Layer::sizeAt(float t) const {
    const float u = std::clamp(t, 0.f, 1.f) * curveSteps;
    const int i = std::min(int(u), curveSteps - 1);
    return size[i] + (size[i + 1] - size[i]) * (u - float(i));
}
std::array<float, 4> Layer::colorAt(float t) const {
    const float u = std::clamp(t, 0.f, 1.f) * curveSteps;
    const int i = std::min(int(u), curveSteps - 1);
    std::array<float, 4> c;
    for (int k = 0; k < 4; ++k) c[k] = color[i][k] + (color[i + 1][k] - color[i][k]) * (u - float(i));
    return c;
}

Collider::Collider(Skin s) : skin(std::move(s)) {
    tree = std::make_unique<spatial::RayTree>(skin.triangles.data(), skin.size());
    low = tree->boxes[0].lo, high = tree->boxes[0].hi;
    double longest = 0;
    for (int k = 0; k < 3; ++k) longest = std::max(longest, high[k] - low[k]);
    cell = std::max(longest / 40, 1e-6);
    for (int k = 0; k < 3; ++k) { // two empty cells on every side
        low[k] -= 2 * cell;
        cells[k] = int(std::ceil((high[k] + 2 * cell - low[k]) / cell));
    }
    const auto [nx, ny, nz] = cells;
    gap.assign(size_t(nx) * ny * nz, 255);
    const auto at = [&](int x, int y, int z) -> uint8_t & { return gap[(size_t(z) * ny + y) * nx + x]; };
    for (size_t i = 0; i < skin.size(); ++i) {
        const double *t = &skin.triangles[i * 9];
        std::array<int, 3> a, b;
        for (int k = 0; k < 3; ++k) {
            a[k] = std::clamp(int((std::min({t[k], t[k + 3], t[k + 6]}) - low[k]) / cell), 0, cells[k] - 1);
            b[k] = std::clamp(int((std::max({t[k], t[k + 3], t[k + 6]}) - low[k]) / cell), 0, cells[k] - 1);
        }
        const FVec &n = skin.normal[i];
        for (int z = a[2]; z <= b[2]; ++z)
            for (int y = a[1]; y <= b[1]; ++y)
                for (int x = a[0]; x <= b[0]; ++x) {
                    // Skip cells of the box that the triangle's plane does not reach.
                    double d = 0;
                    const int c[]{x, y, z};
                    for (int k = 0; k < 3; ++k) d += (low[k] + (c[k] + .5) * cell - t[k]) * n[k];
                    if (std::abs(d) <= cell) at(x, y, z) = 0;
                }
    }
    // Two passes give the number of whole steps, diagonals included, to a filled cell.
    for (const int way : {1, -1})
        for (int kz = 0; kz < nz; ++kz)
            for (int ky = 0; ky < ny; ++ky)
                for (int kx = 0; kx < nx; ++kx) {
                    const int x = way > 0 ? kx : nx - 1 - kx, y = way > 0 ? ky : ny - 1 - ky, z = way > 0 ? kz : nz - 1 - kz;
                    int best = at(x, y, z);
                    for (int i = 0; i < 13; ++i) { // the half of the neighbours already done
                        const int j = i, dx = j % 3 - 1, dy = j / 3 % 3 - 1, dz = j / 9 - 1;
                        const int u = x + dx * way, v = y + dy * way, w = z + dz * way;
                        if (u < 0 || v < 0 || w < 0 || u >= nx || v >= ny || w >= nz) continue;
                        best = std::min(best, at(u, v, w) + 1);
                    }
                    at(x, y, z) = uint8_t(std::min(best, 255));
                }
}
bool Collider::near(const FVec &p, float length) const {
    std::array<int, 3> c;
    double outside = 0;
    for (int k = 0; k < 3; ++k) {
        const double u = (p[k] - low[k]) / cell;
        if (u < 0 || u >= cells[k]) {
            outside = std::max(outside, (u < 0 ? -u : u - cells[k]) * cell);
            c[k] = u < 0 ? 0 : cells[k] - 1;
        } else
            c[k] = int(u);
    }
    if (outside > length) return false;
    if (outside > 0) return true;
    return (gap[(size_t(c[2]) * cells[1] + c[1]) * cells[0] + c[0]] - 1) * cell <= length;
}

size_t Simulation::State::bytes() const {
    size_t n = sizeof *this;
    for (const auto &c : clouds) n += c.bytes();
    return n;
}
int Simulation::trailEvery(const Layer &l, int samples) {
    return std::max(1, int(std::ceil(l.trailSeconds() * rate / std::max(1, samples - 1))));
}
Simulation::Simulation(std::shared_ptr<const Effect> effect, size_t budget) : program(std::move(effect)), budget(budget) {
    const auto &layers = program->layers;
    children.resize(layers.size());
    for (size_t i = 0; i < layers.size(); ++i) {
        const int parent = layers[i].parent;
        if (parent >= int(i)) throw std::invalid_argument("A layer must follow the one that triggers it");
        if (parent >= 0) children[parent].push_back(int(i));
        away.push_back(parent < 0 ? Matrix{} : inverse(layers[i].place) * layers[parent].place);
        Cloud c;
        if (const float s = layers[i].trailSeconds(); s > 0) c.samples = std::clamp(int(s * rate) + 1, 3, 16);
        now.clouds.push_back(std::move(c));
    }
    saved.emplace(0, now);
}
Matrix Simulation::moved(int layer, int64_t tick) const {
    return inverse(program->layers[size_t(layer)].place) * path(layer, double(tick) / rate - program->prewarm);
}
double Simulation::seconds() const { return double(now.tick) / rate - program->prewarm; }

void Simulation::spawn(int index, int count, float early, const Hit *from, std::vector<Hit> *births) {
    const Layer &l = program->layers[index];
    const Birth &b = l.birth;
    Cloud &c = now.clouds[index];
    const uint32_t seed = b.seed * 31u + uint32_t(index) * 7919u + 17u;
    float speed = 1, size = 1, life = 1;
    for (const auto &d : l.drives) {
        const float level = d.now(now.tick);
        speed *= Drive::follow(d.speed, level);
        size *= Drive::follow(d.size, level);
        life *= Drive::follow(d.life, level);
    }
    const int room = std::max(0, b.capacity - int(c.size()));
    if (count > room) {
        now.stats.dropped += size_t(count - room);
        count = room;
    }
    const FVec axis = unit(b.direction);
    const auto triangle = [&](float u) {
        const auto &a = b.skin->area;
        return std::min(size_t(std::lower_bound(a.begin(), a.end(), u * a.back()) - a.begin()), a.size() - 1);
    };
    const auto ball = [](float u, float v) { // a direction, evenly over the sphere
        const float y = 1 - 2 * u, r = std::sqrt(std::max(0.f, 1 - y * y)), a = v * tau;
        return FVec{r * std::cos(a), y, r * std::sin(a)};
    };
    // Where the layer stood at the last tick and stands at the next one. Events have been turned already.
    const bool stays = l.leave && path && !from;
    const Matrix before = stays && early > 0 ? moved(index, now.tick) : Matrix{}, after = stays ? moved(index, now.tick + 1) : Matrix{};
    for (int k = 0; k < count; ++k) {
        const uint32_t id = c.born++;
        const auto random = [&](uint32_t slot) { return chance(seed, id, slot); };
        FVec p{}, n = from ? from->n : axis;
        switch (b.shape) {
        case Birth::point: break;
        case Birth::sphere:
        case Birth::shell: {
            n = ball(random(0), random(1));
            const float r = b.size[0] * (b.shape == Birth::shell ? 1 : std::cbrt(random(2)));
            p = {n[0] * r, n[1] * r, n[2] * r};
            break;
        }
        case Birth::box:
            for (int j = 0; j < 3; ++j) p[j] = (2 * random(j) - 1) * b.size[j];
            break;
        case Birth::ring:
        case Birth::disc: {
            const float a = random(0) * tau, r = b.size[0] * (b.shape == Birth::ring ? 1 : std::sqrt(random(1)));
            n = {std::cos(a), 0, std::sin(a)};
            p = {n[0] * r, 0, n[2] * r};
            break;
        }
        case Birth::mesh: {
            const size_t t = triangle(random(0));
            const double *q = &b.skin->triangles[t * 9];
            const float r = std::sqrt(random(1)), s = random(2);
            for (int j = 0; j < 3; ++j) p[j] = float(q[j] * (1 - r) + q[j + 3] * (r * (1 - s)) + q[j + 6] * (r * s));
            n = b.skin->normal[t];
            break;
        }
        case Birth::points: p = narrow((*b.places)[id % b.places->size()]); break;
        }
        for (int j = 0; j < 3; ++j) p[j] += b.offset[j];
        // A direction within the cone around the axis.
        const FVec to = from && length(b.direction) < 1e-6f ? unit(from->n) : axis;
        const float y = 1 - random(3) * (1 - std::cos(b.spread)), a = random(4) * tau, r = std::sqrt(std::max(0.f, 1 - y * y));
        const FVec side = unit(outer(to, std::abs(to[1]) < .95f ? FVec{0, 1, 0} : FVec{1, 0, 0})), up = outer(to, side);
        const float push = b.speed * (1 - b.speedSpread * random(5));
        FVec v;
        for (int j = 0; j < 3; ++j)
            v[j] = (to[j] * y + (side[j] * std::cos(a) + up[j] * std::sin(a)) * r) * push + n[j] * b.outward * (1 - b.speedSpread * random(6));
        if (b.around) {
            const FVec t = unit({-(p[2] - b.offset[2]), 0, p[0] - b.offset[0]}, {0, 0, 0});
            v[0] += t[0] * b.around, v[2] += t[2] * b.around;
        }
        for (float &q : v) q *= speed;
        if (from)
            for (int j = 0; j < 3; ++j) p[j] += from->p[j], v[j] += from->v[j] * l.inherit;
        const float age = early > 0 ? random(7) * early : 0;
        for (int j = 0; j < 3; ++j) p[j] += v[j] * age;
        if (stays) {
            Matrix m = after;
            if (age > 0)
                for (size_t j = 0; j < 12; ++j) m.m[j] += (before.m[j] - after.m[j]) * double(age * rate);
            p = narrow(m.point({p[0], p[1], p[2]})), v = narrow(m.linear({v[0], v[1], v[2]})), n = unit(narrow(m.linear({n[0], n[1], n[2]})));
        }
        c.x.push_back(p[0]), c.y.push_back(p[1]), c.z.push_back(p[2]);
        c.vx.push_back(v[0]), c.vy.push_back(v[1]), c.vz.push_back(v[2]);
        c.age.push_back(age);
        c.life.push_back(std::max(dt, b.life * life * (1 - b.lifeSpread * random(8))));
        c.scale.push_back(size * (1 - l.sizeSpread * random(9)));
        c.held.push_back(1);
        c.id.push_back(id);
        for (int j = 0; j < c.samples; ++j) c.history.insert(c.history.end(), p.begin(), p.end());
        if (births) births->push_back({Event::birth, p, v, n});
        ++now.stats.born;
    }
}

void Simulation::update(int index, std::vector<Hit> &hits) {
    const Layer &l = program->layers[index];
    Cloud &c = now.clouds[index];
    const int count = int(c.size());
    if (!count) return;
    bool deaths = false, impacts = false;
    float travel = 0;
    for (int k : children[index]) {
        const auto &child = program->layers[k];
        deaths |= child.event == Event::death;
        impacts |= child.event == Event::impact;
        if (child.event == Event::travel) travel = child.travelRate;
    }
    // Fields are read once, for the whole layer.
    std::vector<Samples> fields;
    for (const auto &f : l.forces) {
        if (f.kind != Force::field) continue;
        Mesh sites;
        sites.points.resize(count);
        for (int i = 0; i < count; ++i) sites.points[i] = {c.x[i], c.y[i], c.z[i]};
        fields.push_back((*f.samples)(Sites(sites, Domain::vertex)));
    }
    // Floors after every push and models last, so the move that is made is the one that was tested.
    std::vector<const Force *> order;
    for (const auto &f : l.forces) order.push_back(&f);
    std::stable_sort(order.begin(), order.end(), [](const Force *a, const Force *b) {
        const auto rank = [](const Force *f) { return f->kind == Force::mesh ? 2 : f->kind == Force::plane ? 1 : 0; };
        return rank(a) < rank(b);
    });
    const float seconds = float(double(now.tick) / rate);
    constexpr int grain = 8192;
    std::vector<std::vector<Hit>> found((count + grain - 1) / grain);
    std::atomic<uint64_t> struck = 0;
    spread(count, grain, [&](int first, int last) {
        // spread may hand over several grains at once when there is one thread.
        for (int at = first; at < last; at += grain) {
            const int n = std::min(grain, last - at);
            auto &out = found[at / grain];
            float *x = &c.x[at], *y = &c.y[at], *z = &c.z[at], *vx = &c.vx[at], *vy = &c.vy[at], *vz = &c.vz[at];
            float *age = &c.age[at], *life = &c.life[at], *held = &c.held[at];
            const auto report = [&](int i, Event e, const FVec &normal) {
                out.push_back({e, {x[i], y[i], z[i]}, {vx[i], vy[i], vz[i]}, normal});
            };
            if (travel > 0)
                for (int i = 0; i < n; ++i)
                    if (age[i] < life[i] && std::floor((age[i] + dt) * travel) > std::floor(age[i] * travel))
                        report(i, Event::travel, unit({vx[i], vy[i], vz[i]}));
            lanes::push(age, dt, n);
            size_t field = 0;
            uint64_t bumps = 0;
            for (const Force *each : order) {
                const Force &f = *each;
                const float *p = f.p;
                switch (f.kind) {
                case Force::gravity:
                    lanes::push(vx, p[0] * dt, n), lanes::push(vy, p[1] * dt, n), lanes::push(vz, p[2] * dt, n);
                    break;
                case Force::drag:
                    for (float *v : {vx, vy, vz}) lanes::slow(v, std::exp(-p[0] * dt), 0, n);
                    break;
                case Force::wind: {
                    const float k = std::exp(-p[3] * dt);
                    lanes::slow(vx, k, p[0], n), lanes::slow(vy, k, p[1], n), lanes::slow(vz, k, p[2], n);
                    break;
                }
                case Force::vortex: lanes::vortex(x, z, vx, vy, vz, p[0], p[1], p[2], p[3], p[4], n); break;
                case Force::attract: lanes::attract(x, y, z, vx, vy, vz, p[0], p[1], p[2], p[3], n); break;
                case Force::curl: lanes::curl(x, y, z, vx, vy, vz, p[0], p[1], seconds * p[2], int(p[3]), n); break;
                case Force::field: {
                    const auto &s = fields[field++];
                    for (int i = 0; i < n; ++i) {
                        const double *q = &s.data[size_t(at + i) * s.width];
                        for (int k = 0; k < 3; ++k) {
                            float &v = (k == 0 ? vx : k == 1 ? vy : vz)[i];
                            const float want = float(s.width == 3 ? q[k] : q[0]) * p[k];
                            v += p[3] > 0 ? (want - v) * (1 - std::exp(-p[3] * dt)) : want * dt;
                        }
                    }
                    break;
                }
                case Force::plane:
                    for (int i = 0; i < n; ++i) {
                        if (y[i] + vy[i] * dt > p[0] || vy[i] >= 0 || !(age[i] < life[i]) || !held[i]) continue;
                        const float speed = -vy[i];
                        y[i] = p[0] + .0005f; // clear of a model standing on it
                        vy[i] = speed < .12f ? 0 : speed * p[1];
                        vx[i] *= 1 - p[2], vz[i] *= 1 - p[2];
                        if (speed > eventSpeed) {
                            ++bumps;
                            if (impacts) report(i, Event::impact, {0, 1, 0});
                        }
                        if (f.impact == Force::stop) held[i] = 0;
                        if (f.impact == Force::die) age[i] = life[i];
                    }
                    break;
                case Force::mesh:
                    for (int i = 0; i < n; ++i) {
                        if (!(age[i] < life[i]) || !held[i]) continue;
                        FVec v{vx[i], vy[i], vz[i]};
                        const float reach = length(v) * dt + 2 * p[0];
                        if (!f.collider->near({x[i], y[i], z[i]}, reach)) continue;
                        const float speed = length(v);
                        if (speed < 1e-6f) continue;
                        const DVec o{x[i], y[i], z[i]}, d{v[0] / speed, v[1] / speed, v[2] / speed};
                        int32_t face;
                        const double t = f.collider->tree->cast(o.data(), d.data(), speed * dt + p[0], face);
                        if (face < 0) continue;
                        FVec normal = f.collider->skin.normal[face];
                        if (inner(normal, v) > 0)
                            for (float &q : normal) q = -q;
                        const float into = -inner(normal, v);
                        x[i] = float(o[0] + d[0] * t) + normal[0] * p[0];
                        y[i] = float(o[1] + d[1] * t) + normal[1] * p[0];
                        z[i] = float(o[2] + d[2] * t) + normal[2] * p[0];
                        const float back = into < .12f ? 0 : into * p[1];
                        for (int k = 0; k < 3; ++k) v[k] = (v[k] + normal[k] * into) * (1 - p[2]) + normal[k] * back;
                        vx[i] = v[0], vy[i] = v[1], vz[i] = v[2];
                        if (into > eventSpeed) {
                            ++bumps;
                            if (impacts) report(i, Event::impact, normal);
                        }
                        if (f.impact == Force::stop) held[i] = 0;
                        if (f.impact == Force::die) age[i] = life[i];
                    }
                    break;
                }
            }
            lanes::move(x, vx, held, n), lanes::move(y, vy, held, n), lanes::move(z, vz, held, n);
            for (int i = 0; i < n; ++i)
                if (life[i] > 0 && age[i] >= life[i]) {
                    if (deaths) report(i, Event::death, unit({vx[i], vy[i], vz[i]}));
                    life[i] = -1;
                }
            struck += bumps;
        }
    });
    now.stats.impacts += struck;
    for (const auto &part : found) hits.insert(hits.end(), part.begin(), part.end());
}

void Simulation::compact(Cloud &c) const {
    size_t dead = 0;
    const size_t n = c.size();
    for (size_t i = 0; i < n; ++i) dead += !c.alive(i);
    if (!dead || (n > 1024 && dead * 8 < n)) return;
    size_t to = 0;
    const size_t row = size_t(c.samples) * 3;
    for (size_t i = 0; i < n; ++i) {
        if (!c.alive(i)) continue;
        if (to != i) {
            for (auto *a : {&c.x, &c.y, &c.z, &c.vx, &c.vy, &c.vz, &c.age, &c.life, &c.scale, &c.held}) (*a)[to] = (*a)[i];
            c.id[to] = c.id[i];
            if (row) std::memmove(&c.history[to * row], &c.history[i * row], row * 4);
        }
        ++to;
    }
    for (auto *a : {&c.x, &c.y, &c.z, &c.vx, &c.vy, &c.vz, &c.age, &c.life, &c.scale, &c.held}) a->resize(to);
    c.id.resize(to);
    c.history.resize(to * row);
}

void Simulation::step() {
    const auto &layers = program->layers;
    std::vector<std::vector<Hit>> hits(layers.size());
    for (size_t i = 0; i < layers.size(); ++i) {
        update(int(i), hits[i]);
        compact(now.clouds[i]);
    }
    for (size_t i = 0; i < layers.size(); ++i) {
        const Layer &l = layers[i];
        const Birth &b = l.birth;
        Cloud &c = now.clouds[i];
        const bool wanted = std::any_of(children[i].begin(), children[i].end(), [&](int k) { return layers[k].event == Event::birth; });
        auto *births = wanted ? &hits[i] : nullptr;
        if (l.parent >= 0) {
            Matrix between = away[i];
            if (path && l.leave != layers[size_t(l.parent)].leave) { // one is held in the world, the other moves
                if (l.leave) between = between * moved(l.parent, now.tick + 1);
                else between = inverse(moved(int(i), now.tick + 1)) * between;
            }
            const auto turned = [&](const FVec &v) { return narrow(between.linear({v[0], v[1], v[2]})); };
            uint32_t n = uint32_t(now.stats.events);
            for (Hit h : hits[l.parent]) {
                if (h.event != l.event) continue;
                if (l.chance < 1 && chance(b.seed ^ 0xa511e9b3u, n, uint32_t(i)) >= l.chance) {
                    ++n;
                    continue;
                }
                ++n;
                ++now.stats.events;
                h.p = narrow(between.point({h.p[0], h.p[1], h.p[2]}));
                h.v = turned(h.v), h.n = unit(turned(h.n));
                spawn(int(i), l.count, 0, &h, births);
            }
        } else {
            const double t = double(now.tick) / rate;
            if (t >= b.start && (b.stop <= 0 || t < b.stop)) {
                float flow = b.rate;
                for (const auto &d : l.drives) flow *= Drive::follow(d.rate, d.now(now.tick));
                c.carry += flow * dt;
                const int n = int(c.carry);
                c.carry -= float(n);
                spawn(int(i), n, dt, nullptr, births);
            }
            for (const auto &burst : b.bursts) {
                const int64_t at = std::llround(burst.at * rate), every = std::llround(burst.every * rate);
                if (now.tick >= at && (every > 0 ? (now.tick - at) % every == 0 : now.tick == at))
                    spawn(int(i), burst.count, 0, nullptr, births);
            }
        }
    }
    ++now.tick;
    for (size_t i = 0; i < layers.size(); ++i) {
        Cloud &c = now.clouds[i];
        if (!c.samples) continue;
        const int every = trailEvery(layers[i], c.samples);
        if (now.tick % every) continue;
        const size_t slot = size_t(now.tick / every % c.samples) * 3, row = size_t(c.samples) * 3;
        for (size_t k = 0; k < c.size(); ++k) {
            float *q = &c.history[k * row + slot];
            q[0] = c.x[k], q[1] = c.y[k], q[2] = c.z[k];
        }
    }
    if (now.tick % spacing == 0) keep();
}
void Simulation::keep() {
    if (!saved.emplace(now.tick, now).second) return;
    held += now.bytes();
    while (held > budget && saved.size() > 2) { // half as many, twice as far apart
        spacing *= 2;
        for (auto it = saved.begin(); it != saved.end();)
            if (it->first % spacing) {
                held -= it->second.bytes();
                it = saved.erase(it);
            } else
                ++it;
    }
}
void Simulation::seek(double seconds, std::stop_token stop) {
    const int64_t target = std::max<int64_t>(0, std::llround((seconds + program->prewarm) * rate));
    const auto after = saved.upper_bound(target);
    const auto &[tick, state] = *std::prev(after); // tick 0 is always there
    if (target < now.tick || tick > now.tick) now = state;
    while (now.tick < target) {
        if (stop.stop_requested()) throw Cancelled();
        step();
    }
}
SimulationStats Simulation::stats() const {
    auto s = now.stats;
    s.live = 0;
    for (const auto &c : now.clouds)
        for (size_t i = 0; i < c.size(); ++i) s.live += c.alive(i);
    return s;
}
uint64_t Simulation::digest() const {
    uint64_t h = 0xcbf29ce484222325ull;
    const auto add = [&](uint32_t v) { h = (h ^ v) * 0x100000001b3ull, h ^= h >> 29; };
    for (const auto &c : now.clouds)
        for (size_t i = 0; i < c.size(); ++i) {
            if (!c.alive(i)) continue;
            add(c.id[i]);
            for (const auto *a : {&c.x, &c.y, &c.z, &c.vx, &c.vy, &c.vz, &c.age, &c.life, &c.scale}) add(std::bit_cast<uint32_t>((*a)[i]));
        }
    return h;
}
} // namespace canis::graph
