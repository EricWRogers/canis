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
inline constexpr uint32_t archiveVersion = 2; // 2 adds particles that stay in the world. Effects without them are written as 1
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
        if (writing && f.samples) throw std::invalid_argument("effect: FieldForce does not work in a scene yet. Use Wind, Vortex or CurlNoise");
        all(f.kind, f.p, f.impact, f.collider);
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
    return e;
}
} // namespace canis::graph
