#pragma once

#include <Canis/DistanceHaze.hpp>
#include <Canis/Math.hpp>

namespace Canis
{
    class PostProcessAsset;
    class Scene;

    struct RenderTarget
    {
        unsigned int framebuffer = 0;
        unsigned int colorTexture = 0;
        unsigned int depthTexture = 0;
        int width = 0;
        int height = 0;
    };

    struct PostProcessEnvironment
    {
        Vector3 directionalLightDirection = Vector3(0, -1, 0);
        float simulationTime = 0.0f;
        int firstPass = 0; // passes before this one ran while the scene was drawn
    };

    struct PostProcessResult
    {
        unsigned int framebuffer = 0;
        unsigned int colorTexture = 0;
    };

    void EnsureRenderTarget(RenderTarget &_target, int _width, int _height);
    void DestroyRenderTarget(RenderTarget &_target);

    PostProcessResult ApplyPostProcessChain(
        const PostProcessAsset *_asset,
        unsigned int _sourceFramebuffer,
        unsigned int _sourceColorTexture,
        unsigned int _sourceDepthTexture,
        int _width,
        int _height,
        const Matrix4 &_projection,
        RenderTarget *_outputTarget = nullptr,
        const Matrix4 &_view = Matrix4(1.0f),
        const PostProcessEnvironment &_environment = {});

    const PostProcessAsset *ScenePostProcess(const Scene &_scene); // null without one

    // Blended things write no depth, so the distance fog pass would haze them by what lies behind them.
    // This runs the chain up to and with that pass on the bound framebuffer, before they are drawn, and tells
    // how to haze them. Returns the first pass that is left, or 0 when nothing ran: no such pass, or bloom
    // comes before it and would miss them. The sizes are those of the picture the rest will work on.
    int ApplyPostProcessBeforeBlending(const PostProcessAsset &_asset, const Matrix4 &_projection, const Matrix4 &_view,
        const PostProcessEnvironment &_environment, int _finalWidth, int _finalHeight, DistanceHaze &_haze);

    void BlitFramebuffer(unsigned int _sourceFramebuffer, int _sourceWidth, int _sourceHeight, unsigned int _destinationFramebuffer, int _destinationWidth, int _destinationHeight);
} // namespace Canis
