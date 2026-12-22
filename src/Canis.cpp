#include <Canis/Canis.hpp>
#include <Canis/Debug.hpp>
#include <Canis/Yaml.hpp>
#include <Canis/IOManager.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#if defined(__APPLE__)
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#endif

namespace Canis
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr const char* kProjectConfigPath = "project_settings/project.canis";
        constexpr const char* kLegacyProjectConfigPath = "project.canis";
        constexpr const char* kEditorConfigPath = "user_settings/editor.conf";
        constexpr const char* kDefaultEditorConfigPath = "project_settings/editor.conf";
        bool g_editorRuntimeEnabled = true;

        fs::path BundledMacUserConfigPath()
        {
#if defined(__APPLE__)
            if (const char* overridePath = std::getenv("CANIS_RUNTIME_CONFIG_PATH");
                overridePath != nullptr && *overridePath != '\0')
                return fs::path(overridePath);
            const char* base = SDL_GetBasePath();
            if (base != nullptr)
            {
                const fs::path resources = fs::path(base).lexically_normal().parent_path();
                const fs::path bundle = resources.parent_path().parent_path();
                if (resources.filename() == "Resources" && bundle.extension() == ".app")
                {
                    const std::string name = bundle.stem().string();
                    if (char* directory = SDL_GetPrefPath("Canis", name.c_str()))
                    {
                        fs::path result = fs::path(directory) / "runtime.canis";
                        SDL_free(directory);
                        return result;
                    }
                }
            }
#endif
            return {};
        }

        int NormalizeProjectSyncMode(int _value)
        {
            if (_value == PROJECT_SYNC_ADAPTIVE ||
                _value == PROJECT_SYNC_OFF ||
                _value == PROJECT_SYNC_VSYNC)
            {
                return _value;
            }

            return PROJECT_SYNC_OFF;
        }

        int NormalizeProjectWindowMode(int _value)
        {
            if (_value == PROJECT_WINDOW_WINDOWED ||
                _value == PROJECT_WINDOW_BORDERLESS ||
                _value == PROJECT_WINDOW_FULLSCREEN)
            {
                return _value;
            }

            return PROJECT_WINDOW_WINDOWED;
        }

        int NormalizeEditorThemeMode(int _value)
        {
            if (_value == EDITOR_THEME_DARK || _value == EDITOR_THEME_LIGHT)
                return _value;

            return EDITOR_THEME_DARK;
        }

        float NormalizeEditorFontScale(float _value)
        {
            if (!std::isfinite(_value))
                return 1.0f;

            return std::clamp(_value, 0.5f, 2.5f);
        }

        float NormalizeSceneCameraPitch(float _value)
        {
            if (!std::isfinite(_value))
                return -12.0f;

            return std::clamp(_value, -89.0f, 89.0f);
        }

        float NormalizeSceneCameraFov(float _value)
        {
            if (!std::isfinite(_value))
                return 60.0f;

            return std::clamp(_value, 1.0f, 179.0f);
        }

        float NormalizeSceneCamera2DScale(float _value)
        {
            if (!std::isfinite(_value))
                return 1.0f;

            return std::clamp(_value, 0.01f, 100.0f);
        }

        Vector2 NormalizeVector2(Vector2 _value, Vector2 _fallback)
        {
            if (!std::isfinite(_value.x) || !std::isfinite(_value.y))
                return _fallback;

            return _value;
        }

        Vector3 NormalizeVector3(Vector3 _value, Vector3 _fallback)
        {
            if (!std::isfinite(_value.x) || !std::isfinite(_value.y) || !std::isfinite(_value.z))
                return _fallback;

            return _value;
        }

        bool SceneAssetHandlesMatch(const SceneAssetHandle &_left, const SceneAssetHandle &_right)
        {
            if (_left.uuid != UUID(0) && _right.uuid != UUID(0))
                return _left.uuid == _right.uuid;

            if (!_left.path.empty() && !_right.path.empty())
                return _left.path == _right.path;

            return false;
        }

        EditorSceneCameraConfig MakeSceneCameraConfigFromEditorFallback(const EditorConfig &_editorConfig)
        {
            EditorSceneCameraConfig sceneCamera = {};
            sceneCamera.scene = _editorConfig.lastEditorScene;
            sceneCamera.sceneCameraMode = (_editorConfig.sceneCameraMode == 0 || _editorConfig.sceneCameraMode == 1)
                ? _editorConfig.sceneCameraMode : 0;
            sceneCamera.sceneCamera3DPosition = NormalizeVector3(_editorConfig.sceneCamera3DPosition, Vector3(0.0f, 2.0f, 8.0f));
            sceneCamera.sceneCamera3DYaw = std::isfinite(_editorConfig.sceneCamera3DYaw) ? _editorConfig.sceneCamera3DYaw : -90.0f;
            sceneCamera.sceneCamera3DPitch = NormalizeSceneCameraPitch(_editorConfig.sceneCamera3DPitch);
            sceneCamera.sceneCamera3DFovDegrees = NormalizeSceneCameraFov(_editorConfig.sceneCamera3DFovDegrees);
            sceneCamera.sceneCamera2DPosition = NormalizeVector2(_editorConfig.sceneCamera2DPosition, Vector2(0.0f));
            sceneCamera.sceneCamera2DScale = NormalizeSceneCamera2DScale(_editorConfig.sceneCamera2DScale);
            return sceneCamera;
        }

        bool HasSceneCameraConfigForScene(const std::vector<EditorSceneCameraConfig> &_sceneCameras, const SceneAssetHandle &_scene)
        {
            for (const EditorSceneCameraConfig &sceneCamera : _sceneCameras)
            {
                if (SceneAssetHandlesMatch(sceneCamera.scene, _scene))
                    return true;
            }

            return false;
        }

        YAML::Node EncodeSceneCameraConfig(const EditorSceneCameraConfig &_sceneCamera)
        {
            YAML::Node node;
            node["scene"] = _sceneCamera.scene;
            node["sceneCameraMode"] = (_sceneCamera.sceneCameraMode == 0 || _sceneCamera.sceneCameraMode == 1)
                ? _sceneCamera.sceneCameraMode : 0;
            node["sceneCamera3DPosition"] = NormalizeVector3(_sceneCamera.sceneCamera3DPosition, Vector3(0.0f, 2.0f, 8.0f));
            node["sceneCamera3DYaw"] = std::isfinite(_sceneCamera.sceneCamera3DYaw) ? _sceneCamera.sceneCamera3DYaw : -90.0f;
            node["sceneCamera3DPitch"] = NormalizeSceneCameraPitch(_sceneCamera.sceneCamera3DPitch);
            node["sceneCamera3DFovDegrees"] = NormalizeSceneCameraFov(_sceneCamera.sceneCamera3DFovDegrees);
            node["sceneCamera2DPosition"] = NormalizeVector2(_sceneCamera.sceneCamera2DPosition, Vector2(0.0f));
            node["sceneCamera2DScale"] = NormalizeSceneCamera2DScale(_sceneCamera.sceneCamera2DScale);
            return node;
        }

        EditorSceneCameraConfig DecodeSceneCameraConfig(const YAML::Node &_node, const EditorConfig &_fallbackConfig)
        {
            EditorSceneCameraConfig sceneCamera = MakeSceneCameraConfigFromEditorFallback(_fallbackConfig);
            sceneCamera.scene = _node["scene"].as<SceneAssetHandle>(sceneCamera.scene);
            sceneCamera.sceneCameraMode = _node["sceneCameraMode"].as<int>(sceneCamera.sceneCameraMode);
            if (sceneCamera.sceneCameraMode < 0 || sceneCamera.sceneCameraMode > 1)
                sceneCamera.sceneCameraMode = 0;
            sceneCamera.sceneCamera3DPosition = NormalizeVector3(
                _node["sceneCamera3DPosition"].as<Vector3>(sceneCamera.sceneCamera3DPosition),
                Vector3(0.0f, 2.0f, 8.0f));
            sceneCamera.sceneCamera3DYaw = _node["sceneCamera3DYaw"].as<float>(sceneCamera.sceneCamera3DYaw);
            if (!std::isfinite(sceneCamera.sceneCamera3DYaw))
                sceneCamera.sceneCamera3DYaw = -90.0f;
            sceneCamera.sceneCamera3DPitch = NormalizeSceneCameraPitch(
                _node["sceneCamera3DPitch"].as<float>(sceneCamera.sceneCamera3DPitch));
            sceneCamera.sceneCamera3DFovDegrees = NormalizeSceneCameraFov(
                _node["sceneCamera3DFovDegrees"].as<float>(sceneCamera.sceneCamera3DFovDegrees));
            sceneCamera.sceneCamera2DPosition = NormalizeVector2(
                _node["sceneCamera2DPosition"].as<Vector2>(sceneCamera.sceneCamera2DPosition),
                Vector2(0.0f));
            sceneCamera.sceneCamera2DScale = NormalizeSceneCamera2DScale(
                _node["sceneCamera2DScale"].as<float>(sceneCamera.sceneCamera2DScale));
            return sceneCamera;
        }

        float NormalizeVolume(float _value)
        {
            if (!std::isfinite(_value))
                return 1.0f;

            return std::clamp(_value, 0.0f, 1.0f);
        }

        bool WriteProjectConfigNode(const fs::path &_path, const YAML::Node &_node)
        {
            std::error_code ec;
            fs::create_directories(_path.parent_path(), ec);
            if (ec)
            {
                Debug::Error("Failed to create project settings directory for %s", _path.generic_string().c_str());
                return false;
            }

            std::ofstream output(_path);
            if (!output.is_open())
            {
                Debug::Error("Failed to save project config to %s", _path.generic_string().c_str());
                return false;
            }

            output << _node;
            return output.good();
        }

        std::string GetReadableProjectConfigPath()
        {
            if (FileExists(kProjectConfigPath))
                return kProjectConfigPath;

            if (FileExists(kLegacyProjectConfigPath))
                return kLegacyProjectConfigPath;

            return kProjectConfigPath;
        }

        std::string GetReadableEditorConfigPath()
        {
            if (FileExists(kEditorConfigPath))
                return kEditorConfigPath;

            if (FileExists(kDefaultEditorConfigPath))
                return kDefaultEditorConfigPath;

            return kEditorConfigPath;
        }
    } // namespace

    ProjectConfig& GetProjectConfig()
    {
        static ProjectConfig projectConfig = {};
        return projectConfig;
    }

    EditorConfig& GetEditorConfig()
    {
        static EditorConfig editorConfig = {};
        return editorConfig;
    }

    bool IsEditorRuntimeEnabled()
    {
        return g_editorRuntimeEnabled;
    }

    void SetEditorRuntimeEnabled(bool _enabled)
    {
        g_editorRuntimeEnabled = _enabled;
    }

    bool IsValidProjectExecutableName(const std::string &_name)
    {
        if (_name.empty())
            return false;

        return std::all_of(_name.begin(), _name.end(), [](unsigned char _character)
        {
            return (_character >= 'a' && _character <= 'z') ||
                   (_character >= 'A' && _character <= 'Z') ||
                   (_character >= '0' && _character <= '9') ||
                   _character == '_' || _character == '.' ||
                   _character == '+' || _character == '-';
        });
    }

    bool SaveProjectConfig()
    {
        ProjectConfig projectConfig = GetProjectConfig();

        if (!IsValidProjectExecutableName(projectConfig.executableName))
        {
            Debug::Error("Executable name must contain only letters, numbers, _, ., +, or -.");
            return false;
        }

        std::vector<std::string> seenTags;
        for (const std::string& tag : projectConfig.tags)
        {
            if (!IsValidProjectTag(tag) ||
                std::find(seenTags.begin(), seenTags.end(), tag) != seenTags.end())
            {
                Debug::Error("Invalid or duplicate project tag: %s", tag.c_str());
                return false;
            }
            seenTags.push_back(tag);
        }

        YAML::Node node;

        node["inputAsset"] = projectConfig.inputAsset;
        node["tags"] = projectConfig.tags;
        node["gameName"] = projectConfig.gameName;
        node["gameVersion"] = projectConfig.gameVersion;
        node["assetVersion"] = projectConfig.assetVersion;
        node["executableName"] = projectConfig.executableName;
        node["useFrameLimit"] = projectConfig.useFrameLimit;
        node["frameLimit"] = projectConfig.frameLimit;
        node["frameLimitEditor"] = projectConfig.frameLimitEditor;
        node["overrideSeed"] = projectConfig.overrideSeed;
        node["seed"] = projectConfig.seed;
        node["volume"] = NormalizeVolume(projectConfig.volume);
        node["musicVolume"] = NormalizeVolume(projectConfig.musicVolume);
        node["sfxVolume"] = NormalizeVolume(projectConfig.sfxVolume);
        node["mute"] = projectConfig.mute;
        node["editor"] = projectConfig.editor;
        node["syncMode"] = NormalizeProjectSyncMode(projectConfig.syncMode);
        node["gpuPreference"] = NormalizeGpuPreference(projectConfig.gpuPreference);
        node["iconUUID"] = std::to_string(projectConfig.iconUUID);
        node["launchScene"] = projectConfig.launchScene;
        node["launchExecutablePath"] = projectConfig.launchExecutablePath;
        node["launchWorkingDirectory"] = projectConfig.launchWorkingDirectory;
        node["launchArguments"] = projectConfig.launchArguments;
        node["targetGameWidth"] = projectConfig.targetGameWidth;
        node["targetGameHeight"] = projectConfig.targetGameHeight;
        node["windowMode"] = NormalizeProjectWindowMode(projectConfig.windowMode);
        node["windowResizable"] = projectConfig.windowResizable;
        node["windowStartMaximized"] = projectConfig.windowStartMaximized;

        const fs::path userConfigPath = BundledMacUserConfigPath();
        const fs::path runtimeConfigPath = userConfigPath.empty() ? fs::path(kProjectConfigPath) : userConfigPath;
        if (!WriteProjectConfigNode(runtimeConfigPath, node))
            return false;

        // Editor builds run from the nested project directory, while root
        // CMake reads the source copy one directory above it. Keep both copies
        // synchronized in a source workspace. Packaged games have no parent
        // CMakeLists.txt and only write their local runtime settings.
        const fs::path workspaceCMakePath = fs::path("..") / "CMakeLists.txt";
        const fs::path sourceConfigPath = fs::path("..") / kProjectConfigPath;
        std::error_code ec;
        if (g_editorRuntimeEnabled && fs::is_regular_file(workspaceCMakePath, ec))
        {
            ec.clear();
            const fs::path canonicalRuntimePath = fs::weakly_canonical(runtimeConfigPath, ec);
            ec.clear();
            const fs::path canonicalSourcePath = fs::weakly_canonical(sourceConfigPath, ec);
            if (canonicalSourcePath != canonicalRuntimePath)
            {
                YAML::Node sourceNode;
                try
                {
                    if (FileExists(sourceConfigPath.generic_string().c_str()))
                        sourceNode = YAML::LoadFile(sourceConfigPath.generic_string());
                }
                catch (const YAML::Exception &_exception)
                {
                    Debug::Error("Failed to load source project config: %s", _exception.what());
                    return false;
                }

                // Mirror source-controlled project settings so a rebuild
                // cannot replace changes made here.
                sourceNode.remove("editorWindowWidth");
                sourceNode.remove("editorWindowHeight");
                sourceNode["inputAsset"] = projectConfig.inputAsset;
                sourceNode["tags"] = projectConfig.tags;
                sourceNode["gameName"] = projectConfig.gameName;
                sourceNode["gameVersion"] = projectConfig.gameVersion;
                sourceNode["assetVersion"] = projectConfig.assetVersion;
                sourceNode["executableName"] = projectConfig.executableName;
                sourceNode["targetGameWidth"] = projectConfig.targetGameWidth;
                sourceNode["targetGameHeight"] = projectConfig.targetGameHeight;
                sourceNode["windowMode"] = NormalizeProjectWindowMode(projectConfig.windowMode);
                sourceNode["gpuPreference"] = NormalizeGpuPreference(projectConfig.gpuPreference);
                sourceNode["windowResizable"] = projectConfig.windowResizable;
                sourceNode["windowStartMaximized"] = projectConfig.windowStartMaximized;
                if (!WriteProjectConfigNode(sourceConfigPath, sourceNode))
                    return false;
            }
        }

        return true;
    }

    bool SaveEditorConfig()
    {
        const EditorConfig editorConfig = GetEditorConfig();

        YAML::Node node;
        node["editorWindowWidth"] = std::max(320, editorConfig.editorWindowWidth);
        node["editorWindowHeight"] = std::max(240, editorConfig.editorWindowHeight);
        node["lastEditorScene"] = editorConfig.lastEditorScene;
        node["lastShaderGraph"] = editorConfig.lastShaderGraph;
        node["lastAnimationClip"] = editorConfig.lastAnimationClip;
        node["theme"] = NormalizeEditorThemeMode(editorConfig.theme);
        node["fontPath"] = editorConfig.fontPath;
        node["fontScale"] = NormalizeEditorFontScale(editorConfig.fontScale);
        node["reloadBuildAutoCloseOnSuccess"] = editorConfig.reloadBuildAutoCloseOnSuccess;
        node["panelVisibility"] = editorConfig.panelVisibility;
        node["showBlockoutGrid"] = editorConfig.showBlockoutGrid;
        node["gridSnappingEnabled"] = editorConfig.gridSnappingEnabled;
        node["translationSnap"] = std::max(0.01f, editorConfig.translationSnap);
        node["rotationSnapDegrees"] = std::clamp(editorConfig.rotationSnapDegrees, 1.0f, 180.0f);
        node["scaleSnap"] = std::max(0.01f, editorConfig.scaleSnap);

        std::vector<EditorSceneCameraConfig> sceneCamerasToSave = editorConfig.sceneCameras;
        if (sceneCamerasToSave.empty() && !editorConfig.lastEditorScene.Empty())
            sceneCamerasToSave.push_back(MakeSceneCameraConfigFromEditorFallback(editorConfig));

        YAML::Node sceneCameras(YAML::NodeType::Sequence);
        for (const EditorSceneCameraConfig &sceneCamera : sceneCamerasToSave)
        {
            if (sceneCamera.scene.Empty())
                continue;

            sceneCameras.push_back(EncodeSceneCameraConfig(sceneCamera));
        }
        node["sceneCameras"] = sceneCameras;

        std::error_code ec;
        fs::create_directories(fs::path(kEditorConfigPath).parent_path(), ec);
        if (ec)
        {
            Debug::Error("Failed to create editor settings directory for %s", kEditorConfigPath);
            return false;
        }

        std::ofstream fout(kEditorConfigPath);
        if (!fout.is_open())
        {
            Debug::Error("Failed to save editor config to %s", kEditorConfigPath);
            return false;
        }

        fout << node;
        return fout.good();
    }

    int Init()
    {
        //SDL_Init(SDL_INIT_EVERYTHING);

        //SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

        // load project.canis
        ProjectConfig& projectConfig = GetProjectConfig();
        EditorConfig& editorConfig = GetEditorConfig();

        YAML::Node node;
        const std::string projectConfigPath = GetReadableProjectConfigPath();
        if (FileExists(projectConfigPath.c_str()))
            node = YAML::LoadFile(projectConfigPath);

        // A signed app's resources remain immutable. Restore only player-facing
        // preferences; each release still owns its startup scene and game data.
        const fs::path userConfigPath = BundledMacUserConfigPath();
        if (!userConfigPath.empty() && FileExists(userConfigPath.string().c_str()))
        {
            try
            {
                const YAML::Node preferences = YAML::LoadFile(userConfigPath.string());
                for (const char* key : {"volume", "musicVolume", "sfxVolume", "mute",
                     "useFrameLimit", "frameLimit", "syncMode", "targetGameWidth", "targetGameHeight",
                     "windowMode", "windowResizable", "windowStartMaximized"})
                    if (preferences[key]) node[key] = preferences[key];
            }
            catch (const YAML::Exception& error)
            {
                Debug::Warning("Unable to restore macOS runtime preferences: %s", error.what());
            }
        }

        YAML::Node editorNode;
        const std::string editorConfigPath = GetReadableEditorConfigPath();
        if (FileExists(editorConfigPath.c_str()))
            editorNode = YAML::LoadFile(editorConfigPath);

        projectConfig.inputAsset = node["inputAsset"].as<std::string>(projectConfig.inputAsset);
        projectConfig.tags = node["tags"].as<std::vector<std::string>>(std::vector<std::string>{});
        projectConfig.gameName = node["gameName"].as<std::string>(projectConfig.gameName);
        projectConfig.gameVersion = node["gameVersion"].as<std::string>(ProjectConfig{}.gameVersion);
        projectConfig.assetVersion = node["assetVersion"].as<std::string>(ProjectConfig{}.assetVersion);
        projectConfig.executableName = node["executableName"].as<std::string>(projectConfig.executableName);
        projectConfig.useFrameLimit = node["useFrameLimit"].as<bool>(projectConfig.useFrameLimit);
        projectConfig.frameLimit = node["frameLimit"].as<float>(projectConfig.frameLimit);
        projectConfig.frameLimitEditor = node["frameLimitEditor"].as<float>(projectConfig.frameLimitEditor);
        projectConfig.overrideSeed = node["overrideSeed"].as<bool>(projectConfig.overrideSeed);
        projectConfig.seed = node["seed"].as<unsigned int>(projectConfig.seed);
        projectConfig.volume = NormalizeVolume(node["volume"].as<float>(node["masterVolume"].as<float>(projectConfig.volume)));
        projectConfig.musicVolume = NormalizeVolume(node["musicVolume"].as<float>(projectConfig.musicVolume));
        projectConfig.sfxVolume = NormalizeVolume(node["sfxVolume"].as<float>(projectConfig.sfxVolume));
        projectConfig.mute = node["mute"].as<bool>(projectConfig.mute);
        projectConfig.editor = node["editor"].as<bool>(projectConfig.editor);
        projectConfig.syncMode = node["syncMode"].as<int>(projectConfig.syncMode);
        if (!node["syncMode"] && node["vsync"])
            projectConfig.syncMode = node["vsync"].as<bool>(false) ? PROJECT_SYNC_VSYNC : PROJECT_SYNC_OFF;
        projectConfig.syncMode = NormalizeProjectSyncMode(projectConfig.syncMode);
        projectConfig.gpuPreference = NormalizeGpuPreference(node["gpuPreference"].as<int>(PROJECT_GPU_AUTOMATIC));
        projectConfig.iconUUID = node["iconUUID"].as<uint64_t>(projectConfig.iconUUID);
        projectConfig.launchScene = node["launchScene"].as<SceneAssetHandle>(projectConfig.launchScene);
        if (!node["launchScene"] && node["LaunchScene"])
            projectConfig.launchScene = node["LaunchScene"].as<SceneAssetHandle>(projectConfig.launchScene);
        projectConfig.launchExecutablePath = node["launchExecutablePath"].as<std::string>(projectConfig.launchExecutablePath);
        projectConfig.launchWorkingDirectory = node["launchWorkingDirectory"].as<std::string>(projectConfig.launchWorkingDirectory);
        projectConfig.launchArguments = node["launchArguments"].as<std::string>(projectConfig.launchArguments);
        projectConfig.targetGameWidth = node["targetGameWidth"].as<int>(projectConfig.targetGameWidth);
        projectConfig.targetGameHeight = node["targetGameHeight"].as<int>(projectConfig.targetGameHeight);
        projectConfig.windowMode = node["windowMode"].as<int>(projectConfig.windowMode);
        if (!node["windowMode"])
        {
            if (node["fullscreen"].as<bool>(false))
                projectConfig.windowMode = PROJECT_WINDOW_FULLSCREEN;
            else if (node["borderless"].as<bool>(false))
                projectConfig.windowMode = PROJECT_WINDOW_BORDERLESS;
        }
        projectConfig.windowMode = NormalizeProjectWindowMode(projectConfig.windowMode);
        projectConfig.windowResizable = node["windowResizable"].as<bool>(
            node["resizeable"].as<bool>(projectConfig.windowResizable));
        projectConfig.windowStartMaximized = node["windowStartMaximized"].as<bool>(projectConfig.windowStartMaximized);

        SetEditorRuntimeEnabled(projectConfig.editor);

        // A user config created before window sizes moved here may lack
        // either dimension. Use the project's editor defaults for those keys.
        YAML::Node editorDefaults;
        if (editorConfigPath == kEditorConfigPath &&
            (!editorNode["editorWindowWidth"] || !editorNode["editorWindowHeight"]) &&
            FileExists(kDefaultEditorConfigPath))
        {
            editorDefaults = YAML::LoadFile(kDefaultEditorConfigPath);
        }
        const auto editorDimension = [&](const char *_key, const char *_legacyKey, int _fallback, int _minimum)
        {
            const int legacy = node[_key].as<int>(node[_legacyKey].as<int>(_fallback));
            return std::max(_minimum, editorNode[_key].as<int>(editorDefaults[_key].as<int>(legacy)));
        };
        editorConfig.editorWindowWidth = editorDimension("editorWindowWidth", "windowWidth", EditorConfig{}.editorWindowWidth, 320);
        editorConfig.editorWindowHeight = editorDimension("editorWindowHeight", "windowHeight", EditorConfig{}.editorWindowHeight, 240);

        editorConfig.lastEditorScene = editorNode["lastEditorScene"].as<SceneAssetHandle>(editorConfig.lastEditorScene);
        if (!editorNode["lastEditorScene"] && editorNode["LastEditorScene"])
            editorConfig.lastEditorScene = editorNode["LastEditorScene"].as<SceneAssetHandle>(editorConfig.lastEditorScene);
        editorConfig.lastShaderGraph = editorNode["lastShaderGraph"].as<ShaderGraphAssetHandle>(editorConfig.lastShaderGraph);
        if (!editorNode["lastShaderGraph"] && editorNode["LastShaderGraph"])
            editorConfig.lastShaderGraph = editorNode["LastShaderGraph"].as<ShaderGraphAssetHandle>(editorConfig.lastShaderGraph);
        editorConfig.lastAnimationClip = editorNode["lastAnimationClip"].as<AnimationClipAssetHandle>(editorConfig.lastAnimationClip);
        if (!editorNode["lastAnimationClip"] && editorNode["LastAnimationClip"])
            editorConfig.lastAnimationClip = editorNode["LastAnimationClip"].as<AnimationClipAssetHandle>(editorConfig.lastAnimationClip);
        editorConfig.theme = NormalizeEditorThemeMode(editorNode["theme"].as<int>(editorConfig.theme));
        editorConfig.fontPath = editorNode["fontPath"].as<std::string>(editorConfig.fontPath);
        editorConfig.fontScale = NormalizeEditorFontScale(editorNode["fontScale"].as<float>(editorConfig.fontScale));
        editorConfig.reloadBuildAutoCloseOnSuccess =
            editorNode["reloadBuildAutoCloseOnSuccess"].as<bool>(editorConfig.reloadBuildAutoCloseOnSuccess);
        editorConfig.panelVisibility.clear();
        if (const auto panels = editorNode["panelVisibility"]; panels.IsMap())
            for (const auto &panel : panels)
                if (panel.first.IsScalar() && panel.second.IsScalar())
                    editorConfig.panelVisibility[panel.first.Scalar()] = panel.second.as<bool>(false);
        editorConfig.showBlockoutGrid = editorNode["showBlockoutGrid"].as<bool>(editorConfig.showBlockoutGrid);
        editorConfig.gridSnappingEnabled = editorNode["gridSnappingEnabled"].as<bool>(editorConfig.gridSnappingEnabled);
        editorConfig.translationSnap = std::max(
            0.01f,
            editorNode["translationSnap"].as<float>(editorConfig.translationSnap));
        editorConfig.rotationSnapDegrees = std::clamp(
            editorNode["rotationSnapDegrees"].as<float>(editorConfig.rotationSnapDegrees),
            1.0f,
            180.0f);
        editorConfig.scaleSnap = std::max(
            0.01f,
            editorNode["scaleSnap"].as<float>(editorConfig.scaleSnap));
        editorConfig.sceneCameraMode = editorNode["sceneCameraMode"].as<int>(editorConfig.sceneCameraMode);
        if (editorConfig.sceneCameraMode < 0 || editorConfig.sceneCameraMode > 1)
            editorConfig.sceneCameraMode = 0;
        editorConfig.sceneCamera3DPosition = NormalizeVector3(
            editorNode["sceneCamera3DPosition"].as<Vector3>(editorConfig.sceneCamera3DPosition),
            Vector3(0.0f, 2.0f, 8.0f));
        editorConfig.sceneCamera3DYaw = editorNode["sceneCamera3DYaw"].as<float>(editorConfig.sceneCamera3DYaw);
        if (!std::isfinite(editorConfig.sceneCamera3DYaw))
            editorConfig.sceneCamera3DYaw = -90.0f;
        editorConfig.sceneCamera3DPitch = NormalizeSceneCameraPitch(
            editorNode["sceneCamera3DPitch"].as<float>(editorConfig.sceneCamera3DPitch));
        editorConfig.sceneCamera3DFovDegrees = NormalizeSceneCameraFov(
            editorNode["sceneCamera3DFovDegrees"].as<float>(editorConfig.sceneCamera3DFovDegrees));
        editorConfig.sceneCamera2DPosition = NormalizeVector2(
            editorNode["sceneCamera2DPosition"].as<Vector2>(editorConfig.sceneCamera2DPosition),
            Vector2(0.0f));
        editorConfig.sceneCamera2DScale = NormalizeSceneCamera2DScale(
            editorNode["sceneCamera2DScale"].as<float>(editorConfig.sceneCamera2DScale));

        editorConfig.sceneCameras.clear();
        if (YAML::Node sceneCamerasNode = editorNode["sceneCameras"])
        {
            if (sceneCamerasNode.IsSequence())
            {
                for (YAML::const_iterator it = sceneCamerasNode.begin(); it != sceneCamerasNode.end(); ++it)
                {
                    const YAML::Node sceneCameraNode = *it;
                    if (!sceneCameraNode || !sceneCameraNode.IsMap())
                        continue;

                    EditorSceneCameraConfig sceneCamera = DecodeSceneCameraConfig(sceneCameraNode, editorConfig);
                    if (!sceneCamera.scene.Empty() && !HasSceneCameraConfigForScene(editorConfig.sceneCameras, sceneCamera.scene))
                        editorConfig.sceneCameras.push_back(sceneCamera);
                }
            }
        }

        const bool hasLegacySceneCameraConfig =
            editorNode["sceneCameraMode"] ||
            editorNode["sceneCamera3DPosition"] ||
            editorNode["sceneCamera3DYaw"] ||
            editorNode["sceneCamera3DPitch"] ||
            editorNode["sceneCamera3DFovDegrees"] ||
            editorNode["sceneCamera2DPosition"] ||
            editorNode["sceneCamera2DScale"];
        if (hasLegacySceneCameraConfig &&
            !editorConfig.lastEditorScene.Empty() &&
            !HasSceneCameraConfigForScene(editorConfig.sceneCameras, editorConfig.lastEditorScene))
        {
            editorConfig.sceneCameras.push_back(MakeSceneCameraConfigFromEditorFallback(editorConfig));
        }

        // Backward compatibility with older game window keys.
        if (!node["targetGameWidth"] && node["windowWidth"])
            projectConfig.targetGameWidth = node["windowWidth"].as<int>(projectConfig.targetGameWidth);
        if (!node["targetGameHeight"] && node["windowHeight"])
            projectConfig.targetGameHeight = node["windowHeight"].as<int>(projectConfig.targetGameHeight);

        if (projectConfig.targetGameWidth < 1)
            projectConfig.targetGameWidth = 1;
        if (projectConfig.targetGameHeight < 1)
            projectConfig.targetGameHeight = 1;
        
        
        return 0;
    }
} // end of Canis namespace
