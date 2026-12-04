#pragma once

namespace Canis
{
inline constexpr const char* ShadowSamplingGLSL = R"GLSL(
float CanisSampleDirectionalShadow(sampler2D shadowMap, vec3 uvDepth, float bias)
{
    vec2 texelSize = 1.0 / vec2(textureSize(shadowMap, 0));
#ifdef GL_ES
    // Estimate how receiver depth changes with shadow-map UV. Each tap
    // compares against the receiver plane at the nearest texel center.
    vec3 dx = dFdx(uvDepth);
    vec3 dy = dFdy(uvDepth);
    float determinant = dx.x * dy.y - dx.y * dy.x;
    vec2 depthSlope = vec2(0.0);
    if (abs(determinant) > 1e-10)
    {
        depthSlope = vec2(dx.z * dy.y - dy.z * dx.y, dx.x * dy.z - dy.x * dx.z) / determinant;
        depthSlope = clamp(depthSlope, vec2(-1.0), vec2(1.0));
    }
#endif
    float shadow = 0.0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            vec2 sampleUV = uvDepth.xy + vec2(float(x), float(y)) * texelSize;
            float receiverDepth = uvDepth.z;
#ifdef GL_ES
            sampleUV = (floor(sampleUV / texelSize) + 0.5) * texelSize;
            receiverDepth += dot(depthSlope, sampleUV - uvDepth.xy);
#endif
            float shadowDepth = texture(shadowMap, sampleUV).r;
            shadow += (receiverDepth - bias > shadowDepth) ? 1.0 : 0.0;
        }
    }
    return shadow / 9.0;
}
)GLSL";
}
