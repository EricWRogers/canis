#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace Canis
{
    // Coordinates are sample indices in a common height field. Adjacent chunks
    // own disjoint cells and share the complete row of samples at their edge.
    struct TerrainChunk
    {
        int x, z, width, depth;
        static constexpr int cells = 32;

        float DistanceSquared(float _x, float _z) const {
            const float dx = _x - std::clamp(_x, float(x), float(x + width));
            const float dz = _z - std::clamp(_z, float(z), float(z + depth));
            return dx * dx + dz * dz;
        }

        template<class Vertex, class Triangle>
        void Build(bool _detail, Vertex _vertex, Triangle _triangle) const {
            // Keep partial tiles at native resolution so their last row is exact.
            const int step = _detail || width % 4 || depth % 4 ? 1 : 4;
            std::vector<int> remap((width + 1) * (depth + 1), -1);
            auto index = [&](int u, int v) {
                int& slot = remap[v * (width + 1) + u];
                if (slot < 0)
                    slot = _vertex(x + u, z + v);
                return slot;
            };

            if (step == 1)
                for (int v = 0; v <= depth; ++v)
                    for (int u = 0; u <= width; ++u)
                        index(u, v);

            for (int v = 0; v < depth; v += step)
            {
                for (int u = 0; u < width; u += step)
                {
                    const int right = u + step, top = v + step;
                    if (step == 1 || (u && v && right < width && top < depth))
                    {
                        const int a = index(u, v), b = index(right, v);
                        const int c = index(u, top), d = index(right, top);
                        _triangle(a, c, b);
                        _triangle(b, c, d);
                        continue;
                    }

                    // Split only the outside edges into single-cell segments.
                    // The interior edge remains a single segment on both sides.
                    const int center = index(u + step / 2, v + step / 2);
                    auto edge = [&](int a, int b, int dx, int dz, bool split) {
                        const int stride = split ? 1 : step;
                        for (int i = 0; i < step; i += stride)
                            _triangle(center, index(a + dx*i, b + dz*i),
                                index(a + dx*(i+stride), b + dz*(i+stride)));
                    };
                    edge(u, v, 0, 1, u == 0);
                    edge(u, top, 1, 0, top == depth);
                    edge(right, top, 0, -1, right == width);
                    edge(right, v, -1, 0, v == 0);
                }
            }
        }
    };

    class TerrainResidency
    {
    public:
        void Reset(int _columns, int _rows) {
            chunks.clear();
            for (int z = 0; z < _rows; z += TerrainChunk::cells)
                for (int x = 0; x < _columns; x += TerrainChunk::cells)
                    chunks.push_back({x, z, std::min(TerrainChunk::cells, _columns - x),
                        std::min(TerrainChunk::cells, _rows - z)});
            m_active.assign(chunks.size(), false);
        }

        template<class Load, class Unload>
        void Update(float _x, float _z, Load _load, Unload _unload, unsigned _budget = 2) {
            constexpr float enter = TerrainChunk::cells * 1.65f;
            constexpr float leave = TerrainChunk::cells * 2.15f;
            std::vector<std::pair<float, int>> requests;
            for (int i = 0; i < int(chunks.size()); ++i)
            {
                const float d = chunks[i].DistanceSquared(_x, _z);
                if (m_active[i] && d > leave * leave)
                {
                    _unload(i);
                    m_active[i] = false;
                }
                if (!m_active[i] && d <= enter * enter)
                    requests.emplace_back(d, i);
            }
            std::sort(requests.begin(), requests.end());
            for (const auto& [distance, i] : requests)
            {
                if (!_budget)
                    break;
                m_active[i] = _load(i);
                --_budget;
            }
        }

        std::vector<TerrainChunk> chunks;

    private:
        std::vector<bool> m_active;
    };
}
