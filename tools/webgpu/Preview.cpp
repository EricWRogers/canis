#include "Window.hpp"
#include <Canis/Asset.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/WebGPUPreview.hpp>
#include <cstdlib>
#include <iostream>
#include <unordered_map>

namespace Canis::WebGPU
{
struct Preview::State
{
    Window window;
    Camera camera;
    Renderer::Lighting lighting;
    std::string postShader;
    bool study = false;
    std::vector<float> palette;
    Sprites clip;
    Sprites::Frame frame;
    std::unordered_map<unsigned, uint32_t> textures;
    uint32_t submitted = 0, presented = 0;
    bool failed = false;

    uint32_t image(unsigned texture)
    {
        if (auto entry = textures.find(texture); entry != textures.end())
            return entry->second;
        // This diagnostic mirrors immutable game atlases once, while their
        // texture is bound. Timed standalone replay never touches OpenGL.
        GLint w = 0, h = 0, filter = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &filter);
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || textures.size() >= 256)
            throw std::runtime_error("Invalid preview sprite texture");
        auto &data = clip.images.emplace_back();
        data.width = w;
        data.height = h;
        data.nearest = filter == GL_NEAREST;
        data.pixels.resize(size_t(w) * h * 4);
        GLint pack, row, skipRows, skipPixels, buffer;
        glGetIntegerv(GL_PACK_ALIGNMENT, &pack);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &row);
        glGetIntegerv(GL_PACK_SKIP_ROWS, &skipRows);
        glGetIntegerv(GL_PACK_SKIP_PIXELS, &skipPixels);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &buffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        glPixelStorei(GL_PACK_SKIP_ROWS, 0);
        glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, data.pixels.data());
        glPixelStorei(GL_PACK_ALIGNMENT, pack);
        glPixelStorei(GL_PACK_ROW_LENGTH, row);
        glPixelStorei(GL_PACK_SKIP_ROWS, skipRows);
        glPixelStorei(GL_PACK_SKIP_PIXELS, skipPixels);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, buffer);
        window.renderer.addSpriteImage(data);
        const auto index = uint32_t(textures.size());
        textures.emplace(texture, index);
        return index;
    }

    void fail(const std::exception &error)
    {
        failed = true;
        std::cerr << "WebGPU preview stopped: " << error.what() << std::endl;
    }
};

thread_local Preview::State *Preview::active = nullptr;

Preview::Preview(const std::string &directory) : state(std::make_unique<State>())
{
    Scene scene;
    scene.load((directory + "/scene.bin").c_str());
    scene.combat.load((directory + "/combat.bin").c_str());
    state->camera = scene.spectator;
    state->palette.resize(scene.combat.matrices * 16);
    scene.combat.frames = 1;
    scene.combat.poses.assign(state->palette.size(), 0.f);
    state->window.open(scene, (directory + "/Blockout.wgsl").c_str(), true);
    state->postShader = directory + "/PostProcess.wgsl";
    if (const auto *study = std::getenv("CANIS_WEBGPU_POST_STUDY"))
    {
        state->window.renderer.setPostProcess(study, Renderer::studyPasses());
        state->study = true;
    }
    SDL_SetWindowTitle(state->window.handle.get(), "Canis WebGPU | Live combat");
}

Preview::~Preview()
{
    if (active == state.get())
        active = nullptr;
    state->window.renderer.wait();
    std::cout << "WebGPU sprite textures=" << state->textures.size()
              << " recorded=" << state->clip.frames.size() << std::endl;
}

size_t Preview::paletteSize() const
{
    return state->palette.size();
}
unsigned Preview::presented() const
{
    return state->presented;
}

void Preview::begin(const std::vector<float> &matrices)
{
    if (state->failed)
        return;
    state->lighting.count = 0;
    state->palette = matrices;
    state->frame.vertices.clear();
    state->frame.batches.clear();
    active = state.get();
}

void Preview::sprites(const SpriteVertex *vertices, unsigned count, const Matrix4 &projection,
                      unsigned texture, bool sdf)
{
    if (!active || active->failed || !texture || !count)
        return;
    try
    {
        auto &frame = active->frame;
        auto index = active->image(texture);
        frame.batches.push_back(
            {index, uint32_t(frame.vertices.size()), count, uint32_t(glIsEnabled(GL_DEPTH_TEST))});
        for (unsigned i = 0; i < count; ++i)
        {
            const auto &v = vertices[i];
            const auto p = projection * Vector4(v.position, 1);
            frame.vertices.push_back({{p.x, p.y, (p.z + p.w) * .5f, p.w},
                                      {v.color.r, v.color.g, v.color.b, v.color.a},
                                      {v.uv.x, 1 - v.uv.y},
                                      sdf ? 1.f : 0.f});
        }
    }
    catch (const std::exception &e)
    {
        active->fail(e);
    }
}

void Preview::beginLights(bool shadows)
{
    if (!active)
        return;
    active->lighting.count = 0;
    active->lighting.disableShadows = !shadows;
}

void Preview::addLight(const Vector3 &position, float range, const Vector3 &color, float intensity,
                       const Vector3 &direction, const Vector2 &cone)
{
    if (!active || active->lighting.count >= 32)
        return;
    auto &settings = active->lighting;
    settings.lights[settings.count++] = {{position.x, position.y, position.z, range},
                                         {color.x, color.y, color.z, intensity},
                                         {direction.x, direction.y, direction.z, cone.y},
                                         cone.x};
}

void Preview::postProcess(const PostProcessAsset *asset)
{
    if (!active || active->failed || active->study)
        return;
    try
    {
        std::vector<Renderer::PostPass> chain;
        if (asset)
        {
            for (const auto &pass : asset->GetPasses())
            {
                if (!pass.enabled || pass.shaderId < 0)
                    continue;
                Renderer::Effect effect;
                if (pass.shaderPath == "assets/shaders/postprocess_ssao")
                    effect = Renderer::Effect::Occlusion;
                else if (pass.shaderPath == "assets/shaders/postprocess_bloom")
                    effect = Renderer::Effect::Bloom;
                else if (pass.shaderPath == "assets/shaders/postprocess_color_correction")
                    effect = Renderer::Effect::Correction;
                else if (pass.shaderPath == "assets/shaders/postprocess_distance_fog")
                    effect = Renderer::Effect::Fog;
                else
                    throw std::runtime_error("No WebGPU post-process shader for " + pass.shaderPath);
                chain.push_back(
                    {effect,
                     {{pass.exposure, pass.contrast, pass.saturation},
                      {pass.bloomThreshold, pass.bloomIntensity},
                      {pass.ssaoRadius, pass.ssaoBias, pass.ssaoStrength, pass.ssaoDistance},
                      {pass.fogClearDistance, pass.fogDensity, pass.fogHeight, pass.fogHeightFalloff},
                      {pass.fogColor.r, pass.fogColor.g, pass.fogColor.b, pass.fogMaxOpacity},
                      {pass.blurStartDistance, pass.blurEndDistance, pass.distanceBlurRadius,
                       pass.distanceBlurStrength}}});
            }
        }
        active->window.renderer.setPostProcess(active->postShader.c_str(), chain);
    }
    catch (const std::exception &e)
    {
        active->fail(e);
    }
}

void Preview::finish()
{
    auto *current = active;
    active = nullptr;
    if (!current || current->failed)
        return;
    try
    {
        current->window.renderer.setLighting(current->lighting);
        if (current->window.renderer.drawLive(current->camera, current->palette, current->frame))
            ++current->presented;
        auto tick = current->submitted++;
        // Match scripts/export-combat.py's 120 Hz warmup and 60 Hz samples.
        if (const auto *path = std::getenv("CANIS_WEBGPU_RECORD_SPRITES");
            path && tick >= 120 && tick < 1080 && tick % 2 == 0)
        {
            current->clip.frames.push_back(current->frame);
            if (current->clip.frames.size() == 480)
                current->clip.save(path);
        }
    }
    catch (const std::exception &e)
    {
        current->fail(e);
    }
}
} // namespace Canis::WebGPU
