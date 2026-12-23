#pragma once

#include <string>
#include <yaml-cpp/yaml.h>

namespace Canis::AssetManager
{
    // Consume the parsed dependency once. Decoding may modify its YAML nodes.
    YAML::Node LoadPrefabDocument(const std::string& path);
}
