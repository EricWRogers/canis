// Vectors and a bounding box tree shared by the geometry core.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <limits>
#include <stdexcept>
#include <mutex>
#include <system_error>
#include <thread>
#include <tuple>
#include <vector>

namespace canis::spatial {
using DVec = std::array<double, 3>;

template <typename T> T cross(const T &a, const T &b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

template <typename T> auto dot(const T &a, const T &b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// Nearest triangle per ray. Shared by ambient occlusion, thickness and ray fields.
struct RayTree {
    struct Box {
        DVec lo, hi;
        int first, count, next;
    };
    const double *tri;
    std::vector<uint32_t> ids;
    std::vector<DVec> middle;
    std::vector<Box> boxes;

    RayTree(const double *data, size_t count) : tri(data), ids(count), middle(count) {
        for (size_t i = 0; i < count; ++i) {
            ids[i] = uint32_t(i);
            for (int k = 0; k < 3; ++k)
                middle[i][k] = tri[i * 9 + k] + tri[i * 9 + 3 + k] + tri[i * 9 + 6 + k];
            if (!std::isfinite(middle[i][0] + middle[i][1] + middle[i][2])) throw std::invalid_argument("Triangles need finite positions");
        }
        boxes.reserve(count);
        build(0, int(count));
    }
    // Binned surface area heuristic. Medians below level 48 bound the depth, and
    // with it the traversal stack, at 48 + 32 levels.
    int split(int first, int count, int axis, double lo, double hi, bool binned) {
        constexpr int bins = 16;
        constexpr double inf = std::numeric_limits<double>::infinity();
        auto start = ids.begin() + first;
        if (binned && hi > lo) {
            struct Bin {
                DVec lo{inf, inf, inf}, hi{-inf, -inf, -inf};
                int count = 0;
                void add(const DVec &a, const DVec &b) {
                    for (int k = 0; k < 3; ++k) lo[k] = std::min(lo[k], a[k]), hi[k] = std::max(hi[k], b[k]);
                }
                double area() const {
                    if (!count) return 0;
                    const double x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2];
                    return x * y + y * z + z * x;
                }
            };
            std::array<Bin, bins> bin;
            const double scale = bins / (hi - lo);
            // Huge spans overflow, and then everything lands in the first bin.
            auto at = [&](uint32_t id) {
                const double x = (middle[id][axis] - lo) * scale;
                return x > 0 ? int(std::min(x, bins - 1.)) : 0;
            };
            for (int i = first; i < first + count; ++i) {
                auto &b = bin[at(ids[i])];
                ++b.count;
                for (int c = 0; c < 3; ++c) {
                    const double *p = tri + ids[i] * size_t(9) + c * 3;
                    b.add({p[0], p[1], p[2]}, {p[0], p[1], p[2]});
                }
            }
            std::array<double, bins> right{};
            Bin sum;
            for (int i = bins - 1; i > 0; --i) {
                sum.count += bin[i].count;
                sum.add(bin[i].lo, bin[i].hi);
                right[i] = sum.area() * sum.count;
            }
            sum = {};
            double best = inf;
            int cut = 0;
            for (int i = 1; i < bins; ++i) {
                sum.count += bin[i - 1].count;
                sum.add(bin[i - 1].lo, bin[i - 1].hi);
                const double cost = sum.area() * sum.count + right[i];
                if (sum.count && sum.count < count && cost < best) best = cost, cut = i;
            }
            if (cut) {
                auto end = std::partition(start, start + count, [&](uint32_t id) { return at(id) < cut; });
                const int left = int(end - start);
                if (left && left < count) return left;
            }
        }
        std::nth_element(start, start + count / 2, start + count,
                         [&](uint32_t a, uint32_t b) { return middle[a][axis] < middle[b][axis]; });
        return count / 2;
    }
    void build(int first, int count, int level = 0) {
        const size_t index = boxes.size();
        constexpr double inf = std::numeric_limits<double>::infinity();
        Box box{{inf, inf, inf}, {-inf, -inf, -inf}, first, count, 0};
        DVec lo = box.lo, hi = box.hi;
        for (int i = first; i < first + count; ++i)
            for (int k = 0; k < 3; ++k) {
                for (int c = 0; c < 3; ++c) {
                    const double x = tri[ids[i] * size_t(9) + c * 3 + k];
                    box.lo[k] = std::min(box.lo[k], x);
                    box.hi[k] = std::max(box.hi[k], x);
                }
                lo[k] = std::min(lo[k], middle[ids[i]][k]);
                hi[k] = std::max(hi[k], middle[ids[i]][k]);
            }
        boxes.push_back(box);
        if (count > 4) {
            int axis = 0;
            for (int k = 1; k < 3; ++k)
                if (hi[k] - lo[k] > hi[axis] - lo[axis]) axis = k;
            const int half = split(first, count, axis, lo[axis], hi[axis], level < 48);
            boxes[index].count = 0;
            boxes[index].first = axis;
            build(first, half, level + 1);
            build(first + half, count - half, level + 1);
        }
        boxes[index].next = int(boxes.size());
    }
    // Two-sided Moller-Trumbore. Returns the distance in direction lengths.
    double cast(const double *o, const double *d, double limit, int32_t &face) const {
        double best = limit;
        face = -1;
        const DVec inv{1 / d[0], 1 / d[1], 1 / d[2]};
        std::array<int, 96> stack;
        int depth = 0;
        stack[depth++] = 0;
        while (depth) {
            const int i = stack[--depth];
            const Box &box = boxes[i];
            double near = 0, far = best;
            for (int k = 0; k < 3; ++k) {
                if (d[k] == 0) {
                    if (o[k] < box.lo[k] || o[k] > box.hi[k]) far = -1;
                    continue;
                }
                const double a = (box.lo[k] - o[k]) * inv[k], b = (box.hi[k] - o[k]) * inv[k];
                near = std::max(near, std::min(a, b));
                far = std::min(far, std::max(a, b));
            }
            if (far < near) continue;
            if (!box.count) {
                // Visit the nearer half first, so its hits shorten the ray.
                const int left = i + 1, right = boxes[left].next;
                const bool flip = d[box.first] < 0;
                stack[depth++] = flip ? left : right;
                stack[depth++] = flip ? right : left;
                continue;
            }
            for (int j = box.first; j < box.first + box.count; ++j) meet(ids[j], o, d, best, face);
        }
        return best;
    }
    // One triangle of a cast.
    void meet(uint32_t id, const double *o, const double *d, double &best, int32_t &face) const {
        const double *t = tri + id * size_t(9);
        const DVec e1{t[3] - t[0], t[4] - t[1], t[5] - t[2]};
        const DVec e2{t[6] - t[0], t[7] - t[1], t[8] - t[2]};
        const DVec dir{d[0], d[1], d[2]};
        const DVec p = cross(dir, e2);
        const double det = dot(e1, p);
        if (det * det <= 1e-24 * dot(e1, e1) * dot(p, p)) return;
        const DVec s{o[0] - t[0], o[1] - t[1], o[2] - t[2]};
        const double u = dot(s, p) / det;
        if (u < 0 || u > 1) return;
        const DVec q = cross(s, e1);
        const double v = dot(dir, q) / det;
        if (v < 0 || u + v > 1) return;
        const double hit = dot(e2, q) / det;
        // The lower index wins a tie, independent of tree order.
        if (hit < 0 || hit > best || (hit == best && face >= 0 && int32_t(id) > face)) return;
        best = hit;
        face = int32_t(id);
    }
    // Triangles that rays from a box can meet within `reach` when they leave along `up`, from a
    // plane at height `level`. Stops once there are more than `most`.
    // Every triangle whose box comes within `reach` of this one, in the order they were given.
    std::vector<uint32_t> within(DVec lo, DVec hi, double reach) const {
        for (int k = 0; k < 3; ++k) lo[k] -= reach, hi[k] += reach;
        std::vector<uint32_t> out;
        for (size_t i = 0; i < boxes.size();) {
            const Box &box = boxes[i];
            bool apart = false;
            for (int k = 0; k < 3; ++k) apart |= box.lo[k] > hi[k] || box.hi[k] < lo[k];
            if (apart) {
                i = size_t(box.next);
                continue;
            }
            for (int j = box.first; box.count && j < box.first + box.count; ++j) {
                const double *t = tri + ids[j] * size_t(9);
                bool far = false;
                for (int k = 0; k < 3; ++k) far |= std::min({t[k], t[k + 3], t[k + 6]}) > hi[k] || std::max({t[k], t[k + 3], t[k + 6]}) < lo[k];
                if (!far) out.push_back(uint32_t(ids[j]));
            }
            ++i;
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    void above(const DVec &lo, const DVec &hi, const DVec &up, double level, double reach, size_t most, std::vector<uint32_t> &out) const {
        out.clear();
        for (size_t i = 0; i < boxes.size();) {
            const Box &box = boxes[i];
            double top = -level, gap = 0;
            for (int k = 0; k < 3; ++k) {
                top += up[k] * (up[k] > 0 ? box.hi[k] : box.lo[k]);
                const double far = std::max({box.lo[k] - hi[k], lo[k] - box.hi[k], 0.});
                gap += far * far;
            }
            if (top <= 0 || gap > reach * reach) {
                i = size_t(box.next);
                continue;
            }
            for (int j = box.first; box.count && j < box.first + box.count; ++j) {
                const double *t = tri + ids[j] * size_t(9);
                double high = -level, away = 0;
                for (int k = 0; k < 3; ++k) {
                    const double far = std::max({std::min({t[k], t[k + 3], t[k + 6]}) - hi[k], lo[k] - std::max({t[k], t[k + 3], t[k + 6]}), 0.});
                    away += far * far;
                }
                if (away > reach * reach) continue;
                high += std::max({dot(up, {t[0], t[1], t[2]}), dot(up, {t[3], t[4], t[5]}), dot(up, {t[6], t[7], t[8]})});
                if (high <= 0) continue;
                out.push_back(ids[j]);
                if (out.size() > most) return;
            }
            ++i;
        }
    }
};

// Squared distance to one triangle (Ericson, Real-Time Collision Detection 5.1.5).
inline double triangleDistance(const DVec &p, const double *t) {
    const DVec a{t[0], t[1], t[2]}, ab{t[3] - t[0], t[4] - t[1], t[5] - t[2]},
        ac{t[6] - t[0], t[7] - t[1], t[8] - t[2]}, ap{p[0] - a[0], p[1] - a[1], p[2] - a[2]};
    auto at = [&](double v, double w) {
        const DVec d{ap[0] - v * ab[0] - w * ac[0], ap[1] - v * ab[1] - w * ac[1], ap[2] - v * ab[2] - w * ac[2]};
        return dot(d, d);
    };
    const double d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return at(0, 0);
    const double bb = dot(ab, ab), bc = dot(ab, ac), cc = dot(ac, ac);
    const double d3 = d1 - bb, d4 = d2 - bc, d5 = d1 - bc, d6 = d2 - cc;
    if (d3 >= 0 && d4 <= d3) return at(1, 0);
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0 && d1 > d3) return at(d1 / (d1 - d3), 0);
    if (d6 >= 0 && d5 <= d6) return at(0, 1);
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0 && d2 > d6) return at(0, d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 >= d3 && d5 >= d6 && (d4 > d3 || d5 > d6)) {
        const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return at(1 - w, w);
    }
    const double total = va + vb + vc;
    if (!(total > 0)) return std::min({at(0, 0), at(1, 0), at(0, 1)});
    return at(vb / total, vc / total);
}

// Nearest point of one triangle.
inline DVec trianglePoint(const DVec &p, const double *t) {
    const DVec a{t[0], t[1], t[2]}, ab{t[3] - t[0], t[4] - t[1], t[5] - t[2]}, ac{t[6] - t[0], t[7] - t[1], t[8] - t[2]};
    const DVec ap{p[0] - a[0], p[1] - a[1], p[2] - a[2]};
    const auto at = [&](double v, double w) {
        return DVec{a[0] + v * ab[0] + w * ac[0], a[1] + v * ab[1] + w * ac[1], a[2] + v * ab[2] + w * ac[2]};
    };
    const double d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    const double bb = dot(ab, ab), bc = dot(ab, ac), cc = dot(ac, ac);
    const double d3 = d1 - bb, d4 = d2 - bc, d5 = d1 - bc, d6 = d2 - cc;
    if (d3 >= 0 && d4 <= d3) return {t[3], t[4], t[5]};
    const double vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0 && d1 > d3) return at(d1 / (d1 - d3), 0);
    if (d6 >= 0 && d5 <= d6) return {t[6], t[7], t[8]};
    const double vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0 && d2 > d6) return at(0, d2 / (d2 - d6));
    const double va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 >= d3 && d5 >= d6 && (d4 > d3 || d5 > d6)) {
        const double w = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return at(1 - w, w);
    }
    const double total = va + vb + vc;
    return total > 0 ? at(vb / total, vc / total) : a;
}
struct Nearest {
    DVec point{};
    double square = std::numeric_limits<double>::infinity();
    int face = -1;
};
// The nearest surface point. Where several triangles share it, the one facing `p` most
// directly wins, so points beside an edge get the normal they would see.
inline Nearest nearest(const RayTree &tree, const DVec &p) {
    Nearest best;
    double facing = -2;
    const auto gap = [&](int i) {
        const auto &box = tree.boxes[i];
        double sum = 0;
        for (int k = 0; k < 3; ++k) {
            const double d = std::max({box.lo[k] - p[k], p[k] - box.hi[k], 0.});
            sum += d * d;
        }
        return sum;
    };
    const auto visit = [&](int id) {
        const double *t = tree.tri + size_t(id) * 9;
        const DVec q = trianglePoint(p, t), d{p[0] - q[0], p[1] - q[1], p[2] - q[2]};
        const double square = dot(d, d);
        if (square > best.square * (1 + 1e-9)) return;
        const DVec e{t[3] - t[0], t[4] - t[1], t[5] - t[2]}, f{t[6] - t[0], t[7] - t[1], t[8] - t[2]}, n = cross(e, f);
        const double toward = dot(n, d) / std::max(std::sqrt(dot(n, n) * square), 1e-300);
        if (square >= best.square * (1 - 1e-9) &&
            (toward < facing - 1e-9 || (toward <= facing + 1e-9 && id > best.face)))
            return;
        best = {q, std::min(square, best.square), id};
        facing = toward;
    };
    std::array<std::pair<double, int>, 96> stack;
    int depth = 0;
    stack[depth++] = {gap(0), 0};
    while (depth) {
        const auto [away, i] = stack[--depth];
        if (away > best.square * (1 + 1e-9)) continue;
        const auto &box = tree.boxes[i];
        if (box.count) {
            for (int j = box.first; j < box.first + box.count; ++j) visit(int(tree.ids[j]));
            continue;
        }
        std::pair<double, int> a{gap(i + 1), i + 1}, b{gap(tree.boxes[i + 1].next), tree.boxes[i + 1].next};
        if (a.first < b.first) std::swap(a, b); // the nearer half is on top
        stack[depth++] = a;
        stack[depth++] = b;
    }
    return best;
}

} // namespace canis::spatial
