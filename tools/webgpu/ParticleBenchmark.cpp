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

static void testBeam(Renderer &renderer)
{
    float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (float pass : {2.f, 4.f, 6.f})
    {
        Renderer::ParticleVertex quad[6]{};
        int corners[6] = {0, 1, 3, 0, 3, 2};
        for (int i = 0; i < 6; ++i)
        {
            auto &v = quad[i];
            float radius = (corners[i] & 2) ? .5f : 1.f;
            v.position[0] = v.coord[0] = (corners[i] & 1) ? radius : -radius;
            v.position[1] = (corners[i] & 2) ? 1 : -1;
            v.tint[0] = v.tint[3] = 1;
            v.softness = pass + radius;
        }
        renderer.drawParticles(identity, quad, 6, 0, nullptr, 0);
        const auto pixels = renderer.capture();
        for (int y = 0; y < Renderer::height; ++y)
        {
            auto at = [&](int x) { return pixels[(y * Renderer::width + x) * 4]; };
            int halfRadius = int(Renderer::width * .25f * (.5f + .5f * (y + .5f) / Renderer::height));
            auto center = at(Renderer::width / 2), edge = at(Renderer::width / 2 + halfRadius);
            if (center < 253 || (pass == 2.f ? (edge < 90 || edge > 96) : edge < 253))
                throw std::runtime_error("Discontinuous tapered beam");
        }
    }
    std::cout << "Beam fringe, body and core passed across the taper\n";
}

// Orthographic camera looking straight down. The raised center platform
// lies at y=.18 and covers the entire middle of the captured image.
static void testStage(Renderer &renderer)
{
    Renderer::ParticleStage stage{};
    stage.vp[0] = stage.vp[15] = stage.inverse[0] = stage.inverse[15] = 1;
    stage.vp[6] = stage.vp[9] = stage.inverse[6] = stage.inverse[9] = -1;
    stage.room[3] = stage.sun[1] = stage.sun[3] = 1;
    stage.eye[1] = 1;
    auto capture = [&] {
        renderer.drawParticles(stage.vp, nullptr, 0, 0, nullptr, 0, true, &stage);
        return renderer.capture();
    };
    const auto floor = capture();
    const size_t center = (Renderer::height / 2 * Renderer::width + Renderer::width / 2) * 4;
    if (floor[center+2] < 40) throw std::runtime_error("Missing preview platform");
    auto changed = [](const auto &a, const auto &b) {
        size_t n = 0;
        for (size_t i = 0; i < a.size(); i += 4)
            if (std::abs(int(a[i])-b[i]) + std::abs(int(a[i+1])-b[i+1]) + std::abs(int(a[i+2])-b[i+2]) > 5)
                ++n;
        return n;
    };
    stage.instances.push_back({{0,.18f,0,.3f, 1,0,0,1, .1f,1,0,-1, .8f},0});
    auto decal = capture();
    if (decal[center] < 240 || decal[center+1] > 8 || changed(floor,decal) < 1000)
        throw std::runtime_error("Missing depth-projected decal");
    auto &item = stage.instances.front();
    item = {{0,-.4f,0,.28f, 1,.5f,.3f,1, 0,0,0,0, 8,4,12,.1f},0};
    if (capture() != floor) throw std::runtime_error("Volume leaked through floor");
    item.data[1] = .55f;
    auto cloud = capture();
    if (changed(floor,cloud) < 500) throw std::runtime_error("Missing scattering volume");
    item = {{0,.48f,0,.23f, .5f,.8f,1,1, 1,.02f,0,1, 0,0,0,0, 0,1.33f},2};
    auto gel = capture();
    item.data[16] = .9f;
    auto glass = capture();
    if (changed(gel,glass) < 1000) throw std::runtime_error("Missing particle refraction");
    item.data[1] = -.5f;
    if (capture() != floor) throw std::runtime_error("Mesh leaked through floor");
    item.data[1] = .23f;
    for (int mode = 0; mode < 4; ++mode)
    {
        item.kind = mode == 0 ? 1 : mode == 3 ? 3 : 2;
        item.data[10] = mode == 3 ? 0 : float(mode);
        if (changed(floor,capture()) < 250) throw std::runtime_error("Missing mesh mode " + std::to_string(mode));
    }
    // A slanted light projects the shadow beyond the visible silhouette.
    item = {{0,.32f,0,.23f, 1,.32f,.1f,1, 1,.12f,2,1, 0,0,0,0, 0,1,1,0},1};
    auto unlit = capture();
    std::copy_n(stage.vp,16,stage.lightMatrix);
    stage.lightMatrix[4]=.85f;
    auto shadowed = capture();
    if (changed(unlit,shadowed)<100) throw std::runtime_error("Missing VFX shadow");
    item.data[19]=1;
    auto hot = capture();
    stage.sunlight[3]=.7f;
    if (changed(hot,capture())<100) throw std::runtime_error("Missing heat distortion");
    std::cout << "Shadow projection and animated heat passed\n";
    std::cout << "Spatial VFX passed: decal, volume, depth, refraction, basalt, ice, wave, drops\n";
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
    testBeam(renderer);
    testStage(renderer);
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
