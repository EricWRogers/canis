#pragma once
#include <Canis/DirectionalShadowFit.hpp>
#include <Canis/System.hpp>
#include <Canis/PostProcessPipeline.hpp>
#include <Canis/Math.hpp>
#include <Canis/LightingProbe.hpp>
#include <Canis/LightingScenario.hpp>
#include <memory>
#include <unordered_map>

namespace Canis
{
    namespace WebGPU { struct MaterialImage; }
    class Shader;
    struct Model;
    struct MeshRendererCache;

    class MeshRenderer3DSystem : public System
    {
    public:
        MeshRenderer3DSystem() : System() { m_name = type_name<MeshRenderer3DSystem>(); }

        void InvalidateLightingProbes() { m_probesDirty=true; m_forceProbeCapture=true; }
        int ReadyLightingProbeCount() const { return (m_scenarioProbeArray || m_inspectionProbes || !m_inspectionProbePixels.empty()) ? int(m_probeSettings.size()) : int(m_probeTextures.size()); }
        // Explicit bake/prepare action may capture; ordinary rendering only loads caches.
        bool PrepareLightingScenarios(bool captureMissing, std::string& error);
        // Scene-load preparation may repair probe caches before gameplay. It
        // never rebakes geometry or accepts incompatible surface lighting.
        bool LoadLightingScenarios(std::string& error);
        bool LightingScenariosReady() const { return m_scenariosReady; }
        bool LightingScenarioProbesReady(const std::string& id) const;
        const std::string& LightingScenariosError() const { return m_scenarioError; }
        void InvalidateStaticShadowCache() { m_farShadow.cacheValid = m_nearShadow.cacheValid = m_closeShadow.cacheValid = false; }
        bool HasStaticShadowCache() const { return m_farShadow.cacheValid; }
        // Prepare a static material on the next normal camera pass.
        enum class MaterialPass { Opaque, Transparent };
        bool QueueMaterialWarmup(const std::string& modelPath, const std::string& materialPath, MaterialPass pass);
        void Create() override;
        void Ready() override;
        void Update(entt::registry &_registry, float _deltaTime) override;
        void OnDestroy() override;

        // Share the light-space map across eye renders, refreshing on every stereo frame.
        void BeginStereoFrame(const Vector3& shadowCenter)
        {
            m_stereoFrame = true;
            m_stereoShadowReady = false;
            m_stereoPrepared = false;
            m_stereoShadowCenter = shadowCenter;
        }
        void EndStereoFrame() { m_stereoFrame = m_stereoShadowReady = m_stereoPrepared = false; m_stereoPass = 0; }
        // 0: normal, 1: opaque geometry into two indexed viewports, 2: per-eye remainder.
        void SetStereoPass(int pass) { m_stereoPass = pass; }
        void SetStereoViews(const Matrix4& left, const Matrix4& right,
                            const Matrix4& leftProjection, const Matrix4& rightProjection,
                            const Vector3& leftEye, const Vector3& rightEye) {
            m_stereoViews[0]=left; m_stereoViews[1]=right;
            m_stereoProjections[0]=leftProjection; m_stereoProjections[1]=rightProjection;
            m_stereoEyes[0]=leftEye; m_stereoEyes[1]=rightEye;
        }

        const PostProcessEnvironment &GetPostProcessEnvironment() const { return m_postProcessEnvironment; }
        // The passes that follow the next frame on a picture of this size, and null after it. With a distance
        // fog pass among them, the frame runs those up to it before it draws blended things.
        void SetPostProcess(const PostProcessAsset *asset, int width = 0, int height = 0)
        {
            m_postProcess = asset;
            m_postProcessWidth = width;
            m_postProcessHeight = height;
            if (asset) m_postProcessEnvironment.firstPass = 0;
        }

    private:
        PostProcessEnvironment m_postProcessEnvironment;
        const PostProcessAsset *m_postProcess = nullptr;
        int m_postProcessWidth = 0, m_postProcessHeight = 0;
        bool m_capturingProbe=false, m_probesDirty=true, m_forceProbeCapture=false;
        Matrix4 m_probeView{1}, m_probeProjection{1};
        Vector3 m_probePosition{0};
        float m_probeNear=.1f, m_probeFar=100;
        std::vector<LightingProbe> m_probeSettings;
        std::vector<float> m_inspectionProbePixels;
        std::shared_ptr<WebGPU::MaterialImage> m_inspectionProbes;
        unsigned int m_scenarioProbeArray=0;
#if defined(__APPLE__)
        unsigned int m_emptyProbeArray=0;
#endif
        bool m_scenariosReady=false;
        bool m_scenarioProbeRepairable=false;
        std::string m_scenarioError, m_scenarioProbeSignature;
        std::vector<std::string> m_scenarioProbeIds;
        std::unordered_map<std::string,std::string> m_scenarioReadySignatures;
        std::vector<std::array<Vector3,9>> m_scenarioProbeIrradiance;
        const LightingScenario* m_probeCaptureScenario=nullptr;
        LightingScenarioBlend RenderLightingScenario() const;
        std::vector<unsigned int> m_probeTextures;
        std::vector<std::array<Vector3,9>> m_probeIrradiance;
        void CaptureNativeProbe(const LightingProbe &, const LightingScenario *, std::vector<float> &, std::array<Vector3,9> &);
        void UpdateLightingProbes(entt::registry& registry);
        void BindLightingProbes(Shader& shader);
        void DestroyLightingProbes();
        int m_stereoPass = 0;
        Matrix4 m_stereoViews[2]{Matrix4(1),Matrix4(1)}, m_stereoProjections[2]{Matrix4(1),Matrix4(1)};
        Vector3 m_stereoEyes[2]{};
        bool m_stereoFrame = false;
        float m_stereoShaderTime = 0.f;
        bool m_stereoPrepared = false;
        bool m_stereoShadowReady = false;
        Vector3 m_stereoShadowCenter{0.0f};
        std::shared_ptr<MeshRendererCache> m_batchCache;
        const Matrix4& RenderMatrix(entt::entity handle, const Transform& transform);
        bool LODBounds(entt::entity handle, const Model& model, Vector3& low, Vector3& high);
        int RenderModelId(entt::entity handle, const Model& model) const;
        int ShadowModelId(entt::entity handle, const Model& model) const;
        Color LODColor(entt::entity handle, Color color) const;
        void SelectLODs(entt::registry& registry, const Matrix4& view, const Matrix4& projection, uint64_t viewKey);
        static constexpr int kMaxPointLights = 8;

        Shader *m_shader = nullptr;
        Shader *m_trailShader = nullptr;
        unsigned int m_trailVao = 0, m_trailVbo = 0;
        void DrawTrails(entt::registry& registry, const Matrix4& projection, const Matrix4& view, Vector3 cameraPosition, const DistanceHaze& haze);
        Shader *m_skyboxShader = nullptr;
        Shader *m_shadowShader = nullptr;
        Shader *m_colliderDebugShader = nullptr;
        unsigned int m_skyboxVao = 0;
        unsigned int m_skyboxVbo = 0;
        unsigned int m_cloudNoiseTexture = 0;
        unsigned int m_colliderDebugVao = 0;
        unsigned int m_colliderDebugVbo = 0;
        unsigned int m_debugGizmoVao = 0;
        unsigned int m_debugGizmoVbo = 0;
        unsigned int m_materialSampler = 0;
        struct { unsigned int framebuffer = 0, color = 0, depth = 0; int width = 0, height = 0, samples = 0, target = 0; bool ready = false; } m_edges;
        bool BeginSmoothEdges(int samples);
        void EndSmoothEdges();
        void ReleaseSmoothEdges();
        unsigned int m_softColorTexture = 0;
        int m_softColorWidth = 0, m_softColorHeight = 0;
        unsigned int m_softDepthTexture = 0;
        int m_softDepthWidth = 0, m_softDepthHeight = 0;
        float m_effectTime = 0;
        struct StaticShadowCaster {
            const void* asset=nullptr;
            uint64_t revision=0;
            int node=-1;
            bool applyNode=true;
            Matrix4 matrix{1};
            bool operator==(const StaticShadowCaster&) const = default;
        };
        struct ShadowMap
        {
            unsigned int framebuffer = 0, texture = 0;
            unsigned int cacheFramebuffer = 0, cacheTexture = 0;
            int size = 0, cacheProgram = 0;
            bool cacheValid = false;
            glm::ivec4 dynamicRect{0}; // Min inclusive, max exclusive in shadow texels.
            Matrix4 matrix{1}, cacheMatrix{1};
            Vector2 scale{1}; // World units per texel, light-space depth range.
            std::vector<StaticShadowCaster> cachedCasters;
        };
        ShadowMap m_farShadow, m_nearShadow, m_closeShadow; // the last one for the people close to the camera


        void CreateSkyboxGeometry();
        void CreateCloudNoiseTexture();
        void DrawSkybox(const Matrix4 &_projection, const Matrix4 &_view);
        void CreateColliderDebugGeometry();
        void DrawColliderDebugLines(entt::registry &_registry, const Matrix4 &_projection, const Matrix4 &_view);
        void CreateDebugGizmoGeometry();
        void DrawDebugGizmoLines(const Matrix4 &_projection, const Matrix4 &_view);
        void ResizeShadowMap(ShadowMap &_map, int _size);
        ShadowCloseUp FindCloseUp(entt::registry &_registry, const Matrix4 &_projection, const Matrix4 &_inverseView);
        void RenderDirectionalShadowMap(ShadowMap &_map, entt::registry &_registry, const DirectionalShadowFit &_fit);
        void RenderDirectionalShadowMap(ShadowMap &_map, entt::registry &_registry,
                                        const Matrix4 &_inverseProjection, const Matrix4 &_inverseView,
                                        const Vector3 &_cameraPosition, const Vector3 &_lightDirection,
                                        float _reach, float _minimumExtent, float _snapDistance, float _minimumDepth);
    };
} // end of Canis namespace
