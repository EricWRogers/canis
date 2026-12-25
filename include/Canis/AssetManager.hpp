#pragma once
#include <string>
#include <map>
#include <filesystem>

#include <Canis/Asset.hpp>
#include <Canis/Debug.hpp>
#include <Canis/AssetHandle.hpp>

namespace YAML { class Node; }

namespace Canis
{
    namespace AssetManager
    {
        struct AssetLibrary
        {
            int nextId{0};
            std::map<int, void *> assets{};
            std::map<std::string, int> assetPath{};
            std::map<UUID, std::string> uuidAssetPath{};
            // assets is untyped and ID zero can belong to an unrelated resource.
            std::map<int, SpriteAnimationAsset*> spriteAnimations{};
        };

        AssetLibrary &GetAssetLibrary();

        void LoadMetadataParallel(const std::vector<std::string> &paths);
        size_t PreloadTexturesParallel(const std::vector<std::string> &paths);
        void PreloadReferencedTextures(const YAML::Node &root);

        bool Has(std::string _name);
        int LoadMetaFile(const std::string &_path);
        MetaFileAsset* GetMetaFile(const std::string &_path);
        MetaFileAsset* GetMetaFile(const int _metaID);

        template <typename T>
        T *Get(int id)
        {
            auto &assetLibrary = GetAssetLibrary();
            return (T *)assetLibrary.assets[id];
        }

        inline std::string GetPath(int _id)
        {
            auto &assetLibrary = GetAssetLibrary();

            for (const auto &[key, value] : assetLibrary.assetPath)
                if (value == _id)
                    return key;

            return std::string("Path was not found in AssetLibrary");
        }

        inline std::string GetPath(UUID _uuid)
        {
            auto &assetLibrary = GetAssetLibrary();

            if (assetLibrary.uuidAssetPath.contains(_uuid))
                return assetLibrary.uuidAssetPath[_uuid];

            /*for (const auto &[key, value] : assetLibrary.assetPath)
                if (value == _id)
                    return key;*/

            return std::string("Path was not found in AssetLibrary");
        }

        inline std::string ResolvePath(const SceneAssetHandle &_sceneAssetHandle)
        {
            if (_sceneAssetHandle.uuid != UUID(0))
            {
                const std::string resolvedPath = GetPath(_sceneAssetHandle.uuid);
                if (resolvedPath != "Path was not found in AssetLibrary")
                    return resolvedPath;

                // Fallback for UUID-only references that were not cached yet.
                std::error_code ec;
                if (std::filesystem::exists("assets", ec) && std::filesystem::is_directory("assets", ec))
                {
                    for (const auto& entry : std::filesystem::recursive_directory_iterator("assets", ec))
                    {
                        if (ec || !entry.is_regular_file())
                            continue;

                        if (entry.path().extension() == ".meta")
                            continue;

                        if (MetaFileAsset* meta = GetMetaFile(entry.path().generic_string()))
                        {
                            if (meta->uuid == _sceneAssetHandle.uuid)
                                return entry.path().generic_string();
                        }
                    }
                }
            }

            return _sceneAssetHandle.path;
        }

        inline std::string ResolvePath(const TextureAssetHandle &handle)
        {
            return ResolvePath(SceneAssetHandle{handle.uuid, handle.path});
        }

        inline std::string ResolvePath(const MaterialAssetHandle &handle)
        {
            return ResolvePath(SceneAssetHandle{handle.uuid, handle.path});
        }

        inline std::string ResolvePath(const ModelAssetHandle &handle)
        {
            return ResolvePath(SceneAssetHandle{handle.uuid, handle.path});
        }

        inline std::string ResolvePath(const AudioAssetHandle &handle)
        {
            return ResolvePath(SceneAssetHandle{handle.uuid, handle.path});
        }

        inline std::string ResolvePath(const ShaderGraphAssetHandle &_shaderGraphAssetHandle)
        {
            if (_shaderGraphAssetHandle.uuid != UUID(0))
            {
                const std::string resolvedPath = GetPath(_shaderGraphAssetHandle.uuid);
                if (resolvedPath != "Path was not found in AssetLibrary")
                    return resolvedPath;

                std::error_code ec;
                if (std::filesystem::exists("assets", ec) && std::filesystem::is_directory("assets", ec))
                {
                    for (const auto &entry : std::filesystem::recursive_directory_iterator("assets", ec))
                    {
                        if (ec || !entry.is_regular_file())
                            continue;

                        if (entry.path().extension() == ".meta")
                            continue;

                        if (MetaFileAsset *meta = GetMetaFile(entry.path().generic_string()))
                        {
                            if (meta->uuid == _shaderGraphAssetHandle.uuid)
                                return entry.path().generic_string();
                        }
                    }
                }
            }

            return _shaderGraphAssetHandle.path;
        }

        inline std::string ResolvePath(const AnimationClipAssetHandle &_animationClipAssetHandle)
        {
            if (_animationClipAssetHandle.uuid != UUID(0))
            {
                const std::string resolvedPath = GetPath(_animationClipAssetHandle.uuid);
                if (resolvedPath != "Path was not found in AssetLibrary")
                    return resolvedPath;

                std::error_code ec;
                if (std::filesystem::exists("assets", ec) && std::filesystem::is_directory("assets", ec))
                {
                    for (const auto &entry : std::filesystem::recursive_directory_iterator("assets", ec))
                    {
                        if (ec || !entry.is_regular_file())
                            continue;

                        if (entry.path().extension() == ".meta")
                            continue;

                        if (MetaFileAsset *meta = GetMetaFile(entry.path().generic_string()))
                        {
                            if (meta->uuid == _animationClipAssetHandle.uuid)
                                return entry.path().generic_string();
                        }
                    }
                }
            }

            return _animationClipAssetHandle.path;
        }

        inline std::string ResolvePath(const AnimatorControllerAssetHandle &_animatorControllerAssetHandle)
        {
            if (_animatorControllerAssetHandle.uuid != UUID(0))
            {
                const std::string resolvedPath = GetPath(_animatorControllerAssetHandle.uuid);
                if (resolvedPath != "Path was not found in AssetLibrary")
                    return resolvedPath;

                std::error_code ec;
                if (std::filesystem::exists("assets", ec) && std::filesystem::is_directory("assets", ec))
                {
                    for (const auto &entry : std::filesystem::recursive_directory_iterator("assets", ec))
                    {
                        if (ec || !entry.is_regular_file())
                            continue;

                        if (entry.path().extension() == ".meta")
                            continue;

                        if (MetaFileAsset *meta = GetMetaFile(entry.path().generic_string()))
                        {
                            if (meta->uuid == _animatorControllerAssetHandle.uuid)
                                return entry.path().generic_string();
                        }
                    }
                }
            }

            return _animatorControllerAssetHandle.path;
        }

        inline std::string ResolvePath(const TerrainAssetHandle &_terrainAssetHandle)
        {
            if (_terrainAssetHandle.uuid != UUID(0))
            {
                const std::string resolvedPath = GetPath(_terrainAssetHandle.uuid);
                if (resolvedPath != "Path was not found in AssetLibrary")
                    return resolvedPath;

                std::error_code ec;
                if (std::filesystem::exists("assets", ec) && std::filesystem::is_directory("assets", ec))
                {
                    for (const auto &entry : std::filesystem::recursive_directory_iterator("assets", ec))
                    {
                        if (ec || !entry.is_regular_file())
                            continue;

                        if (entry.path().extension() == ".meta")
                            continue;

                        if (MetaFileAsset *meta = GetMetaFile(entry.path().generic_string()))
                        {
                            if (meta->uuid == _terrainAssetHandle.uuid)
                                return entry.path().generic_string();
                        }
                    }
                }
            }

            return _terrainAssetHandle.path;
        }

        inline auto FindAssetPath(AssetLibrary &library, const std::string &path)
        {
            auto entry = library.assetPath.find(path);
            if (entry != library.assetPath.end())
                return entry;
            return library.assetPath.find(std::filesystem::path(path).lexically_normal().generic_string());
        }

        inline int GetID(std::string _path)
        {
            auto &library = GetAssetLibrary();
            auto entry = FindAssetPath(library, _path);
            return entry == library.assetPath.end() ? -1 : entry->second;
        }

        inline int GetID(UUID _uuid)
        {
            return GetID(GetPath(_uuid));
        }

        bool MoveAsset(std::string _source, std::string _target);
        bool DeleteAsset(std::string _path);

        template <typename T>
        void Free(std::string _name)
        {
            auto &assetLibrary = GetAssetLibrary();
            auto entry = FindAssetPath(assetLibrary, _name);
            if (entry == assetLibrary.assetPath.end())
                return;

            // Erase the actual cache key. Indexing by a spelling that is missing
            // would insert ID zero and could free an unrelated texture.
            const int assetId = entry->second;
            assetLibrary.assetPath.erase(entry);
            assetLibrary.spriteAnimations.erase(assetId);

            if (!assetLibrary.assets.contains(assetId))
                return;

            ((T *)assetLibrary.assets[assetId])->Free();
            delete ((T *)assetLibrary.assets[assetId]);

            {
                std::map<int, void *>::iterator it;
                it = assetLibrary.assets.find(assetId);

                assetLibrary.assets.erase(it);
            }
        }

        int LoadTexture(const std::string &_path);
        bool ReloadTexture(const std::string &_path);
        u64 GetRenderReloadRevision();
        TextureAsset *GetTexture(const std::string &_path);
        TextureAsset *GetTexture(const int _textureID);

        TextureHandle GetTextureHandle(const std::string &_path);
        TextureHandle GetTextureHandle(const int _textureID);

        int LoadText(const std::string &_path, unsigned int _fontSize);
        TextAsset *GetText(const std::string &_path, unsigned int _fontSize);
        TextAsset *GetText(i32 _textID);

        int LoadAudioClip(const std::string &_path);
        AudioClipAsset *GetAudioClip(const std::string &_path);
        AudioClipAsset *GetAudioClip(i32 _audioID);

        int LoadSound(const std::string &_path);
        SoundAsset *GetSound(const std::string &_path);
        SoundAsset *GetSound(i32 _soundID);

        int LoadMusic(const std::string &_path);
        MusicAsset *GetMusic(const std::string &_path);
        MusicAsset *GetMusic(i32 _musicID);

        int LoadShader(const std::string &_pathWithOutExtension);
        void ReloadLoadedShaders();

        int LoadSpriteAnimation(const std::string &_path);
        SpriteAnimationAsset* GetSpriteAnimation(const std::string &_path);
        SpriteAnimationAsset* GetSpriteAnimation(i32 _animationID);

        int LoadAnimationClip(const std::string &_path);
        AnimationClipAsset* GetAnimationClip(const std::string &_path);
        AnimationClipAsset* GetAnimationClip(i32 _animationID);

        int LoadAnimatorController(const std::string &_path);
        AnimatorControllerAsset* GetAnimatorController(const std::string &_path);
        AnimatorControllerAsset* GetAnimatorController(i32 _animatorControllerID);

        int LoadModel(const std::string &_path);
        bool ReloadModel(const std::string &_path);
        int CreateModel();
        void FreeModel(i32 _modelID);
        ModelAsset* GetModel(const std::string &_path);
        ModelAsset* GetModel(i32 _modelID);

        int LoadMaterial(const std::string &_path);
        MaterialAsset* GetMaterial(const std::string &_path);
        MaterialAsset* GetMaterial(i32 _materialID);
        bool ReloadMaterial(const std::string &_path);
        int LoadTerrain(const std::string &_path);
        bool ReloadTerrain(const std::string &_path);
        TerrainAsset* GetTerrain(const std::string &_path);
        TerrainAsset* GetTerrain(i32 _terrainID);
        bool ReloadAsset(const std::string &_path);

        int LoadSkybox(const std::string &_path);
        SkyboxAsset* GetSkybox(const std::string &_path);
        SkyboxAsset* GetSkybox(i32 _skyboxID);

        int LoadPostProcess(const std::string &_path);
        PostProcessAsset* GetPostProcess(const std::string &_path);
        PostProcessAsset* GetPostProcess(i32 _postProcessID);
    } // end of AssetManager namespace
} // end of Canis namespace
