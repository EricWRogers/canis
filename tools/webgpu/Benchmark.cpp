#include "Renderer.hpp"
#include <array>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <iostream>
using namespace Canis::WebGPU;
using Clock = std::chrono::steady_clock;

// Independent CPU reference for the WebGPU clip volume. Do not use the
// OpenGL near plane (-w) when checking a zero-to-one depth projection.
static uint32_t visible(const Camera &camera, const Scene &scene)
{
    uint32_t count = 0;
    for (auto &obj : scene.objects)
    {
        int reject = 63;
        for (int k = 0; k < 8; ++k)
        {
            float c[4]{};
            for (int row = 0; row < 4; ++row)
            {
                for (int j = 0; j < 3; ++j)
                    c[row] += camera.vp[4 * j + row] * ((k & (1 << j)) ? obj.high[j] : obj.low[j]);
                c[row] += camera.vp[12 + row];
            }
            float w = c[3] + .0001f;
            reject &= (c[0] < -w ? 1 : 0) | (c[0] > w ? 2 : 0) | (c[1] < -w ? 4 : 0) | (c[1] > w ? 8 : 0) |
                      (c[2] < -.0001f ? 16 : 0) | (c[2] > w ? 32 : 0);
        }
        if (!reject)
            count += obj.count;
    }
    return count;
}
int main(int argc, char **argv)
try
{
    if (argc < 3)
        throw std::runtime_error("Usage: CanisWebGPU scene.bin Blockout.wgsl [frames] "
                                 "[auto|vulkan|metal|dx12|gles] [combat.bin] [sprites.bin]");
    Scene scene;
    scene.load(argv[1]);
    if (argc > 5)
        scene.combat.load(argv[5]);
    if (argc > 6)
    {
        scene.sprites.load(argv[6]);
        if (scene.sprites.frames.size() != scene.combat.frames)
            throw std::runtime_error("Sprite and combat clips have different lengths");
    }
    int frames = argc > 3 ? std::stoi(argv[3]) : 360;
    if (frames < 0 || frames > 100000)
        throw std::runtime_error("Invalid frame count");
    std::string backend = argc > 4 ? argv[4] : "auto";
    WGPUBackendType api = WGPUBackendType_Undefined;
    if (backend == "vulkan")
        api = WGPUBackendType_Vulkan;
    else if (backend == "metal")
        api = WGPUBackendType_Metal;
    else if (backend == "dx12")
        api = WGPUBackendType_D3D12;
    else if (backend == "gles")
        api = WGPUBackendType_OpenGLES;
    else if (backend != "auto")
        throw std::runtime_error("Unknown backend");
    Renderer renderer;
    renderer.initialize(scene, argv[2], api);
    if (auto path = std::getenv("CANIS_WEBGPU_POST_STUDY"))
        renderer.setPostProcess(path, Renderer::studyPasses());
    std::cout << scene.objects.size() << " meshes " << scene.indices.size() / 3
              << " triangles 1280x720, 2x2048 shadow" << std::endl;
    uint32_t lo = scene.header.indices, hi = 0;
    std::vector<uint8_t> lastPose;
    for (int sample = 0; sample < 6; ++sample)
    {
        auto &cam = scene.cameras[scene.cameras.size() * sample / 6];
        const uint32_t pose = 46 + sample * scene.combat.frames / 6;
        if (scene.combat.frames)
            cam = scene.spectator;
        renderer.draw(cam, Path::PerMesh, true, pose);
        auto reference = renderer.capture();
        if (scene.combat.frames)
        {
            if (reference == lastPose)
                throw std::runtime_error("Combat poses produced a frozen frame");
            lastPose = reference;
        }
        if (sample == 0)
        {
            size_t changed = 0;
            for (size_t i = 4; i < reference.size(); i += 4)
                if (!std::equal(reference.begin(), reference.begin() + 3, reference.begin() + i))
                    ++changed;
            if (changed < reference.size() / 400)
                throw std::runtime_error("Empty frame");
            std::cout << "Non-background pixels " << changed << std::endl;
            std::ofstream out("frame.ppm", std::ios::binary);
            out << "P6\n1280 720\n255\n";
            for (size_t i = 0; i < reference.size(); i += 4)
                out.write(reinterpret_cast<const char *>(&reference[i]), 3);
            if (!out)
                throw std::runtime_error("Cannot write capture");
        }
        renderer.draw(cam, Path::Merged, false, pose);
        if (renderer.capture() != reference)
            throw std::runtime_error("Merged pixels differ");
        renderer.draw(cam, Path::Bundle, false, pose);
        if (renderer.capture() != reference)
            throw std::runtime_error("Render bundle pixels differ");
        renderer.draw(cam, Path::Indirect, false, pose);
        auto count = renderer.visibleIndices();
        if (count != visible(cam, scene))
            throw std::runtime_error("GPU and CPU visibility counts differ");
        lo = std::min(lo, count);
        hi = std::max(hi, count);
        if (renderer.capture() != reference)
            throw std::runtime_error("Indirect pixels differ");
    }
    std::cout << "PASS 6 views: merged, bundled and indirect pixels identical, visible triangles " << lo / 3
              << ".." << hi / 3 << std::endl;
    if (const auto *enabled = std::getenv("CANIS_WEBGPU_PROFILE"); enabled && std::string(enabled) == "1")
        renderer.profileCombat(scene.spectator);

    // Recording is deliberately outside every timed loop. Readbacks would
    // serialize the CPU and GPU and invalidate the throughput measurements.
    if (const char *path = std::getenv("CANIS_WEBGPU_RECORD_RGBA"))
    {
        if (frames || !scene.combat.frames)
            throw std::runtime_error("Recording requires a combat clip and zero timed frames");
        std::ofstream out(path, std::ios::binary);
        out.exceptions(std::ios::badbit | std::ios::failbit);
        for (uint32_t i = 0; i < scene.combat.frames; ++i)
        {
            renderer.draw(scene.spectator, Path::Bundle, true, i);
            auto pixels = renderer.capture();
            out.write(reinterpret_cast<const char *>(pixels.data()), pixels.size());
        }
        out.close();
    }
    if (!frames)
        return 0;
    struct Test
    {
        const char *name;
        Path path;
        bool refresh;
    };
    Test tests[] = {{"per-mesh + redraw shadows", Path::PerMesh, true},
                    {"merged + redraw shadows", Path::Merged, true},
                    {"merged + cached shadows", Path::Merged, false},
                    {"indirect + cached shadows", Path::Indirect, false},
                    {"bundle + cached shadows", Path::Bundle, false}};
    std::cout << std::fixed << std::setprecision(3);
    for (auto test : tests)
    {
        if (scene.combat.frames)
        {
            if (!test.refresh && test.path == Path::Merged)
                continue;
            if (test.path == Path::Indirect)
                test.name = "indirect + redraw shadows";
            if (test.path == Path::Bundle)
                test.name = "bundle + redraw shadows";
        }
        for (int i = 0; i < 12; ++i)
            renderer.draw(scene.cameras[scene.combat.frames ? 0 : i % scene.cameras.size()], test.path,
                          test.refresh, i);
        renderer.wait();
        auto start = Clock::now();
        for (int i = 0; i < frames; ++i)
        {
            renderer.draw(scene.cameras[scene.combat.frames ? 0 : i % scene.cameras.size()], test.path,
                          test.refresh, i);
            if (i % 8 == 7)
                renderer.wait();
        }
        renderer.wait();
        auto seconds = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << (scene.combat.frames ? "combat " : "") << test.name << " frames=" << frames
                  << " ms/frame=" << seconds * 1000 / frames << " fps=" << frames / seconds << std::endl;
    }
}
catch (const std::exception &e)
{
    std::cerr << "FAIL " << e.what() << std::endl;
    return 1;
}
