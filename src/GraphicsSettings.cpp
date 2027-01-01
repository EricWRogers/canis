#include <Canis/GraphicsSettings.hpp>
#include <cstdlib>
namespace Canis
{
GraphicsSettings& GetGraphicsSettings()
{
    static GraphicsSettings settings = [] {
        GraphicsSettings defaults;
        if (const char* value = std::getenv("CANIS_SHADOW_CASCADES"))
            defaults.shadowCascades = std::clamp(std::atoi(value), 1, 2);
        if (const char* value = std::getenv("CANIS_ANTI_ALIASING"))
            defaults.antiAliasing = std::atoi(value);
        if (const char* value = std::getenv("CANIS_SHADOW_SOFTNESS"))
            defaults.shadowSoftness = std::strtof(value, nullptr);
        return defaults;
    }();
    return settings;
}
}
