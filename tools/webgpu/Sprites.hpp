#pragma once
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace Canis::WebGPU
{
// Projection is already applied. One stream represents original world-space
// effects and HUD layers, including their draw order and signed-distance text.
struct Sprite
{
    float clip[4], color[4], uv[2], sdf;
};
struct SpriteBatch
{
    uint32_t image, first, count, depth;
};
static_assert(sizeof(Sprite) == 44 && sizeof(SpriteBatch) == 16);
struct Sprites
{
    struct Image
    {
        uint32_t width{}, height{}, nearest{};
        std::vector<uint8_t> pixels;
    };
    struct Frame
    {
        std::vector<Sprite> vertices;
        std::vector<SpriteBatch> batches;
    };
    std::vector<Image> images;
    std::vector<Frame> frames;

    void save(const char *path) const
    {
        std::ofstream file(path, std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        auto word = [&](uint32_t n) { file.write(reinterpret_cast<const char *>(&n), 4); };
        auto array = [&](const auto &values) {
            word(uint32_t(values.size()));
            if (!values.empty())
                file.write(reinterpret_cast<const char *>(values.data()), values.size() * sizeof(values[0]));
        };
        word(0x53505201);
        word(uint32_t(images.size()));
        for (auto &image : images)
        {
            word(image.width);
            word(image.height);
            word(image.nearest);
            array(image.pixels);
        }
        word(uint32_t(frames.size()));
        for (auto &frame : frames)
        {
            array(frame.vertices);
            array(frame.batches);
        }
        file.close();
    }

    void load(const char *path)
    {
        std::ifstream file(path, std::ios::binary);
        load(file);
    }
    void load(std::istream &file)
    {
        file.exceptions(std::ios::badbit | std::ios::failbit);
        auto word = [&](uint32_t max) {
            uint32_t value = 0;
            file.read(reinterpret_cast<char *>(&value), 4);
            if (value > max)
                throw std::runtime_error("Invalid sprite clip range");
            return value;
        };
        size_t remaining = 256u << 20;
        auto array = [&](auto &values, uint32_t max) {
            auto count = word(max);
            auto bytes = count * sizeof(values[0]);
            if (bytes > remaining)
                throw std::runtime_error("Sprite clip exceeds memory budget");
            remaining -= bytes;
            values.resize(count);
            if (count)
                file.read(reinterpret_cast<char *>(values.data()), bytes);
        };
        if (word(UINT32_MAX) != 0x53505201)
            throw std::runtime_error("Invalid sprite clip");
        images.resize(word(256));
        for (auto &image : images)
        {
            image.width = word(8192);
            image.height = word(8192);
            image.nearest = word(1);
            auto bytes = image.width * image.height * 4;
            array(image.pixels, bytes);
            if (!bytes || image.pixels.size() != bytes)
                throw std::runtime_error("Invalid sprite image");
        }
        frames.resize(word(4096));
        if (frames.empty())
            throw std::runtime_error("Empty sprite clip");
        for (auto &frame : frames)
        {
            array(frame.vertices, 65536);
            array(frame.batches, 16384);
            for (auto &batch : frame.batches)
                if (batch.image >= images.size() || batch.first > frame.vertices.size() ||
                    batch.count > frame.vertices.size() - batch.first || batch.count % 4 || batch.depth > 1)
                    throw std::runtime_error("Invalid sprite draw");
        }
    }
};
} // namespace Canis::WebGPU
