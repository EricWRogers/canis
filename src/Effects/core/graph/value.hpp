// The few values that the shared effect sources need, laid out as Canis Assets writes them.
#pragma once
#include "../spatial.hpp"
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace canis::mesh {
using namespace spatial;
inline DVec add(const DVec &a, const DVec &b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
inline DVec sub(const DVec &a, const DVec &b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
inline DVec mul(const DVec &a, double s) { return {a[0] * s, a[1] * s, a[2] * s}; }
inline DVec unit(const DVec &a) { return mul(a, 1 / std::max(std::sqrt(dot(a, a)), 1e-12)); }
} // namespace canis::mesh
namespace canis::graph {
using mesh::DVec;
// Row major. Points are columns.
struct Matrix {
    std::array<double, 16> m{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    bool operator==(const Matrix &) const = default;
    Matrix operator*(const Matrix &b) const {
        Matrix r;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) {
                r.m[i * 4 + j] = 0;
                for (int k = 0; k < 4; ++k) r.m[i * 4 + j] += m[i * 4 + k] * b.m[k * 4 + j];
            }
        return r;
    }
    DVec linear(const DVec &p) const {
        DVec r{};
        for (int i = 0; i < 3; ++i) r[i] = m[i * 4] * p[0] + m[i * 4 + 1] * p[1] + m[i * 4 + 2] * p[2];
        return r;
    }
    DVec point(const DVec &p) const { return mesh::add(linear(p), {m[3], m[7], m[11]}); }
};
// Face i owns ids[start[i]..start[i+1]).
struct Polygons {
    std::vector<int> start{0}, ids;
    size_t size() const { return start.size() - 1; }
    int corners(size_t i) const { return start[i + 1] - start[i]; }
    const int *operator[](size_t i) const { return ids.data() + start[i]; }
};
struct Smooth {
    double angle = 35;
    bool weighted = true;
};
struct Mesh {
    std::vector<DVec> points;
    Polygons faces;
    std::optional<Smooth> smooth; // flat when empty
    bool mirrored = false;
};
struct Image {
    int width = 0, height = 0, channels = 1;
    std::vector<float> data;
    int columns = 1, rows = 1;
    double fps = 0;
};
struct Part {
    std::shared_ptr<const Mesh> mesh;
    Matrix matrix;
    std::array<double, 3> tint{1, 1, 1};
    std::string slot;
};
using Parts = std::vector<Part>;
using Points = std::vector<DVec>;
enum class Domain { vertex };
struct Sites {
    const std::vector<DVec> &points;
    Sites(const Mesh &m, Domain) : points(m.points) {}
};
struct Samples {
    int width = 1; // 1 or 3
    std::vector<double> data;
};
using Field = std::function<Samples(const Sites &)>;
} // namespace canis::graph
