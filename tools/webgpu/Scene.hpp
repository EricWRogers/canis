#pragma once
#include "Combat.hpp"
#include "Sprites.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace Canis::WebGPU
{
// Little-endian stream shared by the Canis exporter and native GPU tests.
// No GL handles, pointers, or compiler-specific GLM alignment in the stream.
struct Header
{
    uint32_t version = 0x57475003, vertices = 0, indices = 0, objects = 0, width = 0, height = 0, cameras = 0,
             skySize = 0;
};
struct Vertex
{
    float position[3], normal[3], uv[2], color[4];
};
struct Object
{
    float low[4], high[4];
    uint32_t first, count, pad[2];
};
struct Camera
{
    float vp[16], sun[16], eye[4], ambient[4], light[4], sunColor[4], surface[4], nearSun[16], shadowScale[4];
};
static_assert(sizeof(Vertex) == 48 && sizeof(Object) == 48 && sizeof(Camera) == 288 && sizeof(Header) == 32);
struct Scene
{
    Combat combat;
    Sprites sprites;
    Header header;
    Camera spectator{};
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<Object> objects;
    std::vector<Camera> cameras;
    std::vector<uint8_t> rgba, sky;
    void load(const char *path)
    {
        std::ifstream f(path, std::ios::binary);
        load(f);
    }
    void load(std::istream &f)
    {
        f.exceptions(std::ios::badbit | std::ios::failbit);
        auto &h = header;
        f.read(reinterpret_cast<char *>(&h), sizeof h);
        if (h.version != Header{}.version || !h.vertices || h.vertices > 4000000 || !h.indices ||
            h.indices > 12000000 || !h.objects || h.objects > 256 || !h.cameras || h.cameras > 4096 ||
            !h.width || h.width > 4096 || !h.height || h.height > 4096 || !h.skySize || h.skySize > 2048)
            throw std::runtime_error("Invalid scene header");
        auto read = [&](auto &v, size_t n) {
            v.resize(n);
            f.read(reinterpret_cast<char *>(v.data()), n * sizeof(v[0]));
        };
        read(vertices, h.vertices);
        read(indices, h.indices);
        read(objects, h.objects);
        read(cameras, h.cameras);
        f.read(reinterpret_cast<char *>(&spectator), sizeof spectator);
        read(rgba, 4 * h.width * h.height);
        read(sky, 24 * h.skySize * h.skySize);
        uint32_t next = 0;
        for (auto &o : objects)
        {
            if (o.first != next || !o.count || o.count % 3 || o.count > h.indices - next)
                throw std::runtime_error("Invalid mesh range");
            next += o.count;
        }
        if (next != h.indices || *std::max_element(indices.begin(), indices.end()) >= h.vertices)
            throw std::runtime_error("Invalid mesh indices");
    }
};
} // namespace Canis::WebGPU
