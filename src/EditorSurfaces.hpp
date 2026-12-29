#pragma once
#include <glm/gtc/packing.hpp>
#include <fstream>
#include <filesystem>
#include <chrono>
#include <unordered_map>

namespace Canis
{
bool BuildWebGPUSurface(const std::string &, const MaterialFields &, std::string &, std::array<int,6> &);

namespace WebGPU
{
// Store all faces for one mip contiguously. The source is the same linear
// capture used by the authored renderer and the persistent probe cache.
inline std::shared_ptr<MaterialImage> makeProbes(const std::vector<float> &source)
{
    const size_t count = source.size() / (64*64*6*4);
    if (!count || count > 42) return {};
    std::vector<uint16_t> packed;
    std::vector<float> pixels = source;
    for (int side = 64; side; side /= 2)
    {
        for (float f : pixels)
            packed.push_back(glm::packHalf1x16(std::isfinite(f) ? std::clamp(f,0.f,65504.f) : 0.f));
        if (side == 1) break;
        size_t out = 0;
        for (size_t face = 0; face < count*6; ++face)
            for (int y = 0; y < side; y += 2)
                for (int x = 0; x < side; x += 2)
                    for (int c = 0; c < 4; ++c)
                    {
                        const auto i = ((face*side+y)*side+x)*4+c;
                        pixels[out++] = (pixels[i]+pixels[i+4]+pixels[i+side*4]+pixels[i+side*4+4])*.25f;
                    }
        pixels.resize(out);
    }
    return uploadProbes(editorDevice(),unsigned(count),packed.data());
}

struct SurfaceCode
{
    std::string body;
    std::array<int,6> textures{};
    bool supported = true;
};

inline const SurfaceCode &surfaceCode(const MaterialAsset &asset)
{
    // A material reload can reuse its address. Include all uniform values
    // and the asset library revision in the key.
    static std::unordered_map<std::string,SurfaceCode> cache;
    struct ShaderSource
    {
        std::string path;
        std::filesystem::file_time_type modified{};
        std::chrono::steady_clock::time_point nextCheck{};
    };
    static std::unordered_map<int,ShaderSource> paths;
    static auto revision = AssetManager::GetRenderReloadRevision();
    if (revision != AssetManager::GetRenderReloadRevision() || cache.size()>256)
    {
        cache.clear();
        paths.clear();
        revision = AssetManager::GetRenderReloadRevision();
    }
    const auto &fields = asset.materialFields;
    auto &source = paths[asset.shaderId];
    if (source.path.empty()) source.path = AssetManager::GetPath(asset.shaderId);
    const auto &path = source.path;
    const bool graph = path.ends_with(".shadergraph");
    const auto now = std::chrono::steady_clock::now();
    if (now >= source.nextCheck)
    {
        std::error_code error;
        source.modified = std::filesystem::last_write_time(graph ? path : path+".wgsl", error);
        source.nextCheck = now + std::chrono::milliseconds(500);
    }
    std::string key = path + ":" + std::to_string(static_cast<long long>(source.modified.time_since_epoch().count())) + ":";
    auto append = [&](const auto &values) {
        for (const auto &u : values) {
            key += u.name;
            key.append(reinterpret_cast<const char *>(&u.value),sizeof(u.value));
        }
    };
    append(fields.GetFloatUniforms()); append(fields.GetColorUniforms());
    append(fields.GetVec2Uniforms()); append(fields.GetVec3Uniforms()); append(fields.GetVec4Uniforms());
    for (const auto &u : fields.GetTextureUniforms()) key += u.name + std::to_string(u.textureId);
    auto [it,fresh] = cache.try_emplace(key);
    auto &code = it->second;
    if (fresh)
    {
        if (graph)
            code.supported = BuildWebGPUSurface(path,fields,code.body,code.textures);
        else if (std::ifstream input(path+".wgsl"); input)
            code.body.assign(std::istreambuf_iterator<char>(input),{});
        else if (!path.ends_with("/model3d") && !path.ends_with("/model3d.fs"))
            Debug::Warning("WebGPU Materials uses standard shading for '%s' without a WGSL companion.", path.c_str());
    }
    return code;
}

inline const std::string &postBody(const std::string &path)
{
    struct Source
    {
        std::chrono::steady_clock::time_point check{};
        std::filesystem::file_time_type modified{};
        std::string body;
    };
    static std::unordered_map<std::string, Source> cache;
    auto &entry = cache[path];
    const auto now = std::chrono::steady_clock::now();
    if (now >= entry.check)
    {
        entry.check = now + std::chrono::milliseconds(500);
        std::error_code error;
        const auto modified = std::filesystem::last_write_time(path + ".wgsl", error);
        if (entry.modified != modified)
        {
            entry.modified = modified;
            std::ifstream file(path + ".wgsl");
            entry.body.assign(std::istreambuf_iterator<char>(file), {});
            if (entry.body.empty())
                Debug::Warning("Missing WebGPU post effect: %s.wgsl", path.c_str());
        }
    }
    return entry.body;
}

// Every change of a view's surfaces, also of their order, compiles all its pipelines again, which stops the game for
// several frames. So a scene keeps the ones it has seen, in the order it met them.
class KeptSurfaces
{
public:
    void begin(ViewportFrame &frame)
    {
        ++now;
        // Without any custom material in sight for a while, the plain pipelines with their shortcuts come back.
        if (!list.empty() && std::all_of(list.begin(),list.end(),[&](const auto &s){return stale(s);})) list.clear();
        for (const auto &s : list) frame.surfaces.push_back(s.body);
        frame.surfaceUsed.assign(list.size(),0);
    }
    void end(const ViewportFrame &frame)
    {
        const bool grown = frame.surfaces.size() > list.size() && frame.surfaces.size() > 24;
        for (size_t i = 0; i < frame.surfaces.size(); ++i)
        {
            if (i == list.size()) list.push_back({frame.surfaces[i],now});
            if (i < frame.surfaceUsed.size() && frame.surfaceUsed[i]) list[i].seen = now;
        }
        // Old text of an edited shader is never worn again. Now and then it leaves, at the price of one more compile.
        if (grown) std::erase_if(list,[&](const auto &s){return stale(s);});
    }
private:
    struct Kept { std::string body; uint64_t seen = 0; };
    bool stale(const Kept &s) const { return s.seen+1800 < now; }
    std::vector<Kept> list;
    uint64_t now = 0;
};

inline float registerSurface(ViewportFrame &frame, const std::string &body)
{
    const size_t index = std::find(frame.surfaces.begin(),frame.surfaces.end(),body)-frame.surfaces.begin();
    if (index == frame.surfaces.size()) frame.surfaces.push_back(body);
    if (frame.surfaceUsed.size() < frame.surfaces.size()) frame.surfaceUsed.resize(frame.surfaces.size());
    frame.surfaceUsed[index] = 1;
    return float(index+1);
}
}
}
