#include "Renderer.hpp"
#include <filesystem>
#include <iostream>
using namespace Canis::WebGPU;
namespace fs = std::filesystem;

// A horizontal surface viewed straight down. Match the reference camera
// and sample a full-resolution region of each authored texture at 1:1.
static void compare(const fs::path &folder, const char *shader, bool wet)
{
    Scene scene;
    scene.header.width = scene.header.height = scene.header.skySize = 1;
    scene.rgba.resize(4, 255);
    scene.sky.resize(24, 0);
    // Keep the static draw outside the viewport. The material uses the mesh path.
    scene.header.indices = 3;
    scene.vertices.resize(3);
    scene.indices = {0, 1, 2};
    scene.objects.push_back({{2, 2, 2, 0}, {3, 3, 3, 0}, 0, 3, {}});
    auto &mesh = scene.combat;
    mesh.frames = mesh.matrices = 1;
    mesh.poses = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    for (int i = 0; i < 4; ++i)
    {
        float u = float(i & 1), v = float(i >> 1);
        mesh.vertices.push_back(
            {{u * 2 - 1, 0, 1 - v * 2}, {0, 1, 0}, {u, v}, {1, 1, 1, 1}, {}, {1, 0, 0, 0}});
    }
    for (auto name : {"base", "normal", "roughMetal", "emission"})
    {
        Combat::Image img{Renderer::width, Renderer::height, {}};
        img.rgba.resize(img.width * img.height * 4);
        std::ifstream file(folder / name, std::ios::binary);
        if (!file.read((char *)img.rgba.data(), img.rgba.size()) || file.peek() != EOF)
            throw std::runtime_error("Bad texture data in " + folder.string());
        mesh.images.push_back(std::move(img));
    }
    Combat::Batch batch;
    batch.indices = {0, 1, 2, 2, 1, 3};
    for (unsigned i = 0; i < 4; ++i)
        batch.textures[i] = i;
    std::ifstream params(folder / "params", std::ios::binary);
    if (!params.read((char *)batch.parameters, sizeof(batch.parameters)))
        throw std::runtime_error("Missing material parameters");
    if (wet)
    {
        batch.weather[0] = .9f;
        batch.weather[1] = .6f;
        batch.weather[2] = .1f;
        batch.weather[3] = .45f;
    }
    mesh.batches.push_back(batch);
    Camera c{};
    c.vp[0] = c.vp[15] = 1;
    c.vp[9] = -1;
    c.vp[14] = .5f;
    c.eye[1] = 3;
    c.ambient[0] = c.ambient[1] = c.ambient[2] = 1;
    c.ambient[3] = .19f;
    c.light[0] = -.6f;
    c.light[1] = -.8f;
    c.light[3] = 1;
    c.sunColor[0] = c.sunColor[1] = c.sunColor[2] = 1;
    Renderer renderer;
#ifdef _WIN32
    renderer.initialize(scene, shader, WGPUBackendType_D3D12);
#elif defined(__APPLE__)
    renderer.initialize(scene, shader, WGPUBackendType_Metal);
#else
    renderer.initialize(scene, shader, WGPUBackendType_Vulkan);
#endif
    Renderer::Lighting lights;
    lights.disableShadows = 1;
    if (wet)
    {
        lights.count = 2;
        lights.lights[0] = {{-.55f, .5f, 0, 1.3f}, {1, .23f, .1f, 3}};
        lights.lights[1] = {{.5f, .65f, 0, 2}, {.05f, .5f, 1, 4}, {0, -1, 0, .73f}, .95f};
    }
    renderer.setLighting(lights);
    renderer.draw(c, Path::Bundle, true);
    auto pixels = renderer.capture();
    const std::string mode = wet ? "wet" : "dry";
    std::ofstream out(folder / (mode + ".wgpu"), std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write((char *)pixels.data(), pixels.size());
    std::vector<uint8_t> ref(pixels.size());
    std::ifstream gl(folder / (mode + ".gl"), std::ios::binary);
    if (!gl.read((char *)ref.data(), ref.size()) || gl.peek() != EOF)
        throw std::runtime_error("Missing GL frame");
    uint64_t sum = 0;
    int worst = 0;
    for (size_t i = 0; i < ref.size(); ++i)
    {
        int err = std::abs(int(pixels[i]) - ref[i]);
        sum += err;
        worst = std::max(worst, err);
    }
    double mean = double(sum) / ref.size();
    std::cout << "material," << folder.filename().string() << "," << mode << "," << mean << "," << worst
              << std::endl;
    if (mean > 1.0 || worst > 16)
        throw std::runtime_error("Surface mismatch");
}
int main(int argc, char **argv)
try
{
    if (argc != 3)
        throw std::runtime_error("Expected shader and material study directory");
    int count = 0;
    for (auto &entry : fs::directory_iterator(argv[2]))
        if (entry.is_directory())
        {
            compare(entry.path(), argv[1], false);
            compare(entry.path(), argv[1], true);
            ++count;
        }
    if (!count)
        throw std::runtime_error("No materials found");
}
catch (const std::exception &e)
{
    std::cerr << e.what() << std::endl;
    return 1;
}
