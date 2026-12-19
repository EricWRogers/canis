#include <Canis/FoliageBounds.hpp>
#include <Canis/TerrainStream.hpp>
#include <set>
#include <stdexcept>
#include <tuple>

using namespace Canis;

static void Check(bool _condition) {
    if (!_condition)
        throw std::runtime_error("Terrain chunk invariant failed");
}

static void Verify(TerrainChunk _tile, bool _detail) {
    std::vector<std::pair<int,int>> points;
    std::set<std::pair<int,int>> boundary;
    int area = 0;
    _tile.Build(_detail, [&](int x, int z) {
        points.emplace_back(x,z);
        if (x == _tile.x || x == _tile.x + _tile.width ||
            z == _tile.z || z == _tile.z + _tile.depth)
            boundary.emplace(x,z);
        return int(points.size()) - 1;
    }, [&](int a, int b, int c) {
        auto [x,z] = points.at(a);
        auto [u,v] = points.at(b);
        auto [s,t] = points.at(c);
        const int twiceArea = (v-z)*(s-x) - (u-x)*(t-z);
        Check(twiceArea > 0);
        area += twiceArea;
    });
    Check(area == 2 * _tile.width * _tile.depth);
    Check(int(boundary.size()) == 2 * (_tile.width + _tile.depth));
    if (_detail)
        Check(int(points.size()) == (_tile.width+1) * (_tile.depth+1));
    else if (_tile.width == 32 && _tile.depth == 32)
        Check(points.size() < 256);
}

static void VerifySeams() {
    TerrainAsset terrain;
    terrain.cellSize = .5f;
    terrain.size = Vector2(32);
    terrain.EnsureDefaults();
    for (int z = 0; z < 65; ++z)
        for (int x = 0; x < 65; ++x)
            terrain.SetHeight(x, z, float((x * z + x + z) % 7) * .125f);

    std::vector<Vector3> points;
    std::vector<u32> indices;
    Check(BuildTerrainCollision(terrain, points, indices));
    Check(indices.size() == 64 * 64 * 6);
    const Matrix4 world = glm::translate(Matrix4(1), Vector3(8, 2, -4));
    float height;
    Vector3 normal;
    for (size_t i = 0; i < indices.size(); i += 3)
    {
        const auto a = points.at(indices[i]);
        const auto b = points.at(indices[i + 1]);
        const auto c = points.at(indices[i + 2]);
        const Vector3 center = world * Vector4((a + b + c) / 3.f, 1);
        Check(SampleTerrainSurface(terrain, world, center, height, normal));
        Check(std::abs(center.y - height) < .0001f);
        Check(glm::distance(glm::normalize(glm::cross(b - a, c - a)), normal) < .0001f);
    }
    for (auto point : points)
    {
        if (point.x != 0 && point.z != 0)
            continue;
        Check(SampleTerrainSurface(terrain, Matrix4(1), point, height, normal));
        Check(std::abs(height - point.y) < .0001f);
    }
    Check(!SampleTerrainSurface(terrain, Matrix4(1), Vector3(16.01f, 0, 0), height, normal));
}

int main() {
    const FoliageBounds flat(Matrix4(1), {-16,0,-2}, {16,1,2});
    Check(!flat.InRange({0,0,16}, {0,13}));
    Check(flat.InRange({0,0,14}, {0,13}));
    Check(flat.InRange({0,0,0}, {10,33}));
    Check(!flat.InRange({0,0,0}, {18,33}));
    auto moved = glm::scale(glm::translate(Matrix4(1), {30,1,0}), {-2,1,1});
    const FoliageBounds mirrored(moved, {1,0,0}, {5,1,1});
    Check(mirrored.InRange({19,1,0}, {0,2}));
    Check(!mirrored.InRange({32,1,0}, {0,2}));

    VerifySeams();
    TerrainResidency residency;
    residency.Reset(513, 257);
    std::set<int> live;
    for (const auto& tile : residency.chunks)
    {
        Verify(tile, false);
        Verify(tile, true);
    }
    auto move = [&](int x) {
        int loads = 0;
        residency.Update(float(x), 128, [&](int i) {
            Check(live.insert(i).second);
            ++loads;
            return true;
        }, [&](int i) { Check(live.erase(i) == 1); });
        Check(loads <= 2 && live.size() <= 30);
    };
    for (int i = 0; i < 20; ++i)
        move(64);
    const auto initial = live;
    Check(!initial.empty());
    for (int x = 64; x < 512; ++x)
        move(x);
    for (int i : initial)
        Check(!live.contains(i));
    for (int x = 512; x >= 64; --x)
        move(x);
    const auto settled = live;
    for (int x = 64; x < 512; ++x)
        move(x);
    for (int x = 512; x >= 64; --x)
        move(x);
    Check(live == settled);
}
