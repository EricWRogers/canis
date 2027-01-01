#include "EditorGPU.hpp"
#include "EditorViewport.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <cstdio>
#include <cstdlib>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <vector>
using namespace Canis::WebGPU;
// Render only the rear triangle in the color pass. The front triangle
// casts a shadow without writing a selection ID into the camera view.
static bool checkLighting(ViewportFrame frame)
{
    auto &camera = frame.camera;
    camera.eyeSpacing[3] = 0;
    frame.indices = {3, 4, 5};
    for (auto &v : frame.vertices)
        for (float &channel : v.color) channel = 1;
    std::vector<unsigned char> pixels(64 * 64 * 4);
    auto red = [&]() -> int {
        auto view = drawViewport(true, 64, 64, frame);
        if (!view || pickViewport(32, 32) != 23 ||
            !captureEditor(nullptr, view, 64, 64, pixels.data())) return -1;
        return pixels[(32 * 64 + 32) * 4];
    };
    if (red() < 240) return false;
    frame.shadowIndices = {0, 1, 2};
    for (auto &matrix : camera.shadowVP)
        for (int i = 0; i < 4; ++i) matrix[5 * i] = 1;
    camera.cascades = 1;
    camera.shadowSize = 64;
    camera.ranges[0] = 3;
    camera.ranges[1] = 4;
    camera.ranges[2] = 8;
    camera.ranges[3] = 10;
    camera.scale[0] = camera.scale[2] = .1f;
    camera.scale[1] = camera.scale[3] = 10;
    if (red() != 0) return false;
    camera.cascades = 2;
    camera.shadowSize = 128;
    camera.shadowVP[0][12] = 3; // Only the near cascade covers the receiver.
    if (red() != 0) return false;
    camera.softness = .05f;
    camera.viewDepth[3] = 3.5f;
    const int transition = red();
    if (transition < 125 || transition > 145) return false;
    // A close-up map decides alone where it is in full use, and by its weight while it fades.
    camera.viewDepth[3] = 0;
    camera.cascades = 3;
    camera.closeUp[1] = .1f;
    camera.closeUp[2] = 10;
    camera.shadowVP[1][12] = 3; // only the close-up sees the caster
    camera.closeUp[0] = 1;
    if (red() != 0) return false;
    camera.closeUp[0] = 0;
    if (red() < 240) return false;
    camera.closeUp[0] = .5f;
    if (const int half = red(); half < 125 || half > 200) return false;
    camera.shadowVP[1][12] = 0;
    camera.cascades = 2;
    camera.shadowVP[0][12] = 0;
    camera.viewDepth[3] = 10;
    if (red() < 240) return false;
    camera.viewDepth[3] = 0;
    frame.shadowIndices.clear();
    if (red() < 240) return false;

    camera.cascades = 0;
    camera.sun[0] = 0;
    camera.lightCount = 1;
    auto &light = camera.lights[0];
    light.positionRange[2] = 1.25f;
    light.positionRange[3] = 2;
    light.colorIntensity[0] = light.colorIntensity[3] = 1;
    light.directionOuter[3] = -2;
    const int point = red();
    if (point < 60 || point > 67) return false;
    light.directionOuter[3] = .8f;
    light.cone[0] = .95f;
    light.directionOuter[2] = 1;
    if (red() != 0) return false;
    light.directionOuter[2] = -1;
    return red() == point;
}

static bool checkMaterials(ViewportFrame frame)
{
    auto &camera = frame.camera;
    camera.eyeSpacing[3] = 0;
    for (int c = 0; c < 3; ++c)
    {
        camera.sun[c] = 0;
        camera.ambient[c] = 1;
    }
    for (auto &v : frame.vertices)
    {
        v.normal[2] = 1;
        v.color[0] = v.color[1] = v.color[2] = 1;
        v.uv[0] = v.position[0] * .5f + .5f;
        v.uv[1] = v.position[1] * .5f + .5f;
    }
    auto image = [](const uint8_t *rgba, unsigned width = 1) {
        ImageSettings settings;
        settings.filter = Filter::Point;
        return uploadMaterialImage(editorDevice(), width, 1, rgba, settings);
    };
    const uint8_t stripe[] = {255,0,0,255, 0,255,0,0, 0,255,0,255};
    const uint8_t blue[] = {0,0,255,255};
    const uint8_t black[] = {0,0,0,255};
    frame.materials.resize(2);
    frame.materials[0][0] = image(blue);
    frame.materials[1][0] = image(stripe, 3);
    frame.indices = {3,4,5,0,1,2};
    frame.opaqueParts = {{0,3,true,0}};
    frame.alpha = {{3,3,false,1}};
    std::vector<unsigned char> pixels(64 * 64 * 4);
    auto render = [&]() {
        auto view = drawViewport(true,64,64,frame);
        return view && captureEditor(nullptr,view,64,64,pixels.data());
    };
    auto at = [&](int x, int c) { return pixels[(30 * 64 + x) * 4 + c]; };
    if (!frame.materials[1][0]->translucent || !render() || at(20,0)<210 || at(32,2)<210 ||
        at(44,1)<210 || pickViewport(32,33)!=23 || pickViewport(20,33)!=17) return false;
    // Blended materials cull as with OpenGL. The triangle faces the eye.
    using Cull = ViewportFrame::Cull;
    for (const bool depth : {false, true})
        for (const auto cull : {Cull::Back, Cull::Front})
        {
            frame.alpha = {{3,3,depth,1,cull}};
            if (!render() || (at(20,0) > 210) != (cull == Cull::Back) || (at(20,2) > 210) != (cull == Cull::Front)) return false;
        }
    frame.alpha = {{3,3,false,1}};

    // Replacing a slot must leave no stale bindings in the next frame.
    frame.alpha.front().depthWrite = true;
    frame.materials[1][0] = image(black);
    frame.materials[1][5] = image(blue);
    for (auto &v : frame.vertices) v.emission[2] = 1;
    if (!render() || at(32,2)<210 || pickViewport(32,33)!=17) return false;
    frame.materials[1][5] = image(black);
    if (!render() || at(32,2)>2) return false;
    for (auto &v : frame.vertices) v.emission[2] = 0;
    camera.sun[0] = 1;
    frame.materials[1][2] = image(black);
    if (!render() || at(32,0)>2) return false;
    frame.materials[1][2].reset();
    if (!render() || at(32,0)<100) return false;
    const uint8_t tangent[] = {255,128,128,255};
    frame.materials[1][1] = image(tangent);
    for (auto &v : frame.vertices) v.normalScale = 1;
    if (!render() || at(32,0) >= 10) return false;

    // Select the blue channel of a packed roughness map. Both the roughness
    // and metallic textures must attenuate this white diffuse surface.
    frame.materials[1][0].reset();
    frame.materials[1][1].reset();
    frame.materials[1][2] = image(black);
    frame.materials[1][3] = image(blue);
    frame.materials[1][4] = image(black);
    camera.ambient[0] = 0;
    for (auto &v : frame.vertices)
    {
        v.normalScale = 0;
        v.surface[0] = v.surface[2] = 1;
    }
    if (!render()) return false;
    const int smooth = at(32, 0);
    for (auto &v : frame.vertices) v.surface[3] = 2;
    if (!render()) return false;
    const int rough = at(32, 0);
    const uint8_t red[] = {255, 0, 0, 255};
    frame.materials[1][4] = image(red);
    if (!render() || smooth <= rough + 5 || rough <= at(32, 0) + 5) return false;

    // Blue baked irradiance must replace ambient and exclude mixed lights.
    // Realtime lights still add red sun and green point lighting.
    for (auto &v : frame.vertices) v.baked[2] = v.baked[3] = 1;
    camera.sun[3] = 1;
    camera.lightCount = 1;
    auto &point = camera.lights[0];
    point = {};
    point.positionRange[2] = 3;
    point.directionOuter[3] = -1;
    point.colorIntensity[1] = point.colorIntensity[3] = 1;
    point.cone[1] = 1;
    if (!render() || at(32,0)>2 || at(32,1)>2 || at(32,2)<210) return false;
    camera.sun[3] = point.cone[1] = 0;
    if (!render() || at(32,0)<100 || at(32,1)<100 || pickViewport(32,33)!=17) return false;
    camera.sun[3] = point.cone[1] = 1;
    for (auto &v : frame.vertices) v.baked[3] = 0;
    if (!render() || at(32,0)<100 || at(32,1)<100) return false;

    // An authored surface and its replacement must retain selection and
    // must not leave a stale material pipeline in the other camera.
    for (auto &v : frame.vertices) v.object[3] = 1;
    frame.surfaces = {"return vec4f(0.,0.,1.,1.);"};
    if (!render() || at(32,2)<250 || at(32,0)>2 || pickViewport(32,33)!=17) return false;
    frame.surfaces[0] = "return vec4f(1.,0.,0.,1.);";
    if (!render() || at(32,0)<250 || at(32,2)>2) return false;

    frame.surfaces[0] += "\n// CANIS_VERTEX_STAGE\nreturn Pose(p+vec3f(3,0,0),normal);";
    if (!render() || pickViewport(32,33)!=0) return false;
    frame.surfaces[0] = "return vec4f(1.,0.,0.,1.);";
    // A blue texture moves both triangles outside the viewport. A black
    // replacement restores them, including the material-bound shadow pass.
    frame.surfaces[0] += "\n// CANIS_VERTEX_STAGE\nreturn Pose(p+vec3f(3.*sgVertexSample(0u,vertexUV).b,0,0),normal);";
    const auto savedMaps = frame.materials;
    frame.materials[0][0] = frame.materials[1][0] = image(blue);
    const auto oldLayers = camera.cascades, oldSize = camera.shadowSize;
    camera.cascades = 1;
    camera.shadowSize = 64;
    frame.shadowParts = {{0,3,true,0}};
    frame.shadowIndices = {3,4,5};
    if (!render() || pickViewport(32,33)!=0) return false;
    frame.materials[0][0] = frame.materials[1][0] = image(black);
    if (!render() || pickViewport(32,33)!=17) return false;
    frame.materials = savedMaps;
    camera.cascades = oldLayers;
    camera.shadowSize = oldSize;
    frame.shadowIndices.clear();
    frame.shadowParts.clear();
    frame.surfaces[0] = "return vec4f(1.,0.,0.,1.);";
    // Front triangle reads the red opaque triangle in the same frame.
    for (size_t i=0; i<3; ++i) frame.vertices[i].object[3] = 2;
    camera.viewport[0] = camera.viewport[1] = 64;
    camera.inverseProjection[0] = camera.inverseProjection[5] = camera.inverseProjection[15] = 1;
    camera.inverseProjection[10] = -1;
    frame.surfaces.push_back("return vec4f(0.,sgSceneColor(vec2f(.5)).r,sgSceneDepthDifference(v.clip),1.);");
    if (!render() || at(32,1)<250 || at(32,2)<10 || pickViewport(32,33)!=17) return false;
    // An isolated graph tile has no opaque geometry. Its scene reader
    // must still be visible when ImGui composites it over a checkerboard.
    const auto oldClear = frame.clear;
    frame.clear = {1,0,0,0};
    frame.opaqueParts.clear();
    if (!render() || at(32,1)<250 || at(32,0)>2) return false;
    frame.opaqueParts = {{0,3,true,0}};
    frame.clear = oldClear;
    // Kept from an earlier frame but worn by nothing, the scene reader must leave the picture alone.
    for (auto &v : frame.vertices) v.object[3] = 1;
    frame.surfaceUsed = {1, 0};
    if (!render() || at(32,0)<250 || at(32,1)>2) return false;
    frame.surfaceUsed.clear();
    frame.surfaces.pop_back();

    // Fill both probe layers and all mips with contrasting half-float colors.
    std::vector<uint16_t> radiance;
    for (int side=64; side; side/=2)
        for (int layer=0; layer<2; ++layer)
            for (int i=0; i<6*side*side; ++i)
                radiance.insert(radiance.end(),{uint16_t(layer?0:0x3c00),uint16_t(layer?0x3c00:0),0,0x3c00});
    frame.probes=uploadProbes(editorDevice(),2,radiance.data());
    camera.probeInfo[0]=camera.probeInfo[2]=1;
    auto &probe=camera.probes[0];
    probe.params[0]=probe.params[2]=1;
    probe.extent[0]=probe.extent[1]=probe.extent[2]=5;
    frame.surfaces[0]="return vec4f(CanisProbeLighting(v.world,vec3f(0,0,1),vec3f(0,0,1),vec3f(0),.5,vec3f(1),0.),1.);";
    if (!render() || at(32,0)<250 || at(32,1)>2) return false;
    camera.probeInfo[3]=.5f;
    if (!render() || std::abs(int(at(32,0))-128)>2 || std::abs(int(at(32,1))-128)>2) return false;
    probe.position[0]=20;
    if (!render() || at(32,0)>2 || at(32,1)>2) return false;

    auto view=drawViewport(true,64,64,frame);
    std::vector<Sprite> quad;
    for (auto x : {1.f,-1.f})
        for (auto y : {x,-x})
            quad.push_back({{x,y,0,1},{1,1,1,1},{.5f,.5f},1});
    drawEditorSprites(true,quad,{6},{image(red)},false);
    return captureEditor(nullptr,view,64,64,pixels.data()) && at(32,0)>250 && at(32,1)>250;
}

// A constant ray selects one cube face without relying on the camera UI.
static bool checkSky(ViewportFrame frame)
{
    frame.camera.eyeSpacing[3] = 0;
    uint8_t faces[24]{};
    for (int i = 0; i < 6; ++i)
    {
        faces[i*4] = uint8_t(30 + i*35);
        faces[i*4+3] = 255;
    }
    frame.sky = uploadSky(editorDevice(), 1, faces);
    frame.camera.skyMix[0] = 1;
    std::vector<unsigned char> pixels(64 * 64 * 4);
    auto render = [&]() {
        const auto view = drawViewport(true, 64, 64, frame);
        return view && captureEditor(nullptr, view, 64, 64, pixels.data()) &&
               pickViewport(1,1) == 0 && pickViewport(32,32) == 17;
    };
    for (int i = 0; i < 6; ++i)
    {
        auto &ray = frame.camera.skyRay[12+i/2];
        ray = i%2 ? -1.f : 1.f;
        if (!render() || std::abs(int(pixels[0])-faces[4*i]) > 2) return false;
        ray = 0;
    }
    frame.camera.skyRay[12] = 1;
    frame.camera.skyMix[0] = 0;
    frame.camera.skyMix[1] = 1;
    frame.camera.skyMix[2] = .5f;
    faces[0] = 255;
    frame.targetSky = uploadSky(editorDevice(), 1, faces);
    // Half the radiance of white maps to approximately 186 in display space.
    if (!render() || pixels[0] < 184 || pixels[0] > 188) return false;
    std::vector<uint8_t> volume(64*64*64*2, 255);
    frame.cloudNoise = volume.data();
    frame.camera.skyRay[12] = 0;
    frame.camera.skyRay[13] = 1;
    frame.camera.skyMix[3] = 16;
    frame.camera.cloudMin[0] = frame.camera.cloudMin[2] = -100;
    frame.camera.cloudMin[1] = 1;
    frame.camera.cloudMin[3] = .01f;
    frame.camera.cloudMax[0] = frame.camera.cloudMax[2] = 100;
    frame.camera.cloudMax[1] = 60;
    frame.camera.cloudMax[3] = .2f;
    frame.camera.cloudWind[2] = frame.camera.cloudWind[3] = 1;
    frame.camera.ambient[1] = 1;
    return render() && pixels[1] > 50 && pixels[0] < 60;
}

// Test the actual HDR Scene/Play attachments with post-processing toggled.
// A particle behind the selected triangle must not paint over it or its ID.
static bool checkLiveParticles(ViewportFrame frame)
{
    EditorViewport viewport;
    frame.particleShader = CANIS_PARTICLE_SHADER;
    frame.camera.eyeSpacing[3] = 0;
    float z = -.8f;
    frame.renderParticles = [&](Renderer &gpu) {
        Renderer::ParticleStage stage{};
        stage.room[3] = 1;
        for (int i = 0; i < 4; ++i) stage.vp[5*i] = stage.inverse[5*i] = 1;
        Renderer::ParticleVertex quad[3]{};
        for (int i = 0; i < 3; ++i)
        {
            auto &v = quad[i];
            v.position[0] = i == 2 ? 0.f : i == 0 ? -.5f : .5f;
            v.position[1] = i == 2 ? .5f : -.5f;
            v.position[2] = z;
            v.tint[1] = v.tint[3] = 1;
            v.softness = -2;
        }
        std::vector<uint8_t> atlas(64*64*4, 255);
        gpu.drawParticles(stage.vp, quad, 3, 3, atlas.data(), uint32_t(atlas.size()), true, &stage);
    };
    for (unsigned size : {64u, 97u})
    {
        for (int i=0; i<3; ++i)
        {
            z = i == 1 ? .8f : -.8f;
            if (i == 2) frame.effects = {{Renderer::Effect::Correction}};
            else frame.effects.clear();
            auto view = viewport.draw(editorDevice(), size, size, frame);
            std::vector<uint8_t> pixels(64*64*4);
            if (!view || !captureEditor(nullptr,view,64,64,pixels.data()) || viewport.pick(size/2,size/2)!=17)
                return false;
            auto *pixel = &pixels[(32*64+32)*4];
            if ((pixel[1] > pixel[0]+60) != (i != 1)) return false;
        }
    }
    std::puts("Live HDR particles passed: atlas, occlusion, selection, post, resize");
    return true;
}

static bool checkTrails(ViewportFrame frame)
{
    frame.camera.eyeSpacing[3] = 0;
    frame.trailVertices = 3;
    for (unsigned i=0; i<3; ++i)
    {
        auto v = frame.vertices[i];
        v.color[0] = v.color[1] = 0;
        v.color[2] = 1;
        v.alpha = .75f;
        v.position[2] = -.8f;
        frame.vertices.push_back(v);
    }
    EditorViewport viewport;
    std::vector<uint8_t> pixels(64*64*4);
    for (int i=0;i<2;++i)
    {
        auto image = viewport.draw(editorDevice(),64,64,frame);
        if (!image || !captureEditor(nullptr,image,64,64,pixels.data()) || viewport.pick(32,32)!=17) return false;
        if ((pixels[(32*64+32)*4+2] > 165) != (i==0)) return false;
        for (auto j=frame.vertices.size()-3; j<frame.vertices.size(); ++j) frame.vertices[j].position[2]=.8f;
    }
    std::puts("Trail blend, depth and picking passed");
    return true;
}

static bool checkLayers(ViewportFrame frame)
{
    frame.camera.eyeSpacing[3] = 0;
    for (int c = 0; c < 3; ++c)
    {
        frame.camera.sun[c] = 0;
        frame.camera.ambient[c] = 1;
    }
    std::vector<unsigned char> pixels(64 * 64 * 4);
    auto render = [&](uint32_t expected) {
        auto view = drawViewport(true, 64, 64, frame);
        return view && pickViewport(32, 32) == expected &&
               captureEditor(nullptr, view, 64, 64, pixels.data());
    };
    for (auto &v : frame.vertices)
    {
        bool front = v.id == 17;
        v.color[0] = front ? 1.f : 0.f;
        v.color[1] = 0;
        v.color[2] = front ? 0.f : 1.f;
        v.alpha = front ? .5f : 1.f;
    }
    frame.indices = {3, 4, 5, 0, 1, 2};
    frame.alpha = {{3, 3, false}};
    const auto *center = pixels.data() + (32 * 64 + 32) * 4;
    if (!render(17) || center[0] < 125 || center[0] > 130 || center[1] > 2 ||
        center[2] < 125 || center[2] > 130)
        return false;
    for (int i = 0; i < 3; ++i)
        frame.vertices[i].alpha = 0;
    if (!render(23) || center[2] < 250)
        return false;

    // The same line behind a mesh is visible only in the overlay pass.
    frame.vertices.push_back({{-1, -.015625f, .8f}, {0, 1, 0}, 0});
    frame.vertices.push_back({{1, -.015625f, .8f}, {0, 1, 0}, 0});
    auto greenLine = [&]() {
        for (int y = 30; y <= 33; ++y)
            if (pixels[(y * 64 + 32) * 4 + 1] > 240)
                return true;
        return false;
    };
    frame.overlayVertices = 2;
    if (!render(23) || !greenLine())
        return false;
    frame.overlayVertices = 0;
    frame.depthLineVertices = 2;
    if (!render(23) || greenLine())
        return false;

    frame.depthLineVertices = 0;
    for (int i = 0; i < 3; ++i)
        frame.vertices[i].alpha = .5f;
    frame.indices = {0, 1, 2, 3, 4, 5};
    frame.alpha = {{0, 3, true}, {3, 3, false}};
    if (!render(17))
        return false;
    frame = {};
    frame.clear = {0, 0, 0, 1};
    return render(0) && !center[0] && !center[1] && !center[2];
}

// A blended triangle and a particle, half before a far sea and half before the sky. The haze pass runs before
// them, so both halves are alike, and the triangle has the haze of its own distance.
static bool checkBlendedHaze(ViewportFrame frame)
{
    constexpr float fog[] = {.6f, .7f, .8f};
    frame.clear = {fog[0], fog[1], fog[2], 1};
    frame.camera.eyeSpacing[3] = 0;
    for (int c = 0; c < 3; ++c) frame.camera.sun[c] = 0, frame.camera.ambient[c] = 1;
    frame.vertices.clear();
    for (int i = 0; i < 3; ++i) // the sea
        frame.vertices.push_back({{i == 1 ? 3.f : 0.f, i == 2 ? 3.f : -1.f, .25f}, {fog[0], fog[1], fog[2]}, 23});
    for (int i = 0; i < 3; ++i)
        frame.vertices.push_back({{i == 2 ? 0.f : i ? .8f : -.8f, i == 2 ? .8f : -.8f, -.25f}, {.9f, .2f, .1f}, 17, .5f});
    frame.indices = {0, 1, 2, 3, 4, 5};
    frame.alpha = {{3, 3, false}};
    Renderer::PostPass haze{Renderer::Effect::Fog}, copy{Renderer::Effect::Custom, {}, "return color;"};
    const float terms[] = {1, .2f, 1000, .001f};
    for (int i = 0; i < 4; ++i) haze.settings.fog[i] = frame.camera.fog[i] = terms[i];
    for (int i = 0; i < 4; ++i) haze.settings.colorOpacity[i] = frame.camera.fogColor[i] = i < 3 ? fog[i] : .9f;
    haze.settings.blur[2] = haze.settings.blur[3] = 0;
    haze.settings.fog[0] = 0, haze.settings.fog[1] = 4; // so that the sea cannot be missed
    frame.particleShader = CANIS_PARTICLE_SHADER;
    const auto particle = [](Renderer &gpu) {
        Renderer::ParticleStage stage{};
        stage.room[3] = 1;
        for (int i = 0; i < 4; ++i) stage.vp[5*i] = stage.inverse[5*i] = 1;
        Renderer::ParticleVertex quad[3]{};
        for (int i = 0; i < 3; ++i)
        {
            auto &v = quad[i];
            v.position[0] = i == 2 ? 0.f : i ? .5f : -.5f;
            v.position[1] = i == 2 ? .5f : -.5f;
            v.position[2] = -.8f;
            v.tint[1] = v.tint[3] = 1;
            v.softness = -2;
        }
        std::vector<uint8_t> atlas(64*64*4, 255);
        gpu.drawParticles(stage.vp, quad, 3, 3, atlas.data(), uint32_t(atlas.size()), true, &stage);
    };
    std::vector<uint8_t> pixels(64*64*4);
    for (const bool particles : {false, true})
        for (const auto &[effects, before] : std::vector<std::pair<std::vector<Renderer::PostPass>, size_t>>{
                 {{haze}, 1}, {{haze, copy}, 1}, {{copy, haze, copy}, 2}, {{copy, haze}, 2}, {{haze, copy}, 0}})
        {
            EditorViewport viewport;
            frame.effects = effects;
            frame.effectsBeforeBlending = before;
            frame.renderParticles = particles ? std::function<void(Renderer &)>(particle) : nullptr;
            const auto view = viewport.draw(editorDevice(), 64, 64, frame);
            if (!view || !captureEditor(nullptr, view, 64, 64, pixels.data()) || viewport.pick(28, 34) != 17) return false;
            const auto *sky = &pixels[(34*64+27)*4], *sea = &pixels[(34*64+36)*4];
            int apart = 0;
            for (int c = 0; c < 3; ++c) apart = std::max(apart, std::abs(sky[c]-sea[c]));
            if (!before ? apart < 40 : apart > 1) return false; // with the haze last, the sea shows through
            if (!before || particles) continue;
            const float hidden = 1-std::exp(-.2f*2.25f);
            for (int c = 0; c < 3; ++c)
            {
                const float own[] = {.9f, .2f, .1f};
                if (std::abs(sky[c]/255.f - .5f*(fog[c]+own[c]*(1-hidden)+fog[c]*hidden)) > .012f) return false;
            }
        }
    std::puts("Blended haze passed: own distance, sky, sea, every place in the chain");
    return true;
}

int main(int, char **)
{
    if (!SDL_Init(SDL_INIT_VIDEO))
        return 1;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE;
#ifdef __APPLE__
    flags |= SDL_WINDOW_METAL;
#endif
    auto *window = SDL_CreateWindow("Canis WebGPU editor test", 960, 600, flags);
    if (!window)
        return 2;
    ImGui::CreateContext();
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    if (!ImGui_ImplSDL3_InitForOther(window) || !startEditor(window))
        return 3;
    ViewportFrame frame;
    frame.clear = {.07, .09, .12, 1};
    for (int k = 0; k < 4; ++k)
        frame.camera.vp[5 * k] = 1;
    for (int k = 0; k < 4; ++k)
        frame.inverseProjection[k * 5] = frame.inverseView[k * 5] = 1;
    frame.camera.eyeSpacing[2] = 3;
    frame.camera.eyeSpacing[3] = 1;
    frame.camera.light[2] = -1;
    frame.camera.sun[0] = frame.camera.sun[1] = frame.camera.sun[2] = 1;
    // Draw the far triangle last. The depth buffer must preserve the nearer ID.
    for (uint32_t id : {17u, 23u})
    {
        float z = id == 17 ? -.25f : .25f;
        frame.vertices.push_back({{-.8f, -.8f, z}, {1, 0, 0}, id});
        frame.vertices.push_back({{.8f, -.8f, z}, {0, 1, 0}, id});
        frame.vertices.push_back({{0, .8f, z}, {0, 0, 1}, id});
    }
    frame.indices = {0, 1, 2, 3, 4, 5};
    {
        EditorViewport preview;
        auto test = frame;
        test.effects = {{Renderer::Effect::Custom, {}, "return vec4f(1.,0.,0.,1.);"},
                        {Renderer::Effect::Custom, {}, "return vec4f(1.-color.rgb,color.a);"}};
        if (!preview.draw(editorDevice(), 37, 23, test)) return 40;
        auto pixels = preview.readRadiance();
        if (pixels.empty() || pixels[0] != 0 || pixels[1] != 0x3c00 || pixels[2] != 0x3c00) return 41;
        test.effects[0].body = "return vec4f(0.,1.,0.,1.);";
        if (!preview.draw(editorDevice(), 37, 23, test)) return 42;
        pixels = preview.readRadiance();
        if (pixels.empty() || pixels[0] != 0x3c00 || pixels[1] != 0 || pixels[2] != 0x3c00) return 43;
        // Editing a body may briefly produce invalid WGSL. Reject it once,
        // then let the same viewport recover as soon as the source changes.
        test.effects[0].body = "return undefinedColor;";
        if (preview.draw(editorDevice(), 37, 23, test)) return 44;
        if (preview.draw(editorDevice(), 37, 23, test)) return 45;
        test.effects[0].body = "return vec4f(0.,0.,1.,1.);";
        if (!preview.draw(editorDevice(), 37, 23, test)) return 46;
        pixels = preview.readRadiance();
        if (pixels.empty() || pixels[0] != 0x3c00 || pixels[1] != 0x3c00 || pixels[2] != 0) return 47;
    }
    if (!checkBlendedHaze(frame)) return 48;
    const bool windows = io.BackendFlags & ImGuiBackendFlags_PlatformHasViewports;
    if (windows)
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    int presented = 0;
    SDL_WindowID detachedID = 0;
    bool resized = false, merged = false;
    uint64_t thumbnail = 0;
    for (int i = 0; i < 120; ++i)
    {
        if (i == 40)
            SDL_SetWindowSize(window, 1160, 700);
        if (i == 80)
            SDL_SetWindowSize(window, 880, 540);
        SDL_Event event;
        while (SDL_PollEvent(&event))
            ImGui_ImplSDL3_ProcessEvent(&event);
        editorFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGui::DockSpaceOverViewport();
        auto *main = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos({main->Pos.x + 16, main->Pos.y + 16});
        ImGui::SetNextWindowViewport(main->ID);
        ImGui::SetNextWindowSize({510, 440});
        ImGui::Begin("Scene");
        ImGui::Text("WebGPU  /  Frame %d", i);
        unsigned n = i < 60 ? 128 : 256;
        std::vector<uint32_t> image(n * n);
        for (unsigned y = 0; y < n; y++)
            for (unsigned x = 0; x < n; x++)
                image[y * n + x] = 0xffa00000u | (((x + i) % 256) << 8) | y;
        if (i == 10 || i == 60)
            frame.effects = Renderer::studyPasses();
        if (i == 40)
            frame.effects.clear();
        if (i == 90)
            frame.effects = {{Renderer::Effect::Correction}};
        frame.camera.light[3] = i >= 60;
        auto scene = drawViewport(true, n, n, frame);
        auto game = drawViewport(false, 96, 64, frame);
        if (!scene || !game || scene == game ||
            (i % 30 == 0 && (pickViewport(n / 2, n / 2) != 17 || pickViewport(1, 1) || pickViewport(n, n))))
            return 5;
        ImGui::Image(ImTextureRef(scene), {450, 330});
        ImGui::End();
        // Detach, resize, return to the main viewport, then exit with a child live.
        const bool detached = windows && ((i >= 10 && i < 60) || i >= 100);
        ImGuiWindowClass inspector;
        if (detached)
            inspector.ViewportFlagsOverrideSet = ImGuiViewportFlags_NoAutoMerge;
        else
            ImGui::SetNextWindowViewport(main->ID);
        ImGui::SetNextWindowClass(&inspector);
        ImGui::SetNextWindowPos({main->Pos.x + 540, main->Pos.y + 16});
        ImGui::SetNextWindowSize({i >= 32 ? 320.f : 300.f, 440});
        ImGui::Begin("Inspector");
        ImGui::TextUnformatted(io.BackendRendererName);
        ImGui::ProgressBar(float(i) / 120);
        ImGui::Image(ImTextureRef(game), {180, 120});
        // A catalog eviction can happen after Image() but before presentation.
        if (!thumbnail)
            thumbnail = createEditorImage(n, n, image.data());
        ImGui::Image(ImTextureRef(thumbnail), {96, 96});
        if (i % 10 == 9)
        {
            releaseEditorImage(thumbnail);
            thumbnail = 0;
        }
        ImGui::End();
        ImGui::Render();
        if (i == 30 || i == 90)
        {
            // A nonaligned width catches padded GPU rows. Use a known opaque
            // image to verify channel order and bottom-up conversion.
            const uint32_t sample[] = {0xff0000ffu, 0xff0000ffu, 0xffff0000u, 0xffff0000u};
            auto tile = createEditorImage(2, 2, sample);
            std::vector<unsigned char> pixels(127 * 93 * 4);
            if (!captureEditor(nullptr, tile, 127, 93, pixels.data()) || pixels[2] < 250 ||
                pixels[0] > 5 || pixels[92 * 127 * 4] < 250) return 6;
            releaseEditorImage(tile);
            if (!captureEditor(ImGui::GetDrawData(), 0, 127, 93, pixels.data())) return 7;
        }
        if (presentEditor(ImGui::GetDrawData()))
            ++presented;
        if (windows)
        {
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            auto &viewports = ImGui::GetPlatformIO().Viewports;
            if (i == 25 || i == 50 || i == 115)
            {
                if (viewports.Size != 2 || !viewports[1]->RendererUserData) return 13;
                detachedID = SDL_WindowID(reinterpret_cast<uintptr_t>(viewports[1]->PlatformHandle));
                auto *child = SDL_GetWindowFromID(detachedID);
                if (!child || child == window || (SDL_GetWindowFlags(child) & SDL_WINDOW_OPENGL)) return 14;
                int w, h;
                if (i == 50 && SDL_GetWindowSize(child, &w, &h) && w == 320) resized = true;
            }
            if (i == 85)
                merged = viewports.Size == 1 && detachedID && !SDL_GetWindowFromID(detachedID);
        }
        if (i == 1 && !checkLayers(frame))
            return 8;
        if (i == 2 && !checkLighting(frame))
            return 9;
        if (i == 3 && !checkMaterials(frame))
            return 10;
        if (i == 5 && !checkLiveParticles(frame)) return 47;
        if (i == 6 && !checkTrails(frame)) return 48;
        if (i == 4 && !checkSky(frame))
            return 11;
    }
    std::printf("WebGPU editor presented=%d resizes=2 GLcontext=%d\n", presented,
                SDL_GL_GetCurrentContext() != nullptr);
    bool ok = presented >= 110 && !SDL_GL_GetCurrentContext();
    std::printf("Detached frames=%u resized=%d merged=%d supported=%d\n",
                detachedEditorFrames(), resized, merged, windows);
    if (windows) ok = ok && detachedEditorFrames() >= 50 && resized && merged;
    stopEditor();
    if (windows && SDL_GetWindowFromID(detachedID)) ok = false;
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return ok ? 0 : 4;
}
