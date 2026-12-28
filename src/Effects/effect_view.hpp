// Draws an effect to a picture without a window or a GPU. The editor, MCP and baked sheets all
// use it, so everybody sees the same pixels. A GPU version may replace it for large live views.
#pragma once
#include "core/graph/effect.hpp"
#include "core/graph/mesh_tools.hpp"
#include "core/parallel.hpp"
#include <algorithm>
#include <cmath>
#include <chrono>
#include <functional>
#include <map>
#include <optional>

namespace EffectView {
namespace cg = canis::graph;
using cg::DVec;
using cg::FVec;
using cg::Look;

inline FVec operator+(const FVec &a, const FVec &b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
inline FVec operator-(const FVec &a, const FVec &b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline FVec operator*(const FVec &a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
inline FVec operator*(const FVec &a, const FVec &b) { return {a[0] * b[0], a[1] * b[1], a[2] * b[2]}; }
inline float dot(const FVec &a, const FVec &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline FVec cross(const FVec &a, const FVec &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
inline FVec unit(const FVec &a) { return a * (1 / std::max(1e-12f, std::sqrt(dot(a, a)))); }
inline float smooth(float a, float b, float x) {
    const float t = std::clamp((x - a) / (b - a), 0.f, 1.f);
    return t * t * (3 - 2 * t);
}

struct Camera {
    float yaw = .5f, pitch = .22f, zoom = 1;
    FVec focus{0, 1, 0};
    float radius = 2;
    bool operator==(const Camera &) const = default;
};
struct Options {
    int fine = 2;       // samples per pixel side
    bool stage = true;  // ground, models and backdrop. Off leaves only particles on clear
    float exposure = 1;
};
struct Picture {
    int width = 0, height = 0;
    std::vector<uint8_t> rgba;
};

// Where a picture is seen from. Focal length and centre are in pixels.
struct Eye {
    FVec at, right, up, forward;
    float focal, cx, cy;
};
// Two layers of haze, as SceneSky has them: metres that hide 63 percent, and the height where it thins.
struct Air {
    struct Haze {
        float range = 0, height = 0;
        FVec color{};
    } layers[2];
    // A renderer's own distance haze instead: how much of a point it hides, and its colour. It is mixed in the
    // colours of the screen, as such renderers do to all else, which a share below zero tells the shaders.
    std::function<float(const FVec &)> hides;
    FVec veil{};
    // Light that still arrives from a point, and the light the air adds.
    float clear(const FVec &from, const FVec &to, FVec &glow) const {
        if (hides) {
            const float k = hides(to);
            glow = veil * k;
            return -std::max(1e-4f, 1 - k);
        }
        const FVec d = to - from;
        const float length = std::sqrt(dot(d, d));
        float left = 1;
        glow = {};
        for (const auto &l : layers) {
            if (l.range <= 0) continue;
            float thick = 1;
            if (l.height > 0) {
                const float a = std::max(from[1], 0.f) / l.height, b = std::max(to[1], 0.f) / l.height, gap = std::abs(a - b);
                thick = gap < .001f ? std::exp(-a) : (std::exp(-std::min(a, b)) - std::exp(-std::max(a, b))) / gap;
            }
            const float k = std::exp(-length * thick / l.range);
            glow = glow * k + l.color * (1 - k), left *= k;
        }
        return left;
    }
};

class Painter {
  public:
    struct Corner {
        FVec p, n;
    };
    struct Triangle {
        Corner c[3];
        FVec color;
        float metal;
    };
    using Model = std::vector<Triangle>;
    struct Texture { // linear light times cover, every frame in halved sizes
        struct Level {
            int w, h;
            std::vector<std::array<float, 4>> data;
            std::vector<std::array<float, 2>> slope; // of its thickness, to the right and down
        };
        int frames = 1;
        std::vector<Level> levels;
        FVec tint{1, 1, 1}; // of the light it gives
    };
    struct Pixel { // what the static scene looks like behind each pixel
        FVec p{}, n{}, color{}, glow{};
        float depth = 1e30f, sun = 1, metal = 0;
        bool hit = false;
    };
    struct Item {
        float x, y, depth, radius; // pixels, metres away
        float ax, ay;              // the sprite's right axis, or the tail end
        float tail;                // tail width over head width
        std::array<float, 4> color, end;
        float frame;
        int look;
        float world;
        FVec sky{1, 1, 1}, sun{}; // light on it: from everywhere, and straight from the sun
        FVec glow{};    // of the air before it
        float left = 1; // of its light behind that air
        float turnX = 0, turnY = 0; // how the sun changes over a radius to the right and down
    };
    // How much smoke lies in the air, to shade what is behind it from the sun.
    struct Haze {
        FVec low{}, size{};
        float cell = 1;
        int n[3]{};
        std::vector<float> data;
        float at(const FVec &p) const {
            float f[3];
            int i[3];
            for (int k = 0; k < 3; ++k) {
                f[k] = (p[k] - low[k]) / cell - .5f;
                if (f[k] < 0 || f[k] >= float(n[k] - 1)) return 0;
                i[k] = int(f[k]), f[k] -= float(i[k]);
            }
            const float *q = &data[(size_t(i[2]) * n[1] + i[1]) * n[0] + i[0]];
            const size_t y = size_t(n[0]), z = y * n[1];
            const auto flat = [&](const float *r) { return (r[0] * (1 - f[0]) + r[1] * f[0]) * (1 - f[1]) + (r[y] * (1 - f[0]) + r[y + 1] * f[0]) * f[1]; };
            return flat(q) * (1 - f[2]) + flat(q + z) * f[2];
        }
        // Share of the light that arrives from a direction.
        float through(const FVec &p, const FVec &to) const {
            if (data.empty()) return 1;
            float in = 0, out = 1e30f; // where the ray is inside the box
            for (int k = 0; k < 3; ++k) {
                if (std::abs(to[k]) < 1e-6f) {
                    if (p[k] < low[k] || p[k] > low[k] + size[k]) return 1;
                    continue;
                }
                const float a = (low[k] - p[k]) / to[k], b = (low[k] + size[k] - p[k]) / to[k];
                in = std::max(in, std::min(a, b)), out = std::min(out, std::max(a, b));
            }
            float sum = 0;
            for (float t = in + cell * .5f; t < out && sum < 5; t += cell) sum += at(p + to * t) * cell;
            return std::exp(-sum);
        }
    };
    struct Light {
        FVec p, color;
        float range;
    };
    struct Body { // one particle model: its place, turned axes and light
        FVec at, turned[3], color, glow;
        float size;
        const Model *model;
        float sunny = 1, left = 1; // sun that reaches it through smoke, light that reaches the eye through haze
        FVec air{};                // added by the haze
        FVec point(const FVec &p) const { return at + turn(p * size); }
        FVec turn(const FVec &v) const { return turned[0] * v[0] + turned[1] * v[1] + turned[2] * v[2]; }
    };
    // Everything one picture shows, lit and sorted from far to near. Painted here or by EffectGpu.
    struct Frame {
        Eye eye{};
        std::vector<Light> lights;
        std::vector<Item> items;
        std::vector<Body> bodies;
        std::vector<Haze> hazes;
    };
    std::vector<Light> around; // lamps of the scene around the effect, which light its smoke and models
    std::vector<cg::Matrix> places; // where the layers stand now. Empty: as the effect says
    const cg::Matrix &placeOf(size_t layer) const { return places.empty() ? effect->layers[layer].place : places[layer]; }
    // The light that particles give to what is around them.
    std::vector<Light> lightsOf(const cg::Simulation &s) const {
        std::vector<Light> lights;
        int number = 0;
        for (size_t l = 0; l < effect->layers.size(); ++l) {
            const auto &layer = effect->layers[l];
            const auto &place = placeOf(l);
            const auto &c = s.clouds()[l];
            const size_t count = std::max<size_t>(1, layer.looks.size());
            const float scale = scaleOf(place);
            float bright = 1;
            for (const auto &d : layer.drives) bright *= cg::Drive::follow(d.light, d.now(s.tick()));
            for (size_t q = 0; q < count; ++q, ++number) {
                const Look &k = *looks[number];
                if (k.kind != Look::light) continue;
                FVec seen{1, 1, 1};
                for (size_t j = 0; j < count; ++j)
                    if (const auto &t = textures[size_t(number) - q + j]) seen = t->tint;
                std::vector<std::array<float, 7>> sum(k.most);
                for (size_t i = 0; i < c.size(); ++i) {
                    if (!c.alive(i)) continue;
                    const float t = c.age[i] / c.life[i], r = layer.sizeAt(t) * c.scale[i] * scale;
                    const auto tint = layer.colorAt(t);
                    const float area = r * r * tint[3] * bright;
                    const float weight = area * (tint[0] + tint[1] + tint[2]);
                    auto &g = sum[c.id[i] % k.most];
                    const auto p = place.point({c.x[i], c.y[i], c.z[i]});
                    for (int j = 0; j < 3; ++j) g[j] += float(p[j]) * weight, g[3 + j] += tint[j] * area;
                    g[6] += weight;
                }
                for (const auto &g : sum)
                    if (g[6] > 1e-9f)
                        lights.push_back({FVec{g[0], g[1], g[2]} * (1 / g[6]), FVec{g[3], g[4], g[5]} * seen * (k.power * .5f), k.range * scale});
            }
        }
        std::sort(lights.begin(), lights.end(), [](const Light &a, const Light &b) { return dot(a.color, {1, 1, 1}) > dot(b.color, {1, 1, 1}); });
        if (lights.size() > 24) lights.resize(24);
        return lights;
    }
    static float scaleOf(const cg::Matrix &m) { return float(std::sqrt(m.m[0] * m.m[0] + m.m[4] * m.m[4] + m.m[8] * m.m[8])); }
    const std::vector<const Look *> &allLooks() const { return looks; }
    const std::vector<std::shared_ptr<const Texture>> &allTextures() const { return textures; }
    const std::vector<std::vector<Model>> &allModels() const { return bodies; }

  private:
    std::shared_ptr<const cg::Effect> effect;
    std::vector<const Look *> looks;
    std::vector<std::shared_ptr<const Texture>> textures;
    std::vector<std::vector<Model>> bodies; // one or more variants per mesh look
    Model scene;
    std::unique_ptr<canis::spatial::RayTree> tree;
    std::vector<double> flat;
    FVec low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    std::optional<float> ground;
    Look plain;
    // The scene behind the particles only changes with the camera.
    Camera seen;
    int seenW = 0, seenH = 0;
    std::vector<Pixel> behind;
    FVec sun{.48f, .74f, .47f};
    const cg::Daylight *outside = nullptr;

    static float decode(float v) { return std::pow(std::max(0.f, v), 2.2f); }
    static Model model(const cg::Parts &parts) {
        Model out;
        for (const auto &part : parts) {
            const auto m = cg::placed(part);
            const auto t = cg::triangulate(m.points, m.faces);
            std::vector<DVec> face(m.faces.size()), corner;
            for (const auto &r : t.rows) {
                const size_t i = size_t(&r - t.rows.data());
                const auto n = canis::spatial::cross(canis::mesh::sub(m.points[r[1]], m.points[r[0]]), canis::mesh::sub(m.points[r[2]], m.points[r[0]]));
                face[t.owner[i]] = canis::mesh::add(face[t.owner[i]], n);
            }
            std::vector<std::vector<int>> around(m.points.size());
            for (size_t f = 0; f < m.faces.size(); ++f)
                for (int k = 0; k < m.faces.corners(f); ++k) around[m.faces[f][k]].push_back(int(f));
            const double limit = m.smooth ? std::cos(m.smooth->angle * M_PI / 180) : 2;
            FVec tint{float(part.tint[0]), float(part.tint[1]), float(part.tint[2])};
            for (size_t i = 0; i < t.rows.size(); ++i) {
                Triangle q;
                const auto own = canis::mesh::unit(face[t.owner[i]]);
                for (int k = 0; k < 3; ++k) {
                    const int id = t.rows[i][k];
                    DVec n = own;
                    if (limit <= 1) {
                        n = {};
                        for (int f : around[id])
                            if (canis::spatial::dot(canis::mesh::unit(face[f]), own) >= limit) n = canis::mesh::add(n, face[f]);
                    }
                    q.c[k] = {cg::narrow(m.points[id]), unit(cg::narrow(canis::mesh::unit(n)))};
                }
                q.color = tint;
                q.metal = part.slot == "metal" || part.slot == "truss" || part.slot == "thruster" ? .8f : 0;
                out.push_back(q);
            }
        }
        return out;
    }
    static std::shared_ptr<const Texture> texture(const cg::Image &m) {
        auto t = std::make_shared<Texture>();
        t->frames = m.columns * m.rows;
        const int w = m.width / m.columns, h = m.height / m.rows;
        Texture::Level base{w, h, std::vector<std::array<float, 4>>(size_t(w) * h * t->frames)};
        for (int f = 0; f < t->frames; ++f)
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const float *p = &m.data[(size_t(f / m.columns * h + y) * m.width + f % m.columns * w + x) * m.channels];
                    auto &q = base.data[(size_t(f) * h + y) * w + x];
                    if (m.channels == 1) q = {p[0], p[0], p[0], p[0]}; // a mask
                    else q = {decode(p[0]), decode(p[1]), decode(p[2]), m.channels > 3 ? p[3] : 1.f};
                }
        t->levels.push_back(std::move(base));
        while (std::min(t->levels.back().w, t->levels.back().h) > 8) {
            const auto &a = t->levels.back();
            Texture::Level b{a.w / 2, a.h / 2, std::vector<std::array<float, 4>>(size_t(a.w / 2) * (a.h / 2) * t->frames)};
            for (int f = 0; f < t->frames; ++f)
                for (int y = 0; y < b.h; ++y)
                    for (int x = 0; x < b.w; ++x)
                        for (int k = 0; k < 4; ++k) {
                            const auto *q = &a.data[(size_t(f) * a.h + 2 * y) * a.w + 2 * x];
                            b.data[(size_t(f) * b.h + y) * b.w + x][k] = .25f * (q[0][k] + q[1][k] + q[a.w][k] + q[a.w + 1][k]);
                        }
            t->levels.push_back(std::move(b));
        }
        // Thick parts bulge towards the viewer.
        for (auto &l : t->levels) {
            l.slope.resize(l.data.size());
            std::vector<float> high(size_t(l.w) * l.h);
            for (int f = 0; f < t->frames; ++f) {
                const auto *from = &l.data[size_t(f) * l.w * l.h];
                float most = .3f;
                for (size_t i = 0; i < high.size(); ++i) most = std::max(most, high[i] = -std::log(1 - std::min(from[i][3], .996f)));
                // Only billows count. Finer grain would look like rock.
                const int wide = l.w / 40;
                std::vector<float> line(size_t(std::max(l.w, l.h)));
                for (int pass = 0; pass < 4 && wide > 0; ++pass) {
                    const bool down = pass & 1;
                    const int n = down ? l.h : l.w, step = down ? l.w : 1;
                    for (int row = 0, rows = down ? l.w : l.h; row < rows; ++row) {
                        float *p = &high[size_t(row) * (down ? 1 : l.w)];
                        for (int i = 0; i < n; ++i) line[i] = p[size_t(i) * step];
                        for (int i = 0; i < n; ++i) {
                            float sum = 0;
                            for (int j = -wide; j <= wide; ++j) sum += line[std::clamp(i + j, 0, n - 1)];
                            p[size_t(i) * step] = sum / float(2 * wide + 1);
                        }
                    }
                }
                const float k = .7f / most * float(l.w) * .5f * .5f; // half a width is one unit
                for (int y = 0; y < l.h; ++y)
                    for (int x = 0; x < l.w; ++x) {
                        const auto read = [&](int i, int j) { return high[size_t(std::clamp(j, 0, l.h - 1)) * l.w + std::clamp(i, 0, l.w - 1)]; };
                        l.slope[(size_t(f) * l.h + y) * l.w + x] = {(read(x + 1, y) - read(x - 1, y)) * k, (read(x, y + 1) - read(x, y - 1)) * k};
                    }
            }
        }
        FVec sum{};
        for (const auto &q : t->levels.back().data) sum = sum + FVec{q[0], q[1], q[2]};
        t->tint = sum * (1 / std::max({sum[0], sum[1], sum[2], 1e-6f}));
        return t;
    }
    static Eye eye(const Camera &c, int w, int h) {
        Eye e;
        const float cp = std::cos(c.pitch), distance = c.radius / std::sin(.3f) / c.zoom;
        const FVec back{std::sin(c.yaw) * cp, std::sin(c.pitch), std::cos(c.yaw) * cp};
        e.at = c.focus + back * distance;
        e.forward = back * -1;
        e.right = unit(cross(e.forward, {0, 1, 0}));
        e.up = cross(e.right, e.forward);
        e.focal = .5f * float(std::min(w, h)) / std::tan(.3f);
        e.cx = w * .5f, e.cy = h * .5f;
        return e;
    }
    // Triangles into a depth buffer. `put` receives the pixel and its weights.
    template <class Put> static void raster(const Eye &e, int w, int h, int top, int bottom, const FVec *p, Put &&put) {
        float sx[3], sy[3], iz[3];
        for (int k = 0; k < 3; ++k) {
            const FVec d = p[k] - e.at;
            const float z = dot(d, e.forward);
            if (z < .01f) return;
            iz[k] = 1 / z;
            sx[k] = e.cx + dot(d, e.right) * e.focal * iz[k];
            sy[k] = e.cy - dot(d, e.up) * e.focal * iz[k];
        }
        const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sx[2] - sx[0]) * (sy[1] - sy[0]);
        if (std::abs(area) < 1e-9f) return;
        const int x0 = std::max(0, int(std::floor(std::min({sx[0], sx[1], sx[2]}) - .5f))), x1 = std::min(w - 1, int(std::ceil(std::max({sx[0], sx[1], sx[2]}))));
        const int y0 = std::max(top, int(std::floor(std::min({sy[0], sy[1], sy[2]}) - .5f))), y1 = std::min(bottom - 1, int(std::ceil(std::max({sy[0], sy[1], sy[2]}))));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float px = x + .5f, py = y + .5f;
                const float a = ((sx[1] - px) * (sy[2] - py) - (sx[2] - px) * (sy[1] - py)) / area;
                const float b = ((sx[2] - px) * (sy[0] - py) - (sx[0] - px) * (sy[2] - py)) / area, c = 1 - a - b;
                if (a < 0 || b < 0 || c < 0) continue;
                const float z = 1 / (a * iz[0] + b * iz[1] + c * iz[2]);
                put(x, y, z, a * iz[0] * z, b * iz[1] * z, c * iz[2] * z);
            }
    }
    FVec backdrop(float height) const { // -1 at the bottom, 1 at the top
        const float t = smooth(-1, 1, height);
        if (outside) return outside->sky * (1.25f - .55f * t) + FVec{.10f, .08f, .05f} * (1 - t);
        return FVec{.0125f, .0165f, .026f} * (1 - t) + FVec{.0042f, .0062f, .012f} * t;
    }
    bool blocked(const FVec &from, const FVec &to, float reach) const {
        if (!tree) return false;
        const DVec o{from[0], from[1], from[2]}, d{to[0], to[1], to[2]};
        int32_t face;
        tree->cast(o.data(), d.data(), reach, face);
        return face >= 0;
    }
    void look(const Camera &c, const Eye &e, int w, int h) {
        if (c == seen && w == seenW && h == seenH) return;
        behind.assign(size_t(w) * h, {});
        canis::spread(h, 16, [&](int top, int bottom) {
            for (const auto &t : scene) {
                const FVec p[]{t.c[0].p, t.c[1].p, t.c[2].p};
                raster(e, w, h, top, bottom, p, [&](int x, int y, float z, float a, float b, float k) {
                    auto &q = behind[size_t(y) * w + x];
                    if (z >= q.depth) return;
                    q.depth = z, q.hit = true;
                    q.p = t.c[0].p * a + t.c[1].p * b + t.c[2].p * k;
                    q.n = unit(t.c[0].n * a + t.c[1].n * b + t.c[2].n * k);
                    q.color = t.color, q.metal = t.metal;
                });
            }
            for (int y = top; y < bottom; ++y)
                for (int x = 0; x < w; ++x) {
                    auto &q = behind[size_t(y) * w + x];
                    const FVec ray = e.forward + e.right * ((x + .5f - e.cx) / e.focal) + e.up * ((e.cy - y - .5f) / e.focal);
                    if (ground && ray[1] < -1e-5f) {
                        const float z = (*ground - e.at[1]) / ray[1];
                        if (z > 0 && z < q.depth) {
                            q.p = e.at + ray * z;
                            q.depth = z, q.hit = true, q.n = {0, 1, 0}, q.metal = 0;
                            // Outdoors the ground runs on towards the horizon.
                            const float far = outside ? .75f + z * std::sin(.3f) * c.zoom / c.radius * .12f : std::hypot(q.p[0] - c.focus[0], q.p[2] - c.focus[2]) / c.radius;
                            // Quiet tiles give the eye a scale without drawing attention.
                            const float unitSize = std::pow(10.f, std::floor(std::log10(c.radius * .7f)));
                            const auto line = [&](float v) {
                                const float f = std::abs(v / unitSize - std::round(v / unitSize)) * unitSize;
                                return 1 - smooth(0, z / e.focal * 1.6f + unitSize * .006f, f);
                            };
                            const float grid = std::max(line(q.p[0]), line(q.p[2])) * .3f;
                            q.color = (outside ? outside->ground : FVec{.105f, .108f, .115f}) * (1 - grid * (outside ? .4f : 1));
                            q.glow = {far, 0, 0}; // kept for the fade
                        }
                    }
                    if (!q.hit) continue;
                    if (dot(q.n, ray) > 0) q.n = q.n * -1;
                    const float lift = z_bias(q.depth);
                    q.sun = blocked(q.p + q.n * lift, sun, c.radius * 8) ? 0 : 1;
                }
        });
        seen = c, seenW = w, seenH = h;
    }
    static float z_bias(float depth) { return .0006f * depth + .0005f; }
    FVec sky(const FVec &n) const {
        if (outside) return outside->sky * (.45f + .25f * n[1]) + outside->ground * outside->light * (.16f - .16f * n[1]);
        return FVec{.030f, .037f, .052f} * (.55f + .45f * n[1]) + FVec{.012f, .010f, .009f} * (.5f - .5f * n[1]);
    }

  public:
    explicit Painter(std::shared_ptr<const cg::Effect> e) : effect(std::move(e)) {
        if ((outside = effect->day.get())) sun = outside->sun;
        std::map<const cg::Image *, std::shared_ptr<const Texture>> made;
        const auto add = [&](const Look &l) {
            looks.push_back(&l);
            textures.push_back(nullptr);
            bodies.emplace_back();
            if (l.image) {
                auto &t = made[l.image.get()];
                if (!t) t = texture(*l.image);
                textures.back() = t;
            }
            if (l.kind == Look::mesh) {
                std::vector<Model> variants;
                if (l.variants)
                    for (const auto &p : *l.parts) variants.push_back(model({p}));
                else
                    variants.push_back(model(*l.parts));
                for (auto &m : variants) { // centred
                    FVec a{1e30f, 1e30f, 1e30f}, b{-1e30f, -1e30f, -1e30f};
                    for (auto &t : m)
                        for (auto &c : t.c)
                            for (int k = 0; k < 3; ++k) a[k] = std::min(a[k], c.p[k]), b[k] = std::max(b[k], c.p[k]);
                    for (auto &t : m)
                        for (auto &c : t.c) c.p = c.p - (a + b) * .5f;
                }
                bodies.back() = std::move(variants);
            }
        };
        for (const auto &l : effect->layers) {
            if (l.looks.empty()) add(plain);
            for (const auto &k : l.looks) add(k);
            if (outside && !ground) ground = 0.f;
            for (const auto &f : l.forces)
                if (f.kind == cg::Force::plane) ground = float(l.place.point({0, f.p[0], 0})[1]);
        }
        if (effect->scene) {
            scene = model(*effect->scene);
            for (const auto &t : scene)
                for (const auto &c : t.c)
                    for (int k = 0; k < 3; ++k) {
                        flat.push_back(c.p[k]);
                        low[k] = std::min(low[k], c.p[k]), high[k] = std::max(high[k], c.p[k]);
                    }
            if (!scene.empty()) tree = std::make_unique<canis::spatial::RayTree>(flat.data(), scene.size());
            // Models that stand on the floor or sink into it a little.
            if (!ground && low[1] < .05f && low[1] > -.3f * (high[1] - low[1])) ground = low[1] > -.05f ? std::min(low[1], 0.f) : 0.f;
        }
    }
    // A view that holds the scene and nearly every particle between two times.
    Camera frame(cg::Simulation &s, double from, double to, std::stop_token stop = {}) const {
        std::array<std::vector<float>, 3> all;
        for (int i = 0; i < 8; ++i) {
            s.seek(from + (to - from) * (i + 1) / 8, stop);
            for (size_t l = 0; l < s.clouds().size(); ++l) {
                const auto &c = s.clouds()[l];
                const auto &layer = effect->layers[l];
                const size_t every = std::max<size_t>(1, c.size() / 2000);
                for (size_t k = 0; k < c.size(); k += every) {
                    if (!c.alive(k) || layer.colorAt(c.age[k] / c.life[k])[3] < .02f) continue;
                    const auto p = layer.place.point({c.x[k], c.y[k], c.z[k]});
                    const float r = layer.sizeAt(c.age[k] / c.life[k]) * c.scale[k] * .35f;
                    for (int j = 0; j < 3; ++j) all[j].push_back(float(p[j]) - r), all[j].push_back(float(p[j]) + r);
                }
            }
        }
        Camera c;
        FVec a = low, b = high;
        if (!all[0].empty())
            for (int j = 0; j < 3; ++j) {
                auto &v = all[j];
                const auto at = [&](double q) {
                    const auto it = v.begin() + std::ptrdiff_t(q * double(v.size() - 1));
                    std::nth_element(v.begin(), it, v.end());
                    return *it;
                };
                a[j] = std::min(a[j], at(.03)), b[j] = std::max(b[j], at(.97));
            }
        if (a[0] > b[0]) return c;
        c.focus = (a + b) * .5f;
        const FVec d = b - a;
        // Tall and flat effects fill a square picture without room for the empty corners.
        c.radius = std::max(.05f, .5f * std::max({d[1], std::hypot(d[0], d[2]) * .92f, .6f * std::sqrt(dot(d, d))}) * 1.08f);
        return c;
    }

    Picture draw(const cg::Simulation &s, const Camera &camera, int width, int height, const Options &o = {}) {
        const int w = width * o.fine, h = height * o.fine;
        const Eye e = eye(camera, w, h);
        if (o.stage) look(camera, e, w, h);
        std::vector<FVec> color;
        std::vector<float> depth(size_t(w) * h, 1e30f), clear;
        paint(s, e, w, h, o, color, depth, clear);
        return develop(color, clear, w, h, o);
    }
    // The same for a GPU: what to draw.
    Frame light(const cg::Simulation &s, const Eye &e, int w, int h, const cg::Daylight &day, const Air &thick) {
        outside = &day, sun = day.sun, air = thick;
        Frame f = gatherFrame(s, e, w, h);
        canis::spread(int(f.bodies.size()), 64, [&](int first, int last) {
            for (int i = first; i < last; ++i) {
                auto &b = f.bodies[size_t(i)];
                b.sunny = through(f, b.at, sun), b.left = air.clear(e.at, b.at, b.air);
            }
        });
        air = {}, outside = nullptr;
        return f;
    }
    // Only the particles, to lay over a picture of a scene whose distances are in `depth`. Colour
    // times cover in linear light, then cover. Smoke also darkens the solid things it shades.
    std::vector<std::array<float, 4>> over(const cg::Simulation &s, const Eye &e, int w, int h, const cg::Daylight &day, const Air &thick, std::vector<float> depth) {
        outside = &day, sun = day.sun, air = thick;
        Options o;
        o.stage = false;
        std::vector<FVec> color;
        std::vector<float> clear;
        paint(s, e, w, h, o, color, depth, clear);
        air = {}, outside = nullptr;
        std::vector<std::array<float, 4>> out(color.size());
        for (size_t i = 0; i < out.size(); ++i) out[i] = {color[i][0], color[i][1], color[i][2], 1 - clear[i]};
        return out;
    }

  private:
    FVec lit(const Frame &f, const FVec &p, const FVec *n, bool shadows) const {
        FVec sum{};
        for (size_t i = 0; i < f.lights.size(); ++i) {
            const auto &l = f.lights[i];
            const FVec d = l.p - p;
            const float r2 = dot(d, d), edge = std::max(0.f, 1 - r2 / (l.range * l.range));
            if (edge <= 0) continue;
            const float r = std::sqrt(r2);
            float k = edge * edge / (r2 + .04f);
            if (n) k *= std::max(0.f, dot(*n, d) / std::max(r, 1e-6f)) * .75f + .02f;
            if (n && shadows && i < 3 && k * dot(l.color, {1, 1, 1}) > .003f && blocked(p + *n * z_bias(r + 1), d * (1 / r), r * .94f)) k *= .12f;
            sum = sum + l.color * k;
        }
        return sum;
    }
    // Share of the light that comes through all smoke.
    float through(const Frame &f, const FVec &p, const FVec &to) const {
        float k = 1;
        for (const auto &g : f.hazes) k *= g.through(p, to);
        return k;
    }
    FVec shade(const Frame &f, const Pixel &q, bool shadows) const {
        const FVec day = outside ? outside->light : FVec{.30f, .29f, .27f};
        const FVec light = day * (q.sun * std::max(0.f, dot(q.n, sun)) * through(f, q.p, sun)) + sky(q.n) + lit(f, q.p, &q.n, shadows);
        FVec out = q.color * light;
        if (q.metal > 0) {
            const FVec in = unit(q.p - f.eye.at), r = in - q.n * (2 * dot(in, q.n));
            out = out * (1 - .5f * q.metal) + q.color * (FVec{.35f, .4f, .5f} * (std::pow(std::max(0.f, r[1]), 2.f) * .35f) + lit(f, q.p + r * .2f, &r, false) * .4f) * q.metal;
        }
        return out;
    }
    Frame gatherFrame(const cg::Simulation &s, const Eye &e, int w, int h) const {
        Frame frame;
        frame.eye = e;
        frame.lights = lightsOf(s);
        frame.lights.insert(frame.lights.end(), around.begin(), around.begin() + std::ptrdiff_t(std::min(around.size(), 24 - frame.lights.size())));
        auto &items = frame.items;
        auto &solid = frame.bodies;
        int number = 0;
        bool layered = false;
        for (size_t l = 0; l < effect->layers.size(); ++l) {
            const auto &layer = effect->layers[l];
            const auto &c = s.clouds()[l];
            const size_t count = std::max<size_t>(1, layer.looks.size());
            const auto &place = placeOf(l);
            const float scale = scaleOf(place);
            float bright = 1;
            for (const auto &d : layer.drives) bright *= cg::Drive::follow(d.light, d.now(s.tick()));
            for (size_t q = 0; q < count; ++q, ++number) {
                const Look &k = *looks[number];
                if (k.kind == Look::light) continue;
                layered |= k.kind != Look::mesh && k.blend != Look::glow;
                const int samples = c.samples, every = samples ? cg::Simulation::trailEvery(layer, samples) : 1;
                for (size_t i = 0; i < c.size(); ++i) {
                    if (!c.alive(i)) continue;
                    const float t = c.age[i] / c.life[i];
                    auto color = layer.colorAt(t);
                    const float r = .5f * layer.sizeAt(t) * c.scale[i] * scale * k.scale;
                    if (r <= 0 || color[3] <= 0) continue;
                    for (int j = 0; j < 3; ++j) color[j] *= bright;
                    const auto random = [&](uint32_t slot) { return cg::chance(layer.birth.seed + 77, c.id[i], slot); };
                    const FVec p = cg::narrow(place.point({c.x[i], c.y[i], c.z[i]}));
                    const FVec v = cg::narrow(place.linear({c.vx[i], c.vy[i], c.vz[i]}));
                    if (k.kind == Look::mesh) {
                        const auto &set = bodies[number];
                        Body b;
                        b.at = p, b.size = 2 * r;
                        b.model = &set[c.id[i] % set.size()];
                        const float y = 2 * random(1) - 1, a = random(2) * 6.2831853f, s1 = std::sqrt(1 - y * y);
                        if (k.align) { // turned to its path
                            const FVec up = unit(v), x = unit(cross(std::abs(up[1]) < .9f ? FVec{0, 1, 0} : FVec{1, 0, 0}, up));
                            b.turned[0] = x, b.turned[1] = up, b.turned[2] = cross(x, up);
                        } else {
                            const FVec axis{s1 * std::cos(a), y, s1 * std::sin(a)};
                            const float angle = random(3) * 6.2831853f + (c.held[i] ? c.age[i] : 0) * k.tumble * (.5f + random(4));
                            const float co = std::cos(angle), si = std::sin(angle);
                            for (int j = 0; j < 3; ++j) {
                                FVec one{};
                                one[j] = 1;
                                b.turned[j] = one * co + cross(axis, one) * si + axis * (axis[j] * (1 - co));
                            }
                        }
                        for (int j = 0; j < 3; ++j) b.color[j] = std::min(1.f, color[j]), b.glow[j] = std::max(0.f, color[j] - 1);
                        solid.push_back(b);
                        continue;
                    }
                    const FVec d = p - e.at;
                    const float z = dot(d, e.forward);
                    if (z < .02f) continue;
                    const auto screen = [&](const FVec &at, float &x, float &y) {
                        const FVec g = at - e.at;
                        const float f = e.focal / std::max(.02f, dot(g, e.forward));
                        x = e.cx + dot(g, e.right) * f, y = e.cy - dot(g, e.up) * f;
                    };
                    Item it{};
                    it.depth = z, it.look = number, it.world = r;
                    screen(p, it.x, it.y);
                    it.radius = r * e.focal / z;
                    if (it.x < -4 * it.radius - w || it.x > 2 * w + 4 * it.radius || it.y < -4 * it.radius - h || it.y > 2 * h + 4 * it.radius) continue;
                    if (it.radius < .75f) { // too small to see, so dim it instead
                        color[3] *= it.radius / .75f * (k.kind == Look::sprite && !k.stretch ? it.radius / .75f : 1);
                        it.radius = .75f;
                    }
                    it.color = it.end = color;
                    if (k.kind == Look::trail) {
                        // From the particle back through its stored positions.
                        const float *row = &c.history[i * samples * 3];
                        const int64_t tick = s.tick();
                        const int newest = int(tick / every % samples);
                        const float step = float(tick % every) / every;
                        const int shown = std::min(samples - 1, int(std::ceil(c.age[i] * 60 / every)) + 1);
                        FVec last = p;
                        float lx = it.x, ly = it.y;
                        for (int j = 0; j < shown; ++j) {
                            const auto at = [&](int back) {
                                const float *g = row + size_t((newest - back + 2 * samples) % samples) * 3;
                                return cg::narrow(place.point({g[0], g[1], g[2]}));
                            };
                            FVec next = at(j);
                            if (j == samples - 2) next = next + (at(j) - at(j + 1)) * 0.f + (last - next) * step;
                            float x, y;
                            screen(next, x, y);
                            const float u0 = std::min(1.f, (j ? j - 1 + step : 0) / (samples - 2)), u1 = std::min(1.f, (j + step) / (samples - 2));
                            Item g = it;
                            g.x = lx, g.y = ly, g.ax = x, g.ay = y;
                            const float w0 = 1 - k.taper * u0, w1 = 1 - k.taper * u1;
                            g.radius = std::max(.5f, it.radius * w0);
                            g.tail = std::max(.5f, it.radius * w1) / g.radius;
                            g.color[3] *= 1 - u0, g.end[3] *= 1 - u1;
                            items.push_back(g);
                            last = next, lx = x, ly = y;
                        }
                        continue;
                    }
                    if (k.stretch > 0) {
                        FVec tail = p - v * std::min(k.stretch, std::max(.004f, c.age[i]));
                        screen(tail, it.ax, it.ay);
                        it.tail = .35f;
                        it.end[3] *= textures[number] ? 1.f : .12f;
                    } else {
                        const float a = (random(5) * 2 - 1) * layer.turn + c.age[i] * layer.spin * (random(6) < .5f ? -1 : 1) * (.6f + .8f * random(7));
                        it.ax = std::cos(a), it.ay = std::sin(a);
                    }
                    it.frame = 0;
                    if (textures[number]) it.frame = std::min(t * k.loops, 4e6f);
                    items.push_back(it);
                }
            }
        }

        const FVec day = outside ? outside->light : FVec{.30f, .29f, .27f};
        const auto where = [&](const Item &it) {
            const float f = it.depth / e.focal;
            return e.at + e.forward * it.depth + e.right * ((it.x - e.cx) * f) + e.up * ((e.cy - it.y) * f);
        };
        if (outside && outside->shade > 0) frame.hazes = gather(items, where);
        const auto through = [&](const FVec &p, const FVec &to) { return this->through(frame, p, to); };
        const auto lit = [&](const FVec &p) { return this->lit(frame, p, nullptr, false); };
        if (layered) {
            std::vector<std::pair<float, uint32_t>> order(items.size());
            for (size_t i = 0; i < items.size(); ++i) order[i] = {-items[i].depth, uint32_t(i)};
            std::sort(order.begin(), order.end());
            std::vector<Item> sorted(items.size());
            for (size_t i = 0; i < items.size(); ++i) sorted[i] = items[order[i].second];
            items = std::move(sorted);
        }
        // Smoke takes its light from where it is.
        canis::spread(int(items.size()), 2048, [&](int first, int last) {
            for (int i = first; i < last; ++i) {
                auto &it = items[i];
                const Look &k = *looks[it.look];
                const FVec p = where(it);
                it.left = air.clear(e.at, p, it.glow);
                if (k.lit <= 0) continue;
                if (outside) {
                    // The sun comes through the smoke before it, more on one side than the other.
                    const float r = it.world * .55f, mid = through(p + sun * (r * .5f), sun);
                    const auto side = [&](const FVec &way) { return .9f * (through(p + way * r, sun) - through(p - way * r, sun)); };
                    it.sun = day * mid;
                    if (mid > .002f && it.radius > 2) it.turnX = std::clamp(side(e.right) / mid, -2.f, 2.f), it.turnY = std::clamp(side(e.up * -1) / mid, -2.f, 2.f);
                    it.sky = sky({0, .3f, 0}) * (.35f + .65f * through(p, {0, 1, 0})) + lit(p);
                    continue;
                }
                const FVec l = day * 2.2f + FVec{.16f, .18f, .22f} + lit(p);
                for (int j = 0; j < 3; ++j) {
                    const float g = 1 - k.lit + k.lit * l[j];
                    it.color[j] *= g, it.end[j] *= g;
                }
            }
        });
        return frame;
    }
    void paint(const cg::Simulation &s, const Eye &e, int w, int h, const Options &o, std::vector<FVec> &color, std::vector<float> &depth, std::vector<float> &clear) {
        const Frame frame = gatherFrame(s, e, w, h);
        const auto &items = frame.items;
        std::vector<Triangle> loose; // of particle models, each followed by one that carries its glow
        for (const auto &b : frame.bodies)
            for (const auto &t : *b.model) {
                Triangle q = t;
                for (auto &c : q.c) c.p = b.point(c.p), c.n = b.turn(c.n);
                q.color = q.color * b.color;
                loose.push_back(q);
                loose.push_back({{}, b.glow * t.color, 0}); // carried along
            }
        seenEye = e;
        // Shade the scene with the sun, the sky and the particles' own light.
        color.assign(size_t(w) * h, {});
        clear.assign(o.stage ? 0 : size_t(w) * h, 1.f);
        // The loose triangles that reach each strip of the picture.
        constexpr int strip = 16;
        std::vector<std::vector<uint32_t>> reach((h + strip - 1) / strip);
        for (size_t t = 0; t < loose.size(); t += 2) {
            float a = 1e30f, b = -1e30f;
            for (const auto &c : loose[t].c) {
                const FVec d = c.p - e.at;
                const float z = dot(d, e.forward), y = z < .01f ? 1e30f : e.cy - dot(d, e.up) * e.focal / z;
                a = std::min(a, y), b = std::max(b, y);
            }
            if (b > 1e29f || b < 0 || a >= float(h)) continue; // behind the eye or outside
            for (int r = std::max(0, int(a - 1) / strip), end = std::min(int(reach.size()) - 1, int(b + 1) / strip); r <= end; ++r) reach[r].push_back(uint32_t(t));
        }
        canis::spread(h, strip, [&](int top, int bottom) {
            for (int y = top; y < bottom; ++y)
                for (int x = 0; x < w; ++x) {
                    const size_t i = size_t(y) * w + x;
                    if (!o.stage) {
                        if (depth[i] > 1e20f || frame.hazes.empty()) continue;
                        const FVec p = e.at + (e.forward + e.right * ((x + .5f - e.cx) / e.focal) + e.up * ((e.cy - y - .5f) / e.focal)) * depth[i];
                        clear[i] = .5f + .5f * through(frame, p, sun);
                        continue;
                    }
                    const auto &q = behind[i];
                    const FVec air = backdrop(1 - 2 * float(y) / h);
                    if (!q.hit) {
                        color[i] = air;
                        continue;
                    }
                    depth[i] = q.depth;
                    color[i] = shade(frame, q, true);
                    if (q.glow[0] > 0) { // ground melts into the backdrop
                        const float far = smooth(1.2f, 3.4f, q.glow[0]);
                        color[i] = color[i] * (1 - far) + air * far;
                    }
                }
            for (uint32_t t : reach[top / strip]) {
                const auto &q = loose[t];
                const FVec p[]{q.c[0].p, q.c[1].p, q.c[2].p};
                raster(e, w, h, top, bottom, p, [&](int x, int y, float z, float a, float b, float k) {
                    const size_t i = size_t(y) * w + x;
                    if (z >= depth[i]) return;
                    depth[i] = z;
                    Pixel r;
                    r.p = p[0] * a + p[1] * b + p[2] * k;
                    r.n = unit(q.c[0].n * a + q.c[1].n * b + q.c[2].n * k);
                    if (dot(r.n, r.p - e.at) > 0) r.n = r.n * -1;
                    r.color = q.color, r.metal = q.metal;
                    FVec glow;
                    const float left = air.clear(e.at, r.p, glow);
                    color[i] = (shade(frame, r, false) + loose[t + 1].color) * left + glow;
                    if (!clear.empty()) clear[i] = 0;
                });
            }
        });

        constexpr int band = 32;
        const int bands = (h + band - 1) / band;
        std::vector<std::vector<uint32_t>> rows(bands);
        for (size_t i = 0; i < items.size(); ++i) {
            const auto &it = items[i];
            const Look &k = *looks[it.look];
            const bool line = k.kind == Look::trail || k.stretch > 0;
            const float reach = it.radius * (line ? 1.1f : textures[it.look] ? 1.5f * tall(*textures[it.look]) : 1) + 1;
            const float a = std::min(it.y, line ? it.ay : it.y) - reach, b = std::max(it.y, line ? it.ay : it.y) + reach;
            if (!(b >= 0) || !(a < h)) continue;
            for (int r = std::max(0, int(a) / band), end = std::min(bands - 1, int(std::min(b, float(h))) / band); r <= end; ++r) rows[r].push_back(uint32_t(i));
        }
        canis::spread(bands, 1, [&](int first, int last) {
            // From front to back, so that what thick smoke hides costs nothing.
            std::vector<std::array<float, 4>> front(size_t(w) * band);
            for (int r = first; r < last; ++r) {
                const int top = r * band, bottom = std::min(h, top + band);
                std::fill(front.begin(), front.end(), std::array<float, 4>{0, 0, 0, 1});
                for (size_t i = rows[r].size(); i-- > 0;) stamp(items[rows[r][i]], w, top, bottom, front, depth);
                for (size_t i = 0, n = size_t(bottom - top) * w, at = size_t(top) * w; i < n; ++i) {
                    const auto &f = front[i];
                    color[at + i] = color[at + i] * f[3] + FVec{f[0], f[1], f[2]};
                    if (!clear.empty()) clear[at + i] *= f[3];
                }
            }
        });
    }
    Eye seenEye{};
    Air air;
    // Spreads the smoke of every lit puff over coarse grids. Layers that touch share one, so a
    // small effect keeps its detail beside a large one.
    template <class Where> std::vector<Haze> gather(const std::vector<Item> &items, const Where &where) const {
        struct Group {
            FVec low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
            std::vector<uint32_t> items;
        };
        std::vector<Group> groups(looks.size());
        for (size_t i = 0; i < items.size(); ++i) {
            const auto &it = items[i];
            if (looks[it.look]->lit <= 0 || looks[it.look]->blend == Look::glow || it.color[3] <= .01f) continue;
            const FVec p = where(it);
            auto &g = groups[it.look];
            g.items.push_back(uint32_t(i));
            for (int k = 0; k < 3; ++k) g.low[k] = std::min(g.low[k], p[k] - it.world), g.high[k] = std::max(g.high[k], p[k] + it.world);
        }
        std::erase_if(groups, [](const Group &g) { return g.items.empty(); });
        for (size_t i = 0; i < groups.size(); ++i)
            for (size_t j = i + 1; j < groups.size(); ++j) {
                auto &a = groups[i], &b = groups[j];
                bool touch = true;
                for (int k = 0; k < 3; ++k) touch &= a.low[k] < b.high[k] && b.low[k] < a.high[k];
                if (!touch) continue;
                for (int k = 0; k < 3; ++k) a.low[k] = std::min(a.low[k], b.low[k]), a.high[k] = std::max(a.high[k], b.high[k]);
                a.items.insert(a.items.end(), b.items.begin(), b.items.end());
                groups.erase(groups.begin() + std::ptrdiff_t(j));
                j = i; // the larger box may touch others now
            }
        std::vector<Haze> out;
        for (const auto &group : groups) {
            Haze g;
            const FVec d = group.high - group.low;
            g.cell = std::max({d[0], d[1], d[2], 1e-4f}) / 44;
            for (int k = 0; k < 3; ++k) g.n[k] = std::max(2, int(d[k] / g.cell) + 3), g.low[k] = group.low[k] - g.cell, g.size[k] = float(g.n[k]) * g.cell;
            g.data.assign(size_t(g.n[0]) * g.n[1] * g.n[2], 0);
            canis::spread(g.n[2], 4, [&](int first, int last) {
                for (uint32_t i : group.items) {
                    const auto &it = items[i];
                    const FVec p = where(it);
                    // Puffs are thin near their edge.
                    const float r = std::max(it.world * .75f, g.cell), thick = -std::log(1 - std::min(.97f, it.color[3] * .8f)) * outside->shade;
                    const float dense = thick / (1.4f * r) * std::min(1.f, (it.world * it.world) / (r * r));
                    int from[3], to[3];
                    for (int k = 0; k < 3; ++k) from[k] = std::max(0, int((p[k] - r - g.low[k]) / g.cell - .5f)), to[k] = std::min(g.n[k] - 1, int((p[k] + r - g.low[k]) / g.cell + .5f));
                    for (int z = std::max(first, from[2]); z <= std::min(last - 1, to[2]); ++z)
                        for (int y = from[1]; y <= to[1]; ++y) {
                            const FVec d = g.low + FVec{.5f, y + .5f, z + .5f} * g.cell - p;
                            const float rest = 1 - (d[1] * d[1] + d[2] * d[2]) / (r * r);
                            if (rest <= 0) continue;
                            float *row = &g.data[(size_t(z) * g.n[1] + y) * g.n[0]];
                            for (int x = from[0]; x <= to[0]; ++x) {
                                const float dx = d[0] + float(x) * g.cell;
                                row[x] += dense * std::max(0.f, rest - dx * dx / (r * r));
                            }
                        }
                }
            });
            out.push_back(std::move(g));
        }
        return out;
    }
    static float tall(const Texture &t) { return std::max(1.f, float(t.levels[0].h) / t.levels[0].w); }
    void stamp(const Item &it, int w, int top, int bottom, std::vector<std::array<float, 4>> &front, const std::vector<float> &depth) const {
        const Look &k = *looks[it.look];
        const Texture *t = textures[it.look].get();
        const bool line = k.kind == Look::trail || k.stretch > 0;
        const float fade = 1 / std::max(1e-4f, std::min(it.world * .7f, outside ? 1e9f : .35f));
        const FVec sunSide{dot(sun, seenEye.right), -dot(sun, seenEye.up), -dot(sun, seenEye.forward)}; // right, down, to the viewer
        const bool shaped = outside && k.lit > 0;
        // Light on one point of a puff, from its place in it and the slope of its thickness.
        const auto shine = [&](float px, float py, float sx, float sy) {
            const float sunny = std::clamp(1 + it.turnX * px + it.turnY * py, 0.f, 3.f);
            float face = .62f;
            if (k.relief > 0) {
                sx *= k.relief, sy *= k.relief;
                const float d = (sunSide[2] - sx * sunSide[0] - sy * sunSide[1]) / std::sqrt(1 + sx * sx + sy * sy);
                face = std::max(0.f, d * .8f + .2f);
            }
            FVec l = it.sun * (sunny * face * 1.5f) + it.sky;
            for (float &v : l) v = 1 - k.lit + k.lit * v;
            return l;
        };
        const auto put = [&](int x, int y, const std::array<float, 4> &c, float cover, const float *image) {
            const size_t i = size_t(y) * w + x;
            const float room = (depth[i] - it.depth) * fade;
            cover *= std::min(1.f, room);
            // Light added and light let through. `image` already holds colour times cover.
            const float a = c[3] * cover;
            const FVec tint{c[0], c[1], c[2]};
            FVec add = image ? tint * FVec{image[0], image[1], image[2]} * a : tint * a;
            const float hide = k.blend == Look::glow ? 0 : std::min(1.f, a * (image ? image[3] : 1));
            add = add * it.left + it.glow * hide;
            auto &f = front[i - size_t(top) * w];
            for (int j = 0; j < 3; ++j) f[j] += add[j] * f[3];
            f[3] *= 1 - hide;
        };
        const auto hidden = [&](int x, int y) {
            const size_t i = size_t(y) * w + x;
            return depth[i] <= it.depth || front[i - size_t(top) * w][3] < .003f;
        };
        if (line) {
            float dx = it.ax - it.x, dy = it.ay - it.y;
            const float length = std::sqrt(dx * dx + dy * dy);
            if (length > 1e-4f) dx /= length, dy /= length;
            else dx = 0, dy = 1;
            const float cap = k.kind == Look::trail ? 0 : it.radius;
            const float reach = it.radius + 1;
            const int x0 = std::max(0, int(std::min(it.x, it.ax) - reach)), x1 = std::min(w - 1, int(std::max(it.x, it.ax) + reach));
            const int y0 = std::max(top, int(std::min(it.y, it.ay) - reach)), y1 = std::min(bottom - 1, int(std::max(it.y, it.ay) + reach));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    if (hidden(x, y)) continue;
                    const float px = x + .5f - it.x, py = y + .5f - it.y;
                    const float along = px * dx + py * dy, side = std::abs(py * dx - px * dy);
                    if (along < -cap - .5f || along > length + (k.kind == Look::trail ? .5f : 0)) continue;
                    const float u = length > 0 ? std::clamp(along / length, 0.f, 1.f) : 0;
                    const float wide = it.radius * (1 + (it.tail - 1) * u);
                    const float d = along < 0 && cap > 0 ? std::sqrt(side * side + along * along) : side;
                    // Trail pieces meet edge to edge, each covering its share of a pixel.
                    const float ends = k.kind == Look::trail ? std::clamp(along + .5f, 0.f, 1.f) - std::clamp(along - length + .5f, 0.f, 1.f) : 1;
                    const float a = (1 - smooth(std::max(0.f, wide * .35f), wide + .35f, d)) * ends;
                    if (a <= 0) continue;
                    std::array<float, 4> c;
                    for (int j = 0; j < 4; ++j) c[j] = it.color[j] + (it.end[j] - it.color[j]) * u;
                    if (shaped) {
                        const FVec l = shine(0, 0, 0, 0);
                        for (int j = 0; j < 3; ++j) c[j] *= l[j];
                    }
                    put(x, y, c, a, nullptr);
                }
            return;
        }
        if (!t) {
            const float reach = it.radius + .5f;
            const int x0 = std::max(0, int(it.x - reach)), x1 = std::min(w - 1, int(it.x + reach));
            const int y0 = std::max(top, int(it.y - reach)), y1 = std::min(bottom - 1, int(it.y + reach));
            const float inner = 1 - std::max(.02f, k.soft);
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    if (hidden(x, y)) continue;
                    const float px = (x + .5f - it.x) / reach, py = (y + .5f - it.y) / reach, d = std::sqrt(px * px + py * py);
                    if (d >= 1) continue;
                    auto c = it.color;
                    if (shaped) {
                        const float bulge = -.7f / std::sqrt(std::max(.05f, 1 - d * d));
                        const FVec l = shine(px, py, px * bulge, py * bulge);
                        for (int j = 0; j < 3; ++j) c[j] *= l[j];
                    }
                    put(x, y, c, 1 - smooth(inner, 1, d), nullptr);
                }
            return;
        }
        // Two frames of the smallest picture that is still sharp enough.
        size_t n = 0;
        while (n + 1 < t->levels.size() && float(t->levels[n + 1].w) >= 2 * it.radius) ++n;
        const auto &m = t->levels[n];
        const float shape = float(m.h) / m.w, reach = it.radius * std::sqrt(1 + shape * shape) + 1;
        const float at = t->frames > 1 ? it.frame * (looks[it.look]->loops > 1 ? t->frames : t->frames - 1.001f) : 0;
        const int f0 = int(at) % t->frames, f1 = (f0 + 1) % t->frames;
        const float blend = at - std::floor(at);
        const int x0 = std::max(0, int(it.x - reach)), x1 = std::min(w - 1, int(it.x + reach));
        const int y0 = std::max(top, int(it.y - reach)), y1 = std::min(bottom - 1, int(it.y + reach));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const float px = (x + .5f - it.x) / it.radius, py = (y + .5f - it.y) / it.radius;
                const float u = (px * it.ax + py * it.ay) * .5f + .5f, v = (-px * it.ay + py * it.ax) / shape * .5f + .5f;
                if (u <= 0 || v <= 0 || u >= 1 || v >= 1 || hidden(x, y)) continue;
                const float sx = std::clamp(u * m.w - .5f, 0.f, m.w - 1.001f), sy = std::clamp(v * m.h - .5f, 0.f, m.h - 1.001f);
                const int ix = int(sx), iy = int(sy);
                const float a = sx - ix, b = sy - iy;
                float c[4]{};
                const auto read = [&](int f, float weight) {
                    const auto *p = &m.data[(size_t(f) * m.h + iy) * m.w + ix];
                    const float g[]{(1 - a) * (1 - b) * weight, a * (1 - b) * weight, (1 - a) * b * weight, a * b * weight};
                    for (int j = 0; j < 4; ++j) c[j] += p[0][j] * g[0] + p[1][j] * g[1] + p[m.w][j] * g[2] + p[m.w + 1][j] * g[3];
                };
                read(f0, 1 - blend);
                if (blend > 0) read(f1, blend);
                if (shaped) {
                    if (c[3] < .002f) continue;
                    const auto &g = m.slope[(size_t(f0) * m.h + iy) * m.w + ix], &n = m.slope[(size_t(f1) * m.h + iy) * m.w + ix];
                    const auto &g1 = m.slope[(size_t(f0) * m.h + iy + 1) * m.w + ix + 1];
                    const float along = ((g[0] + g1[0]) * .5f) * (1 - blend) + n[0] * blend, down = ((g[1] + g1[1]) * .5f) * (1 - blend) + n[1] * blend;
                    // Back from the turned picture to the screen.
                    const FVec l = shine(px, py, along * it.ax - down * it.ay, along * it.ay + down * it.ax);
                    for (int j = 0; j < 3; ++j) c[j] *= l[j];
                }
                put(x, y, it.color, 1, c);
            }
    }
    static Picture develop(std::vector<FVec> &color, const std::vector<float> &clear, int w, int h, const Options &o) {
        // Bright light spills over its surroundings, near and far.
        const int s = 4 * std::max(1, o.fine), bw = (w + s - 1) / s, bh = (h + s - 1) / s;
        std::vector<FVec> glow(size_t(bw) * bh), wide;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const auto &c = color[size_t(y) * w + x];
                const float peak = std::max({c[0], c[1], c[2]}), k = std::max(0.f, peak - .25f) / std::max(peak, 1e-6f) / float(s * s);
                auto &g = glow[size_t(y / s) * bw + x / s];
                g = g + c * (k * std::min(1.f, 24 / std::max(peak, 1e-6f)));
            }
        const auto blur = [&](std::vector<FVec> m, int r) {
            std::vector<FVec> out(m.size());
            for (int pass = 0; pass < 2; ++pass) {
                for (int way = 0; way < 2; ++way) {
                    const int n = way ? bh : bw, lines = way ? bw : bh, step = way ? bw : 1, jump = way ? 1 : bw;
                    for (int line = 0; line < lines; ++line) {
                        FVec sum{};
                        const FVec *p = &m[size_t(line) * jump];
                        for (int i = 0; i <= std::min(r, n - 1); ++i) sum = sum + p[size_t(i) * step];
                        for (int i = 0; i < n; ++i) {
                            out[size_t(line) * jump + size_t(i) * step] = sum * (1.f / float(2 * r + 1));
                            if (i + r + 1 < n) sum = sum + p[size_t(i + r + 1) * step];
                            if (i - r >= 0) sum = sum - p[size_t(i - r) * step];
                        }
                    }
                    std::swap(m, out);
                }
            }
            return m;
        };
        wide = blur(glow, std::max(2, bw / 14));
        glow = blur(std::move(glow), std::max(1, bw / 60));
        Picture p{w / o.fine, h / o.fine, {}};
        p.rgba.resize(size_t(p.width) * p.height * 4);
        static const auto encode = [] {
            std::array<uint8_t, 4097> t;
            for (int i = 0; i <= 4096; ++i) t[i] = uint8_t(std::pow(i / 4096.f, 1 / 2.2f) * 255 + .5f);
            return t;
        }();
        canis::spread(p.height, 16, [&](int first, int last) {
            for (int y = first; y < last; ++y)
                for (int x = 0; x < p.width; ++x) {
                    FVec sum{};
                    float open = 0;
                    const float gx = std::clamp((x + .5f) * o.fine / s - .5f, 0.f, bw - 1.001f), gy = std::clamp((y + .5f) * o.fine / s - .5f, 0.f, bh - 1.001f);
                    const int ix = int(gx), iy = int(gy), jx = std::min(ix + 1, bw - 1), jy = std::min(iy + 1, bh - 1);
                    const float a = gx - ix, b = gy - iy;
                    const auto read = [&](const std::vector<FVec> &m) {
                        return (m[size_t(iy) * bw + ix] * (1 - a) + m[size_t(iy) * bw + jx] * a) * (1 - b) +
                               (m[size_t(jy) * bw + ix] * (1 - a) + m[size_t(jy) * bw + jx] * a) * b;
                    };
                    const FVec spill = read(glow) * .22f + read(wide) * .16f;
                    for (int v = 0; v < o.fine; ++v)
                        for (int u = 0; u < o.fine; ++u) {
                            const size_t i = size_t(y * o.fine + v) * w + x * o.fine + u;
                            const FVec c = (color[i] + spill) * (o.exposure * 1.25f);
                            for (int k = 0; k < 3; ++k) {
                                // A filmic shoulder that lets very bright colours turn pale.
                                const float mixed = c[k] + .06f * std::max(0.f, (c[0] + c[1] + c[2]) / 3 - 1);
                                sum[k] += std::clamp(mixed * (2.51f * mixed + .03f) / (mixed * (2.43f * mixed + .59f) + .14f), 0.f, 1.f);
                            }
                            if (!clear.empty()) open += clear[i];
                        }
                    const float k = 1.f / float(o.fine * o.fine);
                    uint8_t *q = &p.rgba[(size_t(y) * p.width + x) * 4];
                    float rgb[]{sum[0] * k, sum[1] * k, sum[2] * k}, alpha = 1;
                    if (!clear.empty()) { // light needs some cover to survive in a picture
                        alpha = std::max(1 - open * k, std::pow(std::max({rgb[0], rgb[1], rgb[2]}), 1 / 2.2f));
                        for (float &v : rgb) v = alpha > 0 ? v / std::pow(alpha, 2.2f) : 0;
                    }
                    for (int j = 0; j < 3; ++j) q[j] = encode[size_t(std::clamp(rgb[j], 0.f, 1.f) * 4096)];
                    q[3] = uint8_t(std::clamp(alpha, 0.f, 1.f) * 255 + .5f);
                }
        });
        return p;
    }
};

// Small digits for the times on a sheet.
inline void label(Picture &p, int x, int y, const std::string &text, int size) {
    static const std::map<char, std::array<uint8_t, 5>> font{
        {'0', {7, 5, 5, 5, 7}}, {'1', {2, 6, 2, 2, 7}}, {'2', {7, 1, 7, 4, 7}}, {'3', {7, 1, 7, 1, 7}}, {'4', {5, 5, 7, 1, 1}}, {'5', {7, 4, 7, 1, 7}},
        {'6', {7, 4, 7, 5, 7}}, {'7', {7, 1, 2, 2, 2}}, {'8', {7, 5, 7, 5, 7}}, {'9', {7, 5, 7, 1, 7}}, {'.', {0, 0, 0, 0, 2}}, {'s', {0, 3, 2, 1, 3}}};
    for (char ch : text) {
        if (const auto it = font.find(ch); it != font.end())
            for (int r = 0; r < 5 * size; ++r)
                for (int c = 0; c < 3 * size; ++c)
                    if (it->second[r / size] >> (2 - c / size) & 1 && x + c < p.width && y + r < p.height)
                        for (int k = 0; k < 3; ++k) p.rgba[(size_t(y + r) * p.width + x + c) * 4 + k] = 210;
        x += 4 * size;
    }
}
struct Sheet {
    Picture picture;
    std::vector<double> times;
    std::vector<size_t> live;
    double simulate = 0, draw = 0; // milliseconds for each frame
};
inline double clock() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
// Frames of an effect in reading order, evenly spaced and ending at `to`.
inline Sheet sheet(cg::Simulation &s, Painter &painter, const Camera &camera, double from, double to, int frames, int columns, int size,
                   bool times = true, const Options &o = {}, std::stop_token stop = {}, const std::function<void(float)> &progress = {}) {
    Sheet out;
    const int rows = (frames + columns - 1) / columns;
    out.picture = {size * columns, size * rows, std::vector<uint8_t>(size_t(size) * columns * size * rows * 4)};
    for (int i = 0; i < frames; ++i) {
        const double t = from + (to - from) * (times ? i + 1 : i) / frames;
        double at = clock();
        s.seek(t, stop);
        out.simulate += clock() - at;
        at = clock();
        auto p = painter.draw(s, camera, size, size, o);
        out.draw += clock() - at;
        if (times) {
            char text[16];
            std::snprintf(text, sizeof text, "%.2fs", t);
            label(p, 6, 6, text, std::max(1, size / 140));
        }
        out.times.push_back(t);
        out.live.push_back(s.stats().live);
        for (int y = 0; y < size; ++y)
            std::copy_n(&p.rgba[size_t(y) * size * 4], size * 4, &out.picture.rgba[(size_t(i / columns * size + y) * out.picture.width + size_t(i % columns) * size) * 4]);
        if (progress) progress(float(i + 1) / frames);
    }
    out.simulate /= frames, out.draw /= frames;
    return out;
}
} // namespace EffectView
