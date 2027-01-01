#pragma once

namespace Canis
{
inline constexpr const char* ShadowSamplingGLSL =
#ifdef __APPLE__
"\n#define CANIS_FEW_TEXTURES\n" // sixteen samplers at most
#endif
R"GLSL(
uniform sampler2D canisNearShadowMap;
uniform mat4 canisNearShadowFromFar;
uniform vec4 canisShadowViewDepth;
// Near blend start/end and distance fade start/end. An end of zero disables that feature.
uniform vec4 canisShadowRanges;
// World units per texel and light-space depth span, for the far and near maps.
uniform vec4 canisShadowScale;
uniform float canisShadowSoftness;
// People close to the camera have a map of their own: its weight, world units per texel and depth span.
#if defined(GL_ES) || defined(CANIS_FEW_TEXTURES)
const vec3 canisCloseShadow = vec3(0.0);
const mat4 canisCloseShadowFromFar = mat4(1.0);
#define canisCloseShadowMap canisNearShadowMap
#else
uniform sampler2D canisCloseShadowMap;
uniform mat4 canisCloseShadowFromFar;
uniform vec3 canisCloseShadow;
#endif

vec2 CanisShadowReceiverSlope(vec3 uvDepth)
{
    vec3 dx = dFdx(uvDepth);
    vec3 dy = dFdy(uvDepth);
    float determinant = dx.x * dy.y - dx.y * dy.x;
    // Compare gradient angles independently of their magnitude. Nearby
    // receivers can have tiny derivatives on a well-defined plane.
    if (abs(determinant) <= 0.0001 * length(dx.xy) * length(dy.xy))
        return vec2(0.0);
    return clamp(vec2(dx.z * dy.y - dy.z * dx.y, dx.x * dy.z - dy.x * dx.z) /
        determinant, vec2(-4.0), vec2(4.0));
}

vec3 CanisShadowWeights(float phase)
{
    float left = 0.5 - phase;
    float right = 0.5 + phase;
    return vec3(0.5 * left * left, 0.75 - phase * phase, 0.5 * right * right);
}

float CanisShadowDepthDelta(sampler2D shadowMap, vec3 receiver, vec2 slope,
                           vec2 texelSize, vec2 tap)
{
    vec2 uv = receiver.xy + tap * texelSize;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
        return -1.0;
    vec2 texelCenter = (floor(uv / texelSize) + 0.5) * texelSize;
    float receiverDepth = receiver.z + dot(slope, texelCenter - receiver.xy);
    return receiverDepth - texture(shadowMap, texelCenter).r;
}

float CanisFilterDirectionalShadow(sampler2D shadowMap, vec3 receiver, vec2 slope,
                                   float bias, vec2 worldScale)
{
    if (any(lessThan(receiver, vec3(0.0))) || any(greaterThanEqual(receiver, vec3(1.0))))
        return 0.0;

    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));
    float radius = 1.0;
    if (canisShadowSoftness > 0.0)
    {
        // Use a bounded search and a fixed number of comparisons for the optional
        // PCSS path. Orthographic depth makes receiver-blocker separation linear.
        float searchRadius = clamp(receiver.z * worldScale.y * canisShadowSoftness / worldScale.x, 1.0, 4.0);
        float blockerGap = 0.0;
        float blockerCount = 0.0;
        for (int i = 0; i < 5; ++i)
        {
            vec2 offset = i == 4 ? vec2(0.0) :
                vec2(i % 2 == 0 ? -1.0 : 1.0, i < 2 ? -1.0 : 1.0) * (0.7071 * searchRadius);
            float gap = CanisShadowDepthDelta(shadowMap, receiver, slope, texelSize, offset);
            if (gap > bias)
            {
                blockerGap += gap;
                blockerCount += 1.0;
            }
        }
        if (blockerCount > 0.0)
            radius = clamp(blockerGap / blockerCount * worldScale.y * canisShadowSoftness / worldScale.x, 1.0, 4.0);
    }

    float shadow = 0.0;
    if (radius == 1.0)
    {
        vec2 texelPosition = receiver.xy / texelSize;
        vec2 center = (floor(texelPosition) + 0.5) * texelSize;
        vec2 phase = fract(texelPosition) - 0.5;
        // Quadratic weights slide the filter across texel boundaries while
        // keeping the same nine depth comparisons.
        vec3 weightsX = CanisShadowWeights(phase.x);
        vec3 weightsY = CanisShadowWeights(phase.y);
        float centerDepth = receiver.z + dot(slope, center - receiver.xy) - bias;
        vec2 depthStep = slope * texelSize;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
            {
                vec2 tap = vec2(float(x), float(y));
                vec2 uv = center + tap * texelSize;
#ifdef GL_ES
                if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0))))
                    continue;
#endif
                if (centerDepth + dot(depthStep, tap) > texture(shadowMap, uv).r)
                    shadow += weightsX[x + 1] * weightsY[y + 1];
            }
        return shadow;
    }
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            vec2 offset = vec2(float(x), float(y)) * radius;
            shadow += CanisShadowDepthDelta(shadowMap, receiver, slope, texelSize, offset) > bias ? 1.0 : 0.0;
        }
    return shadow / 9.0;
}

float CanisSampleDirectionalShadow(sampler2D shadowMap, vec3 uvDepth, float bias)
{
    vec4 farClip = vec4(uvDepth * 2.0 - 1.0, 1.0);
    float viewDepth = dot(canisShadowViewDepth, farClip);
    bool useNear = canisShadowRanges.y > 0.0;
    vec3 nearCoordinates = vec3(0.0);
    vec2 farSlope = CanisShadowReceiverSlope(uvDepth);
    vec2 nearSlope = vec2(0.0);
    if (useNear)
    {
        // Both directional projections are orthographic, so the conversion is affine.
        nearCoordinates = (canisNearShadowFromFar * farClip).xyz * 0.5 + 0.5;
        nearSlope = CanisShadowReceiverSlope(nearCoordinates);
    }

    vec3 closeCoordinates = vec3(-1.0);
    vec2 closeSlope = vec2(0.0);
    if (canisCloseShadow.x > 0.0)
    {
        closeCoordinates = (canisCloseShadowFromFar * farClip).xyz * 0.5 + 0.5;
        // This map is narrow and deep. A triangle that the sun only grazes would reach through a whole neck.
        float steep = 4.0 * canisCloseShadow.y * float(textureSize(canisCloseShadowMap, 0).x) / canisCloseShadow.z;
        closeSlope = clamp(CanisShadowReceiverSlope(closeCoordinates), vec2(-steep), vec2(steep));
    }

    float fade = 1.0;
    if (canisShadowRanges.w > 0.0)
    {
        if (viewDepth >= canisShadowRanges.w)
            return 0.0;
        fade -= smoothstep(canisShadowRanges.z, canisShadowRanges.w, viewDepth);
    }

    // Skin asks for the most: a collarbone is smaller than a texel and would shade itself in blocks.
    float biasInTexels = 0.55 * clamp(bias / 0.0006, 1.0, 6.0);
    float closeShadow = 0.0;
    float closeWeight = 0.0;
    if (canisCloseShadow.x > 0.0 && closeCoordinates.z >= 0.0 && closeCoordinates.z < 1.0)
    {
        vec2 edge = min(closeCoordinates.xy, 1.0 - closeCoordinates.xy);
        closeWeight = canisCloseShadow.x * smoothstep(0.002, 0.06, min(edge.x, edge.y));
        if (closeWeight > 0.0)
        {
            // The sun is a disc, so the edge of a shadow is some millimetres wide. Skin shows that and takes four
            // filters side by side. Hair and cloth hide it, and one is enough for them.
            int filters = biasInTexels > 3.0 ? 4 : 1;
            vec2 a = filters == 1 ? vec2(0.0) : vec2(1.6, 0.6) / vec2(textureSize(canisCloseShadowMap, 0));
            for (int i = 0; i < filters; ++i)
            {
                closeShadow += 1.0 / float(filters) * CanisFilterDirectionalShadow(canisCloseShadowMap, closeCoordinates + vec3(a, dot(closeSlope, a)),
                    closeSlope, biasInTexels * canisCloseShadow.y / canisCloseShadow.z, canisCloseShadow.yz);
                a = vec2(-a.y, a.x);
            }
        }
        if (closeWeight >= 1.0)
            return closeShadow * fade;
    }
    // Keep one far-filter call site. Some drivers inline every nine-tap filter,
    // even on mutually exclusive branches of the cascade transition.
    float nearShadow = 0.0;
    float farWeight = 1.0;
    if (useNear && viewDepth < canisShadowRanges.y &&
        all(greaterThanEqual(nearCoordinates, vec3(0.0))) && all(lessThan(nearCoordinates, vec3(1.0))))
    {
        float nearBias = biasInTexels * canisShadowScale.z / canisShadowScale.w;
        nearShadow = CanisFilterDirectionalShadow(
            canisNearShadowMap, nearCoordinates, nearSlope, nearBias, canisShadowScale.zw);
        if (viewDepth <= canisShadowRanges.x)
            return mix(nearShadow, closeShadow, closeWeight) * fade;

        farWeight = smoothstep(canisShadowRanges.x, canisShadowRanges.y, viewDepth);
    }

    float farBias = canisShadowScale.x > 0.0 && canisShadowScale.y > 0.0
        ? biasInTexels * canisShadowScale.x / canisShadowScale.y : bias;
    float farShadow = CanisFilterDirectionalShadow(shadowMap, uvDepth, farSlope, farBias, canisShadowScale.xy);
    return mix(mix(nearShadow, farShadow, farWeight), closeShadow, closeWeight) * fade;
}
)GLSL";
}
