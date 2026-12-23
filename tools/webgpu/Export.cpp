#include "Scene.hpp"
#include <Canis/DirectionalShadowFit.hpp>
#include <Canis/Blockout.hpp>
#include <Canis/Components.hpp>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <yaml-cpp/yaml.h>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include <stb_image.h>
using namespace Canis::WebGPU;
static glm::vec3 vec3(YAML::Node n)
{
    return {n[0].as<float>(), n[1].as<float>(), n[2].as<float>()};
}
int main(int argc, char **argv)
try
{
    if (argc != 6)
        throw std::runtime_error("Run from project: CanisWebGPUExport map.scene grid.png output.bin "
                                 "player.scene environment.skybox");
    Scene data;
    auto root = YAML::LoadFile(argv[1]);
    const auto uuid = YAML::LoadFile(std::string(argv[2]) + ".meta")["UUID"].as<uint64_t>();
    const auto environment = root["Environment"];
    const auto ambient = vec3(environment["AmbientLight"]);
    const auto skybox = YAML::LoadFile(argv[5]);
    if (YAML::LoadFile(std::string(argv[5]) + ".meta")["UUID"].as<uint64_t>() !=
        environment["SkyboxAsset"]["uuid"].as<uint64_t>())
        throw std::runtime_error("Skybox does not match scene");
    for (const auto *name : {"right", "left", "top", "bottom", "front", "back"})
    {
        int w, h, channels;
        auto face = stbi_load(skybox[name].as<std::string>().c_str(), &w, &h, &channels, 4);
        if (!face || w != h || w > 2048 || (data.header.skySize && data.header.skySize != uint32_t(w)))
        {
            stbi_image_free(face);
            throw std::runtime_error("Expected six equal square skybox faces");
        }
        data.header.skySize = w;
        data.sky.insert(data.sky.end(), face, face + size_t(w) * h * 4);
        stbi_image_free(face);
    }
    YAML::Node light;
    auto player = YAML::LoadFile(argv[4]);
    for (auto entity : player["Entities"])
        if (entity["Canis::DirectionalLight"] && entity["Canis::DirectionalLight"]["enabled"].as<bool>(true))
            light = entity["Canis::DirectionalLight"];
    auto direction =
        glm::normalize(light["direction"] ? vec3(light["direction"]) : Canis::DirectionalLight{}.direction);
    auto lightColor = vec3(light["color"]);
    glm::vec3 surface{};
    for (auto e : root["Entities"])
    {
        auto b = e["Canis::BlockoutShape"];
        if (!b || !e["Active"].as<bool>(true) || !b["visibleInGame"].as<bool>(true) ||
            !b["active"].as<bool>(true))
            continue;
        auto t = e["Canis::Transform"];
        if (t["parent"].as<uint64_t>(0) || b["meshEdited"].as<bool>(false))
            throw std::runtime_error("Only unparented primitive blockouts are supported");
        if (!t["active"].as<bool>(true))
            continue;
        Canis::BlockoutShape shape;
        shape.type = b["type"].as<int>();
        shape.size = vec3(b["size"]);
        shape.sides = b["sides"].as<int>(shape.sides);
        shape.stepCount = b["stepCount"].as<int>(shape.stepCount);
        if (auto uv = b["uvScale"])
            shape.uvScale = {uv[0].as<float>(), uv[1].as<float>()};
        auto q = t["rotation"];
        glm::mat4 model =
            glm::translate(glm::mat4(1), vec3(t["position"])) *
            glm::mat4_cast(glm::quat(q[3].as<float>(), q[0].as<float>(), q[1].as<float>(), q[2].as<float>()));
        model = glm::scale(model, vec3(t["scale"]));
        const auto normal = glm::transpose(glm::inverse(glm::mat3(model)));
        const auto mat = YAML::LoadFile(e["Canis::Material"]["MaterialSlots"][0]["path"].as<std::string>());
        if (mat["albedo"]["uuid"].as<uint64_t>() != uuid)
            throw std::runtime_error("Unexpected albedo");
        auto color = mat["color"];
        const glm::vec3 values(mat["roughnessValue"].as<float>(), mat["specularValue"].as<float>(),
                               mat["metallicValue"].as<float>());
        if (!data.objects.empty() && surface != values)
            throw std::runtime_error("Blockouts need a common material response");
        surface = values;
        Canis::BlockoutMeshData mesh;
        std::string error;
        if (!Canis::BuildBlockoutMesh(shape, mesh, &error))
            throw std::runtime_error(error);
        Object obj{};
        obj.first = uint32_t(data.indices.size());
        obj.count = uint32_t(mesh.indices.size());
        for (auto i : mesh.indices)
            data.indices.push_back(uint32_t(data.vertices.size()) + i);
        glm::vec3 low(1e30f), high(-1e30f);
        for (auto &v : mesh.vertices)
        {
            glm::vec3 p = model * glm::vec4(v.position, 1), n = glm::normalize(normal * v.normal);
            low = glm::min(low, p);
            high = glm::max(high, p);
            data.vertices.push_back(
                {{p.x, p.y, p.z},
                 {n.x, n.y, n.z},
                 {v.uv.x, v.uv.y},
                 {color[0].as<float>(), color[1].as<float>(), color[2].as<float>(), color[3].as<float>()}});
        }
        for (int j = 0; j < 3; ++j)
        {
            obj.low[j] = low[j];
            obj.high[j] = high[j];
        }
        data.objects.push_back(obj);
    }
    if (data.objects.empty() || data.objects.size() > 256)
        throw std::runtime_error("Expected 1..256 blockouts");
    // Reproducible camera loop through both halves of the arena, including near-plane crossings.
    // The fixed spectator pose has the player prefab's field of view.
    YAML::Node lens;
    for (auto entity : player["Entities"])
        if (entity["Canis::Camera"])
        {
            lens = entity["Canis::Camera"];
            break;
        }
    auto projection = glm::perspectiveRH_NO(glm::radians(lens["fovDegrees"].as<float>()), 1280.f / 720.f,
                                            lens["nearClip"].as<float>(), lens["farClip"].as<float>());
    const glm::vec3 spectator(0, 5.3f, 14.6f);
    auto view = glm::lookAt(spectator, glm::vec3(0, 1, 7), glm::vec3(0, 1, 0));
    auto inverseProjection = glm::inverse(projection);
    auto inverseView = glm::inverse(view);
    auto farFit = Canis::FitDirectionalShadow(inverseProjection, inverseView, spectator, direction, 120, 20,
                                              8, 50, 2048);
    auto nearFit = Canis::FitDirectionalShadow(inverseProjection, inverseView, spectator, direction, 24, 4, 2,
                                               (farFit.scale.y + .1f) * .5f, 2048);
    glm::mat4 zo(1);
    zo[2][2] = zo[3][2] = .5f;
    auto sun = zo * farFit.matrix;
    auto nearSun = zo * nearFit.matrix;
    for (int i = 0; i < 180; ++i)
    {
        float a = float(i) * 6.2831853f / 180;
        glm::vec3 eye(14 * sin(a), 8 + 5 * cos(2 * a), 21 * cos(a));
        auto vp = glm::perspectiveRH_ZO(glm::radians(65.f), 1280.f / 720.f, .1f, 150.f) *
                  glm::lookAt(eye, glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
        Camera camera{};
        std::copy_n(glm::value_ptr(eye), 3, camera.eye);
        std::copy_n(glm::value_ptr(ambient), 3, camera.ambient);
        camera.ambient[3] = environment["AmbientLightIntensity"].as<float>();
        std::copy_n(glm::value_ptr(direction), 3, camera.light);
        camera.light[3] = light["intensity"].as<float>();
        std::copy_n(glm::value_ptr(lightColor), 3, camera.sunColor);
        std::copy_n(glm::value_ptr(surface), 3, camera.surface);
        std::copy_n(glm::value_ptr(vp), 16, camera.vp);
        std::copy_n(glm::value_ptr(sun), 16, camera.sun);
        std::copy_n(glm::value_ptr(nearSun), 16, camera.nearSun);
        std::copy_n(glm::value_ptr(farFit.scale), 2, camera.shadowScale);
        std::copy_n(glm::value_ptr(nearFit.scale), 2, camera.shadowScale + 2);
        data.cameras.push_back(camera);
    }
    int w, h, c;
    auto pixels = stbi_load(argv[2], &w, &h, &c, 4);
    if (!pixels)
        throw std::runtime_error("Grid texture decode failed");
    auto &hdr = data.header;
    hdr.width = w;
    hdr.height = h;
    hdr.objects = data.objects.size();
    hdr.vertices = data.vertices.size();
    hdr.indices = data.indices.size();
    hdr.cameras = data.cameras.size();
    std::ofstream out(argv[3], std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(reinterpret_cast<const char *>(&hdr), sizeof hdr);
    auto write = [&](const auto &v) {
        out.write(reinterpret_cast<const char *>(v.data()), v.size() * sizeof(v[0]));
    };
    write(data.vertices);
    write(data.indices);
    write(data.objects);
    write(data.cameras);
    data.spectator = data.cameras.front();
    std::copy_n(glm::value_ptr(spectator), 3, data.spectator.eye);
    std::copy_n(glm::value_ptr(zo * projection * view), 16, data.spectator.vp);
    out.write(reinterpret_cast<const char *>(&data.spectator), sizeof data.spectator);
    out.write(reinterpret_cast<char *>(pixels), size_t(w) * h * 4);
    write(data.sky);
    out.close();
    stbi_image_free(pixels);
    std::cout << hdr.objects << " meshes, " << hdr.indices / 3 << " triangles, " << w << "x" << h
              << " albedo\n";
}
catch (const std::exception &e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
