#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace Canis::WebGPU
{
struct SkinVertex
{
    float position[3], normal[3], uv[2], color[4], joints[4], weights[4];
};
static_assert(sizeof(SkinVertex) == 80);

struct Combat
{
    struct Image
    {
        uint32_t width{}, height{};
        std::vector<uint8_t> rgba;
    };
    struct Batch
    {
        uint32_t textures[4]{};
        float parameters[8]{};
        // Optional runtime overrides. Older captured clips keep their dry, opaque defaults.
        float weather[4]{-1, 0, 0, 0}; // wetness (-1 disables), dry/wet roughness, darkening
        float alphaCutoff{};
        std::vector<uint32_t> indices;
    };
    std::vector<Image> images;
    std::vector<Batch> batches;
    std::vector<SkinVertex> vertices;
    std::vector<float> poses;
    uint32_t frames{}, matrices{};
    void load(const char *path)
    {
        std::ifstream file(path, std::ios::binary);
        load(file);
    }
    void load(std::istream &file)
    {
        file.exceptions(std::ios::badbit | std::ios::failbit);
        auto word = [&]() {
            uint32_t value;
            file.read(reinterpret_cast<char *>(&value), 4);
            return value;
        };
        size_t remaining = 512ull << 20;
        auto read = [&](auto &array, size_t count) {
            size_t bytes = count * sizeof(array[0]);
            if (!count || bytes > remaining)
                throw std::runtime_error("Combat clip exceeds memory budget");
            remaining -= bytes;
            array.resize(count);
            file.read(reinterpret_cast<char *>(array.data()), bytes);
        };
        if (word() != 0x434D4203)
            throw std::runtime_error("Unknown combat clip");
        const auto count = word(), materials = word();
        frames = word();
        matrices = word();
        const auto textures = word();
        if (!textures || textures > 512 || !materials || materials > 128 || frames > 4096 || matrices > 2048)
            throw std::runtime_error("Invalid clip dimensions");
        read(vertices, count);
        read(poses, frames * matrices * 16);
        for (auto &v : vertices)
            for (float joint : v.joints)
                if (!(joint >= 0 && joint < matrices))
                    throw std::runtime_error("Invalid bone index");
        images.resize(textures);
        for (auto &image : images)
        {
            image.width = word();
            image.height = word();
            if (image.width > 8192 || image.height > 8192)
                throw std::runtime_error("Invalid material texture");
            read(image.rgba, image.width * image.height * 4);
        }
        batches.resize(materials);
        for (auto &batch : batches)
        {
            auto n = word();
            for (auto &index : batch.textures)
            {
                index = word();
                if (index >= textures)
                    throw std::runtime_error("Bad material texture index");
            }
            file.read(reinterpret_cast<char *>(batch.parameters), sizeof batch.parameters);
            if (n % 3)
                throw std::runtime_error("Invalid material batch");
            read(batch.indices, n);
            if (*std::max_element(batch.indices.begin(), batch.indices.end()) >= count)
                throw std::runtime_error("Invalid character index");
        }
    }
};
} // namespace Canis::WebGPU
