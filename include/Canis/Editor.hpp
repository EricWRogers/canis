#include <Canis/Entity.hpp>
#if CANIS_CSHARP
#include <Canis/Scripting/CSharpRuntime.hpp>
#endif
#pragma once

#include <functional>
#include <memory>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <mutex>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Canis/UUID.hpp>
#include <Canis/ScriptDocument.hpp>
#include <Canis/ScriptWorkspace.hpp>
#include <Canis/EditorPanelMaximizer.hpp>
#include <Canis/Asset.hpp>
#include <Canis/IOManager.hpp>
#include <Canis/LightingBake.hpp>
#include <future>
#include <Canis/AssetHandle.hpp>
#include <Canis/PostProcessPipeline.hpp>
#include <Canis/Blockout.hpp>
#include <Canis/ComponentClipboard.hpp>
#if CANIS_EDITOR
#include <Canis/EditorRelease.hpp>
#endif

struct SDL_Process;

namespace Canis
{
    class Scene;
    class App;
    class Window;
    class Camera2D;
    class Entity;
    struct ScriptConf;
    struct SpriteEditorState;
    struct GameCodeObject;

    enum EditorMode
    {
        EDIT,
        PLAY,
        PAUSE,
        HIDDEN
    };

    enum GuizmoMode
    {
        LOCAL = 0,
        WORLD = 1,
    };

    struct AssetDragData
    {
        UUID uuid;
        char path[1024]; // full path to file
    };

    class Editor
    {
    friend class Scene;
    friend class App;
    friend struct EditorSceneTabsTestAccess;
    friend class McpBridge;

    public:
        void OpenScriptDocument(const std::filesystem::path& path, int line = 0, int column = 1);
        Editor() = default;
        ~Editor();
        void Init(Window* _window);
        void Draw(Scene* _scene, Window* _window, App* _app, GameCodeObject* _gameSharedLib, float _deltaTime);
        void BeginGameRender(Window* _window);
        void BeginPlayRender(Window* _window);
        void EndGameRender(Window* _window);
        void RenderGameDebug();
        unsigned int GetGameInputWindowID() const { return m_gameInputWindowID; }

        EditorMode GetMode() { return m_mode; }
        bool IsScriptEditorVisible() const { return m_showScriptEditor; }
        bool IsPlayPending() const { return m_playPending; }
        void RequestStopPlayMode() { m_stopPlayModeRequested = true; }
        bool ConsumeStopPlayModeRequest()
        {
            const bool requested = m_stopPlayModeRequested;
            m_stopPlayModeRequested = false;
            return requested;
        }
        void StopPlayMode();
        void SetVRPlayError(const std::string &_error) { m_vrPlayError = _error; }
        void FocusEntity(Canis::Entity* _entity);
        // Call after a scene command that does not use an edited property widget.
        void NotifySceneChanged() { m_sceneHistoryEditWasActive = true; }
        void DrawComponentValueMenu(Entity& entity, const ScriptConf& conf);
        void DrawManagedComponentValueMenu(Entity& entity, uint64_t token);
        void RevealAsset(const std::string& _path);
        void NavigateAssetReference(const std::string& _path);
        void OpenSpriteEditor(const std::string& _texturePath);
        bool BakeBlockoutEntity(Canis::Entity* _entity);
        void RebuildPrefabInstance(Canis::Entity* _entity);
        void RebuildAllPrefabInstances();
        void ApplyPrefabInstanceOverrides(Canis::Entity* _entity);
        void NotifyAnimationPropertyEdited(
            Canis::Entity& _entity,
            const std::string &_componentName,
            const std::string &_propertyName,
            AnimationValueType _type,
            AnimationInterpolation _interpolation,
            const AnimationValue &_value);

        // inspector variables
        void InputEntity(const std::string& _name, Entity& _variable);
        void InputEntity(const std::string& _name, const char* _idSuffix, Entity& _variable);
        void InputEntity(const std::string& _name, Canis::Entity* &_variable);
        void InputEntity(const std::string& _name, const char* _idSuffix, Canis::Entity* &_variable);
        void InputAudioAsset(const std::string& _name, Canis::AudioAssetHandle &_variable);
        void InputAudioAsset(const std::string& _name, const char* _idSuffix, Canis::AudioAssetHandle &_variable);
        void InputAnimationClip(const std::string& _name, Canis::AnimationClip2DID &_variable);
        void InputAnimationClip(const std::string& _name, const char* _idSuffix, Canis::AnimationClip2DID &_variable);
        void InputAnimationClipAsset(const std::string& _name, Canis::AnimationClipAssetHandle &_variable);
        void InputAnimationClipAsset(const std::string& _name, const char* _idSuffix, Canis::AnimationClipAssetHandle &_variable);
        void InputAnimatorControllerAsset(const std::string& _name, Canis::AnimatorControllerAssetHandle &_variable);
        void InputAnimatorControllerAsset(const std::string& _name, const char* _idSuffix, Canis::AnimatorControllerAssetHandle &_variable);
        void InputSceneAsset(const std::string& _name, Canis::SceneAssetHandle &_variable);
        void InputSceneAsset(const std::string& _name, const char* _idSuffix, Canis::SceneAssetHandle &_variable);
        void InputTextureAsset(const std::string&, const char*, Canis::TextureAssetHandle&);
        void InputMaterialAsset(const std::string&, const char*, Canis::MaterialAssetHandle&);
        void InputModelAsset(const std::string&, const char*, Canis::ModelAssetHandle&);
        bool InputTerrainAsset(const std::string& _name, Canis::TerrainAssetHandle &_variable);
        bool InputTerrainAsset(const std::string& _name, const char* _idSuffix, Canis::TerrainAssetHandle &_variable);
        //void InputScriptableEntity(const std::string& _name, const std::string& _script, );

        template <typename T, typename Drawer>
        void RegisterInspectorFieldDrawer(Drawer&& _drawer)
        {
            using FieldType = std::remove_cvref_t<T>;

            m_inspectorFieldDrawers[std::type_index(typeid(FieldType))] =
                [drawer = std::forward<Drawer>(_drawer)](Editor& _editor, const char* _label, const char* _idSuffix, void* _value) mutable
                {
                    drawer(_editor, _label, _idSuffix, *static_cast<FieldType*>(_value));
                };
        }

        template <typename T>
        void UnregisterInspectorFieldDrawer()
        {
            m_inspectorFieldDrawers.erase(std::type_index(typeid(std::remove_cvref_t<T>)));
        }

        template <typename T>
        bool DrawRegisteredInspectorField(const char* _label, const char* _idSuffix, T& _value)
        {
            auto drawerIt = m_inspectorFieldDrawers.find(std::type_index(typeid(std::remove_cvref_t<T>)));
            if (drawerIt == m_inspectorFieldDrawers.end())
                return false;

            drawerIt->second(*this, _label, _idSuffix, static_cast<void*>(&_value));
            return true;
        }
    private:
        ComponentClipboard m_componentClipboard;
        using InspectorFieldDrawer = std::function<void(Editor&, const char*, const char*, void*)>;

        struct AnimationRestoreBinding
        {
            std::string path = "";
            std::string component = "";
            std::string property = "";
            AnimationValue value = {};
        };

        struct SceneHistoryState
        {
            struct TerrainAssetSnapshot
            {
                std::string path = "";
                int version = 1;
                Canis::Vector2 size = Canis::Vector2(32.0f, 32.0f);
                float cellSize = 0.5f;
                std::vector<float> heights = {};
                std::vector<Canis::TerrainAsset::Layer> layers = {};
                Canis::UUID materialUUID = Canis::UUID(0);
                std::string materialPath = "";
                int selectedTool = 0;
                int selectedLayer = 0;
                float brushRadius = 1.5f;
                float brushStrength = 0.35f;
                float flattenHeight = 0.0f;
                int splatmapWidth = Canis::TerrainAsset::DefaultSplatmapResolution;
                int splatmapHeight = Canis::TerrainAsset::DefaultSplatmapResolution;
                std::vector<unsigned char> splatmap = {};
            };

            std::string sceneYaml = "";
            UUID selectedEntityUUID = UUID(0);
            std::vector<UUID> selectedEntityUUIDs = {};
            std::vector<UUID> hierarchyRootOrder = {};
            std::vector<TerrainAssetSnapshot> terrainAssets = {};
            UUID meshEntity = UUID(0);
            int meshSelectionMode = 2;
            std::vector<u32> meshSelection;
        };

        struct PendingHotReloadAsset
        {
            std::filesystem::file_time_type writeTime = {};
            float debounceSeconds = 0.0f;
        };

        struct SceneTabState
        {
            std::string path = "";
            SceneHistoryState workingState = {};
            SceneHistoryState savedState = {};
            std::vector<SceneHistoryState> undoStack = {};
            std::vector<SceneHistoryState> redoStack = {};
            SceneHistoryState historyCurrentState = {};
            SceneHistoryState historyPendingBeforeState = {};
            bool hasHistoryCurrentState = false;
            bool hasHistoryPendingBeforeState = false;
            bool historyEditWasActive = false;
            UUID meshEntity = UUID(0);
            int meshMode = 2;
            std::vector<u32> meshSelection;
        };

        struct ModelMaterialExportDialogState
        {
            std::mutex mutex = {};
            std::string modelPath = {};
            std::string defaultLocation = {};
            std::string selectedFolder = {};
            std::string error = {};
            bool active = false;
            bool pending = false;
            bool canceled = false;
        };

        void DrawMainDockspace();
        EditorPanelMaximizer m_panelMaximizer;
        void ApplyInternalSceneCamera(float _deltaTime);
        void DrawSceneView();
        void DrawSceneTabs();
        int DrawSceneToolbar();
        void DrawMeshEditToolbar();
        void DrawMeshEditViewport(bool _hovered);
        void ToggleMeshEdit();
        void FinishMeshOperation(bool _confirm);
        void BeginMeshOperation(int _operation);
        void ExitMeshEdit();
        Entity* MeshEditEntity() const;
        void InitializeSceneTabs();
        void StoreActiveSceneTab();
        void OpenSceneTab(const std::string &_path);
        void SwitchSceneTab(int _index);
        void CloseSceneTab(int _index, bool _discard = false);
        bool SaveActiveSceneTab();
        bool ResolveSceneTabClose(bool _save);
        void DrawSceneTabCloseDialog();
        bool IsSceneTabDirty(int _index) const;
        void DrawGameView();
        void PrepareSceneViewGizmo();
        void DrawSceneViewGizmo();
        void DrawEditorWindowMenu();
        void EnsureGameRenderTarget(int _width, int _height);
        void EnsureGamePickingRenderTarget(int _width, int _height);
        void EnsurePlayRenderTarget(int _width, int _height);
        void DestroyGameRenderTarget();
        void DestroyGamePickingRenderTarget();
        void DestroyPlayRenderTarget();
        void DrawInspectorPanel(bool _refresh);
        void DrawAddComponentDropDown(bool _refresh);
        //void DrawSystemPanel();
        bool IsDescendantOf(Canis::Entity* _parent, Canis::Entity* _potentialChild);
        void DrawHierarchyNode(Canis::Entity* _entity, std::vector<Canis::Entity*>& _entities,bool& _refresh);
        bool DrawHierarchyPanel();
        bool DrawHierarchyElement(int _index);
        void DrawEnvironment();
        void DrawAssetsPanel();
        struct AssetBrowser;
        std::shared_ptr<AssetBrowser> m_browser;
        void UpdateAssetBrowser();
        void AcceptHierarchyPrefabDrop(const std::filesystem::path &_folderPath);
        void DrawAssetCreateMenu(const std::filesystem::path &_folderPath);
        bool DrawAssetPreviewCard(
            const std::string &_assetPath,
            const std::string &_displayName,
            MetaFileAsset *_meta,
            bool _selected,
            float _cardWidth,
            float _cardHeight);
        bool GetMaterialPreviewTexture(const std::string &_materialPath, unsigned int &_textureId);
        unsigned int RenderAnimatorPreview(ModelAsset &model, const ModelAsset::Pose3D &pose,
                                           float yaw, float pitch, float zoom, float aspect);
        bool GetModelPreviewTexture(const std::string &_modelPath, unsigned int &_textureId);
        bool GetScenePreviewTexture(
            const std::string &_scenePath,
            uint64_t &_textureId,
            int &_width,
            int &_height);
        void DestroyAssetPreviewCache();
        void CacheSceneCameraFrameIfNeeded();
        void DrawScriptsPanel();
        void DrawScriptEditor();
        void TickScriptWorkspace();
        void DrawScriptTools(ScriptEditing::Document* active);
        void RequestScriptCompletion(ScriptEditing::Document& document);
        void AcceptScriptCompletion(ScriptEditing::Document& document);
        void DrawScriptIntellisense(ScriptEditing::Document& document, unsigned int codeId);
        void RestoreScriptSession();
        void SaveScriptSession();
        ScriptEditing::Workspace m_scriptWorkspace;

        bool SaveScriptDocuments(const std::string& onlyPath = {});
        bool m_syncScriptHeaders = true;
        bool m_scriptBuildOutputPinned = false;
        void DrawScriptBuildLog(const std::string& output);
        std::vector<ScriptEditing::Document> m_scriptDocuments;
        std::string m_activeScriptDocument;
        std::unordered_map<std::string, std::string> m_scriptTabFiles;
        std::string m_scriptEditorMessage;
        std::string m_scriptSearch;
        bool m_showScriptEditor = false;
        bool m_focusScriptDocument = false;
#if CANIS_CSHARP
        std::shared_ptr<Scripting::CSharpRuntime> m_csharp;
#endif
        bool m_csharpReloadOnSave = true;
        bool m_scriptBuildRequested = false;
        bool m_scriptsNeedBuild = false;
        int m_scriptGotoLine = 1;
        void DrawScriptDirectoryRecursive(const std::filesystem::path &_includeRoot, const std::filesystem::path &_currentDir, const std::filesystem::path &_sourceRoot);
        void CommitAssetRename();
        void CommitScriptFolderRename(const std::filesystem::path &_includeRoot, const std::filesystem::path &_sourceRoot);
        bool DrawModelAssetInspector(const std::string &_modelPath);
        bool DrawTextureAssetInspector(const std::string &_texturePath);
        bool DrawTextureAssetInspector(const std::vector<std::string> &_texturePaths);
        void SyncAssetSelection();
        void SelectAsset(const std::string &_path, bool _toggle, bool _range);
        void DrawSpriteEditor();
        std::shared_ptr<SpriteEditorState> m_spriteEditor;
        bool DrawMaterialAssetInspector(const std::string &_materialPath);
        bool DrawSkyboxAssetInspector(const std::string &_skyboxPath);
        bool DrawPostProcessAssetInspector(const std::string &_postProcessPath);
        bool DrawAnimationClipAssetInspector(const std::string &_animationClipPath);
        bool DrawAnimatorControllerAssetInspector(const std::string &_animatorControllerPath);
        bool DrawShaderGraphAssetInspector(const std::string &_shaderGraphPath);
        bool DrawTerrainAssetInspector(const std::string &_terrainPath);
        bool DrawTileMapBrush(bool hovered);
        UUID m_tileBrushTarget{0};
        int m_tileBrushColumn = -1, m_tileBrushRow = -1;
        bool m_tileBrushErase = false;
        void UpdateTerrainBrush();
        bool TryGetSceneViewMouseRay(Canis::Vector3 &_origin, Canis::Vector3 &_direction, float &_length) const;
        bool TryGetTerrainBrushHit(Canis::Entity *_entity, Canis::Vector3 &_localPoint, Canis::Vector3 &_worldPoint) const;
        bool TryGetTerrainBrushHit(Canis::Vector3 &_worldPoint, Canis::Entity *&_hitEntity, Canis::Vector3 &_hitLocalPoint) const;
        bool DrawTerrainExpansionGizmos(Canis::Entity *_selected, Canis::TerrainAsset *_selectedAsset);
        bool TryCreateAdjacentTerrainTile(Canis::Entity &_sourceEntity, Canis::TerrainAsset &_sourceAsset, const std::string &_sourceTerrainPath, int _direction);
        void RebuildTerrainEntity(Canis::Entity &_entity);
        void DrawAnimationWindow(float _deltaTime);
        void RestoreAnimationPreviewState();
        void CaptureAnimationLightingPreview();
        void RestoreAnimationLightingPreview();
        void DrawAnimatorWindow();
        bool DrawAnimatorDetails(AnimatorControllerAsset *controller, bool parameters);
        std::string ResolveRememberedAnimationClipPath() const;
        void RememberLastAnimationClipAssetPath(const std::string &_path);
        void ClearRememberedAnimationClipAssetPathIfMatches(const std::string &_path);
        void DrawShaderGraphWindow();
        void DrawProjectSettings();
        void DrawSystemPanel();
        void DrawConsolePanel();
        void DrawEditorPanel();
        std::string ResolveRememberedShaderGraphPath() const;
        void RememberLastShaderGraphAssetPath(const std::string &_path);
        void ClearRememberedShaderGraphAssetPathIfMatches(const std::string &_path);
        void ApplyEditorTheme(int _theme);
        void RefreshEditorFontOptions();
        void ApplyEditorFont(const std::string &_fontPath);
        void QueueEditorFontApply(const std::string &_fontPath, bool _saveConfig);
        void DrawReloadBuildPopup();
        void FinalizeReloadBuildIfReady();
        void FrameEntityInScene(Canis::Entity *_entity);
        Canis::Entity* RebuildPrefabInstanceNow(Canis::Entity* _entity, bool _focusSelection);
        void ProcessQueuedPrefabRebuilds();
        void RequestHierarchyReveal(Canis::Entity *_entity);
        void ResetSceneHistory();
        void BeginSceneHistoryFrame();
        void EndSceneHistoryFrame();
        void FlushSceneHistoryPendingChange();
        void CommitSceneHistoryPendingChange();
        void CommitSceneHistoryImmediateChange(const SceneHistoryState &_beforeState);
        void UndoSceneEdit();
        void RedoSceneEdit();
        bool CanUndoSceneEdit() const;
        bool CanRedoSceneEdit() const;
        bool HandleSceneHistoryShortcuts(float &_hotKeyCoolDown, float _hotKeyReset);
        bool RemoveSceneEntity(Canis::Entity *_entity);
        bool HandleSceneViewDeleteShortcut();
        bool CanTrackSceneHistory() const;
        bool IsSceneHistoryEditInProgress() const;
        SceneHistoryState CaptureSceneHistoryState() const;
        std::vector<SceneHistoryState::TerrainAssetSnapshot> CaptureTerrainAssetHistory() const;
        bool TerrainAssetSnapshotEquals(
            const SceneHistoryState::TerrainAssetSnapshot &_left,
            const SceneHistoryState::TerrainAssetSnapshot &_right) const;
        bool TerrainAssetHistoryEquals(
            const std::vector<SceneHistoryState::TerrainAssetSnapshot> &_left,
            const std::vector<SceneHistoryState::TerrainAssetSnapshot> &_right) const;
        void RestoreTerrainAssetHistory(const std::vector<SceneHistoryState::TerrainAssetSnapshot> &_snapshots);
        bool SceneHistoryContentEquals(const SceneHistoryState &_left, const SceneHistoryState &_right) const;
        void PushSceneUndoState(const SceneHistoryState &_state);
        void RestoreSceneHistoryState(const SceneHistoryState &_state, bool keepTileBrush = false);
        void ReleasePlayMouseCapture();
        void UpdatePlayMouseCapture();
        void PrimeAssetHotReloadState();
        void PollAssetHotReload(float _deltaTime);
        void RequestModelMaterialExport(const std::string &_modelPath);
        void ProcessModelMaterialExportDialog();
        void ResetVertexSnapDrag();
        bool TryApplyVertexSnap(Canis::Entity *_selected, const Matrix4 &_selectedWorldMatrix, Vector3 &_worldPosition, const Vector3 &_dragDelta);
        void LoadSceneCameraConfig();
        void SaveSceneCameraConfig();
        void MarkSceneCameraConfigDirty();
        void UpdateSceneCameraConfigAutosave(float _deltaTime);
        bool SaveSceneTerrainAssets();
        void SelectEntity(Canis::Entity *_entity, bool _additive, bool _toggle);
        bool IsEntitySelected(const Canis::Entity *_entity) const;
        std::vector<Canis::Entity*> GetSelectedEntities() const;
        bool DuplicateSelectedEntities();
        bool DropSelectedEntitiesToFloor();
        void StartPlayModeAt(const Canis::Vector3 *_position);

        void SelectSprite2D();
        void SelectModel3D();
        void DrawBoundingBox(Camera2D *_camera2D);
        void DrawSelectionMouseDebug(Camera2D *_camera2D);

        //bool IsDescendantOf(Entity _potentialAncestor, Entity _entity);

        //SceneManager& GetSceneManager();

        // this should be a seperate system that runs after editor draw
        // that can take elements to draw queue them then draw at the end of a frame
        enum DebugDraw
        {
            NONE,
            RECT,
        };

        enum SceneCameraMode
        {
            SCENE_CAMERA_3D = 0,
            SCENE_CAMERA_2D = 1,
        };

        Scene *m_scene = nullptr;
        App *m_app = nullptr;
        Window* m_window = nullptr;
        GameCodeObject* m_gameSharedLib = nullptr;
        int m_index = 0;
        bool m_forceRefresh = false;
        EditorMode m_mode = EditorMode::EDIT;
        int m_vrFoveation = 0; // Auto, fixed, eye-tracked, off.
        int m_playTarget = 0; // Desktop, Headset, VR Simulation.
        int m_vrPreviewEye = 0; // Both eyes, left eye, right eye (editor preview only).
        bool m_playPending = false;
        bool m_pendingPlayHasPosition = false;
        Vector3 m_pendingPlayPosition = Vector3(0);
        uint64_t m_pendingPlayEpoch = 0;
        std::string m_playStatus;
        std::string m_vrPlayError;
        DebugDraw m_debugDraw = DebugDraw::NONE;
        SceneCameraMode m_sceneCameraMode = SceneCameraMode::SCENE_CAMERA_3D;
        GuizmoMode m_guizmoMode = GuizmoMode::WORLD;
        std::vector<std::string> m_assetPaths = {};
        Vector3 m_editorCamera3DPosition = Vector3(0.0f, 2.0f, 8.0f);
        float m_editorCamera3DYaw = -90.0f;
        float m_editorCamera3DPitch = -12.0f;
        float m_editorCamera3DFovDegrees = 60.0f;
        float m_editorCamera3DMoveSpeed = 8.0f;
        float m_editorCamera3DLookSensitivity = 0.12f;
        Vector2 m_editorCamera2DPosition = Vector2(0.0f);
        float m_editorCamera2DScale = 1.0f;
        Vector2 m_selectionMouseWorld = Vector2(0.0f);

        // asset panel
        bool m_isRenamingAsset = false;
        bool m_focusAssetRenameInput = false;
        std::string m_renamingPath;
        char m_renameBuffer[256] = {};
        std::string m_selectedAssetPath = {};
        std::vector<std::string> m_selectedAssetPaths;
        std::string m_assetSelectionAnchor;
        std::vector<std::string> m_visibleAssetPaths;
        std::string m_pendingAssetSelection;
        bool m_pendingAssetToggle = false;
        bool m_pendingAssetRange = false;
        std::string m_assetSearch = {};
        std::string m_assetRevealTargetPath = {};
        std::vector<std::string> m_assetRevealFolders = {};
        bool m_focusAssetsPanel = false;
        std::string m_prefabDropStatus = {};
        struct MaterialPreviewCacheEntry
        {
            RenderTarget renderTarget = {};
            std::filesystem::file_time_type writeTime = std::filesystem::file_time_type::min();
            double lastRenderSeconds = -1.0;
            double lastSourceCheckSeconds = -1.0;
            bool diskCacheChecked = false;
        };
        std::unordered_map<std::string, MaterialPreviewCacheEntry> m_materialPreviewCache = {};
        std::unordered_map<std::string, MaterialPreviewCacheEntry> m_modelPreviewCache = {};
        struct ScenePreviewCacheEntry
        {
            uint64_t image = 0;
            int width = 0, height = 0;
            std::filesystem::file_time_type writeTime = std::filesystem::file_time_type::min();
        };
        std::unordered_map<std::string, ScenePreviewCacheEntry> m_scenePreviewCache = {};
        double m_lastSceneCameraCacheSeconds = -1.0;
        std::string m_lastSceneCameraCachePath = {};
        std::string m_selectedScriptPath = {};
        std::string m_animationClipStatePath = {};
        std::string m_animatorStatePath = {};
        int m_animationSelectedTrack = -1;
        int m_animationSelectedEvent = -1;
        int m_animatorSelectedState = -1;
        int m_animatorSelectedTransition = -1;
        int m_animationFirstFrame = 0;
        bool m_animationExpanded = true;
        bool m_animationPreviewEnabled = true;
        bool m_animationRecordEnabled = false;
        bool m_animationPlaying = false;
        bool m_animationLoopPreview = true;
        bool m_animationShowCurves = false;
        float m_animationPlaybackSpeed = 1.0f;
        float m_animationTimelineZoom = 1.0f;
        float m_animationTimelineStart = 0.0f;
        bool m_animationSnapToFrames = true;
        float m_animationTime = 0.0f;
        UUID m_animationTargetUUID = UUID(0);
        UUID m_animationPreviewTargetUUID = UUID(0);
        std::string m_animationPreviewClipPath = {};
        std::vector<AnimationRestoreBinding> m_animationRestoreBindings = {};
        struct AnimationLightingPreviewState
        {
            Scene* scene = nullptr;
            std::string path, from, to;
            float blend = 0;
            float wetnessAmount = 0;
            bool captured = false, active = false;
        } m_animationLightingPreview;
        std::string m_animationAddPropertySearch = {};
        std::string m_shaderGraphStatePath = {};
        int m_shaderGraphSelectedNodeId = -1;
        bool m_openScriptCreatePopup = false;
        bool m_focusScriptCreateNameInput = false;
        char m_scriptCreateNameBuffer[128] = {};
        std::string m_scriptCreateTargetDir = {};
        std::string m_scriptCreateError = {};
        int m_scriptCreateTypeSelection = 0;
        bool m_isRenamingScriptFolder = false;
        bool m_focusScriptFolderRenameInput = false;
        char m_scriptFolderRenameBuffer[128] = {};
        std::string m_scriptFolderRenamingPath = {};
        std::string m_scriptFolderRenameError = {};
        int m_editorThemeSelection = 0;
        int m_editorFontSelection = 0;
        float m_editorUiScale = 1.0f;
        float m_editorFontScale = 1.0f;
        void SyncPanelVisibility(bool _restore);
        bool m_showScenePanel = true;
        bool m_showGamePanel = true;
        bool m_focusGamePanelNextFrame = false;
        bool m_showHierarchyPanel = true;
        bool m_showInspectorPanel = true;
        bool m_showEnvironmentPanel = true;
        std::future<LightingBakeResult> m_environmentBakeJob;
        std::atomic<bool> m_environmentBakeCancel{false};
        bool m_environmentBakeRunning = false;
        std::string m_environmentBakeStatus;
        std::future<LightingScenarioBakeResult> m_lightingScenarioBakeJob;
        struct LightingScenarioValidation {
            std::string scenePath, sourceHash;
            std::unordered_map<std::string,std::string> errors;
            std::unordered_map<std::string,std::string> authoringHashes, settingsHashes;
            std::unordered_map<std::string,std::pair<float,int>> qualities;
        };
        std::future<LightingScenarioValidation> m_lightingScenarioCheckJob;
        std::unordered_map<std::string,std::string> m_lightingScenarioValidationErrors;
        std::unordered_map<std::string,std::string> m_lightingScenarioAuthoringHashes, m_lightingScenarioSettingsHashes;
        std::unordered_map<std::string,std::pair<float,int>> m_lightingScenarioQualities;
        std::atomic<bool> m_lightingScenarioBakeCancel{false};
        std::mutex m_lightingScenarioBakeMutex;
        bool m_lightingScenarioBakeRunning = false;
        std::string m_lightingScenarioBakeProgress, m_lightingScenarioStatus;
        std::string m_selectedLightingScenario, m_lightingScenarioPreviewFrom, m_lightingScenarioPreviewTo;
        std::string m_lightingScenarioCheckedPath, m_lightingScenarioSourceHash;
        float m_lightingScenarioPreviewAmount = 0, m_lightingScenarioSpacing = 1.8f;
        int m_lightingScenarioSamples = 4;
        bool m_lightingScenarioPreviewEnabled = false;
        double m_lightingScenarioNextCheck = 0;
        void DrawLightingScenarios();
        void DrawCloudVolume();
        void DrawSurfaceWetness();
        void StartLightingScenarioBake(bool all);
        void UpdateLightingScenarioBake();
        void StartEnvironmentBake();
        void UpdateEnvironmentBake();
        bool m_showSystemsPanel = false;
        bool m_showAssetsPanel = true;
        bool m_showScriptsPanel = true;
        bool m_showAnimationPanel = true;
        bool m_showAnimatorPanel = true;
        bool m_showShaderGraphPanel = true;
        bool m_showProjectSettingsPanel = true;
        bool m_showInputActionsPanel = false;
        bool m_showConsolePanel = true;
        bool m_playViewHovered = false;
        bool m_playMouseCaptured = false;
        bool m_sceneViewClicked = false;
        bool m_sceneViewFocused = false;
        bool m_sceneCameraConfigDirty = false;
        float m_sceneCameraConfigSaveDelay = 0.0f;
        bool m_vertexSnappingEnabled = false;
        bool m_showBlockoutGrid = true;
        bool m_gridSnappingEnabled = true;
        float m_translationSnap = 0.25f;
        float m_rotationSnapDegrees = 15.0f;
        float m_scaleSnap = 0.25f;
        Vector3 m_blockoutPlacementPosition = Vector3(0.0f);
        Vector3 m_playPlacementPosition = Vector3(0.0f);
        std::vector<UUID> m_selectedEntityUUIDs = {};
        int m_blockoutDrawType = -1;
        UUID m_meshEditEntity = UUID(0);
        int m_meshSelectMode = 2;
        std::vector<u32> m_meshSelection;
        std::vector<std::pair<u32,u32>> m_meshEdges;
        int m_meshOperation = 0; // 1 move, 2 rotate, 3 scale, 4 extrude, 5 loop
        int m_meshAxis = -1;
        bool m_meshPlaneConstraint = false;
        int m_meshCutCount = 1;
        int m_meshHover = -1;
        std::pair<u32,u32> m_meshLoopEdge = {0,0};
        Vector2 m_meshDragStart = Vector2(0);
        float m_meshAmount = 0;
        std::string m_meshNumeric;
        std::string m_meshError;
        EditableBlockoutMesh m_meshBefore;
        EditableBlockoutMesh m_meshPreview;
        SceneHistoryState m_meshHistoryBefore;
        bool m_meshBoxSelect = false;
        bool m_meshDeleteRequested = false;
        int m_meshGizmoMode = 0;
        Matrix4 m_meshGizmoStart = Matrix4(1);
        Matrix4 m_meshGizmoCurrent = Matrix4(1);
        bool m_blockoutDrawActive = false;
        UUID m_blockoutDrawEntity = UUID(0);
        Vector3 m_blockoutDrawStart = Vector3(0.0f);
        float m_blockoutDrawStartMouseY = 0.0f;
        SceneHistoryState m_blockoutDrawBeforeState = {};
        bool m_marqueeSelectActive = false;
        Vector2 m_marqueeSelectStart = Vector2(0.0f);
        bool m_vertexSnapDragActive = false;
        int m_vertexSnapAxesMask = 0;
        Vector3 m_vertexSnapDragDirection = Vector3(0.0f);
        bool m_terrainToolEnabled = false;
        bool m_terrainStrokeActive = false;
        Canis::UUID m_terrainStrokeEntity = Canis::UUID(0);
        SceneHistoryState m_terrainStrokeBeforeState = {};
        bool m_terrainBrushDebugValid = false;
        int m_terrainBrushDebugX = 0;
        int m_terrainBrushDebugZ = 0;
        unsigned char m_terrainBrushDebugWeights[4] = {0, 0, 0, 0};
        float m_assetHotReloadPollTimer = 0.0f;
        bool m_hotReloadAssets = true;
        std::vector<std::string> m_editorFontPaths = {};
        std::vector<std::string> m_editorFontLabels = {};
        bool m_editorFontApplyQueued = false;
        bool m_editorFontApplyShouldSaveConfig = false;
        std::string m_queuedEditorFontPath = {};
#if CANIS_EDITOR
        EditorRelease m_release;
#endif
        std::thread m_reloadBuildThread = {};
        std::mutex m_reloadBuildMutex = {};
        std::string m_reloadBuildCommand = {};
        std::string m_reloadBuildOutput = {};
        std::string m_reloadBuildBackupPath = {};
        bool m_reloadBuildInProgress = false;
        bool m_reloadBuildFinished = false;
        bool m_reloadBuildSucceeded = false;
        bool m_reloadBuildAwaitingFinalize = false;
        bool m_showReloadBuildPopup = false;
        bool m_openReloadBuildPopup = false;
        bool m_reloadBuildAutoCloseOnSuccess = false;
        int m_reloadBuildExitCode = -1;
        std::uint64_t m_reloadBuildStartTicks = 0;
        std::vector<UUID> m_hierarchyRootOrder = {};
        std::vector<SceneTabState> m_sceneTabs = {};
        int m_activeSceneTab = -1;
        int m_sceneTabSelectionRequest = -1;
        int m_pendingSceneTabClose = -1;
        std::string m_sceneTabCloseError;
        std::vector<UUID> m_queuedPrefabInstanceRebuilds = {};
        bool m_rebuildAllPrefabInstancesRequested = false;
        UUID m_hierarchyRevealTargetUUID = UUID(0);
        std::vector<UUID> m_hierarchyRevealPath = {};
        std::vector<SceneHistoryState> m_sceneUndoStack = {};
        std::vector<SceneHistoryState> m_sceneRedoStack = {};
        SceneHistoryState m_sceneHistoryCurrentState = {};
        SceneHistoryState m_sceneHistoryPendingBeforeState = {};
        bool m_hasSceneHistoryCurrentState = false;
        bool m_hasSceneHistoryPendingBeforeState = false;
        bool m_sceneHistoryEditWasActive = false;
        bool m_sceneHistoryRestoring = false;
        std::unordered_map<std::string, std::filesystem::file_time_type> m_assetHotReloadWriteTimes = {};
        std::shared_ptr<const AssetDirectorySnapshot> m_assetHotReloadSnapshot;
        std::future<std::shared_ptr<const AssetDirectorySnapshot>> m_assetHotReloadScan;
        std::unordered_map<std::string, PendingHotReloadAsset> m_pendingHotReloadAssets = {};
        ModelMaterialExportDialogState m_modelMaterialExportDialog = {};
        std::string m_consoleSearch = {};
        bool m_consoleShowLogs = true;
        bool m_consoleShowWarnings = true;
        bool m_consoleShowErrors = true;
        bool m_consoleShowFatal = true;
        bool m_consoleAutoScroll = true;
        bool m_consoleCollapseDuplicates = false;
        uint64_t m_consoleLastEntryId = 0u;

        unsigned int m_gameFramebuffer = 0;
        unsigned int m_gameColorTexture = 0;
        unsigned int m_gameDepthRbo = 0;
        RenderTarget m_gameViewPostProcessTarget = {};
        RenderTarget m_sceneThumbnailTarget = {};
        RenderTarget m_animatorPreviewTarget = {};
        unsigned int m_gamePickingFramebuffer = 0;
        unsigned int m_gamePickingColorTexture = 0;
        unsigned int m_gamePickingDepthRbo = 0;
        Matrix4 m_gameRenderProjection = Matrix4(1.0f);
        Matrix4 m_gameRenderView = Matrix4(1.0f);
        int m_gameFirstPass = 0; // post passes before it ran while the view was drawn
        int m_gameViewportWidth = 0;
        int m_gameViewportHeight = 0;
        float m_gameViewportPosX = 0.0f;
        float m_gameViewportPosY = 0.0f;
        float m_gameViewportDrawWidth = 0.0f;
        float m_gameViewportDrawHeight = 0.0f;
        unsigned int m_gameViewportId = 0;
        bool m_gameViewHovered = false;
        int m_gameTextureWidth = 0;
        int m_gameTextureHeight = 0;
        int m_gamePickingTextureWidth = 0;
        int m_gamePickingTextureHeight = 0;

        unsigned int m_playFramebuffer = 0;
        unsigned int m_playColorTexture = 0;
        unsigned int m_playDepthRbo = 0;
        RenderTarget m_playViewPostProcessTarget = {};
        Matrix4 m_playRenderProjection = Matrix4(1.0f);
        Matrix4 m_playRenderView = Matrix4(1.0f);
        int m_playFirstPass = 0;
        int m_playViewportWidth = 0;
        int m_playViewportHeight = 0;
        float m_playViewportPosX = 0.0f;
        float m_playViewportPosY = 0.0f;
        float m_playViewportDrawWidth = 0.0f;
        float m_playViewportDrawHeight = 0.0f;
        int m_playTextureWidth = 0;
        int m_playTextureHeight = 0;

        unsigned int m_mainDockspaceID = 0;
        unsigned int m_gameInputWindowID = 0;
        std::unordered_map<std::type_index, InspectorFieldDrawer> m_inspectorFieldDrawers = {};
        int m_addComponentSelection = 0;
        std::string m_addComponentSearch = {};
        bool m_focusAddComponentSearch = false;
        bool m_stopPlayModeRequested = false;
    };
}
