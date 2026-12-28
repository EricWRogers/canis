// Saved effects hold their models as triangles, so these stay simple.
#pragma once
#include "value.hpp"

namespace canis::graph {
struct Triangles {
    std::vector<std::array<int, 3>> rows;
    std::vector<int> owner;
};
inline Triangles triangulate(const std::vector<DVec> &, const Polygons &faces) {
    Triangles out;
    for (size_t i = 0; i < faces.size(); ++i)
        for (int j = 1; j + 1 < faces.corners(i); ++j) out.rows.push_back({faces[i][0], faces[i][j], faces[i][j + 1]}), out.owner.push_back(int(i));
    return out;
}
inline Mesh placed(const Part &p) {
    Mesh m = *p.mesh;
    for (auto &x : m.points) x = p.matrix.point(x);
    return m;
}
} // namespace canis::graph
