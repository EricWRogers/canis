#pragma once
#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include <map>

#include <Canis/Shader.hpp>
#include <Canis/BakedVisibility.hpp>
#include <Canis/Data/GLTexture.hpp>
#include <Canis/Data/Character.hpp>

#include <Canis/UUID.hpp>
#include <Canis/Data/Types.hpp>
#include <Canis/AnimationTypes.hpp>
#include <Canis/AssetHandle.hpp>
#include <Canis/TextureImport.hpp>

namespace Canis
{
    namespace AnimatorMotion { struct RigCache; }
    typedef i32 AnimationClip2DID;
    typedef i32 ModelID;

    class Asset
    {
    public:
        Asset();
        ~Asset();

        Asset(const Asset &) = delete;
        Asset &operator=(const Asset &) = delete;

        virtual bool Load(std::string _path) = 0;
        virtual bool Free() = 0;
    };

    namespace WebGPU { struct MaterialImage; struct ResidentMesh; }

    class TextureAsset : public Asset
    {
    private:
        GLTexture m_texture{};
        std::string m_path = "";
        TextureImportSettings m_importSettings{};
        std::shared_ptr<WebGPU::MaterialImage> m_inspectionImage;

    public:
        bool Load(std::string _path) override;
        bool Reload(std::string _path);
        bool LoadDecoded(const std::string &path, const struct DecodedImage &image);
        bool Free() override;
#ifdef CANIS_WEBGPU_PREVIEW
        std::shared_ptr<WebGPU::MaterialImage> GetInspectionImage();
#endif
        GLTexture GetGLTexture() { return m_texture; }
        GLTexture *GetPointerToTexture() { return &m_texture; }
        std::string GetPath() { return m_path; }
        const TextureImportSettings &GetImportSettings() const { return m_importSettings; }
    };

    class SkyboxAsset : public Asset
    {
    private:
        unsigned int m_cubemapTexture = 0;
        bool m_loaded = false;

    public:
        bool Load(std::string _path) override;
        bool Free() override;
        unsigned int GetTexture() const { return m_cubemapTexture; }
        bool IsLoaded() const { return m_loaded; }
    };

    struct PostProcessPass
    {
        std::string name = "";
        std::string shaderPath = "";
        i32 shaderId = -1;
        bool enabled = true;
        float exposure = 1.0f;
        float contrast = 1.05f;
        float saturation = 1.0f;
        float bloomThreshold = 0.5f;
        float bloomIntensity = 0.85f;
        float bloomRadius = 24.0f;
        float ssaoRadius = 0.85f;
        float ssaoBias = 0.025f;
        float ssaoStrength = 1.25f;
        float ssaoDistance = 0.0f; // metres. Above 0, soft shade where things meet, in place of the radius in pixels
        float fogClearDistance = 72.0f;
        float fogDensity = 0.009f;
        float fogHeight = 12.0f;
        float fogHeightFalloff = 0.16f;
        float fogMaxOpacity = 0.8f;
        Vector3 fogColor = Vector3(0.26f,0.34f,0.38f);
        float blurStartDistance = 72.0f;
        float blurEndDistance = 240.0f;
        float distanceBlurRadius = 4.0f;
        float distanceBlurStrength = 1.0f;
    };

    class ShaderAsset : public Asset
    {
    private:
        Canis::Shader *m_shader;
        bool m_graphInstancing=false, m_vertexDeformation=true, m_shaderGraph=false;

    public:
        ShaderAsset() { m_shader = new Canis::Shader(); }

        bool Load(std::string _path) override;
        bool Free() override;

        Canis::Shader *GetShader() { return m_shader; }
        void LoadGraphSources(const std::string &path, const std::string &vertex, const std::string &fragment,
                              bool instancing, bool deformation);
        bool SupportsGraphInstancing() const { return m_graphInstancing; }
        bool IsShaderGraph() const { return m_shaderGraph; }
        bool HasVertexDeformation() const { return m_vertexDeformation; }
    };

    class PostProcessAsset : public Asset
    {
    private:
        std::string m_path = "";
        std::vector<PostProcessPass> m_passes = {};

    public:
        bool Load(std::string _path) override;
        bool Free() override;

        const std::string& GetPath() const { return m_path; }
        const std::vector<PostProcessPass>& GetPasses() const { return m_passes; }
        std::vector<PostProcessPass>& GetPasses() { return m_passes; }
    };

    class TextAsset : public Asset
    {
    private:
        std::string m_path = "";
        unsigned int m_texture = 0;
        unsigned int m_vao = 0;
        unsigned int m_vbo = 0;
        unsigned int m_fontSize = 0;
        struct FontAtlas;
        std::shared_ptr<FontAtlas> m_atlas;
        bool m_sdf = false;
        static const int atlasWidth = 1024;
        static const int atlasHeight = 1024;
    public:
        explicit TextAsset(unsigned int _fontSize) : m_fontSize(_fontSize) {}

        Character characters[127];

        bool Load(std::string _path) override;
        bool Free() override;
        unsigned int GetTexture() { return m_texture; }
        unsigned int GetVAO() { return m_vao; }
        unsigned int GetVBO() { return m_vbo; }
        unsigned int GetFontSize() { return m_fontSize; }
        bool IsSignedDistance() const { return m_sdf; }
        bool UsesFixedStrike() const;
        std::string GetPath() { return m_path; }
    };

    class AudioClipAsset : public Asset
    {
    private:
        std::string m_path = "";
        std::shared_ptr<const std::vector<float>> m_samples;
        int m_sampleRate = 0;
        int m_channels = 0;

    public:
        bool Load(std::string _path) override;
        bool Free() override;

        const std::string& GetPath() const { return m_path; }
        const float* GetSamples() const { return !m_samples || m_samples->empty() ? nullptr : m_samples->data(); }
        std::shared_ptr<const std::vector<float>> GetSampleData() const { return m_samples; }
        int GetSampleRate() const { return m_sampleRate; }
        int GetChannels() const { return m_channels; }
        int GetFrameCount() const { return m_channels > 0 ? static_cast<int>(m_samples ? m_samples->size() : 0) / m_channels : 0; }
        bool IsLoaded() const { return m_sampleRate > 0 && m_channels > 0 && m_samples && !m_samples->empty(); }
    };

    using SoundAsset = AudioClipAsset;
    using MusicAsset = AudioClipAsset;

    class MetaFileAsset : public Asset
    {
    private:
    public:
        enum FileType {
            FILE_UNKNOWN,
            FRAGMENT,
            VERTEX,
            TEXTURE,
            AUDIO,
            SCENE,
            ANIMATIONCLIP2D,
            ANIMATIONCLIP,
            ANIMATORCONTROLLER,
            MODEL,
            MATERIAL,
            SKYBOX,
            POSTPROCESS,
            SHADERGRAPH,
            TERRAIN,
            CSHARP,
            TILETERRAIN,
        };

        MetaFileAsset() {}

        bool LoadExisting(const std::string &path);
        void CreateMetaFile(std::string _path);
        void Save();

        bool Load(std::string _path) override;
        bool Free() override { return true; }

        FileType type = FILE_UNKNOWN;
        UUID uuid;
        std::string path = "";
        std::string name = "";
        std::string extension = "";
        u64 size = 0;
        // i64 created
        i64 modified = 0; // nanoseconds since the Unix epoch (Jan 1, 1970).
        // i64 accessed
    };

    struct SpriteFrame
    {
        f32 timeOnFrame = 0.0f;
        i32 textureId = 0u;
        u16 offsetX = 0u;
        u16 offsetY = 0u;
        u16 row = 0u;
        u16 col = 0u;
        u16 width = 0u;
        u16 height = 0u;
    };

    class SpriteAnimationAsset : public Asset
    {
    private:
    public:
        SpriteAnimationAsset() {}

        bool Load(std::string _path) override;
        bool Free() override;

        std::vector<SpriteFrame> frames = {};
        bool loop = true;
        bool hasPivot = false;
        Vector2 pivotPixels{0.0f}; // From top left of each frame.
        double duration = 0.0;
    };

    struct AnimationKeyframe
    {
        float time = 0.0f;
        AnimationValue value = {};
    };

    struct AnimationTrack
    {
        std::string path = "";
        std::string component = "";
        std::string property = "";
        AnimationValueType type = AnimationValueType::NONE;
        AnimationInterpolation interpolation = AnimationInterpolation::LINEAR;
        std::vector<AnimationKeyframe> keys = {};
    };

    struct AnimationEvent
    {
        float time = 0.0f;
        std::string path = "";
        std::string script = "";
        std::string name = "";
        std::string stringPayload = "";
        float floatPayload = 0.0f;
        int intPayload = 0;
    };

    class AnimationClipAsset : public Asset
    {
    private:
        std::string m_path = "";

    public:
        bool Load(std::string _path) override;
        bool Free() override;
        bool Save(const std::string &_path = "") const;

        const std::string& GetPath() const { return m_path; }

        float length = 1.0f;
        std::vector<AnimationTrack> tracks = {};
        std::vector<AnimationEvent> events = {};
    };

    enum class AnimatorParameterType
    {
        FLOAT = 0,
        INT,
        BOOL,
        TRIGGER,
    };

    enum class AnimatorConditionMode
    {
        GREATER = 0,
        LESS,
        EQUAL,
        NOT_EQUAL,
        IF_TRUE,
        IF_FALSE,
        TRIGGERED,
    };

    struct AnimatorParameterDefinition
    {
        std::string name = "";
        AnimatorParameterType type = AnimatorParameterType::FLOAT;
        AnimationValue defaultValue = AnimationValue::Float(0.0f);
    };

    struct AnimatorTransitionCondition
    {
        std::string parameter = "";
        AnimatorConditionMode mode = AnimatorConditionMode::GREATER;
        AnimationValue value = AnimationValue::Float(0.0f);
    };

    struct AnimatorTransition
    {
        std::string toState = "";
        bool hasExitTime = false;
        float exitTimeNormalized = 1.0f;
        float duration = 0.15f;
        bool preserveNormalizedTime = false;
        std::vector<AnimatorTransitionCondition> conditions = {};
    };

    struct AnimatorBlendMotion
    {
        float threshold = 0;
        i32 animationIndex = 0;
        std::string modelPath; // Empty uses the state's model.
        float thresholdY = 0;
    };

    struct AnimatorMotionSample
    {
        i32 modelId = -1;
        i32 index = 0;
        float time = 0;
        float weight = 0;
    };

    struct AnimatorState
    {
        std::string name = "State";
        AnimationClipAssetHandle clip = {};
        // A state can drive either a regular property clip or an imported 3D
        // model animation. Imported animations keep the entity's material and
        // renderer configuration while swapping the compatible animation source.
        std::string modelPath = "";
        i32 modelAnimationIndex = 0;
        bool loop = true;
        float speed = 1.0f;
        std::string speedParameter = "";
        Vector3 rootMotionMask = Vector3(0.0f);
        Vector2 editorPosition = Vector2(0.0f);
        std::vector<AnimatorTransition> transitions = {};
        // Names stay globally unique so existing Play calls and transitions remain valid.
        std::string parentMachine;
        bool isMachine = false;
        std::string childEntry;
        std::string blendParameter, blendParameterY;
        std::vector<AnimatorBlendMotion> motions;

    };

    enum class AnimatorLayerBlendMode
    {
        OVERRIDE = 0,
        ADDITIVE,
    };

    struct AnimatorMaskBoneWeight
    {
        std::string boneName = "";
        float weight = 1.0f;
    };

    // A generic skeleton mask. Each named root includes all of its descendants.
    // An empty mask affects the complete skeleton.
    struct AnimatorLayer
    {
        std::string name = "Layer";
        AnimatorLayerBlendMode blendMode = AnimatorLayerBlendMode::OVERRIDE;
        float weight = 1.0f;
        std::string weightParameter = "";
        std::vector<std::string> maskRoots = {};
        std::vector<std::string> maskBones = {};
        std::vector<AnimatorMaskBoneWeight> maskWeights = {};
        std::string entryState = "";
        std::vector<AnimatorState> states = {};
    };

    struct AnimatorRigProfile
    {
        std::string targetPath, sourcePath;
        // Target joint to source joint. An empty value explicitly keeps the rest pose.
        std::map<std::string,std::string> overrides;
    };

    struct AnimatorContactSettings
    {
        bool enabled = true;
        float strength = 1;
        float groundOffset = 0;
        std::map<std::string,bool> feet;
        bool operator==(const AnimatorContactSettings &) const = default;
    };

    struct AnimatorContacts
    {
        struct Anchor
        {
            Vector3 world{0};
            bool planted = false;
        };
        std::map<int,Anchor> anchors;
        int modelId = -1;
        u64 revision = 0;
        float time = -1;
        std::string state;
    };

    class AnimatorControllerAsset : public Asset
    {
    private:
        std::string m_path = "";

    public:
        bool Load(std::string _path) override;
        bool Free() override;
        bool Save(const std::string &_path = "") const;

        const std::string& GetPath() const { return m_path; }

        std::string entryState = "";
        std::vector<AnimatorParameterDefinition> parameters = {};
        std::vector<AnimatorState> states = {};
        // The legacy top-level state machine is the base layer. Additional
        // layers are evaluated independently and composed in list order.
        std::vector<AnimatorLayer> layers = {};
        std::vector<AnimatorRigProfile> rigProfiles;
        std::map<std::string,AnimatorContactSettings> contacts;
    };

    // Removes a state and every transition targeting it. If the removed state
    // was the entry state, the first remaining state becomes the new entry.
    bool RemoveAnimatorState(
        AnimatorControllerAsset& _controller,
        std::size_t _stateIndex);

    enum MaterialInfo : u32
    {
        MATERIAL_HAS_SHADER = 1u << 0u,
        MATERIAL_HAS_ALBEDO = 1u << 1u,
        MATERIAL_HAS_SPECULAR = 1u << 2u,
        MATERIAL_HAS_EMISSION = 1u << 3u,
        MATERIAL_HAS_COLOR = 1u << 4u,
        MATERIAL_BACK_FACE_CULLING = 1u << 5u,
        MATERIAL_FRONT_FACE_CULLING = 1u << 6u,
        MATERIAL_HAS_ROUGHNESS = 1u << 7u,
        MATERIAL_HAS_METALLIC = 1u << 8u,
        MATERIAL_HAS_NORMAL = 1u << 9u,
    };

    class MaterialFields
    {
    public:
        struct IntUniformData
        {
            std::string name = "";
            int value = 0;
        };

        struct FloatUniformData
        {
            std::string name = "";
            float value = 0.0f;
        };

        struct Vec2UniformData
        {
            std::string name = "";
            Vector2 value = Vector2(0.0f);
        };

        struct Vec3UniformData
        {
            std::string name = "";
            Vector3 value = Vector3(0.0f);
        };

        struct Vec4UniformData
        {
            std::string name = "";
            Vector4 value = Vector4(0.0f);
        };

        struct ColorUniformData
        {
            std::string name = "";
            Color value = Color(1.0f);
        };

        struct TextureUniformData
        {
            std::string name = "";
            i32 textureId = -1;
        };

    private:
        std::vector<IntUniformData> m_intUniformData = {};
        std::vector<FloatUniformData> m_floatUniformData = {};
        std::vector<Vec2UniformData> m_vec2UniformData = {};
        std::vector<Vec3UniformData> m_vec3UniformData = {};
        std::vector<Vec4UniformData> m_vec4UniformData = {};
        std::vector<ColorUniformData> m_colorUniformData = {};
        std::vector<TextureUniformData> m_textureUniformData = {};

    public:
        int Use(Shader &_shader, int _firstTextureUnit) const;
        void Use(Shader &_shader) const { (void)Use(_shader, 5); }

        void SetInt(const std::string &_name, int _value);
        bool TryGetInt(const std::string &_name, int &_outValue) const;
        void RemoveInt(const std::string &_name);

        void SetFloat(const std::string &_name, float _value);
        bool TryGetFloat(const std::string &_name, float &_outValue) const;
        void RemoveFloat(const std::string &_name);

        void SetVec2(const std::string &_name, const Vector2 &_value);
        bool TryGetVec2(const std::string &_name, Vector2 &_outValue) const;
        void RemoveVec2(const std::string &_name);

        void SetVec3(const std::string &_name, const Vector3 &_value);
        bool TryGetVec3(const std::string &_name, Vector3 &_outValue) const;
        void RemoveVec3(const std::string &_name);

        void SetVec4(const std::string &_name, const Vector4 &_value);
        bool TryGetVec4(const std::string &_name, Vector4 &_outValue) const;
        void RemoveVec4(const std::string &_name);

        void SetColor(const std::string &_name, const Color &_value);
        bool TryGetColor(const std::string &_name, Color &_outValue) const;
        void RemoveColor(const std::string &_name);

        void SetTexture(const std::string &_name, i32 _textureId);
        bool TryGetTexture(const std::string &_name, i32 &_outTextureId) const;
        void RemoveTexture(const std::string &_name);

        void Clear();
        const std::vector<IntUniformData>& GetIntUniforms() const { return m_intUniformData; }
        const std::vector<FloatUniformData>& GetFloatUniforms() const { return m_floatUniformData; }
        const std::vector<Vec2UniformData>& GetVec2Uniforms() const { return m_vec2UniformData; }
        const std::vector<Vec3UniformData>& GetVec3Uniforms() const { return m_vec3UniformData; }
        const std::vector<Vec4UniformData>& GetVec4Uniforms() const { return m_vec4UniformData; }
        const std::vector<ColorUniformData>& GetColorUniforms() const { return m_colorUniformData; }
        const std::vector<TextureUniformData>& GetTextureUniforms() const { return m_textureUniformData; }
    };

    struct MaterialAsset
    {
        // Refractive surfaces can render before ordinary alpha geometry and
        // provide depth for submerged fragments without changing opaque scene capture.
        int transparentPriority = 0;
        bool transparentDepthWrite = false;
        u32 info = 0u;
        i32 shaderId = -1;
        i32 albedoId = -1;
        i32 normalId = -1;
        i32 specularId = -1;
        i32 roughnessId = -1;
        i32 metallicId = -1;
        i32 emissionId = -1;
        Color color = Color(1.0f);
        Color emissionColor = Color(1.0f);
        float emissionIntensity = 0.0f;
        float specularValue = 0.5f;
        float roughnessValue = 0.5f;
        int roughnessChannel = 0;
        float metallicValue = 0.0f;
        float normalScale = 1.0f;
        MaterialFields materialFields = {};
    };

    class ModelAsset : public Asset
    {
    public:
        struct RenderVertex3D
        {
            Vector3 position = Vector3(0.0f);
            Vector3 normal = Vector3(0.0f, 1.0f, 0.0f);
            Vector2 uv = Vector2(0.0f);
            Color color = Color(1.0f);
        };

        struct SkinVertex3D
        {
            Vector4 joints = Vector4(0.0f);
            Vector4 weights = Vector4(0.0f);
        };

        // Shape keys (glTF morph targets). Loading keeps at most this many per mesh.
        static constexpr size_t MaxShapeKeys = 128;

        // One key on one primitive. Only the points that move are kept, and a key
        // that only bends normals stores no positions.
        struct ShapeDelta3D
        {
            std::vector<u32> vertices = {};
            std::vector<Vector3> positions = {}, normals = {};
            float reach = 0.0f; // the furthest any point moves at weight one
        };
        struct PrimitiveShapes3D
        {
            i32 firstKey = 0;                 // of the model's shape key list
            std::vector<ShapeDelta3D> keys;
            u32 first = 0, count = 0;         // vertex range that any key moves
        };
        // The active keys of one pose added up for one primitive: a position and a normal
        // offset for every vertex of its range. Never edited once it is made, so the
        // renderers can tell by the id whether their copy is still good.
        struct ShapeBlock3D
        {
            struct Offset { float position[3], normal[3]; };
            u64 id = 0;
            u32 first = 0;
            float reach = 0.0f;
            std::vector<Offset> offsets;
            std::vector<float> weights; // of the keys of this primitive, as they were added up
        };
        struct ShapeKey3D
        {
            std::string name = "";
            i32 node = -1;
            float weight = 0.0f; // without animation
        };

        struct PrimitiveBuild3D
        {
            std::vector<RenderVertex3D> vertices = {};
            std::vector<unsigned int> indices = {};
            std::vector<SkinVertex3D> skinVertices = {};
            i32 nodeIndex = -1;
            i32 skinIndex = -1;
            i32 materialSlot = -1;
            i32 textureId = -1;
            Color baseColor = Color(1.0f);
            bool dynamicVertices = false;
            bool bakedLighting = false;
            std::map<std::string, std::vector<Vector3>> lightingScenarios;
            bool skin = false; // living skin, by the name of its material
            bool groom = false;
            i32 normalTextureId = -1, emissionTextureId = -1;
            i32 roughnessTextureId = -1; // cloth, hair and eyes of a person, see Material::skin
            Vector3 emissionFactor{0};
        };

        // CPU-only import shared by runtime rendering and offline baking. No GL context required.
        static bool ReadOBJGeometry(const std::string& path,
                                    std::vector<PrimitiveBuild3D>& primitives,
                                    std::vector<std::string>& materialSlotNames);

        // A source keeps its own visibility range inside a shared static buffer.
        struct IndexRange3D { unsigned int first = 0, count = 0; };
        using DrawRanges3D = std::vector<std::vector<IndexRange3D>>;
        struct StaticSource3D
        {
            const ModelAsset* model = nullptr;
            Matrix4 matrix{1};
            i32 nodeIndex = -1;
            bool applyNodeTransform = true;
        };
        bool BuildStaticBatch(const std::vector<StaticSource3D>& sources,
                              std::vector<DrawRanges3D>& sourceRanges);

        struct Primitive3D
        {
            struct InstanceBuffer {
                unsigned int buffer=0;
                uint64_t used=0;
                bool applyNodeTransform=false;
                std::vector<Matrix4> matrices;
                std::vector<Color> colors;
            };
            // Shared immutable bind geometry, discarded with the primitive on reload.
            mutable std::shared_ptr<WebGPU::ResidentMesh> residentMesh;
            std::vector<InstanceBuffer> instanceCache;
            uint64_t instanceSequence=0;
            unsigned int vao = 0;
            unsigned int vbo = 0;
            unsigned int ebo = 0;
            unsigned int instanceVbo = 0;
            unsigned int skinVbo = 0;
            unsigned int lightingScenarioBuffer = 0, lightingScenarioTexture = 0;
            std::map<std::string, int> lightingScenarioOffsets;
            std::vector<RenderVertex3D> bindVertices = {};
            std::vector<RenderVertex3D> skinnedVertices = {};
            std::vector<SkinVertex3D> skinVertices = {};
            std::shared_ptr<const PrimitiveShapes3D> shapes; // empty when no key moves it
            std::vector<unsigned int> indices = {};
            // Shorter triangle lists over the same vertices, for a figure seen from further away. Skin weights,
            // shape keys and texture coordinates all stay valid. They follow `indices` in the index buffer.
            struct Detail3D
            {
                float error = 0;            // how far the surface may be off, in the space of the vertices
                u32 first = 0, count = 0;   // in the index buffer
                u32 vertices = 0;           // only vertices before this one are used
            };
            std::vector<Detail3D> details; // finest first, without the full list
            std::vector<unsigned int> detailIndices;
            i32 nodeIndex = -1;
            i32 skinIndex = -1;
            i32 materialSlot = -1;
            i32 textureId = -1;
            Color baseColor = Color(1.0f);
            bool hasSkinning = false;
            bool dynamicVertices = false;
            bool bakedLighting = false;
            std::map<std::string, std::vector<Vector3>> lightingScenarios;
            bool skin = false; // living skin, by the name of its material
            bool groom = false; // locks of hair. The alpha of a vertex holds the role of its strand, 1 to 4, and half the way across it
            i32 normalTextureId = -1, emissionTextureId = -1;
            i32 roughnessTextureId = -1; // cloth, hair and eyes of a person, see Material::skin
            Vector3 emissionFactor{0};
        };

        struct Node3D
        {
            std::string name = "";
            i32 parent = -1;
            std::vector<i32> children = {};
            i32 mesh = -1;
            i32 skin = -1;
            Vector3 translation = Vector3(0.0f);
            Vector4 rotation = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
            Vector3 scale = Vector3(1.0f);
            Matrix4 localMatrix = Matrix4(1.0f);
            Matrix4 globalMatrix = Matrix4(1.0f);
            bool hasMatrix = false;
            i32 firstShapeKey = -1, shapeKeyCount = 0;
        };

        struct Skin3D
        {
            std::vector<i32> joints = {};
            std::vector<Matrix4> inverseBindMatrices = {};
        };

        enum AnimationPath3D
        {
            TRANSLATION = 0,
            ROTATION = 1,
            SCALE = 2,
            WEIGHTS = 3,
        };

        struct AnimationSampler3D
        {
            std::vector<float> inputs = {};
            std::vector<Vector4> outputs = {};
            std::vector<float> weights = {}; // instead of outputs, for shape keys
            std::string interpolation = "LINEAR";
            bool cubicSpline = false;
        };

        struct AnimationChannel3D
        {
            i32 sampler = -1;
            i32 targetNode = -1;
            AnimationPath3D path = AnimationPath3D::TRANSLATION;
        };

        struct AnimationClip3D
        {
            std::string name = "";
            float duration = 0.0f;
            std::vector<AnimationSampler3D> samplers = {};
            std::vector<AnimationChannel3D> channels = {};
        };

        struct PoseGPUCache;
        struct Pose3D
        {
            // Copied poses share GPU resources until edited. CPU vertices are lazy
            // for legacy shaders and exact geometry queries (e.g. ragdoll bounds).
            u64 skinRevision = 0;
            mutable std::shared_ptr<PoseGPUCache> gpuCache;
            std::vector<Matrix4> localNodeMatrices = {};
            std::vector<Matrix4> globalNodeMatrices = {};
            // One weight per shape key of the model. Empty for models without any.
            std::vector<float> shapeWeights = {};
            struct ShapeCache
            {
                const ModelAsset* model = nullptr;
                u64 geometryRevision = 0;
                std::vector<float> weights;
                float detailError = 0;
                std::vector<std::shared_ptr<const ShapeBlock3D>> blocks; // one per primitive, empty at rest
            };
            mutable std::shared_ptr<const ShapeCache> shapeCache;
            mutable std::vector<std::vector<RenderVertex3D>> skinnedVertices = {};
            mutable u64 cpuSkinRevision = ~u64(0);
            // How far the surface may be off in the view being drawn. See ModelAsset::UseDetail.
            mutable float detailError = 0;
            std::vector<std::vector<Matrix4>> skinMatricesScratch = {};
            std::vector<Vector3> translationsScratch = {};
            std::vector<Vector4> rotationsScratch = {};
            std::vector<Vector3> scalesScratch = {};
            std::vector<bool> trsChangedScratch = {};
            std::vector<bool> rootMotionRootsScratch = {};
            std::vector<bool> visitedScratch = {};
            mutable u64 boundsRevision = ~u64(0);
            mutable std::map<std::pair<i32,bool>,std::pair<Vector3,Vector3>> boundsCache;
        };

        bool Load(std::string _path) override;
        bool Free() override;
        bool SetRuntimePrimitives(
            const std::vector<PrimitiveBuild3D> &_primitives,
            const std::vector<std::string> &_materialSlotNames = {});
        // Rigid CPU geometry for authoring caches; imported node transforms are
        // optionally flattened without uploading or changing the source model.
        bool ExportStaticPrimitives(std::vector<PrimitiveBuild3D>& primitives,
                                    i32 nodeIndex = -1, bool applyNodeTransform = true) const;

        // Snapshot for inspection. Posed vertices are already in model space.
        bool ExportInspectionPrimitives(std::vector<PrimitiveBuild3D>& primitives,
                                        const Pose3D* pose, i32 nodeIndex = -1,
                                        bool applyNodeTransform = true) const;

        bool UpdateAnimation(i32 _clipIndex, float _timeSeconds);
        bool UpdateAnimation(
            Pose3D &_pose,
            i32 _clipIndex,
            float _timeSeconds,
            const Vector3 &_rootMotionMask = Vector3(0.0f)) const;
        bool BlendPoseFromLocalMatrices(
            Pose3D &_pose,
            const std::vector<Matrix4> &_sourceLocalMatrices,
            float _targetWeight,
            // Without shape weights the pose keeps its own, as for ragdolls and foot placement.
            const std::vector<float> *_sourceShapeWeights = nullptr) const;
        bool BlendPoseLayer(
            Pose3D &_pose,
            const std::vector<Matrix4> &_layerLocalMatrices,
            float _weight,
            const std::vector<std::string> &_maskRoots,
            const std::vector<std::string> &_maskBones,
            const std::vector<AnimatorMaskBoneWeight> &_maskWeights,
            bool _additive,
            const std::vector<float> *_layerShapeWeights = nullptr) const;
        i32 GetShapeKeyCount() const { return static_cast<i32>(m_shapeKeys.size()); }
        const std::vector<ShapeKey3D>& GetShapeKeys() const { return m_shapeKeys; }
        i32 FindShapeKey(const std::string &_name) const; // the first of that name, or -1
        // Every key of that name, so a body and its clothes follow one call. False when there is none.
        bool SetShapeKey(Pose3D &_pose, const std::string &_name, float _weight) const;
        // The sum of the active keys, made again only when a weight has changed. Null at rest.
        const std::shared_ptr<const ShapeBlock3D>& PoseShapes(const Pose3D &_pose, size_t _primitive) const;
        // A figure can come with shorter triangle lists (primitive extras `canisDetails`). Both renderers say here how
        // far its surface may be off in this view, and every primitive then draws its shortest list within that.
        bool HasDetails() const { return m_hasDetails; }
        void UseDetail(const Pose3D &_pose, float _error) const;
        // A shadow falls on a map with coarse texels and shows no shading, so its triangles may be further off.
        static constexpr float ShadowDetail = 3.0f;
        static const Primitive3D::Detail3D *PoseDetail(const Pose3D *_pose, const Primitive3D &_primitive, float _scale = 1.0f);
        // Render thread only. Prepare a linked static transparent shader before play.
        bool WarmTransparentShader(Shader &shader) const;
        void ResetPose();
        void ResetPose(Pose3D &_pose) const;
        void Draw(
            Shader &_shader,
            const Matrix4 &_modelMatrix,
            const Pose3D *_pose = nullptr,
            i32 _overrideTextureId = -1,
            const Color &_baseColor = Color(1.0f),
            const std::vector<MaterialAsset*> *_slotMaterialOverrides = nullptr,
            i32 _nodeIndex = -1,
            bool _applyNodeTransform = true,
            const MaterialAsset *_baseMaterial = nullptr,
            const VisibilityView *_visibility = nullptr,
            const DrawRanges3D* ranges = nullptr,
            float _detailScale = 1.0f); // see PoseDetail
        // Selecting channels changes only uniforms and texture bindings, never geometry.
        void SetLightingScenarioBlend(const std::string& from, const std::string& to, float blend);
        bool HasBakedVisibility() const { return !m_bakedVisibility.bounds.empty(); }
        void DrawInstanced(
            Shader &_shader,
            const std::vector<Matrix4> &_modelMatrices,
            i32 _overrideTextureId = -1,
            const Color &_baseColor = Color(1.0f),
            i32 _nodeIndex = -1,
            bool _applyNodeTransform = true,
            const std::vector<Color>* _instanceColors = nullptr,
            const MaterialAsset* _baseMaterial = nullptr);

        i32 GetAnimationCount() const { return (i32)m_animations.size(); }
        std::string GetAnimationName(i32 _index) const;
        float GetAnimationDuration(i32 _index) const;
        i32 GetMaterialSlotCount() const { return static_cast<i32>(m_materialSlotNames.size()); }
        std::string GetMaterialSlotName(i32 _index) const;
        i32 GetNodeCount() const { return static_cast<i32>(m_nodes.size()); }
        const Node3D* GetNode(i32 _index) const;
        const std::vector<i32>& GetSceneRoots() const { return m_sceneRoots; }
        std::string GetNodeName(i32 _index) const;
        bool NodeHasPrimitives(i32 _index) const;

        std::string GetPath() const { return m_path; }
        u64 GetGeometryRevision() const { return m_geometryRevision; }
        bool GetLocalBounds(Vector3 &_min, Vector3 &_max, i32 _nodeIndex = -1, bool _applyNodeTransform = true) const;
        // Conservative envelope of every imported clip, including joint rotations.
        // Unsupported deformation returns false so visibility remains conservative.
        bool GetAnimationBounds(Vector3 &_min, Vector3 &_max, i32 _nodeIndex = -1, bool _applyNodeTransform = true) const;
        bool GetPoseBounds(const Pose3D &_pose, Vector3 &_min, Vector3 &_max, i32 _nodeIndex = -1, bool _applyNodeTransform = true) const;
        bool GetPoseVisibilityBounds(const Pose3D &_pose, Vector3 &_min, Vector3 &_max, i32 _nodeIndex = -1, bool _applyNodeTransform = true) const;
        bool HasDeformingGeometry() const;
        const std::vector<Primitive3D>& BindPrimitives() const { return m_primitives; }
        bool HasLivingSkin() const { return std::any_of(m_primitives.begin(), m_primitives.end(), [](const Primitive3D& p) { return p.skin; }); }
        const Pose3D& SharedPose() const { return m_sharedPose; }
        bool BuildTriangleMesh(std::vector<Vector3> &_vertices, std::vector<u32> &_indices, i32 _nodeIndex = -1, bool _applyNodeTransform = true) const;

    private:
        std::string m_path = "";
        std::string m_lightingScenarioFrom, m_lightingScenarioTo;
        float m_lightingScenarioBlend = 0;
        void BindLightingScenarios(Shader& shader, const Primitive3D& primitive) const;
        friend struct AnimatorMotion::RigCache;
        mutable std::shared_ptr<AnimatorMotion::RigCache> m_retargetRig;
        std::vector<Node3D> m_nodes = {};
        std::vector<i32> m_sceneRoots = {};
        std::vector<Skin3D> m_skins = {};
        std::vector<ShapeKey3D> m_shapeKeys = {};
        bool m_hasDetails = false;
        std::shared_ptr<const ShapeBlock3D> SumShapes(const Primitive3D &_primitive, const std::vector<float> &_weights,
                                                      u32 _vertices) const; // of vertices before that one
        std::vector<AnimationClip3D> m_animations = {};
        std::vector<Primitive3D> m_primitives = {};
        std::vector<std::string> m_materialSlotNames = {};
        std::vector<Vector3> m_bindTranslations = {};
        std::vector<Vector4> m_bindRotations = {};
        std::vector<Vector3> m_bindScales = {};
        std::vector<Matrix4> m_bindLocalMatrices = {};
        Pose3D m_sharedPose = {};
        std::vector<std::weak_ptr<PoseGPUCache>> m_poseGPUCaches;
        u64 m_geometryRevision = 0u;
        BakedVisibility m_bakedVisibility;
        std::vector<unsigned char> m_bakedRejected;
        mutable std::map<std::pair<i32,bool>,std::pair<Vector3,Vector3>> m_boundsCache;
        mutable std::map<std::pair<i32,bool>,std::pair<Vector3,Vector3>> m_animationBoundsCache;

        struct JointBounds
        {
            Vector3 low{}, high{};
            bool used = false;
        };
        mutable std::vector<std::vector<JointBounds>> m_jointBounds;

        void EnsurePose(Pose3D &_pose) const;
        void VisitNodeRecursive(i32 _nodeIndex, const Matrix4 &_parentMatrix, Pose3D &_pose, std::vector<bool> &_visited) const;
        void UpdateGlobalMatrices(Pose3D &_pose) const;
        void UpdateSkinning(Pose3D &_pose) const;
        void EnsureCpuSkinning(const Pose3D &_pose) const;
        void ResetShapeWeights(Pose3D &_pose) const;
        float ShapeReach(const Pose3D &_pose, const Primitive3D &_primitive) const;
        unsigned int ShapeVertexArray(const Pose3D& pose, size_t primitiveIndex, const ShapeBlock3D& block);
        void FreePrimitives();
        bool UploadPrimitive(Primitive3D &_primitive) const;
        unsigned int PoseVertexArray(const Pose3D& pose, size_t primitiveIndex);
        PoseGPUCache& GetPoseGpuCache(const Pose3D& pose);
        bool BindSkinPalette(Shader& shader, const Pose3D& pose, size_t skinIndex);
    };

    class TerrainAsset : public Asset
    {
    public:
        static constexpr int MaxLayers = 4;
        static constexpr int DefaultSplatmapResolution = 256;

        struct Layer
        {
            UUID textureUUID = UUID(0);
            std::string texturePath = "";
        };

        bool Load(std::string _path) override;
        bool Free() override;
        bool Save(const std::string &_path = "") const;
        bool EnsureDefaults();
        void MarkSplatmapDirty() const;
        std::shared_ptr<WebGPU::MaterialImage> GetInspectionSplatmap() const;
        GLTexture GetSplatmapTexture() const;
        // Call after bulk edits to heights. SetHeight invalidates automatically.
        void MarkHeightmapDirty() const { m_heightmapDirty = true; }
        GLTexture GetHeightmapTexture() const;

        const std::string& GetPath() const { return m_path; }
        int GetSampleWidth() const;
        int GetSampleDepth() const;
        int GetSplatmapWidth() const { return m_splatmapWidth; }
        int GetSplatmapHeight() const { return m_splatmapHeight; }
        void SetSplatmapSize(int _width, int _height);
        int GetHeightIndex(int _x, int _z) const;
        int GetSplatIndex(int _x, int _z) const;
        float GetHeight(int _x, int _z) const;
        void SetHeight(int _x, int _z, float _height);
        Vector3 GetLocalPosition(int _x, int _z) const;
        bool SampleHeightBilinear(float _localX, float _localZ, float &_height) const;

        int version = 1;
        Vector2 size = Vector2(32.0f, 32.0f);
        float cellSize = 0.5f;
        std::vector<float> heights = {};
        Layer layers[MaxLayers] = {};
        UUID materialUUID = UUID(0);
        std::string materialPath = "";
        int selectedTool = 0;
        int selectedLayer = 0;
        float brushRadius = 1.5f;
        float brushStrength = 0.35f;
        float flattenHeight = 0.0f;
        std::vector<unsigned char> splatmap = {};

    private:
        std::string m_path = "";
        int m_splatmapWidth = DefaultSplatmapResolution;
        int m_splatmapHeight = DefaultSplatmapResolution;
        mutable GLTexture m_heightmapTexture = {};
        mutable bool m_heightmapDirty = true;
        mutable GLTexture m_splatmapTexture = {};
        mutable bool m_splatmapTextureDirty = true;
        mutable std::shared_ptr<WebGPU::MaterialImage> m_inspectionSplatmap;
    };
} // end of Canis namespace
