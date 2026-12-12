#pragma once
namespace Canis
{
// Match the renderer's light budget in generated and handwritten shaders.
#define CANIS_RUNTIME_LIGHT_LIMIT 32
#define CANIS_LIGHT_LIMIT_TEXT(value) #value
#define CANIS_EXPAND_LIGHT_LIMIT(value) CANIS_LIGHT_LIMIT_TEXT(value)
inline constexpr int MaxRuntimePointLights = CANIS_RUNTIME_LIGHT_LIMIT;

// Shared by lit material shaders. Baked lights never enter the runtime arrays.
inline constexpr const char* DirectLightingGLSL = "\n#define CANIS_MAX_POINT_LIGHTS " CANIS_EXPAND_LIGHT_LIMIT(CANIS_RUNTIME_LIGHT_LIMIT) "\n" R"GLSL(
uniform bool canisDirectCapture;
uniform int directionalLightMode;
uniform int pointLightModes[CANIS_MAX_POINT_LIGHTS];
uniform vec3 pointLightDirections[CANIS_MAX_POINT_LIGHTS];
uniform vec2 pointLightCones[CANIS_MAX_POINT_LIGHTS];
bool CanisDirectLightVisible(int mode, bool bakedSurface)
{
    if (mode == 2 || (mode == 0 && canisDirectCapture)) return false;
    return mode == 0 || !bakedSurface;
}
float CanisLightAttenuation(int index, vec3 toLight, bool bakedSurface)
{
    if (!CanisDirectLightVisible(pointLightModes[index], bakedSurface)) return 0.0;
    // A negative outer cosine identifies an omnidirectional point light.
    vec2 cone = pointLightCones[index];
    if (cone.y < 0.0) return 1.0;
    float angle = dot(pointLightDirections[index], -normalize(toLight));
    return smoothstep(cone.y, max(cone.y + 0.0001, cone.x), angle);
}
)GLSL";
#undef CANIS_EXPAND_LIGHT_LIMIT
#undef CANIS_LIGHT_LIMIT_TEXT
#undef CANIS_RUNTIME_LIGHT_LIMIT
}
