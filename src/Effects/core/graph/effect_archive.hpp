// The bytes of an effect: its program as one block, its pictures as PNG files that several effects
// share. The including file provides stb_image.
#pragma once
#include "effect.hpp"
#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <type_traits>

namespace canis::graph {
inline constexpr uint32_t archiveVersion = 3; // 2 adds particles that stay in the world, 3 fields. Effects are written as the oldest that holds them
inline constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
inline std::string encode(const std::vector<uint8_t> &b) {
    std::string out;
    out.reserve((b.size() + 2) / 3 * 4);
    for (size_t i = 0; i < b.size(); i += 3) {
        const uint32_t v = b[i] << 16 | (i + 1 < b.size() ? b[i + 1] << 8 : 0) | (i + 2 < b.size() ? b[i + 2] : 0);
        out += table[v >> 18], out += table[v >> 12 & 63];
        out += i + 1 < b.size() ? table[v >> 6 & 63] : '=';
        out += i + 2 < b.size() ? table[v & 63] : '=';
    }
    return out;
}
inline std::vector<uint8_t> decode(const std::string &s) {
    static const auto back = [] {
        std::array<int8_t, 256> t;
        t.fill(-1);
        for (int i = 0; i < 64; ++i) t[uint8_t(table[i])] = int8_t(i);
        return t;
    }();
    std::vector<uint8_t> out;
    out.reserve(s.size() / 4 * 3);
    uint32_t v = 0;
    int bits = 0;
    for (char c : s) {
        if (c == '=') break;
        const int d = back[uint8_t(c)];
        if (d < 0) throw std::invalid_argument("Unreadable effect in the scene");
        v = v << 6 | uint32_t(d);
        if ((bits += 6) >= 8) out.push_back(uint8_t(v >> (bits -= 8)));
    }
    return out;
}
// A field read on a regular grid, as saved effects hold it. Between the samples it is linear, and
// outside it keeps the value of its edge.
struct FieldGrid {
    DVec low{};
    double cell = 1;
    std::array<int, 3> n{2, 2, 2};
    int width = 1; // 1 or 3
    std::vector<float> data;
    size_t size() const { return size_t(n[0]) * size_t(n[1]) * size_t(n[2]); }
    bool valid() const {
        for (const double v : low)
            if (!std::isfinite(v)) return false;
        for (const int k : n)
            if (k < 2 || k > 256) return false;
        return cell > 0 && std::isfinite(cell) && (width == 1 || width == 3) && data.size() == size() * size_t(width);
    }
    Samples operator()(const Sites &sites) const {
        const auto &points = sites.points;
        Samples out;
        out.width = width;
        out.data.resize(points.size() * size_t(width));
        for (size_t i = 0; i < points.size(); ++i) {
            size_t at[3];
            double part[3];
            for (size_t k = 0; k < 3; ++k) {
                double q = (points[i][k] - low[k]) / cell;
                q = q > 0 ? std::min(q, double(n[k] - 1)) : 0; // also when it is not a number
                at[k] = std::min(size_t(q), size_t(n[k] - 2)), part[k] = q - double(at[k]);
            }
            for (size_t c = 0; c < 8; ++c) {
                const size_t dx = c & 1, dy = c >> 1 & 1, dz = c >> 2;
                const double w = (dx ? part[0] : 1 - part[0]) * (dy ? part[1] : 1 - part[1]) * (dz ? part[2] : 1 - part[2]);
                const size_t from = (((at[2] + dz) * size_t(n[1]) + at[1] + dy) * size_t(n[0]) + at[0] + dx) * size_t(width);
                for (size_t j = 0; j < size_t(width); ++j) out.data[i * size_t(width) + j] += w * double(data[from + j]);
            }
        }
        return out;
    }
};
using PictureFile = std::pair<std::string, std::string>; // name and base64
// One description of the bytes for both ways.
struct Archive {
    std::vector<uint8_t> &data;
    std::map<std::string, std::string> &images; // PNG files as base64, by name
    const bool writing;
    PictureFile (*file)(const std::shared_ptr<const Image> &) = nullptr; // only for writing
    std::map<std::string, std::shared_ptr<const Image>> seen{};
    size_t at = 0;
    uint32_t version = 1;

    void raw(void *p, size_t n) {
        if (writing) {
            const auto *b = static_cast<const uint8_t *>(p);
            data.insert(data.end(), b, b + n);
        } else {
            if (n > data.size() - at) throw std::invalid_argument("The effect in the scene ends early");
            std::memcpy(p, data.data() + at, n);
            at += n;
        }
    }
    template <class... T> void all(T &...v) { (io(v), ...); }
    template <class T> void io(T &v) requires std::is_trivially_copyable_v<T> { raw(&v, sizeof v); }
    template <class T> void io(std::vector<T> &v) {
        uint64_t n = v.size();
        io(n);
        if (!writing) {
            if (n > data.size() - at) throw std::invalid_argument("The effect in the scene ends early");
            v.resize(n);
        }
        if constexpr (std::is_trivially_copyable_v<T>) raw(v.data(), n * sizeof(T));
        else
            for (auto &x : v) io(x);
    }
    void io(std::string &v) {
        std::vector<char> t(v.begin(), v.end());
        io(t);
        v.assign(t.begin(), t.end());
    }
    template <class T> void io(std::optional<T> &v) {
        bool there = v.has_value();
        io(there);
        if (!writing && there) v.emplace();
        if (there) io(*v);
    }
    template <class T, class F> void shared(std::shared_ptr<const T> &p, F &&body) {
        bool there = bool(p);
        io(there);
        if (!there) return;
        if (writing) body(const_cast<T &>(*p)); // only read
        else {
            auto made = std::make_shared<T>();
            body(*made);
            p = std::move(made);
        }
    }
    void io(std::shared_ptr<const Skin> &p) { shared(p, [&](Skin &s) { all(s.triangles, s.area, s.normal); }); }
    void io(std::shared_ptr<const Points> &p) { shared(p, [&](Points &s) { io(s); }); }
    void io(std::shared_ptr<const Envelope> &p) { shared(p, [&](Envelope &s) { io(s.level); }); }
    void io(std::shared_ptr<const Mesh> &p) {
        shared(p, [&](Mesh &m) { all(m.points, m.faces.start, m.faces.ids, m.smooth, m.mirrored); });
    }
    void io(std::shared_ptr<const Parts> &p) {
        shared(p, [&](Parts &all) {
            uint64_t n = all.size();
            io(n);
            if (!writing) {
                if (n > data.size() - at) throw std::invalid_argument("The effect in the scene ends early");
                all.resize(n);
            }
            for (auto &x : all) this->all(x.mesh, x.matrix, x.tint, x.slot);
        });
    }
    void io(std::shared_ptr<const Collider> &p) {
        bool there = bool(p);
        io(there);
        if (!there) return;
        Skin s;
        if (writing) s = p->skin;
        all(s.triangles, s.area, s.normal);
        if (!writing) p = std::make_shared<const Collider>(std::move(s));
    }
    void io(std::shared_ptr<const Image> &p) {
        std::string name;
        if (writing && p) {
            auto [key, text] = file(p);
            name = key;
            images.emplace(name, text);
        }
        io(name);
        int columns = p ? p->columns : 1, rows = p ? p->rows : 1, channels = p ? p->channels : 0;
        double fps = p ? p->fps : 0;
        all(columns, rows, channels, fps);
        if (writing || name.empty()) return;
        auto &made = seen[name];
        if (!made) {
            const auto file = decode(images[name]);
            auto m = std::make_shared<Image>();
            int found;
            auto *b = stbi_load_from_memory(file.data(), int(file.size()), &m->width, &m->height, &found, channels);
            if (!b) throw std::invalid_argument("Unreadable picture of an effect in the scene");
            m->channels = channels, m->columns = columns, m->rows = rows, m->fps = fps;
            m->data.resize(size_t(m->width) * m->height * channels);
            for (size_t i = 0; i < m->data.size(); ++i) m->data[i] = b[i] / 255.f;
            stbi_image_free(b);
            made = std::move(m);
        }
        p = made;
    }
    void io(Force &f) {
        all(f.kind, f.p, f.impact, f.collider);
        if (version < 3) return;
        FieldGrid g;
        const auto *own = writing && f.samples ? f.samples->target<FieldGrid>() : nullptr; // packEffect puts them there
        if (writing && f.samples && !own) throw std::invalid_argument("effect: a field was not read before it was saved");
        bool there = own != nullptr;
        io(there);
        if (!there) return;
        if (writing) g = *own;
        float peak = 0; // the largest number. The others are shares of it in 16 bits
        std::vector<int16_t> share;
        if (writing) {
            for (const float v : g.data) peak = std::max(peak, std::abs(v));
            for (const float v : g.data) share.push_back(int16_t(std::lround(peak > 0 ? v / peak * 32767 : 0)));
        }
        all(g.low, g.cell, g.n, g.width, peak, share);
        if (writing) return;
        for (const int16_t v : share) g.data.push_back(float(v) / 32767 * peak);
        if (!g.valid()) throw std::invalid_argument("Damaged field in an effect");
        f.samples = std::make_shared<const Field>(std::move(g));
    }
    void io(Drive &d) { all(d.signal, d.level, d.rate, d.speed, d.size, d.light, d.life); }
    void io(Look &l) {
        all(l.kind, l.blend, l.image, l.parts, l.stretch, l.soft, l.lit, l.relief, l.loops, l.scale, l.seconds, l.taper, l.range, l.power,
            l.most, l.align, l.variants, l.tumble);
    }
    void io(Birth &b) {
        all(b.shape, b.offset, b.size, b.skin, b.places, b.rate, b.start, b.stop, b.bursts, b.life, b.lifeSpread, b.direction, b.speed,
            b.speedSpread, b.spread, b.outward, b.around, b.capacity, b.seed);
    }
    void io(Layer &l) {
        all(l.name, l.birth, l.forces, l.drives, l.looks, l.size, l.color, l.sizeSpread, l.turn, l.spin, l.spinSpread, l.parent, l.event,
            l.count, l.travelRate, l.inherit, l.chance, l.place);
        if (version > 1) io(l.leave);
    }
    void io(Effect &e) { all(e.layers, e.seconds, e.prewarm); } // the scene has its own models and light
};

inline Effect readEffect(const std::string &text, std::map<std::string, std::string> images) {
    auto data = decode(text);
    Archive a{data, images, false};
    uint32_t v = 0;
    Effect e;
    a.io(v);
    if (v < 1 || v > archiveVersion) throw std::invalid_argument("This effect was saved by another version. Open its graph instead");
    a.version = v;
    a.io(e);
    for (const auto &l : e.layers)
        for (const auto &f : l.forces)
            if (f.kind == Force::field && !f.samples) throw std::invalid_argument("A field of the effect is missing");
    return e;
}
} // namespace canis::graph
