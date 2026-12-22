#pragma once
#include <Canis/AssetManager.hpp>
#include <Canis/IOManager.hpp>

namespace Canis::Browser
{
// Only the editor thread enters this scope, around a single synchronous draw.
// Newly created texture IDs belong exclusively to the temporary source asset.
struct PreviewResources
{
    inline static thread_local PreviewResources *active = nullptr;
    std::vector<std::string> textures;
    std::map<std::string, DecodedImage> decoded;
    std::string path;
    bool model;
    PreviewResources(const std::string &p, bool isModel) : path(p), model(isModel)
    {
        if (!AssetManager::Has(path)) active = this;
    }
    ~PreviewResources()
    {
        if (active != this) return;
        active = nullptr;
        int id = AssetManager::GetID(path);
        if (id >= 0)
        {
            if (model)
                AssetManager::FreeModel(id);
            else
            {
                auto &library = AssetManager::GetAssetLibrary();
                delete AssetManager::GetMaterial(id);
                library.assets.erase(id);
                library.assetPath.erase(path);
            }
        }
        for (auto &texture : textures) AssetManager::Free<TextureAsset>(texture);
    }
};
} // namespace Canis::Browser
