#include "Renderer.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
namespace fs = std::filesystem;
using Canis::WebGPU::Renderer;

static void testBlending(Renderer &renderer)
{
    float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    Renderer::ParticleVertex v[9]{};
    for (int i = 0; i < 9; ++i)
    {
        v[i].position[0] = i % 3 == 1 ? 1.f : -1.f;
        v[i].position[1] = i % 3 == 2 ? 1.f : -1.f;
        v[i].tint[i / 3] = 1;
        v[i].tint[3] = .5f;
        v[i].softness = -1;
    }
    // Half red under half green, then additive blue. Alpha still accumulates normally.
    renderer.drawParticles(identity, v, 9, 6, nullptr, 0);
    auto result = renderer.capture();
    const int expected[] = {64, 128, 128, 223};
    for (int i = 0; i < 4; ++i)
        if (std::abs(int(result[(540 * 1280 + 320) * 4 + i]) - expected[i]) > 1)
            throw std::runtime_error("Incorrect particle composition");
    renderer.drawParticles(identity, nullptr, 0, 0, nullptr, 0);
    result = renderer.capture();
    if (std::any_of(result.begin(), result.end(), [](auto v) { return v != 0; }))
        throw std::runtime_error("Stale particles after clear");
}

int main(int argc, char **argv)
try
{
    if (argc < 2 || argc > 4)
        throw std::runtime_error("Expected shader [capture directory [save]]");
    Renderer renderer;
#ifdef _WIN32
    renderer.initializeParticles(argv[1], WGPUBackendType_D3D12);
#elif defined(__APPLE__)
    renderer.initializeParticles(argv[1], WGPUBackendType_Metal);
#else
    renderer.initializeParticles(argv[1], WGPUBackendType_Vulkan);
#endif
    testBlending(renderer);
    if (argc == 2)
        return 0;
    std::vector<fs::path> paths;
    for (auto &entry : fs::directory_iterator(argv[2]))
        if (entry.path().extension() == ".batch")
            paths.push_back(entry.path());
    if (paths.empty())
        throw std::runtime_error("No particle captures");
    std::sort(paths.begin(), paths.end());
    std::cout << "frame,vertices,active_pixels,changed_pixels,max_error,mean_error,over_16\n";
    int failed = 0;
    for (auto path : paths)
    {
        std::ifstream f(path, std::ios::binary);
        f.exceptions(std::ios::badbit | std::ios::failbit);
        uint32_t h[4];
        float matrix[16];
        f.read((char *)h, sizeof(h));
        f.read((char *)matrix, sizeof(matrix));
        if (h[0] > Renderer::maxParticleVertices || h[2] > Renderer::atlasBytes || h[3])
            throw std::runtime_error("Oversize or spatial batch: " + path.string());
        std::vector<Renderer::ParticleVertex> vertices(h[0]);
        std::vector<uint8_t> atlas(h[2]);
        static_assert(sizeof(Renderer::ParticleVertex) == 40);
        if (h[0])
            f.read((char *)vertices.data(), h[0] * 40);
        if (h[2])
            f.read((char *)atlas.data(), h[2]);
        if (f.peek() != EOF)
            throw std::runtime_error("Unexpected trailing data");
        renderer.drawParticles(matrix, vertices.data(), h[0], h[1], atlas.data(), h[2]);
        auto actual = renderer.capture();
        if (argc == 4)
        {
            std::ofstream out(path.replace_extension(".wgpu"), std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            out.write((char *)actual.data(), actual.size());
        }
        std::vector<uint8_t> ref(actual.size());
        std::ifstream gl(path.replace_extension(".gl"), std::ios::binary);
        if (!gl.read((char *)ref.data(), ref.size()) || gl.peek() != EOF)
            throw std::runtime_error("Invalid GL reference: " + path.string());
        int active = 0, changed = 0, worst = 0, large = 0;
        uint64_t total = 0;
        for (size_t i = 0; i < ref.size(); i += 4)
        {
            bool lit = false, diff = false, outlier = false;
            for (int j = 0; j < 4; ++j)
            {
                int e = std::abs(int(actual[i + j]) - ref[i + j]);
                lit |= ref[i + j] != 0;
                diff |= e != 0;
                outlier |= e > 16;
                worst = std::max(worst, e);
                total += e;
            }
            active += lit;
            changed += diff;
            large += outlier;
        }
        double mae = double(total) / (4 * std::max(active, 1));
        std::cout << path.stem().string() << "," << h[0] << "," << active << "," << changed << "," << worst
                  << "," << mae << "," << large << "\n";
        if (!active || mae > 1.0 || large > std::max(8, active / 200))
            ++failed;
    }
    std::cerr << failed << " failed of " << paths.size() << " frames\n";
    return failed ? 1 : 0;
}
catch (const std::exception &e)
{
    std::cerr << e.what() << std::endl;
    return 1;
}
