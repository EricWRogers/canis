#include "GraphicsBackend.hpp"
#include "ShaderGraphTiming.hpp"
#include "ShaderGraphLinks.hpp"
#include "ShaderGraphPreparation.hpp"
#include <future>
#include <Canis/Editor.hpp>
#include <Canis/ShaderGraphPanel.hpp>
#include "EditorToolbar.hpp"
#include "ShaderGraphEditing.hpp"
#include <cctype>

#include <Canis/AssetManager.hpp>
#include <Canis/Debug.hpp>
#include <Canis/IOManager.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/ShaderGraph.hpp>
#ifdef CANIS_WEBGPU_PREVIEW
#include "EditorGPU.hpp"
#include "EditorViewport.hpp"
namespace Canis {
bool BuildWebGPUSurface(const ShaderGraphDocument &, const MaterialFields &, std::string &, std::array<int,6> &);
}
#endif
#include <Canis/Time.hpp>

#include <imgui.h>
#include <imgui_stdlib.h>

#include <Canis/ShaderGraphGraphEditor.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace Canis
{
    namespace GraphEditor = CanisGraphEditor;

    namespace
    {
        constexpr int kShaderGraphFragmentOutputSelectionId = -2;
        constexpr int kShaderGraphVertexOutputSelectionId = -3;
        constexpr GraphEditor::NodeIndex kInvalidGraphNodeIndex = static_cast<GraphEditor::NodeIndex>(-1);
        constexpr GraphEditor::SlotIndex kInvalidGraphSlotIndex = static_cast<GraphEditor::SlotIndex>(-1);

        struct ShaderGraphPendingLinkCreate
        {
            bool valid = false;
            bool startedFromInput = false;
            int nodeId = -1;
            std::string slot = {};
            Vector2 graphPosition = Vector2(0.0f);
        };

        struct ShaderGraphResolvedLink
        {
            GraphEditor::Link graphLink = {};
            bool targetsOutput = false;
            GraphEditor::NodeIndex targetNodeIndex = kInvalidGraphNodeIndex;
            std::string targetPinName = {};
        };

        struct GraphBuild
        {
            PreparedGraph output;
            GraphLinks::Dependencies dependencies;
            std::string error;
        };

        GraphBuild BuildWithLinks(const std::string &path, const ShaderGraphDocument &doc)
        {
            GraphBuild build;
            try
            {
                ShaderGraphDocument storage;
                const auto &resolved = GraphLinks::resolve(doc,storage,&build.dependencies);
                build.output = PrepareGraphSources(path,resolved);
            }
            catch (const std::exception &e) { build.error = e.what(); }
            return build;
        }

        struct ShaderGraphEditorViewState
        {
            bool fitted = false;
            bool blackboard = true, minimap = true, live = true, snap = false;
            bool loaded = false, dirty = false, generate = false, restoring = false, gesture = false;
            int inspected = -1, mesh = 0;
            float yaw = 0, pitch = 0, scale = 1;
            bool complexity = false;
            std::string snippet, parentGraph;
            bool error = false;
            int contextId = -1;
            int revision = 0, preparing = -1;
            bool force = false, pending = false;
            std::future<GraphBuild> job;
            GraphLinks::Dependencies dependencies;
            double nextDependencyCheck = 0;
            bool scanLinks = false;
            std::string lastVertex, lastFragment;
            double prepareMs = -1;
            std::string status, query, filter, find, vertex, fragment, sourceError;
            double lastEdit = -1;
            std::filesystem::file_time_type stamp{};
            GraphEditing::History history;
            GraphEditing::Selection selected;
            std::vector<ShaderGraphNode> clipboard;
            ShaderGraphDocument cached;
            ImVec2 previousSize{};
            std::vector<ShaderGraphResolvedLink> links;
            bool linksDirty = true;

            GraphEditor::Options options = {};
            GraphEditor::ViewState viewState = {};
            ImVec2 contextMousePos = ImVec2(0.0f, 0.0f);
            ShaderGraphPendingLinkCreate pendingLinkCreate = {};
        };

        std::unordered_map<std::string, ShaderGraphEditorViewState> g_shaderGraphEditorViewStates = {};

        struct ShaderGraphRenderedPreviewCacheEntry
        {
            RenderTarget renderTarget = {};
            uint64_t view = 0;
#ifdef CANIS_WEBGPU_PREVIEW
            std::unique_ptr<WebGPU::EditorViewport> native;
            std::string program;
            std::array<int,6> images{};
#endif
            uint64_t image() const { return view ? view : renderTarget.colorTexture; }
            int revision = -1;
            double lastDraw = -1;
            bool failed = false;
            std::string vertex, fragment, message;
            int requested = -1;
            GraphTiming::Samples gpu;
        };

        std::unordered_map<std::string, ShaderGraphRenderedPreviewCacheEntry> g_shaderGraphRenderedPreviewCache = {};

        GraphTiming::Timer previewTimer;

        constexpr const char *kShaderGraphPreviewMeshSphere = "sphere";
        constexpr const char *kShaderGraphPreviewMeshCube = "cube";
        constexpr const char *kShaderGraphPreviewMeshPlane = "plane";
        constexpr const char *kShaderGraphPreviewMeshCustom = "custom";

        enum ShaderGraphTemplateIndex : size_t
        {
            ShaderGraphTemplate_Float = 0,
            ShaderGraphTemplate_Vector2,
            ShaderGraphTemplate_Vector3,
            ShaderGraphTemplate_Vector4,
            ShaderGraphTemplate_Color,
            ShaderGraphTemplate_UV,
            ShaderGraphTemplate_Time,
            ShaderGraphTemplate_Position,
            ShaderGraphTemplate_Normal,
            ShaderGraphTemplate_AmbientLight,
            ShaderGraphTemplate_PropertyFloat,
            ShaderGraphTemplate_PropertyVector2,
            ShaderGraphTemplate_PropertyVector3,
            ShaderGraphTemplate_PropertyVector4,
            ShaderGraphTemplate_PropertyColor,
            ShaderGraphTemplate_PropertyTexture2D,
            ShaderGraphTemplate_Texture2D,
            ShaderGraphTemplate_Add,
            ShaderGraphTemplate_Multiply,
            ShaderGraphTemplate_Subtract,
            ShaderGraphTemplate_Sine,
            ShaderGraphTemplate_Lerp,
            ShaderGraphTemplate_ColorRamp,
            ShaderGraphTemplate_Difference,
            ShaderGraphTemplate_ValueNoise,
            ShaderGraphTemplate_VoronoiNoise,
            ShaderGraphTemplate_Grayscale,
            ShaderGraphTemplate_Panner,
            ShaderGraphTemplate_StickyNote,
            ShaderGraphTemplate_Preview,
            ShaderGraphTemplate_VertexOutput,
            ShaderGraphTemplate_Output,
            ShaderGraphTemplate_ToonLighting,
            ShaderGraphTemplate_SpecularLighting,
            ShaderGraphTemplate_ProbeReflection,
            ShaderGraphTemplate_Posterize,
            ShaderGraphTemplate_Fresnel,
            ShaderGraphTemplate_Dot,
            ShaderGraphTemplate_ObjectToWorldPosition,
            ShaderGraphTemplate_LocalPosition,
            ShaderGraphTemplate_ScreenUV,
            ShaderGraphTemplate_SceneColor,
            ShaderGraphTemplate_SceneDepthDifference,
            ShaderGraphTemplate_Length,
            ShaderGraphTemplate_SplitXYZ,
            ShaderGraphTemplate_Saturate,
            ShaderGraphTemplate_OneMinus,
            ShaderGraphTemplate_Divide,
            ShaderGraphTemplate_Step,
            ShaderGraphTemplate_Subgraph,
            ShaderGraphTemplate_Count = ShaderGraphTemplate_Subgraph + 5
        };

        const char *kTextureUvInputNames[] = { "UV" };
        const char *kToonInputs[] = { "Normal", "Bands", "Point Softness" };
        const char *kPosterizeInputs[] = { "Value", "Steps" };
        const char *kFresnelInputs[] = { "Normal", "Power" };
        const char *kProbeReflectionInputs[] = { "Normal", "Roughness", "Reflectance" };
        const char *kTextureOutputNames[] = { "Color" };
        const char *kMathInputNames[] = { "A", "B" };
        const char *kMathOutputNames[] = { "Value" };
        const char *kSingleInputName[] = { "In" };
        const char *kSingleOutputName[] = { "Value" };
        const char *kLerpInputNames[] = { "A", "B", "T" };
        const char *kRampInputNames[] = { "Low", "High", "Factor" };
        const char *kPannerInputNames[] = { "UV", "Speed" };
        const char *kValueNoiseInputNames[] = { "UV" };
        const char *kVoronoiNoiseInputNames[] = { "UV" };
        const char *kPreviewInputNames[] = { "In" };
        const char *kUvOutputNames[] = { "UV" };
        const char *kTimeOutputNames[] = { "Time" };
        const char *kPositionOutputNames[] = { "Position" };
        const char *kNormalOutputNames[] = { "Normal" };
        const char *kAmbientLightOutputNames[] = { "Ambient" };
        const char *kVertexOutputInputNames[] = { "Position", "Normal" };
        const char *kOutputInputNames[] = { "Color", "Alpha" };
        const char *kColorOutputNames[] = { "Color" };

        ImU32 kTextureInputColors[] = { IM_COL32(96, 156, 255, 255) };
        ImU32 kTextureOutputColors[] = { IM_COL32(255, 214, 64, 255) };
        ImU32 kMathInputColors[] = { IM_COL32(180, 180, 180, 255), IM_COL32(180, 180, 180, 255), IM_COL32(180, 180, 180, 255) };
        ImU32 kMathOutputColors[] = { IM_COL32(255, 214, 64, 255) };
        ImU32 kSingleInputColors[] = { IM_COL32(180, 180, 180, 255) };
        ImU32 kPannerInputColors[] = { IM_COL32(96, 156, 255, 255), IM_COL32(96, 156, 255, 255) };
        ImU32 kSingleOutputFloatColors[] = { IM_COL32(205, 160, 255, 255) };
        ImU32 kSingleOutputVec2Colors[] = { IM_COL32(96, 156, 255, 255) };
        ImU32 kSingleOutputVec3Colors[] = { IM_COL32(90, 208, 160, 255) };
        ImU32 kSingleOutputVec4Colors[] = { IM_COL32(255, 182, 82, 255) };
        ImU32 kProbeReflectionInputColors[] = { IM_COL32(90, 208, 160, 255), IM_COL32(205, 160, 255, 255), IM_COL32(205, 160, 255, 255) };
        ImU32 kVertexOutputInputColors[] = { IM_COL32(90, 208, 160, 255), IM_COL32(90, 208, 160, 255) };
        ImU32 kOutputInputColors[] = { IM_COL32(255, 182, 82, 255), IM_COL32(205, 160, 255, 255) };

        GraphEditor::Template MakeTemplate(
            ImU32 _headerColor,
            ImU32 _backgroundColor,
            ImU32 _hoverColor,
            ImU8 _inputCount,
            const char **_inputNames,
            ImU32 *_inputColors,
            ImU8 _outputCount,
            const char **_outputNames,
            ImU32 *_outputColors)
        {
            GraphEditor::Template graphTemplate{};
            graphTemplate.mHeaderColor = _headerColor;
            graphTemplate.mBackgroundColor = _backgroundColor;
            graphTemplate.mBackgroundColorOver = _hoverColor;
            graphTemplate.mInputCount = _inputCount;
            graphTemplate.mInputNames = _inputNames;
            graphTemplate.mInputColors = _inputColors;
            graphTemplate.mOutputCount = _outputCount;
            graphTemplate.mOutputNames = _outputNames;
            graphTemplate.mOutputColors = _outputColors;
            return graphTemplate;
        }

        std::string FormatShaderGraphFloat(float _value, int _precision = 2)
        {
            std::ostringstream stream;
            stream << std::fixed << std::setprecision(_precision) << _value;
            std::string value = stream.str();

            const std::size_t decimalPoint = value.find('.');
            if (decimalPoint != std::string::npos)
            {
                while (!value.empty() && value.back() == '0')
                    value.pop_back();
                if (!value.empty() && value.back() == '.')
                    value.pop_back();
            }

            if (value == "-0")
                value = "0";

            return value;
        }

        std::string FormatShaderGraphVector2(const Vector2 &_value)
        {
            return FormatShaderGraphFloat(_value.x) + ", " + FormatShaderGraphFloat(_value.y);
        }

        std::string FormatShaderGraphVector3(const Vector3 &_value)
        {
            return FormatShaderGraphFloat(_value.x) + ", " + FormatShaderGraphFloat(_value.y) + ", " + FormatShaderGraphFloat(_value.z);
        }

        std::string FormatShaderGraphVector4(const Vector4 &_value)
        {
            return FormatShaderGraphFloat(_value.x) + ", " + FormatShaderGraphFloat(_value.y) + ", " + FormatShaderGraphFloat(_value.z) + ", " + FormatShaderGraphFloat(_value.w);
        }

        float ScaleShaderGraphUi(float _value, float _zoom, float _minimum)
        {
            return std::max(_minimum, _value * _zoom);
        }

        float GetShaderGraphNodeBodyFontSize(float _zoom)
        {
            return ScaleShaderGraphUi(ImGui::GetFontSize() * 0.92f, _zoom, 5.0f);
        }

        float DrawShaderGraphNodeText(ImDrawList *_drawList, const ImRect &_rect, ImVec2 &_cursor, const std::string &_text, ImU32 _color, float _zoom)
        {
            const float fontSize = GetShaderGraphNodeBodyFontSize(_zoom);
            const float wrapWidth = std::max(1.0f, _rect.GetWidth() - ScaleShaderGraphUi(8.0f, _zoom, 4.0f));
            const ImVec2 textSize = ImGui::GetFont()->CalcTextSizeA(fontSize, wrapWidth, wrapWidth, _text.c_str());
            const ImVec4 clipRect(_rect.Min.x, _rect.Min.y, _rect.Max.x, _rect.Max.y);
            _drawList->AddText(ImGui::GetFont(), fontSize, _cursor, _color, _text.c_str(), nullptr, wrapWidth, &clipRect);
            _cursor.y += textSize.y + ScaleShaderGraphUi(6.0f, _zoom, 3.0f);
            return textSize.y;
        }

        const char *GetShaderGraphPreviewMeshDisplayName(const std::string &_mesh)
        {
            if (_mesh == kShaderGraphPreviewMeshCube)
                return "Cube";
            if (_mesh == kShaderGraphPreviewMeshPlane)
                return "Plane";
            if (_mesh == kShaderGraphPreviewMeshCustom)
                return "Custom";
            return "Sphere";
        }

        int GetShaderGraphPreviewMeshComboIndex(const std::string &_mesh)
        {
            if (_mesh == kShaderGraphPreviewMeshCube)
                return 1;
            if (_mesh == kShaderGraphPreviewMeshPlane)
                return 2;
            if (_mesh == kShaderGraphPreviewMeshCustom)
                return 3;
            return 0;
        }

        std::string GetShaderGraphPreviewMeshFromComboIndex(int _index)
        {
            switch (_index)
            {
                case 1: return kShaderGraphPreviewMeshCube;
                case 2: return kShaderGraphPreviewMeshPlane;
                case 3: return kShaderGraphPreviewMeshCustom;
                default: return kShaderGraphPreviewMeshSphere;
            }
        }

        ShaderGraphValueType ResolveShaderGraphLinkOutputType(const ShaderGraphDocument &_document, const ShaderGraphLink &_link)
        {
            if (!_link.IsValid())
                return ShaderGraphValueType::UNKNOWN;

            const ShaderGraphNode *node = FindShaderGraphNode(_document, _link.nodeId);
            if (node == nullptr)
                return ShaderGraphValueType::UNKNOWN;

            for (const ShaderGraphPinInfo &pin : GetShaderGraphNodeOutputPins(*node))
            {
                if (pin.name == _link.slot)
                    return pin.type;
            }

            return ShaderGraphValueType::UNKNOWN;
        }

        ShaderGraphDocument BuildShaderGraphPreviewDocument(const ShaderGraphDocument &_document, const ShaderGraphNode &_previewNode)
        {
            if (_previewNode.id == -2) return GraphEditing::previewBranch(_document);
            ShaderGraphDocument previewDocument = _document;
            const ShaderGraphLink previewLink = GetShaderGraphNodeInputLink(_previewNode, "input");
            const ShaderGraphValueType previewType = ResolveShaderGraphLinkOutputType(_document, previewLink);

            ShaderGraphLink colorLink = previewLink;
            if (previewType == ShaderGraphValueType::FLOAT)
            {
                ShaderGraphNode grayscaleNode = CreateShaderGraphNode("Grayscale", previewDocument.nextNodeId++, _previewNode.position + Vector2(220.0f, 0.0f));
                grayscaleNode.inputA = previewLink;
                colorLink = ShaderGraphLink{ .nodeId = grayscaleNode.id, .slot = "color" };
                previewDocument.nodes.push_back(grayscaleNode);
            }

            ShaderGraphNode alphaNode = CreateShaderGraphNode("Float", previewDocument.nextNodeId++, _previewNode.position + Vector2(220.0f, 90.0f));
            alphaNode.floatValue = 1.0f;
            previewDocument.nodes.push_back(alphaNode);

            previewDocument.outputColor = colorLink;
            previewDocument.outputAlpha = ShaderGraphLink{ .nodeId = alphaNode.id, .slot = "value" };
            return GraphEditing::previewBranch(previewDocument);
        }

        std::string GetShaderGraphPreviewTempGraphPath(const std::string &_graphPath, const int _nodeId)
        {
            namespace fs = std::filesystem;

            std::ostringstream name;
            name << "preview_" << std::hex << std::hash<std::string>{}(_graphPath) << "_" << std::dec << _nodeId << ".shadergraph";
            return (fs::temp_directory_path() / "canis_shadergraph_previews" / name.str()).string();
        }

        const GraphTiming::Samples *PreviewTiming(const std::string &path, int id, int revision)
        {
            auto it = g_shaderGraphRenderedPreviewCache.find(GetShaderGraphPreviewTempGraphPath(path,id));
            if (it == g_shaderGraphRenderedPreviewCache.end() || it->second.revision != revision ||
                !it->second.gpu.count) return nullptr;
            return &it->second.gpu;
        }

        ModelAsset &GetShaderGraphPreviewPlaneModel()
        {
            static ModelAsset planeModel = {};
            static bool initialized = false;

            if (initialized)
                return planeModel;

            ModelAsset::PrimitiveBuild3D primitive = {};
            primitive.vertices =
            {
                { Vector3(-0.5f, -0.5f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector2(0.0f, 0.0f) },
                { Vector3( 0.5f, -0.5f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector2(1.0f, 0.0f) },
                { Vector3( 0.5f,  0.5f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector2(1.0f, 1.0f) },
                { Vector3(-0.5f,  0.5f, 0.0f), Vector3(0.0f, 0.0f, 1.0f), Vector2(0.0f, 1.0f) },
            };
            primitive.indices = { 0, 1, 2, 0, 2, 3 };
            (void)planeModel.SetRuntimePrimitives({ primitive });
            initialized = true;
            return planeModel;
        }

        ModelAsset *ResolveShaderGraphPreviewModel(const ShaderGraphNode &_node)
        {
            if (_node.previewMesh == kShaderGraphPreviewMeshCube)
                return AssetManager::GetModel("assets/defaults/models/cube.glb");
            if (_node.previewMesh == kShaderGraphPreviewMeshPlane)
                return &GetShaderGraphPreviewPlaneModel();
            if (_node.previewMesh == kShaderGraphPreviewMeshCustom)
            {
                if (!_node.previewModelPath.empty())
                {
                    if (ModelAsset *customModel = AssetManager::GetModel(_node.previewModelPath))
                        return customModel;
                }
            }

            return AssetManager::GetModel("assets/defaults/models/sphere.glb");
        }

        Matrix4 BuildShaderGraphPreviewModelMatrix(ModelAsset &_model, const ShaderGraphNode &_node)
        {
            Vector3 minBounds(-0.5f);
            Vector3 maxBounds(0.5f);
            (void)_model.GetLocalBounds(minBounds, maxBounds);

            const Vector3 center = (minBounds + maxBounds) * 0.5f;
            const Vector3 size = glm::max(maxBounds - minBounds, Vector3(0.001f));
            const float maxDimension = std::max(size.x, std::max(size.y, size.z));
            const float fitScale = (maxDimension > 0.0001f) ? (1.2f / maxDimension) : 1.0f;

            Matrix4 modelMatrix(1.0f);
            if (_node.previewMesh != kShaderGraphPreviewMeshPlane)
            {
                modelMatrix = glm::rotate(modelMatrix, DEG2RAD * -18.0f, Vector3(1.0f, 0.0f, 0.0f));
                modelMatrix = glm::rotate(modelMatrix, DEG2RAD * 32.0f, Vector3(0.0f, 1.0f, 0.0f));
            }

            modelMatrix = glm::translate(modelMatrix, -center);
            modelMatrix = glm::scale(modelMatrix, Vector3(fitScale));
            return modelMatrix;
        }

        bool EnsureShaderGraphPreviewAssetsCurrent(
            const std::string &_graphPath,
            const ShaderGraphDocument &_document,
            const ShaderGraphNode &_previewNode)
        {
            if (_previewNode.type != "Preview")
                return false;

            const ShaderGraphLink previewLink = GetShaderGraphNodeInputLink(_previewNode, "input");
            if (!previewLink.IsValid())
                return false;

            const auto &state = g_shaderGraphEditorViewStates.at(_graphPath);
            const std::string previewGraphPath = GetShaderGraphPreviewTempGraphPath(_graphPath, _previewNode.id);
            ShaderGraphRenderedPreviewCacheEntry &cacheEntry = g_shaderGraphRenderedPreviewCache[previewGraphPath];

            if (cacheEntry.revision == state.revision) return !cacheEntry.failed;
            // Only one cold shader per frame, even after expanding a whole graph.
            static int preparedFrame = -1;
            if (preparedFrame == ImGui::GetFrameCount() || state.generate || state.job.valid()) return false;
            preparedFrame = ImGui::GetFrameCount();
            cacheEntry.gpu = {};
            cacheEntry.revision = state.revision;
            cacheEntry.failed = true;
            cacheEntry.message.clear();
            try
            {
                const auto preview = BuildShaderGraphPreviewDocument(_document, _previewNode);
#ifdef CANIS_WEBGPU_PREVIEW
                cacheEntry.view = 0;
                cacheEntry.program.clear();
                if (WebGPU::editorActive() && BuildWebGPUSurface(preview,MaterialFields{},cacheEntry.program,cacheEntry.images))
                {
                    cacheEntry.lastDraw = -1;
                    cacheEntry.failed = false;
                    return true;
                }
                cacheEntry.program.clear();
                if (GraphicsBackend::webGPUOnly)
                {
                    cacheEntry.failed = true;
                    cacheEntry.message = "This graph could not be compiled for WebGPU.";
                    return false;
                }
#endif
                auto output = PrepareGraphSources(previewGraphPath, preview);
                if (!SaveShaderGraphDocument(previewGraphPath, preview) ||
                    !output.publish(output.vertex, output.fragment, &cacheEntry.message)) return false;

                const int id = AssetManager::GetID(previewGraphPath);
                if (id < 0)
                {
                    if (AssetManager::LoadShader(previewGraphPath) < 0) return false;
                }
                else if (output.vertex != cacheEntry.vertex || output.fragment != cacheEntry.fragment)
                {
                    auto *shader = AssetManager::Get<ShaderAsset>(id);
                    if (!shader) return false;
                    shader->LoadGraphSources(previewGraphPath, output.vertex, output.fragment,
                                             preview.outputAlpha.nodeId <= 0, preview.vertexPosition.nodeId > 0);
                }
                cacheEntry.vertex = std::move(output.vertex);
                cacheEntry.fragment = std::move(output.fragment);
                (void)AssetManager::ReloadMaterial(GetShaderGraphGeneratedMaterialPath(previewGraphPath));
            }
            catch (const std::exception &e)
            {
                cacheEntry.message = e.what();
                return false;
            }
            cacheEntry.failed = false;
            cacheEntry.lastDraw = -1;
            return true;
        }

#ifdef CANIS_WEBGPU_PREVIEW
#include "ShaderGraphViewport.inl"
#endif
        bool RenderShaderGraphPreviewToTexture(
            const std::string &_graphPath,
            const ShaderGraphDocument &_document,
            const ShaderGraphNode &_previewNode,
            const int _width,
            const int _height,
            uint64_t &_outTextureId)
        {
            _outTextureId = 0;
            if (_previewNode.type != "Preview" || _width <= 0 || _height <= 0)
                return false;

            if (!EnsureShaderGraphPreviewAssetsCurrent(_graphPath, _document, _previewNode))
                return false;

            auto &cached = g_shaderGraphRenderedPreviewCache[GetShaderGraphPreviewTempGraphPath(_graphPath, _previewNode.id)];
            if (cached.lastDraw >= 0 && cached.image() &&
                (!g_shaderGraphEditorViewStates.at(_graphPath).live || ImGui::GetTime() - cached.lastDraw < 1.0 / 24.0))
            {
                _outTextureId = cached.image();
                return true;
            }
            // Give overdue visible nodes priority even at frame rates below the preview rate.
            static int frame = -1, draws = 0;
            static double deadline = 0;
            if (frame != ImGui::GetFrameCount())
            {
                frame = ImGui::GetFrameCount();
                draws = 0;
                std::vector<double> due;
                for (auto &[key, entry] : g_shaderGraphRenderedPreviewCache)
                    if (entry.requested == frame-1) due.push_back(entry.lastDraw);
                std::sort(due.begin(),due.end());
                deadline = due.size() > 4 ? due[3] : ImGui::GetTime();
            }
            cached.requested = frame;
            if (draws >= 4 || cached.lastDraw > deadline)
            {
                _outTextureId = cached.lastDraw < 0 ? 0 : cached.image();
                return _outTextureId != 0;
            }
            ++draws;
            ModelAsset *model = ResolveShaderGraphPreviewModel(_previewNode);
            if (model == nullptr)
                return false;

            const float aspect = static_cast<float>(_width) / static_cast<float>(_height);
            // The preview plane spans [-.6,.6]. Map all of its UVs to the tile without a camera margin.
            const bool tile = _previewNode.previewMesh == kShaderGraphPreviewMeshPlane && _previewNode.id != -2;
            const Matrix4 projection = tile ? glm::ortho(-.6f,.6f,-.6f,.6f,.05f,32.f)
                                            : glm::perspective(DEG2RAD * 36.0f, std::max(aspect, 0.01f), 0.05f, 32.0f);
            const Vector3 cameraPosition = (_previewNode.previewMesh == kShaderGraphPreviewMeshPlane)
                ? Vector3(0.0f, 0.0f, 2.1f)
                : Vector3(0.0f, 0.15f, 2.7f);
            const Matrix4 view = glm::lookAt(cameraPosition, Vector3(0.0f), Vector3(0.0f, 1.0f, 0.0f));
            Matrix4 modelMatrix = BuildShaderGraphPreviewModelMatrix(*model, _previewNode);
            if (_previewNode.id == -2)
            {
                auto &state = g_shaderGraphEditorViewStates.at(_graphPath);
                Matrix4 orbit = glm::rotate(Matrix4(1.f), state.pitch, Vector3(1,0,0));
                orbit = glm::rotate(orbit, state.yaw, Vector3(0,1,0));
                modelMatrix = glm::scale(orbit, Vector3(state.scale)) * modelMatrix;
            }

#ifdef CANIS_WEBGPU_PREVIEW
            if (!cached.program.empty())
            {
                if (!DrawGraphViewport(cached,*model,projection,view,modelMatrix,cameraPosition,_width,_height))
                {
                    cached.failed=true;
                    cached.message="WebGPU preview could not render this surface";
                    return false;
                }
                _outTextureId=cached.view;
                return true;
            }
#endif
            const std::string previewGraphPath = GetShaderGraphPreviewTempGraphPath(_graphPath, _previewNode.id);
            MaterialAsset *materialAsset = AssetManager::GetMaterial(GetShaderGraphGeneratedMaterialPath(previewGraphPath));
            if (materialAsset == nullptr || materialAsset->shaderId < 0)
                return false;

            ShaderAsset *shaderAsset = AssetManager::Get<ShaderAsset>(materialAsset->shaderId);
            if (shaderAsset == nullptr || shaderAsset->GetShader() == nullptr)
                return false;

            Shader *shader = shaderAsset->GetShader();
            if (!shader->IsLinked())
                shader->Link();
            if (!shader->IsLinked())
                return false;

            ShaderGraphRenderedPreviewCacheEntry &cacheEntry = g_shaderGraphRenderedPreviewCache[previewGraphPath];
            EnsureRenderTarget(cacheEntry.renderTarget, _width, _height);
            if (cacheEntry.renderTarget.framebuffer == 0)
                return false;

            GLint previousFramebuffer = 0;
            GLint previousViewport[4] = { 0, 0, 0, 0 };
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previousFramebuffer);
            glGetIntegerv(GL_VIEWPORT, previousViewport);

            glBindFramebuffer(GL_FRAMEBUFFER, cacheEntry.renderTarget.framebuffer);
            glViewport(0, 0, cacheEntry.renderTarget.width, cacheEntry.renderTarget.height);
            glEnable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            glDepthFunc(GL_LESS);
            glDisable(GL_BLEND);
            glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            if ((materialAsset->info & MATERIAL_BACK_FACE_CULLING) != 0u)
            {
                glEnable(GL_CULL_FACE);
                glCullFace(GL_BACK);
            }
            else if ((materialAsset->info & MATERIAL_FRONT_FACE_CULLING) != 0u)
            {
                glEnable(GL_CULL_FACE);
                glCullFace(GL_FRONT);
            }
            else
            {
                glDisable(GL_CULL_FACE);
            }

            shader->Use();
            shader->SetMat4("P", projection);
            shader->SetMat4("V", view);
            shader->SetVec3("ambientLightColor", 0.24f, 0.26f, 0.32f);
            shader->SetFloat("ambientLightIntensity", 1.0f);
            shader->SetVec3("cameraPosition",cameraPosition);
            shader->SetBool("useDirectionalLight",true);
            shader->SetBool("useDirectionalShadow",false);
            shader->SetVec3("directionalLightDirection",-.4f,-1.0f,-.6f);
            shader->SetVec3("directionalLightColor",1.0f,.95f,.85f);
            shader->SetFloat("directionalLightIntensity",.85f);
            shader->SetInt("pointLightCount",0);
            shader->SetFloat("TIME", static_cast<float>(Time::TimeSinceLaunch()) / 1000.0f);
            (void)materialAsset->materialFields.Use(*shader, 5);
            auto *query = g_shaderGraphEditorViewStates.at(_graphPath).complexity
                              ? previewTimer.begin(previewGraphPath,cacheEntry.revision) : nullptr;
            model->Draw(*shader, modelMatrix, nullptr, materialAsset->albedoId, Color(1.0f), nullptr);
            previewTimer.end(query);
            shader->UnUse();

            glBindFramebuffer(GL_FRAMEBUFFER, previousFramebuffer);
            glViewport(previousViewport[0], previousViewport[1], previousViewport[2], previousViewport[3]);
            glDisable(GL_CULL_FACE);
            glDisable(GL_DEPTH_TEST);

            cacheEntry.lastDraw = ImGui::GetTime();
            _outTextureId = cacheEntry.renderTarget.colorTexture;
            return _outTextureId != 0;
        }

        bool DrawShaderGraphRenderedPreview(
            ImDrawList *_drawList,
            const ImRect &_previewRect,
            const std::string &_graphPath,
            const ShaderGraphDocument &_document,
            const ShaderGraphNode &_previewNode)
        {
            const int previewWidth = 256;
            const int previewHeight = 256;
            uint64_t textureId = 0;
            if (!RenderShaderGraphPreviewToTexture(_graphPath, _document, _previewNode, previewWidth, previewHeight, textureId))
                return false;

            _drawList->AddImageRounded(
                (ImTextureID)(intptr_t)textureId,
                _previewRect.Min,
                _previewRect.Max,
                ImVec2(0, textureId > UINT32_MAX ? 0 : 1),
                ImVec2(1, textureId > UINT32_MAX ? 1 : 0),
                IM_COL32(255, 255, 255, 255), 3.f, ImDrawFlags_RoundCornersBottom);
            return true;
        }

        enum class ShaderGraphPreviewKind
        {
            NONE = 0,
            FLOAT,
            VEC2,
            VEC3,
            VEC4,
            COLOR,
            TEXTURE,
            UV,
            TIME,
            POSITION,
            NORMAL,
            AMBIENT_LIGHT
        };

        struct ShaderGraphPreviewValue
        {
            ShaderGraphPreviewKind kind = ShaderGraphPreviewKind::NONE;
            ShaderGraphValueType numericType = ShaderGraphValueType::UNKNOWN;
            Vector4 numericValue = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
            std::string texturePath = {};
            ImVec4 tint = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        };

        int GetShaderGraphValueTypeRank(ShaderGraphValueType _type)
        {
            switch (_type)
            {
                case ShaderGraphValueType::FLOAT: return 1;
                case ShaderGraphValueType::VEC2: return 2;
                case ShaderGraphValueType::VEC3: return 3;
                case ShaderGraphValueType::VEC4: return 4;
                default: return 0;
            }
        }

        ShaderGraphValueType GetHigherShaderGraphValueType(ShaderGraphValueType _a, ShaderGraphValueType _b)
        {
            return (GetShaderGraphValueTypeRank(_a) >= GetShaderGraphValueTypeRank(_b)) ? _a : _b;
        }

        ShaderGraphPreviewKind GetShaderGraphPreviewKind(ShaderGraphValueType _type, bool _preferColor = false)
        {
            switch (_type)
            {
                case ShaderGraphValueType::FLOAT: return ShaderGraphPreviewKind::FLOAT;
                case ShaderGraphValueType::VEC2: return ShaderGraphPreviewKind::VEC2;
                case ShaderGraphValueType::VEC3: return ShaderGraphPreviewKind::VEC3;
                case ShaderGraphValueType::VEC4: return _preferColor ? ShaderGraphPreviewKind::COLOR : ShaderGraphPreviewKind::VEC4;
                default: return ShaderGraphPreviewKind::NONE;
            }
        }

        bool HasShaderGraphNumericPreview(const ShaderGraphPreviewValue &_preview)
        {
            return _preview.kind == ShaderGraphPreviewKind::FLOAT ||
                _preview.kind == ShaderGraphPreviewKind::VEC2 ||
                _preview.kind == ShaderGraphPreviewKind::VEC3 ||
                _preview.kind == ShaderGraphPreviewKind::VEC4 ||
                _preview.kind == ShaderGraphPreviewKind::COLOR ||
                _preview.kind == ShaderGraphPreviewKind::AMBIENT_LIGHT;
        }

        ShaderGraphPreviewValue MakeShaderGraphNumericPreview(ShaderGraphValueType _type, const Vector4 &_value, bool _preferColor = false)
        {
            ShaderGraphPreviewValue preview;
            preview.kind = GetShaderGraphPreviewKind(_type, _preferColor);
            preview.numericType = _type;
            preview.numericValue = _value;
            return preview;
        }

        Vector4 ConvertShaderGraphPreviewNumeric(const Vector4 &_value, ShaderGraphValueType _sourceType, ShaderGraphValueType _targetType)
        {
            if (_targetType == ShaderGraphValueType::UNKNOWN || _sourceType == _targetType)
                return _value;

            switch (_targetType)
            {
                case ShaderGraphValueType::FLOAT:
                    return Vector4(_value.x, 0.0f, 0.0f, 1.0f);
                case ShaderGraphValueType::VEC2:
                    switch (_sourceType)
                    {
                        case ShaderGraphValueType::FLOAT: return Vector4(_value.x, _value.x, 0.0f, 1.0f);
                        case ShaderGraphValueType::VEC3:
                        case ShaderGraphValueType::VEC4: return Vector4(_value.x, _value.y, 0.0f, 1.0f);
                        default: return _value;
                    }
                case ShaderGraphValueType::VEC3:
                    switch (_sourceType)
                    {
                        case ShaderGraphValueType::FLOAT: return Vector4(_value.x, _value.x, _value.x, 1.0f);
                        case ShaderGraphValueType::VEC2: return Vector4(_value.x, _value.y, 0.0f, 1.0f);
                        case ShaderGraphValueType::VEC4: return Vector4(_value.x, _value.y, _value.z, 1.0f);
                        default: return _value;
                    }
                case ShaderGraphValueType::VEC4:
                    switch (_sourceType)
                    {
                        case ShaderGraphValueType::FLOAT: return Vector4(_value.x, _value.x, _value.x, _value.x);
                        case ShaderGraphValueType::VEC2: return Vector4(_value.x, _value.y, 0.0f, 1.0f);
                        case ShaderGraphValueType::VEC3: return Vector4(_value.x, _value.y, _value.z, 1.0f);
                        default: return _value;
                    }
                default:
                    return _value;
            }
        }

        ImVec4 ClampPreviewColor(const Vector4 &_value)
        {
            return ImVec4(
                std::clamp(_value.x, 0.0f, 1.0f),
                std::clamp(_value.y, 0.0f, 1.0f),
                std::clamp(_value.z, 0.0f, 1.0f),
                std::clamp(_value.w, 0.0f, 1.0f));
        }

        float HashShaderGraphPreviewNoise(int _x, int _y)
        {
            const float value = std::sin(static_cast<float>(_x) * 127.1f + static_cast<float>(_y) * 311.7f) * 43758.5453f;
            return value - std::floor(value);
        }

        float SampleShaderGraphValueNoisePreview(const Vector2 &_uv)
        {
            const int cellX = static_cast<int>(std::floor(_uv.x));
            const int cellY = static_cast<int>(std::floor(_uv.y));
            const float localX = _uv.x - std::floor(_uv.x);
            const float localY = _uv.y - std::floor(_uv.y);
            const float smoothX = localX * localX * (3.0f - 2.0f * localX);
            const float smoothY = localY * localY * (3.0f - 2.0f * localY);
            const float a = HashShaderGraphPreviewNoise(cellX, cellY);
            const float b = HashShaderGraphPreviewNoise(cellX + 1, cellY);
            const float c = HashShaderGraphPreviewNoise(cellX, cellY + 1);
            const float d = HashShaderGraphPreviewNoise(cellX + 1, cellY + 1);
            const float ab = a + (b - a) * smoothX;
            const float cd = c + (d - c) * smoothX;
            return ab + (cd - ab) * smoothY;
        }

        float SampleShaderGraphVoronoiNoisePreview(const Vector2 &_uv)
        {
            const int cellX = static_cast<int>(std::floor(_uv.x));
            const int cellY = static_cast<int>(std::floor(_uv.y));
            const float localX = _uv.x - std::floor(_uv.x);
            const float localY = _uv.y - std::floor(_uv.y);
            float nearest = 8.0f;
            float secondNearest = 8.0f;

            for (int y = -1; y <= 1; ++y)
            {
                for (int x = -1; x <= 1; ++x)
                {
                    const int baseX = cellX + x;
                    const int baseY = cellY + y;
                    const float pointX = HashShaderGraphPreviewNoise(baseX + 17, baseY + 91);
                    const float pointY = HashShaderGraphPreviewNoise(baseX + 53, baseY + 11);
                    const float deltaX = static_cast<float>(x) + pointX - localX;
                    const float deltaY = static_cast<float>(y) + pointY - localY;
                    const float distanceSquared = deltaX * deltaX + deltaY * deltaY;

                    if (distanceSquared < nearest)
                    {
                        secondNearest = nearest;
                        nearest = distanceSquared;
                    }
                    else if (distanceSquared < secondNearest)
                    {
                        secondNearest = distanceSquared;
                    }
                }
            }

            const float edge = std::sqrt(std::max(secondNearest, 0.0f)) - std::sqrt(std::max(nearest, 0.0f));
            return std::clamp(1.0f - edge * 3.5f, 0.0f, 1.0f);
        }

        ImVec4 GetShaderGraphPreviewTint(const ShaderGraphPreviewValue &_preview)
        {
            if (_preview.kind == ShaderGraphPreviewKind::TEXTURE)
                return _preview.tint;

            if (HasShaderGraphNumericPreview(_preview))
                return ClampPreviewColor(ConvertShaderGraphPreviewNumeric(_preview.numericValue, _preview.numericType, ShaderGraphValueType::VEC4));

            if (_preview.kind == ShaderGraphPreviewKind::FLOAT)
            {
                const float value = std::clamp(_preview.numericValue.x, 0.0f, 1.0f);
                return ImVec4(value, value, value, 1.0f);
            }

            return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
        }

        ShaderGraphPreviewValue ResolveShaderGraphPreviewValue(const ShaderGraphDocument &_document, const ShaderGraphLink &_link, int _depth = 0);

        ShaderGraphPreviewValue ResolveShaderGraphPreviewValue(const ShaderGraphDocument &_document, const ShaderGraphNode &_node, int _depth)
        {
            if (_depth > 24)
                return {};

            if (_node.type == "Float")
                return MakeShaderGraphNumericPreview(ShaderGraphValueType::FLOAT, Vector4(_node.floatValue, 0.0f, 0.0f, 1.0f));

            if (_node.type == "Vector2")
                return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC2, Vector4(_node.vec2Value.x, _node.vec2Value.y, 0.0f, 1.0f));

            if (_node.type == "Vector3")
                return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC3, Vector4(_node.vec3Value.x, _node.vec3Value.y, _node.vec3Value.z, 1.0f));

            if (_node.type == "Vector4")
                return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC4, _node.vec4Value);

            if (_node.type == "Color")
                return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC4, _node.colorValue, true);

            if (_node.type == "UV")
            {
                ShaderGraphPreviewValue preview;
                preview.kind = ShaderGraphPreviewKind::UV;
                return preview;
            }

            if (_node.type == "Time")
            {
                ShaderGraphPreviewValue preview;
                preview.kind = ShaderGraphPreviewKind::TIME;
                return preview;
            }

            if (_node.type == "Position")
            {
                ShaderGraphPreviewValue preview;
                preview.kind = ShaderGraphPreviewKind::POSITION;
                return preview;
            }

            if (_node.type == "Normal")
            {
                ShaderGraphPreviewValue preview;
                preview.kind = ShaderGraphPreviewKind::NORMAL;
                return preview;
            }

            if (_node.type == "AmbientLight")
            {
                ShaderGraphPreviewValue preview;
                preview.kind = ShaderGraphPreviewKind::AMBIENT_LIGHT;
                preview.numericType = ShaderGraphValueType::VEC3;
                preview.numericValue = Vector4(0.24f, 0.26f, 0.32f, 1.0f);
                return preview;
            }

            if (_node.type == "Texture2D")
            {
                ShaderGraphPreviewValue preview;
                preview.kind = ShaderGraphPreviewKind::TEXTURE;
                preview.texturePath = _node.texturePath;
                preview.tint = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
                return preview;
            }

            if (_node.type == "Property")
            {
                const ShaderGraphProperty *property = FindShaderGraphProperty(_document, _node.propertyId);
                if (property == nullptr)
                    return {};

                switch (property->type)
                {
                    case ShaderGraphPropertyType::FLOAT:
                        return MakeShaderGraphNumericPreview(ShaderGraphValueType::FLOAT, Vector4(property->floatValue, 0.0f, 0.0f, 1.0f));
                    case ShaderGraphPropertyType::VEC2:
                        return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC2, Vector4(property->vec2Value.x, property->vec2Value.y, 0.0f, 1.0f));
                    case ShaderGraphPropertyType::VEC3:
                        return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC3, Vector4(property->vec3Value.x, property->vec3Value.y, property->vec3Value.z, 1.0f));
                    case ShaderGraphPropertyType::VEC4:
                        return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC4, property->vec4Value);
                    case ShaderGraphPropertyType::COLOR:
                        return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC4, property->colorValue, true);
                    case ShaderGraphPropertyType::TEXTURE:
                    {
                        ShaderGraphPreviewValue preview;
                        preview.kind = ShaderGraphPreviewKind::TEXTURE;
                        preview.texturePath = property->texturePath;
                        preview.tint = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
                        return preview;
                    }
                }
            }

            if (_node.type == "ValueNoise")
            {
                Vector2 sampleUv = Vector2(0.37f, 0.61f);
                const ShaderGraphPreviewValue uv = ResolveShaderGraphPreviewValue(_document, _node.inputUV, _depth + 1);
                if (HasShaderGraphNumericPreview(uv))
                {
                    const Vector4 uvValue = ConvertShaderGraphPreviewNumeric(uv.numericValue, uv.numericType, ShaderGraphValueType::VEC2);
                    sampleUv = Vector2(uvValue.x, uvValue.y);
                }

                const float noise = SampleShaderGraphValueNoisePreview(sampleUv);
                return MakeShaderGraphNumericPreview(ShaderGraphValueType::FLOAT, Vector4(noise, 0.0f, 0.0f, 1.0f));
            }

            if (_node.type == "VoronoiNoise")
            {
                Vector2 sampleUv = Vector2(0.37f, 0.61f);
                const ShaderGraphPreviewValue uv = ResolveShaderGraphPreviewValue(_document, _node.inputUV, _depth + 1);
                if (HasShaderGraphNumericPreview(uv))
                {
                    const Vector4 uvValue = ConvertShaderGraphPreviewNumeric(uv.numericValue, uv.numericType, ShaderGraphValueType::VEC2);
                    sampleUv = Vector2(uvValue.x, uvValue.y);
                }

                const float noise = SampleShaderGraphVoronoiNoisePreview(sampleUv);
                return MakeShaderGraphNumericPreview(ShaderGraphValueType::FLOAT, Vector4(noise, 0.0f, 0.0f, 1.0f));
            }

            if (_node.type == "Dot")
            {
                auto a=ResolveShaderGraphPreviewValue(_document,_node.inputA,_depth+1);
                auto b=ResolveShaderGraphPreviewValue(_document,_node.inputB,_depth+1);
                if (HasShaderGraphNumericPreview(a) && HasShaderGraphNumericPreview(b))
                {
                    auto type=GetHigherShaderGraphValueType(a.numericType,b.numericType);
                    auto av=ConvertShaderGraphPreviewNumeric(a.numericValue,a.numericType,type);
                    auto bv=ConvertShaderGraphPreviewNumeric(b.numericValue,b.numericType,type);
                    int count=type==ShaderGraphValueType::VEC4?4:type==ShaderGraphValueType::VEC3?3:type==ShaderGraphValueType::VEC2?2:1;
                    float value=0;for(int i=0;i<count;++i)value+=av[i]*bv[i];
                    return MakeShaderGraphNumericPreview(ShaderGraphValueType::FLOAT,Vector4(value,0,0,1));
                }
                return {};
            }
            if (_node.type == "Add" || _node.type == "Multiply" || _node.type == "Subtract" || _node.type == "Difference")
            {
                const ShaderGraphPreviewValue a = ResolveShaderGraphPreviewValue(_document, _node.inputA, _depth + 1);
                const ShaderGraphPreviewValue b = ResolveShaderGraphPreviewValue(_document, _node.inputB, _depth + 1);

                if (_node.type == "Multiply")
                {
                    if (a.kind == ShaderGraphPreviewKind::TEXTURE && HasShaderGraphNumericPreview(b))
                    {
                        ShaderGraphPreviewValue preview = a;
                        preview.tint = GetShaderGraphPreviewTint(b);
                        return preview;
                    }

                    if (b.kind == ShaderGraphPreviewKind::TEXTURE && HasShaderGraphNumericPreview(a))
                    {
                        ShaderGraphPreviewValue preview = b;
                        preview.tint = GetShaderGraphPreviewTint(a);
                        return preview;
                    }
                }

                if (HasShaderGraphNumericPreview(a) && HasShaderGraphNumericPreview(b))
                {
                    const ShaderGraphValueType resultType = GetHigherShaderGraphValueType(a.numericType, b.numericType);
                    const Vector4 aValue = ConvertShaderGraphPreviewNumeric(a.numericValue, a.numericType, resultType);
                    const Vector4 bValue = ConvertShaderGraphPreviewNumeric(b.numericValue, b.numericType, resultType);
                    Vector4 resultValue = Vector4(0.0f, 0.0f, 0.0f, 1.0f);

                    if (_node.type == "Add")
                    {
                        resultValue = Vector4(aValue.x + bValue.x, aValue.y + bValue.y, aValue.z + bValue.z, aValue.w + bValue.w);
                    }
                    else if (_node.type == "Subtract")
                    {
                        resultValue = Vector4(aValue.x - bValue.x, aValue.y - bValue.y, aValue.z - bValue.z, aValue.w - bValue.w);
                    }
                    else if (_node.type == "Difference")
                    {
                        resultValue = Vector4(
                            std::abs(aValue.x - bValue.x),
                            std::abs(aValue.y - bValue.y),
                            std::abs(aValue.z - bValue.z),
                            std::abs(aValue.w - bValue.w));
                    }
                    else
                    {
                        resultValue = Vector4(aValue.x * bValue.x, aValue.y * bValue.y, aValue.z * bValue.z, aValue.w * bValue.w);
                    }

                    const bool preferColor = a.kind == ShaderGraphPreviewKind::COLOR || b.kind == ShaderGraphPreviewKind::COLOR;
                    return MakeShaderGraphNumericPreview(resultType, resultValue, preferColor);
                }

                return (a.kind != ShaderGraphPreviewKind::NONE) ? a : b;
            }

            if (_node.type == "Grayscale")
            {
                const ShaderGraphPreviewValue input = ResolveShaderGraphPreviewValue(_document, _node.inputA, _depth + 1);
                if (HasShaderGraphNumericPreview(input))
                {
                    const float scalar = std::clamp(ConvertShaderGraphPreviewNumeric(input.numericValue, input.numericType, ShaderGraphValueType::FLOAT).x, 0.0f, 1.0f);
                    return MakeShaderGraphNumericPreview(ShaderGraphValueType::VEC4, Vector4(scalar, scalar, scalar, 1.0f), true);
                }
            }

            if (_node.type == "Lerp")
            {
                const ShaderGraphPreviewValue a = ResolveShaderGraphPreviewValue(_document, _node.inputA, _depth + 1);
                const ShaderGraphPreviewValue b = ResolveShaderGraphPreviewValue(_document, _node.inputB, _depth + 1);
                const ShaderGraphPreviewValue t = ResolveShaderGraphPreviewValue(_document, _node.inputT, _depth + 1);

                if (HasShaderGraphNumericPreview(a) && HasShaderGraphNumericPreview(b) && HasShaderGraphNumericPreview(t))
                {
                    const ShaderGraphValueType resultType = GetHigherShaderGraphValueType(a.numericType, b.numericType);
                    const Vector4 aValue = ConvertShaderGraphPreviewNumeric(a.numericValue, a.numericType, resultType);
                    const Vector4 bValue = ConvertShaderGraphPreviewNumeric(b.numericValue, b.numericType, resultType);
                    const float mixValue = ConvertShaderGraphPreviewNumeric(t.numericValue, t.numericType, ShaderGraphValueType::FLOAT).x;
                    const Vector4 resultValue = Vector4(
                        aValue.x + (bValue.x - aValue.x) * mixValue,
                        aValue.y + (bValue.y - aValue.y) * mixValue,
                        aValue.z + (bValue.z - aValue.z) * mixValue,
                        aValue.w + (bValue.w - aValue.w) * mixValue);
                    const bool preferColor = a.kind == ShaderGraphPreviewKind::COLOR || b.kind == ShaderGraphPreviewKind::COLOR;
                    return MakeShaderGraphNumericPreview(resultType, resultValue, preferColor);
                }

                return (a.kind != ShaderGraphPreviewKind::NONE) ? a : b;
            }

            if (_node.type == "Sine")
            {
                const ShaderGraphPreviewValue input = ResolveShaderGraphPreviewValue(_document, _node.inputA, _depth + 1);
                if (HasShaderGraphNumericPreview(input))
                {
                    const Vector4 value = ConvertShaderGraphPreviewNumeric(input.numericValue, input.numericType, input.numericType);
                    const Vector4 resultValue = Vector4(std::sin(value.x), std::sin(value.y), std::sin(value.z), std::sin(value.w));
                    return MakeShaderGraphNumericPreview(input.numericType, resultValue, input.kind == ShaderGraphPreviewKind::COLOR);
                }
            }

            return {};
        }

        ShaderGraphPreviewValue ResolveShaderGraphPreviewValue(const ShaderGraphDocument &_document, const ShaderGraphLink &_link, int _depth)
        {
            if (!_link.IsValid() || _depth > 24)
                return {};

            const ShaderGraphNode *node = FindShaderGraphNode(_document, _link.nodeId);
            if (node == nullptr)
                return {};

            return ResolveShaderGraphPreviewValue(_document, *node, _depth + 1);
        }

        void DrawShaderGraphCheckerboard(ImDrawList *_drawList, const ImRect &_rect, float _cellSize, ImU32 _lightColor, ImU32 _darkColor, float _rounding)
        {
            _drawList->AddRectFilled(_rect.Min, _rect.Max, _darkColor, _rounding);

            const int cellCountX = std::max(1, static_cast<int>(std::ceil(_rect.GetWidth() / _cellSize)));
            const int cellCountY = std::max(1, static_cast<int>(std::ceil(_rect.GetHeight() / _cellSize)));
            for (int y = 0; y < cellCountY; ++y)
            {
                for (int x = 0; x < cellCountX; ++x)
                {
                    if (((x + y) & 1) != 0)
                        continue;

                    const ImVec2 min(_rect.Min.x + x * _cellSize, _rect.Min.y + y * _cellSize);
                    const ImVec2 max(std::min(min.x + _cellSize, _rect.Max.x), std::min(min.y + _cellSize, _rect.Max.y));
                    _drawList->AddRectFilled(min, max, _lightColor);
                }
            }
        }

        void DrawShaderGraphPreviewSphere(ImDrawList *_drawList, const ImRect &_rect, const ImVec4 &_tint)
        {
            const float radius = std::min(_rect.GetWidth(), _rect.GetHeight()) * 0.34f;
            const ImVec2 center((_rect.Min.x + _rect.Max.x) * 0.5f, _rect.Min.y + _rect.GetHeight() * 0.56f);

            for (int i = 0; i < 18; ++i)
            {
                const float t = static_cast<float>(i) / 17.0f;
                const float r = radius * (1.0f - t * 0.92f);
                const float light = 0.92f - t * 0.46f;
                const ImVec2 offset(-radius * 0.25f * t, -radius * 0.28f * t);
                const ImVec4 color(
                    std::clamp(_tint.x * light + 0.14f, 0.0f, 1.0f),
                    std::clamp(_tint.y * light + 0.14f, 0.0f, 1.0f),
                    std::clamp(_tint.z * light + 0.14f, 0.0f, 1.0f),
                    1.0f);
                _drawList->AddCircleFilled(
                    ImVec2(center.x + offset.x, center.y + offset.y),
                    r,
                    ImGui::ColorConvertFloat4ToU32(color),
                    48);
            }

            _drawList->AddCircle(center, radius, IM_COL32(16, 16, 16, 220), 64, 2.0f);
            _drawList->AddCircleFilled(ImVec2(center.x - radius * 0.35f, center.y - radius * 0.42f), radius * 0.16f, IM_COL32(255, 255, 255, 110), 24);
        }

        void DrawPreviewFallback(ImDrawList *_drawList, const ImRect &previewRect,
                                 const ShaderGraphPreviewValue &_preview, float _zoom)
        {
            const float rounding = 3.f;
            if (_preview.kind == ShaderGraphPreviewKind::TEXTURE && !_preview.texturePath.empty())
            {
                DrawShaderGraphCheckerboard(_drawList, previewRect, ScaleShaderGraphUi(12.0f, _zoom, 6.0f), IM_COL32(86, 92, 102, 255), IM_COL32(58, 64, 74, 255), rounding);
                if (TextureAsset *texture = AssetManager::GetTexture(_preview.texturePath))
                {
                    _drawList->AddImage(
                        (ImTextureID)(intptr_t)texture->GetGLTexture().id,
                        previewRect.Min,
                        previewRect.Max,
                        ImVec2(0.0f, 1.0f),
                        ImVec2(1.0f, 0.0f),
                        ImGui::ColorConvertFloat4ToU32(_preview.tint));
                }
            }
            else if (_preview.kind == ShaderGraphPreviewKind::COLOR ||
                     _preview.kind == ShaderGraphPreviewKind::VEC4 ||
                     _preview.kind == ShaderGraphPreviewKind::VEC3 ||
                     _preview.kind == ShaderGraphPreviewKind::VEC2 ||
                     _preview.kind == ShaderGraphPreviewKind::FLOAT)
            {
                DrawShaderGraphCheckerboard(_drawList, previewRect, ScaleShaderGraphUi(12.0f, _zoom, 6.0f), IM_COL32(84, 88, 96, 255), IM_COL32(54, 58, 66, 255), rounding);
                DrawShaderGraphPreviewSphere(_drawList, previewRect, GetShaderGraphPreviewTint(_preview));
            }
            else if (_preview.kind == ShaderGraphPreviewKind::UV)
            {
                DrawShaderGraphCheckerboard(_drawList, previewRect, ScaleShaderGraphUi(18.0f, _zoom, 8.0f), IM_COL32(72, 92, 118, 255), IM_COL32(40, 52, 68, 255), rounding);
                for (int i = 1; i < 5; ++i)
                {
                    const float x = ImLerp(previewRect.Min.x, previewRect.Max.x, i / 5.0f);
                    const float y = ImLerp(previewRect.Min.y, previewRect.Max.y, i / 5.0f);
                    _drawList->AddLine(ImVec2(x, previewRect.Min.y), ImVec2(x, previewRect.Max.y), IM_COL32(98, 146, 216, 180), 1.0f);
                    _drawList->AddLine(ImVec2(previewRect.Min.x, y), ImVec2(previewRect.Max.x, y), IM_COL32(98, 146, 216, 180), 1.0f);
                }
            }
            else if (_preview.kind == ShaderGraphPreviewKind::TIME)
            {
                _drawList->AddRectFilled(previewRect.Min, previewRect.Max, IM_COL32(52, 42, 72, 255), rounding);
                const ImVec2 center((previewRect.Min.x + previewRect.Max.x) * 0.5f, (previewRect.Min.y + previewRect.Max.y) * 0.5f);
                const float radius = std::min(previewRect.GetWidth(), previewRect.GetHeight()) * 0.3f;
                _drawList->AddCircle(center, radius, IM_COL32(210, 182, 255, 220), 48, 2.0f);
                _drawList->AddLine(center, ImVec2(center.x + radius * 0.6f, center.y - radius * 0.42f), IM_COL32(210, 182, 255, 220), 2.0f);
                _drawList->AddLine(center, ImVec2(center.x, center.y - radius * 0.72f), IM_COL32(210, 182, 255, 220), 2.0f);
            }
            else if (_preview.kind == ShaderGraphPreviewKind::POSITION)
            {
                _drawList->AddRectFilledMultiColor(previewRect.Min, previewRect.Max,
                    IM_COL32(46, 96, 84, 255), IM_COL32(82, 132, 98, 255), IM_COL32(28, 62, 54, 255), IM_COL32(38, 74, 68, 255));
                const ImVec2 center((previewRect.Min.x + previewRect.Max.x) * 0.5f, (previewRect.Min.y + previewRect.Max.y) * 0.5f);
                const float axis = std::min(previewRect.GetWidth(), previewRect.GetHeight()) * 0.28f;
                _drawList->AddLine(center, ImVec2(center.x + axis, center.y), IM_COL32(228, 86, 86, 220), 2.0f);
                _drawList->AddLine(center, ImVec2(center.x, center.y - axis), IM_COL32(90, 220, 110, 220), 2.0f);
                _drawList->AddLine(center, ImVec2(center.x - axis * 0.6f, center.y + axis * 0.5f), IM_COL32(96, 156, 255, 220), 2.0f);
            }
            else if (_preview.kind == ShaderGraphPreviewKind::NORMAL)
            {
                DrawShaderGraphCheckerboard(_drawList, previewRect, ScaleShaderGraphUi(14.0f, _zoom, 7.0f), IM_COL32(80, 102, 128, 255), IM_COL32(54, 68, 86, 255), rounding);
                DrawShaderGraphPreviewSphere(_drawList, previewRect, ImVec4(0.48f, 0.76f, 1.0f, 1.0f));
            }
            else
            {
                _drawList->AddRectFilled(previewRect.Min, previewRect.Max, IM_COL32(36, 40, 48, 255), rounding);
                ImVec2 cursor(previewRect.Min.x + ScaleShaderGraphUi(12.0f, _zoom, 5.0f), previewRect.Min.y + ScaleShaderGraphUi(12.0f, _zoom, 5.0f));
                DrawShaderGraphNodeText(_drawList, previewRect, cursor, "Connect a node output to preview it here.", IM_COL32(210, 216, 226, 255), _zoom);
            }

        }

        GraphEditor::Template GetShaderGraphTemplate(size_t _index)
        {
            if (_index >= ShaderGraphTemplate_Subgraph && _index < ShaderGraphTemplate_Count)
            {
                static const char *ports[] = {"A","B","C","D"};
                static ImU32 colors[] = {0xffd1c297,0xffd1c297,0xffd1c297,0xffd1c297};
                return MakeTemplate(IM_COL32(49,131,127,255), IM_COL32(30,63,68,255), IM_COL32(44,82,86,255),
                                    _index-ShaderGraphTemplate_Subgraph,ports,colors,1,kSingleOutputName,kMathOutputColors);
            }
            switch (_index)
            {
                case ShaderGraphTemplate_Dot:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 2, kMathInputNames, kMathInputColors, 1, kSingleOutputName, kSingleOutputFloatColors);
                case ShaderGraphTemplate_ObjectToWorldPosition:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 1, kSingleInputName, kMathInputColors, 1, kSingleOutputName, kSingleOutputVec3Colors);
                case ShaderGraphTemplate_LocalPosition:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 0, nullptr, kMathInputColors, 1, kPositionOutputNames, kSingleOutputVec3Colors);
                case ShaderGraphTemplate_ScreenUV:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 0, nullptr, kMathInputColors, 1, kUvOutputNames, kSingleOutputVec2Colors);
                case ShaderGraphTemplate_SceneColor:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 1, kTextureUvInputNames, kMathInputColors, 1, kColorOutputNames, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_SceneDepthDifference:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 0, nullptr, kMathInputColors, 1, kSingleOutputName, kMathOutputColors);
                case ShaderGraphTemplate_SplitXYZ: {
                    static const char *axes[] = {"X","Y","Z"};
                    static ImU32 colors[] = {IM_COL32(255,110,110,255), IM_COL32(110,255,160,255), IM_COL32(110,160,255,255)};
                    return MakeTemplate(IM_COL32(90,126,164,255), IM_COL32(40,62,86,255), IM_COL32(52,78,102,255), 1, kSingleInputName, kMathInputColors, 3, axes, colors);
                }
                case ShaderGraphTemplate_Length:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 1, kSingleInputName, kMathInputColors, 1, kSingleOutputName, kMathOutputColors);
                case ShaderGraphTemplate_Saturate:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 1, kSingleInputName, kMathInputColors, 1, kSingleOutputName, kMathOutputColors);
                case ShaderGraphTemplate_OneMinus:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 1, kSingleInputName, kMathInputColors, 1, kSingleOutputName, kMathOutputColors);
                case ShaderGraphTemplate_Divide:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 2, kMathInputNames, kMathInputColors, 1, kSingleOutputName, kMathOutputColors);
                case ShaderGraphTemplate_Step:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 2, kMathInputNames, kMathInputColors, 1, kSingleOutputName, kMathOutputColors);
                case ShaderGraphTemplate_Float:
                    return MakeTemplate(IM_COL32(108, 82, 140, 255), IM_COL32(62, 46, 90, 255), IM_COL32(76, 58, 105, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputFloatColors);
                case ShaderGraphTemplate_Vector2:
                    return MakeTemplate(IM_COL32(62, 110, 176, 255), IM_COL32(40, 72, 114, 255), IM_COL32(48, 84, 130, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec2Colors);
                case ShaderGraphTemplate_Vector3:
                    return MakeTemplate(IM_COL32(52, 122, 102, 255), IM_COL32(34, 82, 68, 255), IM_COL32(40, 96, 78, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec3Colors);
                case ShaderGraphTemplate_Vector4:
                    return MakeTemplate(IM_COL32(164, 116, 48, 255), IM_COL32(104, 72, 30, 255), IM_COL32(122, 84, 36, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_Color:
                    return MakeTemplate(IM_COL32(188, 142, 42, 255), IM_COL32(112, 84, 24, 255), IM_COL32(128, 96, 30, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_UV:
                    return MakeTemplate(IM_COL32(54, 98, 176, 255), IM_COL32(32, 60, 110, 255), IM_COL32(38, 72, 126, 255), 0, nullptr, nullptr, 1, kUvOutputNames, kSingleOutputVec2Colors);
                case ShaderGraphTemplate_Time:
                    return MakeTemplate(IM_COL32(118, 88, 164, 255), IM_COL32(70, 52, 98, 255), IM_COL32(84, 62, 116, 255), 0, nullptr, nullptr, 1, kTimeOutputNames, kSingleOutputFloatColors);
                case ShaderGraphTemplate_Position:
                    return MakeTemplate(IM_COL32(56, 150, 114, 255), IM_COL32(32, 84, 66, 255), IM_COL32(38, 96, 76, 255), 0, nullptr, nullptr, 1, kPositionOutputNames, kSingleOutputVec3Colors);
                case ShaderGraphTemplate_Normal:
                    return MakeTemplate(IM_COL32(72, 160, 138, 255), IM_COL32(36, 88, 78, 255), IM_COL32(42, 102, 90, 255), 0, nullptr, nullptr, 1, kNormalOutputNames, kSingleOutputVec3Colors);
                case ShaderGraphTemplate_AmbientLight:
                    return MakeTemplate(IM_COL32(78, 168, 132, 255), IM_COL32(34, 82, 62, 255), IM_COL32(42, 96, 74, 255), 0, nullptr, nullptr, 1, kAmbientLightOutputNames, kSingleOutputVec3Colors);
                case ShaderGraphTemplate_PropertyFloat:
                    return MakeTemplate(IM_COL32(150, 112, 206, 255), IM_COL32(56, 48, 72, 255), IM_COL32(68, 58, 88, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputFloatColors);
                case ShaderGraphTemplate_PropertyVector2:
                    return MakeTemplate(IM_COL32(80, 144, 210, 255), IM_COL32(42, 58, 74, 255), IM_COL32(50, 70, 90, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec2Colors);
                case ShaderGraphTemplate_PropertyVector3:
                    return MakeTemplate(IM_COL32(72, 180, 132, 255), IM_COL32(42, 66, 58, 255), IM_COL32(50, 80, 68, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec3Colors);
                case ShaderGraphTemplate_PropertyVector4:
                    return MakeTemplate(IM_COL32(210, 152, 70, 255), IM_COL32(72, 58, 42, 255), IM_COL32(88, 70, 50, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_PropertyColor:
                    return MakeTemplate(IM_COL32(224, 174, 76, 255), IM_COL32(76, 62, 38, 255), IM_COL32(94, 76, 46, 255), 0, nullptr, nullptr, 1, kSingleOutputName, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_PropertyTexture2D:
                    return MakeTemplate(IM_COL32(220, 116, 76, 255), IM_COL32(76, 48, 40, 255), IM_COL32(92, 58, 48, 255), 1, kTextureUvInputNames, kTextureInputColors, 1, kTextureOutputNames, kTextureOutputColors);
                case ShaderGraphTemplate_Texture2D:
                    return MakeTemplate(IM_COL32(182, 148, 46, 255), IM_COL32(106, 86, 26, 255), IM_COL32(124, 100, 30, 255), 1, kTextureUvInputNames, kTextureInputColors, 1, kTextureOutputNames, kTextureOutputColors);
                case ShaderGraphTemplate_SpecularLighting:
                    return MakeTemplate(IM_COL32(142, 78, 62, 255), IM_COL32(84, 44, 34, 255), IM_COL32(100, 52, 40, 255),
                        2, kFresnelInputs, kMathInputColors, 1, kColorOutputNames, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_ProbeReflection:
                    return MakeTemplate(IM_COL32(90, 126, 164, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255),
                        3, kProbeReflectionInputs, kProbeReflectionInputColors, 1, kColorOutputNames, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_Add:
                case ShaderGraphTemplate_ToonLighting:
                case ShaderGraphTemplate_Posterize:
                case ShaderGraphTemplate_Fresnel:
                    return MakeTemplate(IM_COL32(142, 78, 62, 255), IM_COL32(84, 44, 34, 255), IM_COL32(100, 52, 40, 255), _index==ShaderGraphTemplate_ToonLighting?3:2,
                        _index==ShaderGraphTemplate_ToonLighting?kToonInputs:_index==ShaderGraphTemplate_Posterize?kPosterizeInputs:_index==ShaderGraphTemplate_Fresnel?kFresnelInputs:kMathInputNames,
                        kMathInputColors, 1, kMathOutputNames, kMathOutputColors);
                case ShaderGraphTemplate_Multiply:
                    return MakeTemplate(IM_COL32(112, 72, 148, 255), IM_COL32(66, 40, 88, 255), IM_COL32(82, 50, 106, 255), 2, kMathInputNames, kMathInputColors, 1, kMathOutputNames, kMathOutputColors);
                case ShaderGraphTemplate_Subtract:
                    return MakeTemplate(IM_COL32(84, 146, 132, 255), IM_COL32(40, 84, 76, 255), IM_COL32(50, 98, 88, 255), 2, kMathInputNames, kMathInputColors, 1, kMathOutputNames, kMathOutputColors);
                case ShaderGraphTemplate_Sine:
                    return MakeTemplate(IM_COL32(64, 126, 118, 255), IM_COL32(38, 74, 70, 255), IM_COL32(46, 88, 84, 255), 1, kSingleInputName, kSingleInputColors, 1, kSingleOutputName, kMathOutputColors);
                case ShaderGraphTemplate_ColorRamp:
                    return MakeTemplate(IM_COL32(142, 80, 111, 255), IM_COL32(86, 48, 65, 255), IM_COL32(106, 56, 82, 255), 3, kRampInputNames, kMathInputColors, 1, kColorOutputNames, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_Lerp:
                    return MakeTemplate(IM_COL32(148, 94, 56, 255), IM_COL32(86, 54, 32, 255), IM_COL32(100, 64, 38, 255), 3, kLerpInputNames, kMathInputColors, 1, kMathOutputNames, kMathOutputColors);
                case ShaderGraphTemplate_Difference:
                    return MakeTemplate(IM_COL32(176, 96, 74, 255), IM_COL32(92, 50, 38, 255), IM_COL32(110, 60, 46, 255), 2, kMathInputNames, kMathInputColors, 1, kMathOutputNames, kMathOutputColors);
                case ShaderGraphTemplate_ValueNoise:
                    return MakeTemplate(IM_COL32(84, 132, 174, 255), IM_COL32(40, 62, 86, 255), IM_COL32(52, 78, 102, 255), 1, kValueNoiseInputNames, kTextureInputColors, 1, kMathOutputNames, kMathOutputColors);
                case ShaderGraphTemplate_VoronoiNoise:
                    return MakeTemplate(IM_COL32(106, 142, 188, 255), IM_COL32(44, 66, 94, 255), IM_COL32(56, 82, 112, 255), 1, kVoronoiNoiseInputNames, kTextureInputColors, 1, kMathOutputNames, kMathOutputColors);
                case ShaderGraphTemplate_Grayscale:
                    return MakeTemplate(IM_COL32(122, 132, 146, 255), IM_COL32(56, 62, 72, 255), IM_COL32(68, 76, 88, 255), 1, kSingleInputName, kSingleInputColors, 1, kColorOutputNames, kSingleOutputVec4Colors);
                case ShaderGraphTemplate_Panner:
                    return MakeTemplate(IM_COL32(58, 116, 164, 255), IM_COL32(36, 68, 96, 255), IM_COL32(42, 82, 110, 255), 2, kPannerInputNames, kPannerInputColors, 1, kUvOutputNames, kSingleOutputVec2Colors);
                case ShaderGraphTemplate_StickyNote:
                    return MakeTemplate(IM_COL32(238, 190, 78, 255), IM_COL32(112, 86, 34, 255), IM_COL32(132, 102, 42, 255), 0, nullptr, nullptr, 0, nullptr, nullptr);
                case ShaderGraphTemplate_Preview:
                    return MakeTemplate(IM_COL32(102, 118, 136, 255), IM_COL32(42, 48, 56, 255), IM_COL32(52, 60, 70, 255), 1, kPreviewInputNames, kSingleInputColors, 0, nullptr, nullptr);
                case ShaderGraphTemplate_VertexOutput:
                    return MakeTemplate(IM_COL32(56, 128, 116, 255), IM_COL32(30, 72, 66, 255), IM_COL32(38, 88, 80, 255), 2, kVertexOutputInputNames, kVertexOutputInputColors, 0, nullptr, nullptr);
                case ShaderGraphTemplate_Output:
                    return MakeTemplate(IM_COL32(54, 132, 74, 255), IM_COL32(30, 74, 40, 255), IM_COL32(40, 90, 52, 255), 2, kOutputInputNames, kOutputInputColors, 0, nullptr, nullptr);
                default:
                    return MakeTemplate(IM_COL32(96, 96, 96, 255), IM_COL32(60, 60, 60, 255), IM_COL32(72, 72, 72, 255), 0, nullptr, nullptr, 0, nullptr, nullptr);
            }
        }

        size_t GetShaderGraphTemplateIndex(const ShaderGraphNode &_node)
        {
            if (_node.type == "Subgraph") return ShaderGraphTemplate_Subgraph + GetShaderGraphNodeInputPins(_node).size();
            if (_node.type == "Dot") return ShaderGraphTemplate_Dot;
            if (_node.type == "ObjectToWorldPosition") return ShaderGraphTemplate_ObjectToWorldPosition;
            if (_node.type == "LocalPosition") return ShaderGraphTemplate_LocalPosition;
            if (_node.type == "ScreenUV") return ShaderGraphTemplate_ScreenUV;
            if (_node.type == "SceneColor") return ShaderGraphTemplate_SceneColor;
            if (_node.type == "SceneDepthDifference") return ShaderGraphTemplate_SceneDepthDifference;
            if (_node.type == "Length") return ShaderGraphTemplate_Length;
            if (_node.type == "SplitXYZ") return ShaderGraphTemplate_SplitXYZ;
            if (_node.type == "Power") return ShaderGraphTemplate_Divide;
            if (_node.type == "Smoothstep") return ShaderGraphTemplate_Lerp;
            if (_node.type == "Saturate") return ShaderGraphTemplate_Saturate;
            if (_node.type == "OneMinus" || _node.type == "Reroute") return ShaderGraphTemplate_OneMinus;
            if (_node.type == "Divide") return ShaderGraphTemplate_Divide;
            if (_node.type == "Step") return ShaderGraphTemplate_Step;
            if(_node.type=="ToonLighting")return ShaderGraphTemplate_ToonLighting;
            if (_node.type == "SpecularLighting") return ShaderGraphTemplate_SpecularLighting;
            if (_node.type == "ProbeReflection") return ShaderGraphTemplate_ProbeReflection;
            if(_node.type=="Posterize")return ShaderGraphTemplate_Posterize;
            if(_node.type=="Fresnel")return ShaderGraphTemplate_Fresnel;
            if (_node.type == "Property")
            {
                switch (_node.propertyType)
                {
                    case ShaderGraphPropertyType::FLOAT: return ShaderGraphTemplate_PropertyFloat;
                    case ShaderGraphPropertyType::VEC2: return ShaderGraphTemplate_PropertyVector2;
                    case ShaderGraphPropertyType::VEC3: return ShaderGraphTemplate_PropertyVector3;
                    case ShaderGraphPropertyType::VEC4: return ShaderGraphTemplate_PropertyVector4;
                    case ShaderGraphPropertyType::COLOR: return ShaderGraphTemplate_PropertyColor;
                    case ShaderGraphPropertyType::TEXTURE: return ShaderGraphTemplate_PropertyTexture2D;
                }
            }
            if (_node.type == "Float") return ShaderGraphTemplate_Float;
            if (_node.type == "Vector2") return ShaderGraphTemplate_Vector2;
            if (_node.type == "Vector3") return ShaderGraphTemplate_Vector3;
            if (_node.type == "Vector4") return ShaderGraphTemplate_Vector4;
            if (_node.type == "Color" || _node.type == "PaintedBase") return ShaderGraphTemplate_Color;
            if (_node.type == "UV") return ShaderGraphTemplate_UV;
            if (_node.type == "Time") return ShaderGraphTemplate_Time;
            if (_node.type == "Position") return ShaderGraphTemplate_Position;
            if (_node.type == "Normal") return ShaderGraphTemplate_Normal;
            if (_node.type == "AmbientLight") return ShaderGraphTemplate_AmbientLight;
            if (_node.type == "Texture2D") return ShaderGraphTemplate_Texture2D;
            if (_node.type == "Add") return ShaderGraphTemplate_Add;
            if (_node.type == "Multiply") return ShaderGraphTemplate_Multiply;
            if (_node.type == "Subtract") return ShaderGraphTemplate_Subtract;
            if (_node.type == "Sine") return ShaderGraphTemplate_Sine;
            if (_node.type == "Lerp") return ShaderGraphTemplate_Lerp;
            if (_node.type == "ColorRamp") return ShaderGraphTemplate_ColorRamp;
            if (_node.type == "Difference") return ShaderGraphTemplate_Difference;
            if (_node.type == "ValueNoise") return ShaderGraphTemplate_ValueNoise;
            if (_node.type == "VoronoiNoise") return ShaderGraphTemplate_VoronoiNoise;
            if (_node.type == "Grayscale") return ShaderGraphTemplate_Grayscale;
            if (_node.type == "Panner") return ShaderGraphTemplate_Panner;
            if (_node.type == "StickyNote") return ShaderGraphTemplate_StickyNote;
            if (_node.type == "Preview") return ShaderGraphTemplate_Preview;
            return ShaderGraphTemplate_Color;
        }

        bool HasInlinePreview(const ShaderGraphNode &node)
        {
            return node.type != "StickyNote" && node.type != "Reroute" &&
                   node.type != "ObjectToWorldPosition" && node.type != "LocalPosition";
        }

        ImVec2 GetShaderGraphNodeSize(const ShaderGraphNode &node)
        {
            const float font = ImGui::GetFontSize();
            if (node.type == "StickyNote") return ImVec2(std::max(280.f,font*14),std::max(176.f,font*8));
            if (node.type == "Reroute") return ImVec2(134,72);
            const auto ports = GetShaderGraphTemplate(GetShaderGraphTemplateIndex(node));
            const int rows = std::max({1,int(ports.mInputCount),int(ports.mOutputCount)});
            const bool wide = node.type == "Texture2D" || node.type == "Property" || node.type == "Vector4" ||
                              node.type == "ObjectToWorldPosition" || node.type == "SceneDepthDifference" ||
                              node.type == "SpecularLighting" || node.type == "ProbeReflection" || rows >= 3;
            const float width = std::max(16.f,font) * (node.type == "Preview" ? 15.f : wide ? 13.f : 11.f);
            const float height = font + 10.f + (font+10.f)*rows + 10.f;
            return ImVec2(width, height + (HasInlinePreview(node) && node.previewExpanded ? width : 0.f));
        }

        std::string DescribeShaderGraphLink(const ShaderGraphDocument &_document, const ShaderGraphLink &_link)
        {
            if (!_link.IsValid())
                return "[ none ]";

            const ShaderGraphNode *node = FindShaderGraphNode(_document, _link.nodeId);
            if (node == nullptr)
                return "[ missing ]";

            return std::string(GetShaderGraphNodeDisplayName(node->type)) + " #" + std::to_string(node->id) + "." + _link.slot;
        }

        std::string GetTexturePathLabel(const std::string &_path)
        {
            if (_path.empty())
                return "[ none ]";

            return std::filesystem::path(_path).stem().string();
        }

        const char *GetShaderGraphNodeTitleTooltip(const ShaderGraphNode &_node)
        {
            if (_node.type == "SpecularLighting")
                return "Adds view-dependent highlights from scene lights. Add its color to the surface color to preserve opacity.";
            if (_node.type == "ProbeReflection")
                return "Samples local reflection probes. Add its color to the surface color to preserve opacity.";
            if (_node.type == "Dot")
                return "Dot product of two vectors. Dot with an axis to extract a coordinate.";
            if (_node.type == "ObjectToWorldPosition")
                return "Transforms a local vertex position by this object or instance model matrix. Vertex stage only.";
            if (_node.type == "UV")
                return "Mesh UV coordinates for sampling textures and scrolling effects.";
            if (_node.type == "Time")
                return "A running time value in seconds. Useful for animation and procedural motion.";
            if (_node.type == "Position")
                return "Current world-space position. In the vertex stage it is the editable vertex position, and in the fragment stage it is the interpolated world position.";
            if (_node.type == "Normal")
                return "Current world-space normal. In the vertex stage it is the editable vertex normal, and in the fragment stage it is the interpolated surface normal.";
            if (_node.type == "AmbientLight")
                return "Scene-wide ambient light from the Environment panel. Use it to lift dark materials or tint stylized shading.";
            if (_node.type == "Texture2D")
                return "Samples a texture using the UV input. If no UV is connected, it uses the mesh UVs.";
            if (_node.type == "Property")
                return "References a blackboard property so the material can override this value per asset or per instance.";
            if (_node.type == "ValueNoise")
                return "Generates smooth procedural 2D value noise from UV coordinates.";
            if (_node.type == "VoronoiNoise")
                return "Generates Voronoi-style cell edges from UV coordinates.";
            if (_node.type == "Difference")
                return "Computes the absolute difference between A and B. Useful for ridge and foam masks.";
            if (_node.type == "Subtract")
                return "Subtracts B from A. Useful for centering texture data like flow maps around zero.";
            if (_node.type == "Grayscale")
                return "Turns a scalar input into a grayscale color while keeping alpha at 1.";
            if (_node.type == "Panner")
                return "Adds time-based motion to UVs so textures can scroll without changing the graph.";
            if (_node.type == "StickyNote")
                return "A documentation note for organizing and explaining the graph. It does not affect the shader.";
            if (_node.type == "Preview")
                return "Renders the connected value on a preview mesh so you can inspect it like a material sample while editing.";
            if (_node.type == "VertexOutput")
                return "Final vertex-stage outputs. Connect world-space position and normal here to deform the mesh before rasterization.";
            if (_node.type == "Output")
                return "Final fragment outputs. Connect color and alpha here to generate the shader.";
            if (_node.type == "Add")
                return "Adds A and B together.";
            if (_node.type == "Multiply")
                return "Multiplies A and B together.";
            if (_node.type == "Sine")
                return "Applies sine to the input value.";
            if (_node.type == "Lerp")
                return "Blends between A and B using T.";
            if (_node.type == "ColorRamp")
                return "Maps Factor through low, middle and high color stops. Edit the stops in the inspector.";
            if (_node.type == "PaintedBase")
                return "Reads the underlying material base color at UV0. A disconnected preview uses white.";
            return nullptr;
        }

        std::string GetGeneratedShaderBasePath(const std::string &_graphPath)
        {
            return _graphPath;
        }

        class ShaderGraphGraphDelegate final : public GraphEditor::Delegate
        {
        public:
            ShaderGraphGraphDelegate(
                const std::string &_graphPath,
                ShaderGraphDocument &_document,
                int &_selectedNodeId,
                bool &_documentChanged,
                bool &_semanticChanged)
                : m_graphPath(_graphPath)
                , m_document(_document)
                , m_state(g_shaderGraphEditorViewStates.at(_graphPath))
                , m_selectedNodeId(_selectedNodeId)
                , m_documentChanged(_documentChanged)
                , m_semanticChanged(_semanticChanged)
            {
            }

            bool AllowedLink(GraphEditor::NodeIndex _from, GraphEditor::NodeIndex _to) override
            {
                return _from != _to && !IsSpecialOutputNodeIndex(_from);
            }

            void SelectNode(GraphEditor::NodeIndex _nodeIndex, bool _selected) override
            {
                auto *node = GetNodeByIndex(_nodeIndex);
                int id = node                                  ? node->id
                         : IsVertexOutputNodeIndex(_nodeIndex) ? kShaderGraphVertexOutputSelectionId
                                                               : kShaderGraphFragmentOutputSelectionId;
                if (_selected)
                {
                    if (id < 0)
                        m_state.selected.clear();
                    else
                        m_state.selected.insert(id);
                    m_selectedNodeId = id;
                }
                else
                {
                    m_state.selected.erase(id);
                    if (m_selectedNodeId == id)
                        m_selectedNodeId = m_state.selected.empty() ? -1 : *m_state.selected.begin();
                }
            }

            void MoveSelectedNodes(const ImVec2 delta) override
            {
                for (auto &node : m_document.nodes)
                    if (m_state.selected.contains(node.id))
                    {
                        node.position += Vector2(delta.x, delta.y);
                        m_documentChanged = true;
                    }
            }

            void SelectLink(GraphEditor::LinkIndex index) override
            {
                if (!ImGui::IsMouseDoubleClicked(0)) return;
                const auto wire = GetLink(index);
                auto source = GetNodeByIndex(wire.mInputNodeIndex);
                if (!source) return;
                auto pins = GetShaderGraphNodeOutputPins(*source);
                if (wire.mInputSlotIndex >= pins.size()) return;
                auto route = CreateShaderGraphNode("Reroute", m_document.nextNodeId++, Vector2(0));
                route.inputA = {source->id, pins[wire.mInputSlotIndex].name};
                const auto mouse = ImGui::GetMousePos();
                route.position = Vector2(mouse.x-origin.x, mouse.y-origin.y) / m_state.viewState.mFactor - Vector2(67,36);
                const auto idx = m_document.nodes.size();
                m_document.nodes.push_back(route);
                // The two stage outputs follow the document nodes in the delegate.
                AddLink(idx, 0, wire.mOutputNodeIndex + (wire.mOutputNodeIndex >= idx), wire.mOutputSlotIndex);
                m_state.selected = {route.id};
                m_selectedNodeId = route.id;
            }

            ImVec2 origin;
            void DrawBackground(ImDrawList *list, ImVec2 offset, float zoom) override
            {
                origin = offset;
                struct Frame { ImRect rect; Vector3 tint; };
                std::map<std::string, Frame> frames;
                for (const auto &n : m_document.nodes)
                {
                    if (n.group.empty() && !m_state.complexity && !m_state.error) continue;
                    ImVec2 min(offset.x + n.position.x*zoom, offset.y + n.position.y*zoom);
                    auto size = GetShaderGraphNodeSize(n);
                    ImRect bounds(min, ImVec2(min.x+size.x*zoom,min.y+size.y*zoom));
                    if (!n.group.empty())
                    {
                        auto [it, inserted] = frames.try_emplace(n.group, Frame{bounds,n.groupColor});
                        if (!inserted) it->second.rect.Add(bounds);
                    }
                    if (m_state.complexity)
                    {
                        if (auto timing = PreviewTiming(m_graphPath,n.id,m_state.revision))
                        {
                            const double us = timing->median();
                            const ImU32 color = us < 50 ? IM_COL32(100,201,151,255) :
                                                us < 200 ? IM_COL32(249,193,78,255) : IM_COL32(255,106,89,255);
                            bounds.Expand(3);
                            list->AddRect(bounds.Min,bounds.Max,color,6,0,3);
                            if (zoom >= .45f)
                            {
                                char label[48];
                                std::snprintf(label,sizeof(label),"%.1f us",us);
                                list->AddText(ImVec2(bounds.Min.x+4,bounds.Min.y-ImGui::GetFontSize()-2),color,label);
                            }
                        }
                    }
                    if (m_state.error && m_state.status.starts_with("Node #" + std::to_string(n.id) + " "))
                    {
                        bounds.Expand(5);
                        list->AddRect(bounds.Min,bounds.Max,IM_COL32(255,84,87,255),6,0,4);
                        list->AddText(ImVec2(min.x,min.y-25),IM_COL32(255,140,139,255),m_state.status.c_str());
                    }
                }
                for (const auto &[name,frame] : frames)
                {
                    auto rect = frame.rect;
                    rect.Expand(12*zoom);
                    rect.Min.y -= 25*zoom;
                    auto color = [&](float alpha) { return ImGui::ColorConvertFloat4ToU32(
                        ImVec4(frame.tint.x,frame.tint.y,frame.tint.z,alpha)); };
                    list->AddRectFilled(rect.Min,rect.Max,color(.14f),8);
                    list->AddRect(rect.Min,rect.Max,color(.8f),8,0,2);
                    list->AddText(ImGui::GetFont(),std::max(10.f,16*zoom),ImVec2(rect.Min.x+6,rect.Min.y+3),
                                  color(1),name.c_str());
                }
            }

            void AddLink(GraphEditor::NodeIndex _sourceNodeIndex, GraphEditor::SlotIndex _sourceOutputSlotIndex,
                         GraphEditor::NodeIndex _targetNodeIndex,
                         GraphEditor::SlotIndex _targetInputSlotIndex) override
            {
                // ImGuizmo's GraphEditor stores the source/output-side node in the
                // fields named "input" and the target/input-side node in the fields
                // named "output". We match that convention here so link drawing and
                // hit-testing stay consistent with the widget internals.
                if (IsSpecialOutputNodeIndex(_sourceNodeIndex))
                    return;

                const ShaderGraphNode *sourceNode = GetNodeByIndex(_sourceNodeIndex);
                if (sourceNode == nullptr)
                    return;

                const std::vector<ShaderGraphPinInfo> sourceOutputs = GetShaderGraphNodeOutputPins(*sourceNode);
                if (_sourceOutputSlotIndex >= sourceOutputs.size())
                    return;

                ShaderGraphLink link;
                link.nodeId = sourceNode->id;
                link.slot = sourceOutputs[_sourceOutputSlotIndex].name;

                if (IsFragmentOutputNodeIndex(_targetNodeIndex))
                {
                    if (_targetInputSlotIndex == 0u)
                        m_document.outputColor = link;
                    else if (_targetInputSlotIndex == 1u)
                        m_document.outputAlpha = link;
                    else
                        return;
                }
                else if (IsVertexOutputNodeIndex(_targetNodeIndex))
                {
                    if (_targetInputSlotIndex == 0u)
                        m_document.vertexPosition = link;
                    else if (_targetInputSlotIndex == 1u)
                        m_document.vertexNormal = link;
                    else
                        return;
                }
                else
                {
                    ShaderGraphNode *targetNode = GetNodeByIndex(_targetNodeIndex);
                    if (targetNode == nullptr)
                        return;

                    const std::vector<ShaderGraphPinInfo> inputPins = GetShaderGraphNodeInputPins(*targetNode);
                    if (_targetInputSlotIndex >= inputPins.size())
                        return;

                    if (!SetShaderGraphNodeInputLink(*targetNode, inputPins[_targetInputSlotIndex].name, link))
                        return;
                }

                m_documentChanged = true;
                m_state.linksDirty = true;
                m_semanticChanged = true;
            }

            void DelLink(GraphEditor::LinkIndex _linkIndex) override
            {
                const auto &links = Links();
                if (_linkIndex >= links.size())
                    return;

                const ShaderGraphResolvedLink &resolved = links[_linkIndex];
                if (resolved.targetsOutput)
                {
                    if (resolved.targetNodeIndex == GetFragmentOutputNodeIndex())
                    {
                        if (resolved.graphLink.mOutputSlotIndex == 0u)
                            m_document.outputColor = {};
                        else if (resolved.graphLink.mOutputSlotIndex == 1u)
                            m_document.outputAlpha = {};
                    }
                    else if (resolved.targetNodeIndex == GetVertexOutputNodeIndex())
                    {
                        if (resolved.graphLink.mOutputSlotIndex == 0u)
                            m_document.vertexPosition = {};
                        else if (resolved.graphLink.mOutputSlotIndex == 1u)
                            m_document.vertexNormal = {};
                    }
                }
                else
                {
                    ShaderGraphNode *targetNode = GetNodeByIndex(resolved.targetNodeIndex);
                    if (targetNode != nullptr)
                        (void)ClearShaderGraphNodeInputLink(*targetNode, resolved.targetPinName);
                }

                m_documentChanged = true;
                m_state.linksDirty = true;
                m_semanticChanged = true;
            }

            void DropLink(GraphEditor::NodeIndex _nodeIndex, GraphEditor::SlotIndex _slotIndex, bool _startedFromInput, const ImVec2 &_graphPos) override
            {
                if (IsSpecialOutputNodeIndex(_nodeIndex))
                    return;

                const ShaderGraphNode *node = GetNodeByIndex(_nodeIndex);
                if (node == nullptr)
                    return;

                const std::vector<ShaderGraphPinInfo> pins = _startedFromInput ? GetShaderGraphNodeInputPins(*node) : GetShaderGraphNodeOutputPins(*node);
                if (_slotIndex >= pins.size())
                    return;

                m_pendingLinkCreate.valid = true;
                m_pendingLinkCreate.startedFromInput = _startedFromInput;
                m_pendingLinkCreate.nodeId = node->id;
                m_pendingLinkCreate.slot = pins[_slotIndex].name;
                m_pendingLinkCreate.graphPosition = Vector2(_graphPos.x, _graphPos.y);

                m_contextNodeIndex = kInvalidGraphNodeIndex;
                m_contextInputSlotIndex = kInvalidGraphSlotIndex;
                m_contextOutputSlotIndex = kInvalidGraphSlotIndex;
                m_contextMenuRequested = true;
                m_contextMenuScreenPos = ImGui::GetMousePos();
            }

            void TogglePreview(GraphEditor::NodeIndex index) override
            {
                if (auto *node = GetNodeByIndex(index); node && HasInlinePreview(*node))
                {
                    node->previewExpanded = !node->previewExpanded;
                    m_documentChanged = true;
                }
            }

            void DrawPreview(ImDrawList *list, ImRect box, GraphEditor::NodeIndex index, float zoom) override
            {
                auto *node = GetNodeByIndex(index);
                if (!node) return;
                const bool dedicated = node->type == "Preview";
                const auto key = GetShaderGraphPreviewTempGraphPath(m_graphPath,node->id);
                auto cached = g_shaderGraphRenderedPreviewCache.find(key);
                // Reuse a finished image at overview zoom without scheduling more GPU work.
                if (zoom < .4f)
                {
                    if (cached != g_shaderGraphRenderedPreviewCache.end() && cached->second.revision == m_state.revision &&
                        cached->second.lastDraw >= 0 && !cached->second.failed)
                        list->AddImageRounded((ImTextureID)(intptr_t)cached->second.image(),
                                              box.Min,box.Max,ImVec2(0,cached->second.view ? 0 : 1),ImVec2(1,cached->second.view ? 1 : 0),IM_COL32_WHITE,3,
                                              ImDrawFlags_RoundCornersBottom);
                    return;
                }
                auto preview = dedicated ? *node : CreateShaderGraphNode("Preview",node->id,node->position);
                if (!dedicated)
                {
                    const auto outputs = GetShaderGraphNodeOutputPins(*node);
                    if (outputs.empty()) return;
                    preview.inputA = {node->id,outputs.front().name};
                    preview.previewMesh = "plane";
                }
                list->AddRectFilled(box.Min,box.Max,IM_COL32(25,28,33,255),3,ImDrawFlags_RoundCornersBottom);
                if (dedicated && preview.previewMesh != "plane")
                    DrawShaderGraphCheckerboard(list,box,std::max(6.f,12*zoom),IM_COL32(64,68,76,255),IM_COL32(47,51,59,255),3);
                if (DrawShaderGraphRenderedPreview(list,box,m_graphPath,m_document,preview)) return;
                if (dedicated)
                {
                    DrawPreviewFallback(list,box,ResolveShaderGraphPreviewValue(m_document,preview.inputA),zoom);
                    return;
                }
                auto it = g_shaderGraphRenderedPreviewCache.find(key);
                const bool failed = it != g_shaderGraphRenderedPreviewCache.end() && it->second.failed;
                const char *label = failed ? "Unavailable" : "Queued...";
                const float size = 14.f*zoom;
                const float width = ImGui::GetFont()->CalcTextSizeA(size,FLT_MAX,0,label).x;
                list->AddText(ImGui::GetFont(),size,ImVec2(box.GetCenter().x-width/2,box.GetCenter().y-size/2),
                              IM_COL32(190,196,208,255),label);
                if (failed && box.Contains(ImGui::GetMousePos()) && !it->second.message.empty())
                    ImGui::SetTooltip("%s",it->second.message.c_str());
            }

            void CustomDraw(ImDrawList *_drawList, ImRect _rectangle, GraphEditor::NodeIndex _nodeIndex, float _zoom) override
            {
                ImVec2 cursor(_rectangle.Min.x + ScaleShaderGraphUi(8.0f, _zoom, 4.0f), _rectangle.Min.y + ScaleShaderGraphUi(6.0f, _zoom, 3.0f));

                if (IsVertexOutputNodeIndex(_nodeIndex))
                {
                    DrawShaderGraphNodeText(_drawList, _rectangle, cursor, "Final vertex stage", IM_COL32(228, 245, 240, 255), _zoom);
                    DrawShaderGraphNodeText(_drawList, _rectangle, cursor, "World Position and Normal", IM_COL32(186, 220, 210, 255), _zoom);
                    return;
                }

                if (IsFragmentOutputNodeIndex(_nodeIndex))
                {
                    DrawShaderGraphNodeText(_drawList, _rectangle, cursor, "Final fragment color", IM_COL32(230, 245, 232, 255), _zoom);
                    DrawShaderGraphNodeText(_drawList, _rectangle, cursor, "Color and Alpha inputs", IM_COL32(190, 220, 196, 255), _zoom);
                    return;
                }

                ShaderGraphNode *node = GetNodeByIndex(_nodeIndex);
                if (node == nullptr)
                    return;

                if (node->type == "StickyNote")
                {
                    DrawShaderGraphNodeText(_drawList,_rectangle,cursor,node->title.empty() ? "Note" : node->title,
                                            IM_COL32(255,242,196,255),_zoom);
                    DrawShaderGraphNodeText(_drawList,_rectangle,cursor,node->text.empty() ? "Explain a graph section here." : node->text,
                                            IM_COL32(38,30,12,255),_zoom);
                    return;
                }
                if (_zoom < .4f) return;
                // Port names already identify the inputs. Only show editable values between them.
                const auto *p = node->type == "Property" ? FindShaderGraphProperty(m_document,node->propertyId) : nullptr;
                std::string value;
                if (node->type == "Preview") value = GetShaderGraphPreviewMeshDisplayName(node->previewMesh);
                else if (node->type == "Color" || (p && p->type == ShaderGraphPropertyType::COLOR))
                {
                    auto c = p ? p->colorValue : node->colorValue;
                    const float y = _rectangle.GetCenter().y;
                    _drawList->AddRectFilled(ImVec2(_rectangle.Min.x+6*_zoom,y-7*_zoom),
                                             ImVec2(_rectangle.Max.x-6*_zoom,y+7*_zoom),
                                             ImGui::ColorConvertFloat4ToU32(ImVec4(c.r,c.g,c.b,c.a)),2);
                    return;
                }
                else if (node->type == "Float" || (p && p->type == ShaderGraphPropertyType::FLOAT))
                    value = FormatShaderGraphFloat(p ? p->floatValue : node->floatValue);
                else if (node->type == "Vector2" || (p && p->type == ShaderGraphPropertyType::VEC2))
                    value = FormatShaderGraphVector2(p ? p->vec2Value : node->vec2Value);
                else if (node->type == "Vector3" || (p && p->type == ShaderGraphPropertyType::VEC3))
                    value = FormatShaderGraphVector3(p ? p->vec3Value : node->vec3Value);
                else if (node->type == "Vector4" || (p && p->type == ShaderGraphPropertyType::VEC4))
                    value = FormatShaderGraphVector4(p ? p->vec4Value : node->vec4Value);
                else if (node->type == "Texture2D" || (p && p->type == ShaderGraphPropertyType::TEXTURE))
                    value = GetTexturePathLabel(p ? p->texturePath : node->texturePath);
                if (value.empty()) return;
                float size = GetShaderGraphNodeBodyFontSize(_zoom);
                const ImVec4 clip(_rectangle.Min.x,_rectangle.Min.y,_rectangle.Max.x,_rectangle.Max.y);
                _drawList->AddText(ImGui::GetFont(),size,ImVec2(_rectangle.Min.x+6*_zoom,_rectangle.GetCenter().y-size*.5f),
                                   IM_COL32(224,228,236,255),value.c_str(),nullptr,0,&clip);
            }

            const char *GetNodeTitleTooltip(GraphEditor::NodeIndex _nodeIndex) override
            {
                if (IsVertexOutputNodeIndex(_nodeIndex))
                    return "Final vertex outputs. Connect world position and normal here.";
                if (IsFragmentOutputNodeIndex(_nodeIndex))
                    return "Final fragment outputs. Connect color and alpha here to generate the shader.";

                const ShaderGraphNode *node = GetNodeByIndex(_nodeIndex);
                if (node == nullptr)
                    return nullptr;

                return GetShaderGraphNodeTitleTooltip(*node);
            }

            void RightClick(GraphEditor::NodeIndex _nodeIndex, GraphEditor::SlotIndex _slotIndexInput, GraphEditor::SlotIndex _slotIndexOutput) override
            {
                m_contextNodeIndex = _nodeIndex;
                m_contextInputSlotIndex = _slotIndexInput;
                m_contextOutputSlotIndex = _slotIndexOutput;
                m_contextMenuRequested = true;
                m_contextMenuScreenPos = ImGui::GetMousePos();
            }

            const size_t GetTemplateCount() override
            {
                return ShaderGraphTemplate_Count;
            }

            const GraphEditor::Template GetTemplate(GraphEditor::TemplateIndex _index) override
            {
                return GetShaderGraphTemplate(_index);
            }

            const size_t GetNodeCount() override
            {
                return m_document.nodes.size() + 2u;
            }

            const GraphEditor::Node GetNode(GraphEditor::NodeIndex _index) override
            {
                if (IsVertexOutputNodeIndex(_index))
                {
                    const ImRect outputRect = GetVertexOutputNodeRect();
                    return GraphEditor::Node{ "Vertex Output", ShaderGraphTemplate_VertexOutput, outputRect, m_selectedNodeId == kShaderGraphVertexOutputSelectionId };
                }

                if (IsFragmentOutputNodeIndex(_index))
                {
                    const ImRect outputRect = GetFragmentOutputNodeRect();
                    return GraphEditor::Node{ "Output", ShaderGraphTemplate_Output, outputRect, m_selectedNodeId == kShaderGraphFragmentOutputSelectionId };
                }

                const ShaderGraphNode *node = GetNodeByIndex(_index);
                if (node == nullptr)
                    return GraphEditor::Node{ "Invalid", ShaderGraphTemplate_Color, ImRect(ImVec2(0.0f, 0.0f), ImVec2(220.0f, 132.0f)), false };

                const ImVec2 size = GetShaderGraphNodeSize(*node);
                const auto *property = node->type == "Property" ? FindShaderGraphProperty(m_document,node->propertyId) : nullptr;
                const bool hasPreview = HasInlinePreview(*node);
                return GraphEditor::Node
                {
                    property ? property->name.c_str() :
                        node->type == "Subgraph" && !node->title.empty() ? node->title.c_str() : GetShaderGraphNodeDisplayName(node->type),
                    GetShaderGraphTemplateIndex(*node),
                    ImRect(ImVec2(node->position.x, node->position.y), ImVec2(node->position.x + size.x, node->position.y + size.y)),
                    m_state.selected.contains(node->id),hasPreview,hasPreview && node->previewExpanded
                };
            }

            const size_t GetLinkCount() override
            {
                return Links().size();
            }

            const GraphEditor::Link GetLink(GraphEditor::LinkIndex _index) override
            {
                return Links().at(_index).graphLink;
            }

            GraphEditor::NodeIndex GetContextNodeIndex() const
            {
                return m_contextNodeIndex;
            }

            bool ConsumeContextMenuRequest(ImVec2 &_screenPos)
            {
                if (!m_contextMenuRequested)
                    return false;

                _screenPos = m_contextMenuScreenPos;
                m_contextMenuRequested = false;
                return true;
            }

            bool ConsumePendingLinkCreate(ShaderGraphPendingLinkCreate &_pendingLinkCreate)
            {
                if (!m_pendingLinkCreate.valid)
                    return false;

                _pendingLinkCreate = m_pendingLinkCreate;
                m_pendingLinkCreate = {};
                return true;
            }

        private:
            GraphEditor::NodeIndex GetVertexOutputNodeIndex() const
            {
                return m_document.nodes.size();
            }

            GraphEditor::NodeIndex GetFragmentOutputNodeIndex() const
            {
                return m_document.nodes.size() + 1u;
            }

            bool IsVertexOutputNodeIndex(GraphEditor::NodeIndex _index) const
            {
                return _index == GetVertexOutputNodeIndex();
            }

            bool IsFragmentOutputNodeIndex(GraphEditor::NodeIndex _index) const
            {
                return _index == GetFragmentOutputNodeIndex();
            }

            bool IsSpecialOutputNodeIndex(GraphEditor::NodeIndex _index) const
            {
                return IsVertexOutputNodeIndex(_index) || IsFragmentOutputNodeIndex(_index);
            }

            ShaderGraphNode *GetNodeByIndex(GraphEditor::NodeIndex _index)
            {
                if (_index >= m_document.nodes.size())
                    return nullptr;
                return &m_document.nodes[_index];
            }

            const ShaderGraphNode *GetNodeByIndex(GraphEditor::NodeIndex _index) const
            {
                if (_index >= m_document.nodes.size())
                    return nullptr;
                return &m_document.nodes[_index];
            }

            GraphEditor::NodeIndex FindNodeIndexById(int _nodeId) const
            {
                for (GraphEditor::NodeIndex index = 0; index < m_document.nodes.size(); ++index)
                {
                    if (m_document.nodes[index].id == _nodeId)
                        return index;
                }

                return kInvalidGraphNodeIndex;
            }

            ImRect GetVertexOutputNodeRect() const
            {
                float maxX = 420.0f;
                float minY = 80.0f;
                for (const ShaderGraphNode &node : m_document.nodes)
                {
                    const ImVec2 size = GetShaderGraphNodeSize(node);
                    maxX = std::max(maxX, node.position.x + size.x);
                    minY = std::min(minY, node.position.y);
                }

                const ImVec2 min(maxX + 180.0f, std::max(48.0f, minY));
                const float outputWidth = std::max(300.0f, ImGui::GetFontSize() * 13.0f);
                const float outputHeight = std::max(128.0f, ImGui::GetFontSize() * 5.8f);
                const ImVec2 max(min.x + outputWidth, min.y + outputHeight);
                return ImRect(min, max);
            }

            ImRect GetFragmentOutputNodeRect() const
            {
                const ImRect vertexRect = GetVertexOutputNodeRect();
                const float outputWidth = std::max(280.0f, ImGui::GetFontSize() * 12.5f);
                const float outputHeight = std::max(128.0f, ImGui::GetFontSize() * 5.8f);
                const float gap = std::max(44.0f, ImGui::GetFontSize() * 2.2f);
                const ImVec2 min(vertexRect.Min.x, vertexRect.Max.y + gap);
                const ImVec2 max(min.x + outputWidth, min.y + outputHeight);
                return ImRect(min, max);
            }

            std::vector<ShaderGraphResolvedLink> BuildLinks() const
            {
                std::vector<ShaderGraphResolvedLink> links = {};

                for (GraphEditor::NodeIndex targetIndex = 0; targetIndex < m_document.nodes.size(); ++targetIndex)
                {
                    const ShaderGraphNode &targetNode = m_document.nodes[targetIndex];
                    const std::vector<ShaderGraphPinInfo> inputPins = GetShaderGraphNodeInputPins(targetNode);
                    for (size_t inputIndex = 0; inputIndex < inputPins.size(); ++inputIndex)
                    {
                        const ShaderGraphLink link = GetShaderGraphNodeInputLink(targetNode, inputPins[inputIndex].name);
                        if (!link.IsValid())
                            continue;

                        const GraphEditor::NodeIndex sourceIndex = FindNodeIndexById(link.nodeId);
                        if (sourceIndex == kInvalidGraphNodeIndex)
                            continue;

                        const ShaderGraphNode &sourceNode = m_document.nodes[sourceIndex];
                        const std::vector<ShaderGraphPinInfo> outputPins = GetShaderGraphNodeOutputPins(sourceNode);
                        const auto outputIt = std::find_if(
                            outputPins.begin(),
                            outputPins.end(),
                            [&](const ShaderGraphPinInfo &_pin)
                            {
                                return link.slot == _pin.name;
                            });

                        if (outputIt == outputPins.end())
                            continue;

                        ShaderGraphResolvedLink resolved{};
                        resolved.graphLink =
                        {
                            sourceIndex,
                            static_cast<GraphEditor::SlotIndex>(std::distance(outputPins.begin(), outputIt)),
                            targetIndex,
                            static_cast<GraphEditor::SlotIndex>(inputIndex)
                        };
                        resolved.targetsOutput = false;
                        resolved.targetNodeIndex = targetIndex;
                        resolved.targetPinName = inputPins[inputIndex].name;
                        links.push_back(resolved);
                    }
                }

                const GraphEditor::NodeIndex vertexOutputNodeIndex = GetVertexOutputNodeIndex();
                const GraphEditor::NodeIndex fragmentOutputNodeIndex = GetFragmentOutputNodeIndex();
                if (m_document.vertexPosition.IsValid())
                {
                    const GraphEditor::NodeIndex sourceIndex = FindNodeIndexById(m_document.vertexPosition.nodeId);
                    if (sourceIndex != kInvalidGraphNodeIndex)
                    {
                        const std::vector<ShaderGraphPinInfo> outputPins = GetShaderGraphNodeOutputPins(m_document.nodes[sourceIndex]);
                        const auto outputIt = std::find_if(
                            outputPins.begin(),
                            outputPins.end(),
                            [&](const ShaderGraphPinInfo &_pin)
                            {
                                return m_document.vertexPosition.slot == _pin.name;
                            });
                        if (outputIt != outputPins.end())
                        {
                            ShaderGraphResolvedLink resolved{};
                            resolved.graphLink =
                            {
                                sourceIndex,
                                static_cast<GraphEditor::SlotIndex>(std::distance(outputPins.begin(), outputIt)),
                                vertexOutputNodeIndex,
                                0u
                            };
                            resolved.targetsOutput = true;
                            resolved.targetNodeIndex = vertexOutputNodeIndex;
                            resolved.targetPinName = "Position";
                            links.push_back(resolved);
                        }
                    }
                }

                if (m_document.vertexNormal.IsValid())
                {
                    const GraphEditor::NodeIndex sourceIndex = FindNodeIndexById(m_document.vertexNormal.nodeId);
                    if (sourceIndex != kInvalidGraphNodeIndex)
                    {
                        const std::vector<ShaderGraphPinInfo> outputPins = GetShaderGraphNodeOutputPins(m_document.nodes[sourceIndex]);
                        const auto outputIt = std::find_if(
                            outputPins.begin(),
                            outputPins.end(),
                            [&](const ShaderGraphPinInfo &_pin)
                            {
                                return m_document.vertexNormal.slot == _pin.name;
                            });
                        if (outputIt != outputPins.end())
                        {
                            ShaderGraphResolvedLink resolved{};
                            resolved.graphLink =
                            {
                                sourceIndex,
                                static_cast<GraphEditor::SlotIndex>(std::distance(outputPins.begin(), outputIt)),
                                vertexOutputNodeIndex,
                                1u
                            };
                            resolved.targetsOutput = true;
                            resolved.targetNodeIndex = vertexOutputNodeIndex;
                            resolved.targetPinName = "Normal";
                            links.push_back(resolved);
                        }
                    }
                }

                if (m_document.outputColor.IsValid())
                {
                    const GraphEditor::NodeIndex sourceIndex = FindNodeIndexById(m_document.outputColor.nodeId);
                    if (sourceIndex != kInvalidGraphNodeIndex)
                    {
                        const std::vector<ShaderGraphPinInfo> outputPins = GetShaderGraphNodeOutputPins(m_document.nodes[sourceIndex]);
                        const auto outputIt = std::find_if(
                            outputPins.begin(),
                            outputPins.end(),
                            [&](const ShaderGraphPinInfo &_pin)
                            {
                                return m_document.outputColor.slot == _pin.name;
                            });
                        if (outputIt != outputPins.end())
                        {
                            ShaderGraphResolvedLink resolved{};
                            resolved.graphLink =
                            {
                                sourceIndex,
                                static_cast<GraphEditor::SlotIndex>(std::distance(outputPins.begin(), outputIt)),
                                fragmentOutputNodeIndex,
                                0u
                            };
                            resolved.targetsOutput = true;
                            resolved.targetNodeIndex = fragmentOutputNodeIndex;
                            resolved.targetPinName = "Color";
                            links.push_back(resolved);
                        }
                    }
                }

                if (m_document.outputAlpha.IsValid())
                {
                    const GraphEditor::NodeIndex sourceIndex = FindNodeIndexById(m_document.outputAlpha.nodeId);
                    if (sourceIndex != kInvalidGraphNodeIndex)
                    {
                        const std::vector<ShaderGraphPinInfo> outputPins = GetShaderGraphNodeOutputPins(m_document.nodes[sourceIndex]);
                        const auto outputIt = std::find_if(
                            outputPins.begin(),
                            outputPins.end(),
                            [&](const ShaderGraphPinInfo &_pin)
                            {
                                return m_document.outputAlpha.slot == _pin.name;
                            });
                        if (outputIt != outputPins.end())
                        {
                            ShaderGraphResolvedLink resolved{};
                            resolved.graphLink =
                            {
                                sourceIndex,
                                static_cast<GraphEditor::SlotIndex>(std::distance(outputPins.begin(), outputIt)),
                                fragmentOutputNodeIndex,
                                1u
                            };
                            resolved.targetsOutput = true;
                            resolved.targetNodeIndex = fragmentOutputNodeIndex;
                            resolved.targetPinName = "Alpha";
                            links.push_back(resolved);
                        }
                    }
                }

                return links;
            }

            const std::string &m_graphPath;
            ShaderGraphDocument &m_document;
            ShaderGraphEditorViewState &m_state;
            const std::vector<ShaderGraphResolvedLink> &Links()
            {
                if (m_state.linksDirty)
                {
                    m_state.links = BuildLinks();
                    m_state.linksDirty = false;
                }
                return m_state.links;
            }
            int &m_selectedNodeId;
            bool &m_documentChanged;
            bool &m_semanticChanged;
            GraphEditor::NodeIndex m_contextNodeIndex = kInvalidGraphNodeIndex;
            GraphEditor::SlotIndex m_contextInputSlotIndex = kInvalidGraphSlotIndex;
            GraphEditor::SlotIndex m_contextOutputSlotIndex = kInvalidGraphSlotIndex;
            bool m_contextMenuRequested = false;
            ImVec2 m_contextMenuScreenPos = ImVec2(0.0f, 0.0f);
            ShaderGraphPendingLinkCreate m_pendingLinkCreate = {};
        };

        int ScoreShaderGraphPinMatch(ShaderGraphValueType _sourceType, ShaderGraphValueType _targetType)
        {
            if (_sourceType == _targetType)
                return 4;
            if (_sourceType == ShaderGraphValueType::UNKNOWN || _targetType == ShaderGraphValueType::UNKNOWN)
                return 3;
            return 2;
        }

        std::size_t FindBestShaderGraphPinIndex(const std::vector<ShaderGraphPinInfo> &_pins, ShaderGraphValueType _preferredType)
        {
            if (_pins.empty())
                return static_cast<std::size_t>(-1);

            int bestScore = -1;
            std::size_t bestIndex = 0;
            for (std::size_t i = 0; i < _pins.size(); ++i)
            {
                const int score = ScoreShaderGraphPinMatch(_preferredType, _pins[i].type);
                if (score > bestScore)
                {
                    bestScore = score;
                    bestIndex = i;
                }
            }

            return bestIndex;
        }

        ShaderGraphValueType FindShaderGraphPinTypeByName(const std::vector<ShaderGraphPinInfo> &_pins, const std::string &_name)
        {
            const auto pinIt = std::find_if(
                _pins.begin(),
                _pins.end(),
                [&](const ShaderGraphPinInfo &_pin)
                {
                    return _pin.name == _name;
                });

            if (pinIt == _pins.end())
                return ShaderGraphValueType::UNKNOWN;

            return pinIt->type;
        }

        bool ApplyPendingLinkCreate(ShaderGraphDocument &_document, const ShaderGraphPendingLinkCreate &_pendingLinkCreate, ShaderGraphNode &_node)
        {
            if (!_pendingLinkCreate.valid)
                return false;

            if (_pendingLinkCreate.startedFromInput)
            {
                ShaderGraphNode *targetNode = FindShaderGraphNode(_document, _pendingLinkCreate.nodeId);
                if (targetNode == nullptr)
                    return false;

                const std::vector<ShaderGraphPinInfo> targetInputPins = GetShaderGraphNodeInputPins(*targetNode);
                const ShaderGraphValueType targetType = FindShaderGraphPinTypeByName(targetInputPins, _pendingLinkCreate.slot);
                const std::vector<ShaderGraphPinInfo> outputPins = GetShaderGraphNodeOutputPins(_node);
                const std::size_t bestIndex = FindBestShaderGraphPinIndex(outputPins, targetType);
                if (bestIndex == static_cast<std::size_t>(-1))
                    return false;

                return SetShaderGraphNodeInputLink(*targetNode, _pendingLinkCreate.slot, ShaderGraphLink{ .nodeId = _node.id, .slot = outputPins[bestIndex].name });
            }

            const ShaderGraphNode *sourceNode = FindShaderGraphNode(_document, _pendingLinkCreate.nodeId);
            if (sourceNode == nullptr)
                return false;

            const std::vector<ShaderGraphPinInfo> sourceOutputPins = GetShaderGraphNodeOutputPins(*sourceNode);
            const ShaderGraphValueType sourceType = FindShaderGraphPinTypeByName(sourceOutputPins, _pendingLinkCreate.slot);
            const std::vector<ShaderGraphPinInfo> inputPins = GetShaderGraphNodeInputPins(_node);
            const std::size_t bestIndex = FindBestShaderGraphPinIndex(inputPins, sourceType);
            if (bestIndex == static_cast<std::size_t>(-1))
                return false;

            return SetShaderGraphNodeInputLink(_node, inputPins[bestIndex].name, ShaderGraphLink{ .nodeId = sourceNode->id, .slot = _pendingLinkCreate.slot });
        }

        ShaderGraphNode CreateShaderGraphPropertyNode(const ShaderGraphProperty &_property, int _nodeId, const Vector2 &_position)
        {
            ShaderGraphNode node = CreateShaderGraphNode("Property", _nodeId, _position);
            node.propertyId = _property.id;
            node.propertyType = _property.type;
            return node;
        }

        bool AcceptShaderGraphTextureDrop(std::string &_texturePath)
        {
            if (!ImGui::BeginDragDropTarget())
                return false;

            bool changed = false;
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
            {
                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                std::string path = std::string(dropped.path);
                if (path.empty() || !FileExists(path.c_str()))
                    path = AssetManager::GetPath(dropped.uuid);

                if (MetaFileAsset *droppedMeta = AssetManager::GetMetaFile(path))
                {
                    if (droppedMeta->type == MetaFileAsset::FileType::TEXTURE)
                    {
                        _texturePath = path;
                        changed = true;
                    }
                }
            }
            ImGui::EndDragDropTarget();
            return changed;
        }

        bool DrawShaderGraphPropertyTypeCombo(const char *_label, ShaderGraphPropertyType &_type)
        {
            bool changed = false;
            if (ImGui::BeginCombo(_label, GetShaderGraphPropertyTypeDisplayName(_type)))
            {
                constexpr ShaderGraphPropertyType kTypes[] =
                {
                    ShaderGraphPropertyType::FLOAT,
                    ShaderGraphPropertyType::VEC2,
                    ShaderGraphPropertyType::VEC3,
                    ShaderGraphPropertyType::VEC4,
                    ShaderGraphPropertyType::COLOR,
                    ShaderGraphPropertyType::TEXTURE
                };

                for (ShaderGraphPropertyType type : kTypes)
                {
                    const bool selected = _type == type;
                    if (ImGui::Selectable(GetShaderGraphPropertyTypeDisplayName(type), selected))
                    {
                        _type = type;
                        changed = true;
                    }

                    if (selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            return changed;
        }

        bool DrawShaderGraphPropertyValueEditor(ShaderGraphProperty &_property)
        {
            bool changed = false;
            changed |= ImGui::InputText("Category", &_property.category);
            changed |= ImGui::InputText("Tooltip", &_property.tooltip);
            changed |= ImGui::Checkbox("Exposed", &_property.exposed);
            ImGui::SetItemTooltip("Allow materials to override the graph default");
            if (_property.type == ShaderGraphPropertyType::COLOR)
                changed |= ImGui::Checkbox("HDR", &_property.hdr);
            if (_property.type == ShaderGraphPropertyType::FLOAT)
            {
                if (ImGui::Checkbox("Range", &_property.ranged))
                {
                    changed = true;
                    _property.minimum = std::min(_property.minimum, _property.floatValue);
                    _property.maximum = std::max(_property.maximum, _property.floatValue);
                }
                if (_property.ranged)
                {
                    changed |= ImGui::DragFloat("Min", &_property.minimum, .01f);
                    changed |= ImGui::DragFloat("Max", &_property.maximum, .01f);
                    _property.maximum = std::max(_property.minimum + .001f, _property.maximum);
                    _property.floatValue = std::clamp(_property.floatValue, _property.minimum, _property.maximum);
                }
            }
            if (ImGui::SmallButton("Reset default"))
            {
                _property.floatValue = _property.ranged ? std::clamp(1.f, _property.minimum, _property.maximum) : 1.f;
                _property.vec2Value = Vector2(1.f);
                _property.vec3Value = Vector3(1.f);
                _property.vec4Value = Vector4(1.f);
                _property.colorValue = Color(1.f);
                _property.texturePath.clear();
                changed = true;
            }
            if (_property.type == ShaderGraphPropertyType::VEC4 || _property.type == ShaderGraphPropertyType::VEC3)
            {
                ImGui::TextDisabled("Default");
                ImGui::SetNextItemWidth(-1.f);
            }
            if (_property.type == ShaderGraphPropertyType::FLOAT)
            {
                float value = _property.floatValue;
                if (_property.ranged ? ImGui::SliderFloat("Default", &value, _property.minimum, _property.maximum,
                                                          "%.3f", ImGuiSliderFlags_AlwaysClamp)
                                     : ImGui::DragFloat("Default", &value, 0.01f))
                {
                    _property.floatValue = value;
                    changed = true;
                }
            }
            else if (_property.type == ShaderGraphPropertyType::VEC2)
            {
                Vector2 value = _property.vec2Value;
                if (ImGui::DragFloat2("Default", &value[0], 0.01f))
                {
                    _property.vec2Value = value;
                    changed = true;
                }
            }
            else if (_property.type == ShaderGraphPropertyType::VEC3)
            {
                Vector3 value = _property.vec3Value;
                if (ImGui::DragFloat3("##Default", &value[0], 0.01f, 0.f, 0.f, "%.2f"))
                {
                    _property.vec3Value = value;
                    changed = true;
                }
            }
            else if (_property.type == ShaderGraphPropertyType::VEC4)
            {
                Vector4 value = _property.vec4Value;
                if (ImGui::DragFloat4("##Default", &value[0], 0.01f, 0.f, 0.f, "%.2f"))
                {
                    _property.vec4Value = value;
                    changed = true;
                }
            }
            else if (_property.type == ShaderGraphPropertyType::COLOR)
            {
                Color value = _property.colorValue;
                const auto flags = ImGui::CalcItemWidth() < 208.f ? ImGuiColorEditFlags_NoInputs : ImGuiColorEditFlags_Float;
                if (ImGui::ColorEdit4("Default", &value[0], flags | (_property.hdr ? ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float : 0)))
                {
                    _property.colorValue = value;
                    changed = true;
                }
            }
            else if (_property.type == ShaderGraphPropertyType::TEXTURE)
            {
                const std::string textureLabel = GetTexturePathLabel(_property.texturePath);
                (void)ImGui::Button(textureLabel.c_str(), ImVec2(std::max(60.f,ImGui::GetContentRegionAvail().x-61.f), 0.0f));
                if (AcceptShaderGraphTextureDrop(_property.texturePath))
                    changed = true;

                ImGui::SameLine();
                if (ImGui::SmallButton("Clear"))
                {
                    _property.texturePath.clear();
                    changed = true;
                }
            }

            return changed;
        }

        Vector2 GetShaderGraphViewCenterPosition(const ImVec2 &_canvasSize, const GraphEditor::ViewState &_viewState)
        {
            const float graphX = (_canvasSize.x * 0.5f) / _viewState.mFactor - _viewState.mPosition.x;
            const float graphY = (_canvasSize.y * 0.5f) / _viewState.mFactor - _viewState.mPosition.y;
            return Vector2(graphX, graphY);
        }

        bool MatchesGraphQuery(std::string label, std::string query)
        {
            auto normalize = [](std::string &s) {
                for (char &c : s)
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                std::erase(s, ' ');
            };
            normalize(label);
            normalize(query);
            return label.find(query) != std::string::npos;
        }

        std::string NodeLabel(const ShaderGraphDocument &doc, const ShaderGraphNode &node)
        {
            std::string result = GetShaderGraphNodeDisplayName(node.type);
            if (node.type == "Property")
                if (auto *p = FindShaderGraphProperty(doc, node.propertyId)) result += " / " + p->name;
            if (!node.title.empty()) result += " / " + node.title;
            return result;
        }

        void DrawShaderGraphBlackboard(ShaderGraphDocument &_document, const ImVec2 &_canvasSize,
                                       const GraphEditor::ViewState &_viewState, int &_selectedNodeId,
                                       bool &_documentChanged, bool &_semanticChanged, std::string &filter, bool &expanded)
        {
            ImGui::AlignTextToFramePadding();
            if (ImGui::ArrowButton("##collapseParameters", ImGuiDir_Left)) expanded = false;
            ImGui::SetItemTooltip("Collapse parameters  (B)");
            ImGui::SameLine();
            ImGui::Text("Parameters  %zu", _document.properties.size());
            ImGui::SameLine();
            if (ImGui::Button("+ Add")) ImGui::OpenPopup("New property");
            if (ImGui::BeginPopup("New property"))
            {
                for (auto type : {ShaderGraphPropertyType::FLOAT, ShaderGraphPropertyType::VEC2,
                                  ShaderGraphPropertyType::VEC3, ShaderGraphPropertyType::VEC4,
                                  ShaderGraphPropertyType::COLOR, ShaderGraphPropertyType::TEXTURE})
                {
                    auto label = GetShaderGraphPropertyTypeDisplayName(type);
                    if (ImGui::MenuItem(label))
                    {
                        _document.properties.push_back(CreateShaderGraphProperty(type, _document.nextPropertyId++,
                                                                                 std::string("New ") + label));
                        filter.clear();
                        _documentChanged = _semanticChanged = true;
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##properties", "Filter properties...", &filter);
            ImGui::Separator();

            if (_document.properties.empty())
            {
                ImGui::TextWrapped("Add a property to expose a material uniform.");
                return;
            }

            std::vector<std::string> categories;
            for (auto &p : _document.properties)
                if (std::find(categories.begin(), categories.end(), p.category) == categories.end())
                    categories.push_back(p.category);
            for (const auto &category : categories)
            {
                if (filter.empty() && !ImGui::CollapsingHeader(category.empty() ? "General" : category.c_str(),
                                                               ImGuiTreeNodeFlags_DefaultOpen)) continue;
                for (std::size_t i = 0; i < _document.properties.size(); ++i)
                {
                    ShaderGraphProperty &property = _document.properties[i];
                    if (property.category != category || !MatchesGraphQuery(property.name+" "+category, filter)) continue;
                    ImGui::PushID(property.id);
                    const float buttonStart = ImGui::GetWindowContentRegionMax().x - 56;
                    ImGui::SetNextItemAllowOverlap();
                    ImGui::PushClipRect(ImGui::GetCursorScreenPos(),
                                        ImVec2(ImGui::GetWindowPos().x + buttonStart - 3,
                                               ImGui::GetCursorScreenPos().y + ImGui::GetFrameHeight()),
                                        true);
                    bool open =
                        ImGui::TreeNodeEx("##prop", ImGuiTreeNodeFlags_SpanAvailWidth, "%s", property.name.c_str());
                    ImGui::PopClipRect();
                    ImGui::SetItemTooltip("%s  /  %s", property.name.c_str(),
                                          GetShaderGraphPropertyTypeDisplayName(property.type));
                    if (!property.tooltip.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", property.tooltip.c_str());
                    if (ImGui::BeginDragDropSource())
                    {
                        ImGui::SetDragDropPayload("CANIS_GRAPH_PARAM", &property.id, sizeof(int));
                        ImGui::TextUnformatted(property.name.c_str());
                        ImGui::EndDragDropSource();
                    }
                    if (ImGui::BeginDragDropTarget())
                    {
                        auto payload = ImGui::AcceptDragDropPayload("CANIS_GRAPH_PARAM");
                        ImGui::EndDragDropTarget();
                        if (payload)
                        {
                            auto from = FindShaderGraphProperty(_document, *static_cast<const int *>(payload->Data));
                            if (from && from != &property)
                            {
                                from->category = category;
                                if (from < &property) std::rotate(from, from+1, &property+1);
                                else std::rotate(&property, from, from+1);
                                _documentChanged = true;
                                if (open) ImGui::TreePop();
                                ImGui::PopID();
                                return;
                            }
                        }
                    }
                    ImGui::SameLine(buttonStart);
                    if (ImGui::SmallButton("+"))
                    {
                        Vector2 position = GetShaderGraphViewCenterPosition(_canvasSize, _viewState);
                        position.x += static_cast<float>(_document.nodes.size() % 4) * 28.0f;
                        position.y += static_cast<float>(_document.nodes.size() % 4) * 24.0f;

                        ShaderGraphNode node =
                            CreateShaderGraphPropertyNode(property, _document.nextNodeId++, position);
                        _document.nodes.push_back(node);
                        _selectedNodeId = node.id;
                        _documentChanged = true;
                    }

                    ImGui::SetItemTooltip("Add a node for this property");
                    ImGui::SameLine();
                    if (ImGui::SmallButton("x"))
                    {
                        const int propertyId = property.id;
                        if (RemoveShaderGraphProperty(_document, propertyId))
                        {
                            _documentChanged = true;
                            _semanticChanged = true;
                        }
                        if (open) ImGui::TreePop();
                        ImGui::PopID();
                        return;
                    }

                    if (open)
                    {
                        ImGui::PushItemWidth(std::max(58.f, ImGui::GetContentRegionAvail().x - 65));
                        std::string name = property.name;
                        if (ImGui::InputText("Name", &name))
                        {
                            property.name = name;
                            _documentChanged = true;
                            _semanticChanged = true;
                        }

                        ShaderGraphPropertyType type = property.type;
                        if (DrawShaderGraphPropertyTypeCombo("Type", type))
                        {
                            property.type = type;
                            for (ShaderGraphNode &node : _document.nodes)
                            {
                                if (node.type == "Property" && node.propertyId == property.id)
                                    node.propertyType = property.type;
                            }
                            _documentChanged = true;
                            _semanticChanged = true;
                        }

                        if (DrawShaderGraphPropertyValueEditor(property))
                        {
                            _documentChanged = true;
                            _semanticChanged = true;
                        }

                        ImGui::PopItemWidth();
                        ImGui::TextWrapped("%s", GetShaderGraphPropertyUniformName(property).c_str());
                        ImGui::TreePop();
                    }

                    ImGui::PopID();
                }
            }
        }

        Vector2 ScreenToShaderGraphPosition(const ImVec2 &_screenPos, const ImVec2 &_canvasScreenPos,
                                            const GraphEditor::ViewState &_viewState)
        {
            const float localX = (_screenPos.x - _canvasScreenPos.x) / _viewState.mFactor;
            const float localY = (_screenPos.y - _canvasScreenPos.y) / _viewState.mFactor;
            return Vector2(localX - _viewState.mPosition.x, localY - _viewState.mPosition.y);
        }

        void RefreshGeneratedShaderGraphAssets(const std::string &path, const ShaderGraphDocument &doc,
                                               const PreparedGraph &output, bool reloadShader)
        {
            const int id = AssetManager::GetID(path);
            if (reloadShader && id >= 0)
            {
                auto *shader = AssetManager::Get<ShaderAsset>(id);
                if (!shader) throw std::runtime_error("Graph shader unavailable");
                shader->LoadGraphSources(path, output.vertex, output.fragment, doc.outputAlpha.nodeId <= 0,
                                         doc.vertexPosition.nodeId > 0);
                shader->GetShader()->Link();
                if (!shader->GetShader()->IsLinked()) throw std::runtime_error("Shader link failed. See Console.");
            }
            (void)AssetManager::GetMetaFile(GetShaderGraphGeneratedMaterialPath(path));
            AssetManager::ReloadGraphMaterials(path);
        }

        bool IsShaderGraphAssetPath(const std::string &_path, MetaFileAsset **_outMeta = nullptr)
        {
            if (_path.empty()) return false;
            MetaFileAsset *meta = AssetManager::GetMetaFile(_path);
            if (_outMeta != nullptr) *_outMeta = meta;

            return meta != nullptr && meta->type == MetaFileAsset::FileType::SHADERGRAPH;
        }

        bool PrepareShaderGraphDocument(const std::string &path, std::string &active, int &selected,
                                        ShaderGraphDocument &document)
        {
            auto &state = g_shaderGraphEditorViewStates[path];
            if (active != path)
            {
                active = path;
                selected = -1;
                state.selected.clear();
                GraphEditor::GraphEditorClear();
            }
            std::error_code ec;
            auto stamp = std::filesystem::last_write_time(path, ec);
            if (!state.loaded || (!state.dirty && stamp != state.stamp))
            {
                try
                {
                    if (ec || !LoadShaderGraphDocument(path, state.cached))
                        throw std::runtime_error("Unable to read graph");
                }
                catch (const std::exception &e)
                {
                    ImGui::TextWrapped("Cannot open %s. %s", path.c_str(), e.what());
                    return false;
                }
                state.history = {};
                state.pending = state.force = false;
                state.dependencies.clear();
                state.scanLinks = std::any_of(state.cached.nodes.begin(), state.cached.nodes.end(),
                                              [](const auto &n){ return n.type == "Subgraph"; });
                state.lastVertex.clear();
                state.prepareMs = -1;
                state.linksDirty = true;
                state.selected.clear();
                state.loaded = true;
                state.stamp = stamp;
                state.fitted = false;
                state.status.clear();
                state.error = false;
                ++state.revision;
            }
            document = state.cached;
            if (selected >= 0 && !FindShaderGraphNode(document, selected)) selected = -1;
            std::erase_if(state.selected, [&](int id) { return !FindShaderGraphNode(document, id); });
            if (selected < 0)
                state.selected.clear();
            else if (!state.selected.contains(selected))
                state.selected = {selected};
            if (!ImGui::IsMouseDown(0) && !ImGui::GetIO().WantTextInput) state.gesture = false;
            return true;
        }

        void CommitShaderGraphDocument(const std::string &path, ShaderGraphDocument &document, bool changed,
                                       bool semantic, bool rebuild)
        {
            auto &state = g_shaderGraphEditorViewStates.at(path);
            const bool editing = ImGui::IsMouseDown(0) || ImGui::GetIO().WantTextInput;
            if (changed)
            {
                if (!state.restoring && state.cached.nodes.size() == document.nodes.size())
                {
                    GraphEditing::Selection expanded;
                    for (size_t i = 0; i < document.nodes.size(); ++i)
                    {
                        const auto &node = document.nodes[i];
                        const auto &old = state.cached.nodes[i];
                        if (node.id == old.id && node.previewExpanded && !old.previewExpanded && HasInlinePreview(node))
                            expanded.insert(node.id);
                    }
                    GraphEditing::makePreviewRoom(document, expanded, GetShaderGraphNodeSize);
                }
                state.lastEdit = ImGui::GetTime();
                if (!state.restoring && !state.gesture) state.history.remember(state.cached);
                state.gesture = editing;
                state.restoring = false;
                state.linksDirty |= semantic || state.cached.nodes.size() != document.nodes.size();
                state.cached = document;
                state.dirty = true;
                state.generate |= semantic;
            }
            if (!rebuild &&
                (!state.dirty || ImGui::IsMouseDown(0) || (editing && ImGui::GetTime() - state.lastEdit < .35)))
                return;
            if (state.dirty)
            {
                std::error_code ec;
                if (std::filesystem::last_write_time(path, ec) != state.stamp || ec)
                {
                    state.error = true;
                    state.status = "File changed externally. Use View to reload or save a copy.";
                    return;
                }
                if (!SaveShaderGraphDocument(path, document))
                {
                    state.error = true;
                    state.status = "Save failed. Check file permissions and retry.";
                    return;
                }
                state.stamp = std::filesystem::last_write_time(path, ec);
                state.dirty = false;
            }
            if (state.generate || rebuild)
            {
                ++state.revision;
                state.generate = state.scanLinks = false;
                state.force |= rebuild;
                state.status = "Preparing...";
                state.error = false;
                state.pending = state.job.valid();
                if (!state.pending)
                {
                    state.preparing = state.revision;
                    state.job = std::async(std::launch::async, BuildWithLinks, path, document);
                }
            }
            else if (!state.error)
                state.status = "Saved";
        }

        void DrawShaderGraphNodeProperties(
            const std::string &_graphPath,
            ShaderGraphDocument &_document,
            int &_selectedNodeId,
            bool &_documentChanged,
            bool &_semanticChanged)
        {
            if (_selectedNodeId == kShaderGraphVertexOutputSelectionId)
            {
                ImGui::TextUnformatted("Vertex Output");

                ImGui::Text("Position: %s", DescribeShaderGraphLink(_document, _document.vertexPosition).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear Position"))
                {
                    _document.vertexPosition = {};
                    _documentChanged = true;
                    _semanticChanged = true;
                }

                ImGui::Text("Normal: %s", DescribeShaderGraphLink(_document, _document.vertexNormal).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear Normal"))
                {
                    _document.vertexNormal = {};
                    _documentChanged = true;
                    _semanticChanged = true;
                }
            }
            else if (_selectedNodeId == kShaderGraphFragmentOutputSelectionId)
            {
                ImGui::TextUnformatted("Output");

                ImGui::Text("Color: %s", DescribeShaderGraphLink(_document, _document.outputColor).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear Color"))
                {
                    _document.outputColor = {};
                    _documentChanged = true;
                    _semanticChanged = true;
                }

                ImGui::Text("Alpha: %s", DescribeShaderGraphLink(_document, _document.outputAlpha).c_str());
                ImGui::SameLine();
                if (ImGui::SmallButton("Clear Alpha"))
                {
                    _document.outputAlpha = {};
                    _documentChanged = true;
                    _semanticChanged = true;
                }
            }
            else if (ShaderGraphNode *selectedNode = FindShaderGraphNode(_document, _selectedNodeId))
            {
                ImGui::Text("%s #%d", GetShaderGraphNodeDisplayName(selectedNode->type), selectedNode->id);
                ImGui::SameLine();
                if (ImGui::SmallButton("Delete Selected"))
                {
                    const int nodeId = selectedNode->id;
                    if (RemoveShaderGraphNode(_document, nodeId))
                    {
                        _selectedNodeId = -1;
                        _documentChanged = true;
                        _semanticChanged = true;
                        selectedNode = nullptr;
                    }
                }

                if (selectedNode == nullptr)
                    return;

                if (selectedNode->type == "Float")
                {
                    float value = selectedNode->floatValue;
                    if (ImGui::DragFloat("value", &value, 0.01f))
                    {
                        selectedNode->floatValue = value;
                        _documentChanged = true;
                        _semanticChanged = true;
                    }
                }
                else if (selectedNode->type == "ColorRamp")
                {
                    auto &stops = selectedNode->vec3Value;
                    bool smooth = selectedNode->floatValue >= .5f;
                    bool changed = ImGui::Checkbox("Smooth interpolation", &smooth);
                    changed |= ImGui::SliderFloat("Low stop", &stops.x, 0.f, stops.y-.001f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    changed |= ImGui::SliderFloat("Middle stop", &stops.y, stops.x+.001f, stops.z-.001f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    changed |= ImGui::SliderFloat("High stop", &stops.z, stops.y+.001f, 1.f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
                    changed |= ImGui::ColorEdit4("Middle color", &selectedNode->colorValue[0], ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_Float);
                    if (changed) {
                        selectedNode->floatValue = smooth ? 1.f : 0.f;
                        _documentChanged = _semanticChanged = true;
                    }
                    auto endpoint = [&](const ShaderGraphLink &link, Vector4 fallback) {
                        const auto preview = ResolveShaderGraphPreviewValue(_document, link, 0);
                        return HasShaderGraphNumericPreview(preview) ?
                            ConvertShaderGraphPreviewNumeric(preview.numericValue,preview.numericType,ShaderGraphValueType::VEC4) : fallback;
                    };
                    const auto low = endpoint(selectedNode->inputA, Vector4(0,0,0,1));
                    const auto high = endpoint(selectedNode->inputB, Vector4(1));
                    const auto p = ImGui::GetCursorScreenPos();
                    const float width = std::max(1.f, ImGui::GetContentRegionAvail().x);
                    const auto sample = [&](float t) {
                        auto weight = [=](float a,float b) {
                            float x = std::clamp((t-a)/std::max(b-a,.0001f),0.f,1.f);
                            return smooth ? x*x*(3.f-2.f*x) : x;
                        };
                        const float a = weight(stops.x,stops.y), b = weight(stops.y,stops.z);
                        const auto c = (low*(1-a) + selectedNode->colorValue*a)*(1-b) + high*b;
                        return ImGui::ColorConvertFloat4ToU32(ImVec4(c.x,c.y,c.z,c.w));
                    };
                    for (int i=0;i<64;++i) {
                        auto a=sample(i/64.f), b=sample((i+1)/64.f);
                        ImGui::GetWindowDrawList()->AddRectFilledMultiColor({p.x+width*i/64,p.y},
                            {p.x+width*(i+1)/64,p.y+22},a,b,b,a);
                    }
                    ImGui::Dummy({width,22});
                    ImGui::TextDisabled("Wire Low and High to set the end colors.");
                }
                else if (selectedNode->type == "Vector2")
                {
                    Vector2 value = selectedNode->vec2Value;
                    if (ImGui::DragFloat2("value", &value[0], 0.01f))
                    {
                        selectedNode->vec2Value = value;
                        _documentChanged = true;
                        _semanticChanged = true;
                    }
                }
                else if (selectedNode->type == "Vector3")
                {
                    Vector3 value = selectedNode->vec3Value;
                    if (ImGui::DragFloat3("value", &value[0], 0.01f))
                    {
                        selectedNode->vec3Value = value;
                        _documentChanged = true;
                        _semanticChanged = true;
                    }
                }
                else if (selectedNode->type == "Vector4")
                {
                    Vector4 value = selectedNode->vec4Value;
                    if (ImGui::DragFloat4("value", &value[0], 0.01f))
                    {
                        selectedNode->vec4Value = value;
                        _documentChanged = true;
                        _semanticChanged = true;
                    }
                }
                else if (selectedNode->type == "Color")
                {
                    Color value = selectedNode->colorValue;
                    if (ImGui::ColorEdit4("color", &value[0], ImGuiColorEditFlags_Float))
                    {
                        selectedNode->colorValue = value;
                        _documentChanged = true;
                        _semanticChanged = true;
                    }
                }
                else if (selectedNode->type == "ProbeReflection")
                {
                    if (ImGui::DragFloat("Roughness", &selectedNode->floatValue, 0.01f, 0.0f, 1.0f))
                        _documentChanged = _semanticChanged = true;
                }
                else if (selectedNode->type == "SpecularLighting")
                {
                    if (ImGui::DragFloat("Power", &selectedNode->floatValue, 0.5f, 1.0f, 256.0f))
                        _documentChanged = _semanticChanged = true;
                }
                else if(selectedNode->type=="ToonLighting" || selectedNode->type=="Posterize" || selectedNode->type=="Fresnel")
                {
                    if(ImGui::DragFloat(selectedNode->type=="Fresnel"?"Power":"Bands",&selectedNode->floatValue,0.1f,1.0f,16.0f))
                        _documentChanged=_semanticChanged=true;
                }
                else if (selectedNode->type == "Texture2D")
                {
                    const std::string textureLabel = GetTexturePathLabel(selectedNode->texturePath);
                    (void)ImGui::Button(textureLabel.c_str(), ImVec2(220.0f, 0.0f));

                    if (AcceptShaderGraphTextureDrop(selectedNode->texturePath))
                    {
                        _documentChanged = true;
                        _semanticChanged = true;
                    }

                    ImGui::SameLine();
                    if (ImGui::SmallButton("Clear Texture"))
                    {
                        selectedNode->texturePath.clear();
                        _documentChanged = true;
                        _semanticChanged = true;
                    }
                }
                else if (selectedNode->type == "Property")
                {
                    const char *preview = "[ missing property ]";
                    if (const ShaderGraphProperty *property = FindShaderGraphProperty(_document, selectedNode->propertyId))
                        preview = property->name.c_str();

                    if (ImGui::BeginCombo("Property", preview))
                    {
                        for (const ShaderGraphProperty &property : _document.properties)
                        {
                            const bool selected = selectedNode->propertyId == property.id;
                            if (ImGui::Selectable(property.name.c_str(), selected))
                            {
                                selectedNode->propertyId = property.id;
                                selectedNode->propertyType = property.type;
                                _documentChanged = true;
                                _semanticChanged = true;
                            }

                            if (selected)
                                ImGui::SetItemDefaultFocus();
                        }
                        ImGui::EndCombo();
                    }

                    if (ShaderGraphProperty *property = FindShaderGraphProperty(_document, selectedNode->propertyId))
                    {
                        ShaderGraphPropertyType type = property->type;
                        if (DrawShaderGraphPropertyTypeCombo("Type", type))
                        {
                            property->type = type;
                            selectedNode->propertyType = type;
                            for (ShaderGraphNode &node : _document.nodes)
                            {
                                if (node.type == "Property" && node.propertyId == property->id)
                                    node.propertyType = type;
                            }
                            _documentChanged = true;
                            _semanticChanged = true;
                        }

                        std::string name = property->name;
                        if (ImGui::InputText("Name", &name))
                        {
                            property->name = name;
                            _documentChanged = true;
                            _semanticChanged = true;
                        }

                        if (DrawShaderGraphPropertyValueEditor(*property))
                        {
                            _documentChanged = true;
                            _semanticChanged = true;
                        }

                        ImGui::TextDisabled("Uniform: %s", GetShaderGraphPropertyUniformName(*property).c_str());
                    }
                }
                else if (selectedNode->type == "Panner")
                {
                    Vector2 value = selectedNode->speedValue;
                    if (ImGui::DragFloat2("speed", &value[0], 0.01f))
                    {
                        selectedNode->speedValue = value;
                        _documentChanged = true;
                        _semanticChanged = true;
                    }
                }
                else if (selectedNode->type == "ValueNoise")
                {
                    ImGui::TextDisabled("Uses the UV input or mesh UVs if nothing is connected.");
                }
                else if (selectedNode->type == "VoronoiNoise")
                {
                    ImGui::TextDisabled("Uses the UV input or mesh UVs if nothing is connected.");
                }
                else if (selectedNode->type == "Difference")
                {
                    ImGui::TextDisabled("Outputs abs(A - B).");
                }
                else if (selectedNode->type == "Subtract")
                {
                    ImGui::TextDisabled("Outputs A - B.");
                }
                else if (selectedNode->type == "Grayscale")
                {
                    ImGui::TextDisabled("Converts the input into a grayscale color with alpha fixed to 1.");
                }
                else if (selectedNode->type == "Position")
                {
                    ImGui::TextDisabled("Built-in world position input.");
                }
                else if (selectedNode->type == "Normal")
                {
                    ImGui::TextDisabled("Built-in world normal input.");
                }
                else if (selectedNode->type == "AmbientLight")
                {
                    ImGui::TextDisabled("Built-in scene ambient light color from the Environment panel.");
                }
                else if (selectedNode->type == "StickyNote")
                {
                    std::string title = selectedNode->title;
                    if (ImGui::InputText("Title", &title))
                    {
                        selectedNode->title = title;
                        _documentChanged = true;
                    }

                    std::string text = selectedNode->text;
                    if (ImGui::InputTextMultiline("Text", &text, ImVec2(-1.0f, 120.0f)))
                    {
                        selectedNode->text = text;
                        _documentChanged = true;
                    }
                }
                else if (selectedNode->type == "Preview")
                {
                    static const char *kPreviewMeshOptions[] = { "Sphere", "Cube", "Plane", "Custom" };
                    int previewMeshIndex = GetShaderGraphPreviewMeshComboIndex(selectedNode->previewMesh);
                    if (ImGui::Combo("mesh", &previewMeshIndex, kPreviewMeshOptions, IM_ARRAYSIZE(kPreviewMeshOptions)))
                    {
                        selectedNode->previewMesh = GetShaderGraphPreviewMeshFromComboIndex(previewMeshIndex);
                        _documentChanged = true;
                    }

                    if (selectedNode->previewMesh == kShaderGraphPreviewMeshCustom)
                    {
                        std::string customModelLabel = "None";
                        if (!selectedNode->previewModelPath.empty())
                        {
                            if (MetaFileAsset *modelMeta = AssetManager::GetMetaFile(selectedNode->previewModelPath))
                                customModelLabel = modelMeta->name;
                            else
                                customModelLabel = std::filesystem::path(selectedNode->previewModelPath).stem().string();
                        }

                        ImGui::Button(customModelLabel.c_str(), ImVec2(220.0f, 0.0f));
                        if (ImGui::BeginDragDropTarget())
                        {
                            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload("ASSET_DRAG"))
                            {
                                const AssetDragData dropped = *static_cast<const AssetDragData *>(payload->Data);
                                std::string droppedPath = AssetManager::GetPath(dropped.uuid);
                                if (droppedPath.rfind("Path was not found", 0) == 0)
                                    droppedPath = std::string(dropped.path);

                                if (MetaFileAsset *droppedMeta = AssetManager::GetMetaFile(droppedPath))
                                {
                                    if (droppedMeta->type == MetaFileAsset::FileType::MODEL)
                                    {
                                        selectedNode->previewModelPath = droppedPath;
                                        _documentChanged = true;
                                    }
                                }
                            }
                            ImGui::EndDragDropTarget();
                        }

                        ImGui::SameLine();
                        if (ImGui::SmallButton("Clear Model"))
                        {
                            selectedNode->previewModelPath.clear();
                            _documentChanged = true;
                        }
                    }

                    ImGui::TextDisabled("Connect any output to render it on the selected preview mesh.");

                    const ShaderGraphLink previewLink = GetShaderGraphNodeInputLink(*selectedNode, "input");
                    if (previewLink.IsValid())
                    {
                        ImGui::Separator();
                        ImGui::TextUnformatted("Live Preview");

                        const float previewWidth = std::min(std::max(ImGui::GetContentRegionAvail().x, 220.0f), 340.0f);
                        const float previewHeight = previewWidth * 0.62f;
                        const ImVec2 previewMin = ImGui::GetCursorScreenPos();
                        const ImRect previewRect(previewMin, ImVec2(previewMin.x + previewWidth, previewMin.y + previewHeight));
                        ImDrawList *drawList = ImGui::GetWindowDrawList();

                        drawList->AddRectFilled(previewRect.Min, previewRect.Max, IM_COL32(28, 33, 40, 255), 8.0f);
                        DrawShaderGraphCheckerboard(drawList, previewRect, 12.0f, IM_COL32(84, 88, 96, 255), IM_COL32(54, 58, 66, 255), 8.0f);
                        if (!DrawShaderGraphRenderedPreview(drawList, previewRect, _graphPath, _document, *selectedNode))
                        {
                            ImVec2 previewCursor(previewRect.Min.x + 12.0f, previewRect.Min.y + 12.0f);
                            DrawShaderGraphNodeText(drawList, previewRect, previewCursor, "Preview unavailable. Check the Console.", IM_COL32(210, 216, 226, 255), 1.0f);
                        }

                        drawList->AddRect(previewRect.Min, previewRect.Max, IM_COL32(84, 96, 112, 255), 8.0f, 0, 1.0f);
                        ImGui::Dummy(ImVec2(previewWidth, previewHeight));
                    }
                    else
                    {
                        ImGui::TextDisabled("Connect an input to see the live mesh preview.");
                    }
                }

                const std::vector<ShaderGraphPinInfo> inputPins = GetShaderGraphNodeInputPins(*selectedNode);
                if (!inputPins.empty())
                {
                    ImGui::Separator();
                    ImGui::TextUnformatted("Inputs");
                    for (const ShaderGraphPinInfo &pin : inputPins)
                    {
                        const ShaderGraphLink link = GetShaderGraphNodeInputLink(*selectedNode, pin.name);
                        ImGui::Text("%s: %s", pin.name, DescribeShaderGraphLink(_document, link).c_str());
                        ImGui::SameLine();
                        if (ImGui::SmallButton((std::string("Clear##") + pin.name).c_str()))
                        {
                            if (ClearShaderGraphNodeInputLink(*selectedNode, pin.name))
                            {
                                _documentChanged = true;
                                _semanticChanged = true;
                            }
                        }
                    }
                }
            }
            else
            {
                ImGui::TextUnformatted("Select a node in the ShaderGraph window to edit it here.");
            }
        }
    }

    void ReleaseShaderGraphPreviews()
    {
        previewTimer.clear();
        for (auto &[key,entry] : g_shaderGraphRenderedPreviewCache) DestroyRenderTarget(entry.renderTarget);
        g_shaderGraphRenderedPreviewCache.clear();
    }

    // Finish gestures and publish completed jobs even while the graph tab is hidden.
    void FlushPendingShaderGraphEdits()
    {
        previewTimer.poll([](const std::string &key,int revision,double us) {
            auto it = g_shaderGraphRenderedPreviewCache.find(key);
            if (it != g_shaderGraphRenderedPreviewCache.end() && it->second.revision == revision)
                it->second.gpu.add(us);
        });
        for (auto &[path, state] : g_shaderGraphEditorViewStates)
        {
            if (state.dirty && !state.error) CommitShaderGraphDocument(path, state.cached, false, false, false);
            if (!state.dirty && !state.job.valid() && state.loaded &&
                (state.scanLinks || (!state.dependencies.empty() && ImGui::GetTime() >= state.nextDependencyCheck)))
            {
                state.nextDependencyCheck = ImGui::GetTime() + .5;
                const bool changed = std::any_of(state.dependencies.begin(),state.dependencies.end(),
                    [](const auto &item){ return GraphLinks::stamp(item.first) != item.second; });
                if ((state.scanLinks || changed) && GraphLinks::stamp(path) == state.stamp)
                    CommitShaderGraphDocument(path,state.cached,false,false,true);
            }
            if (!state.job.valid() || state.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                continue;
            if (state.preparing != state.revision)
            {
                state.job = {};
                if (state.pending)
                {
                    state.pending = false;
                    state.preparing = state.revision;
                    state.job = std::async(std::launch::async, BuildWithLinks, path, state.cached);
                }
                continue;
            }
            try
            {
                auto build = state.job.get();
                state.dependencies = std::move(build.dependencies);
                if (!build.error.empty()) throw std::runtime_error(build.error);
                auto &output = build.output;
                std::error_code ec;
                if (std::filesystem::last_write_time(path, ec) != state.stamp || ec) continue;
                state.prepareMs = output.milliseconds;
                std::string error;
                if (!output.publish(output.vertex, output.fragment, &error)) throw std::runtime_error(error);
                bool reload = state.force || state.lastVertex != output.vertex || state.lastFragment != output.fragment;
                RefreshGeneratedShaderGraphAssets(path, state.cached, output, reload);
                state.lastVertex = std::move(output.vertex);
                state.lastFragment = std::move(output.fragment);
                state.force = false;
                state.status = reload ? "Generated" : "Defaults updated";
            }
            catch (const std::exception &e)
            {
                state.error = true;
                state.status = e.what();
                Debug::Warning("%s", e.what());
            }
        }
    }

    void Editor::DrawShaderGraphWindow()
    {
        std::string activeShaderGraphPath = m_selectedAssetPath;
        MetaFileAsset *meta = nullptr;
        if (!IsShaderGraphAssetPath(activeShaderGraphPath, &meta))
        {
            activeShaderGraphPath = ResolveRememberedShaderGraphPath();
            if (!activeShaderGraphPath.empty()) IsShaderGraphAssetPath(activeShaderGraphPath, &meta);
        }

        if (meta && meta->type == MetaFileAsset::FileType::SHADERGRAPH)
            RememberLastShaderGraphAssetPath(activeShaderGraphPath);
        ShaderGraphPanel panel{m_shaderGraphStatePath,m_shaderGraphSelectedNodeId,m_assetPaths,m_showShaderGraphPanel,
            [this](const auto& path){ RevealAsset(path); },
            [this](const auto& path){ SelectAsset(path,false,false); }};
        panel.Window(m_panelMaximizer, m_mainDockspaceID, activeShaderGraphPath, [this] {
            m_showAssetsPanel = m_focusAssetsPanel = true;
            m_assetSearch = ".shadergraph";
        });
    }

    void ShaderGraphPanel::Window(EditorPanelMaximizer& panels, unsigned int dock,
        const std::string& path, const std::function<void()>& browse, const std::function<void()>& commands)
    {
        if (dock != 0u) ImGui::SetNextWindowDockID(dock, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(960.0f, 640.0f), ImGuiCond_FirstUseEver);

        const bool shaderGraphVisible = panels.Begin("ShaderGraph", &visible);
        if (!shaderGraphVisible)
        {
            ImGui::End();
            return;
        }

        if (commands) commands();
        MetaFileAsset* meta = nullptr;
        if (!IsShaderGraphAssetPath(path, &meta))
        {
            ImGui::TextWrapped("Choose a shader graph to edit.");
            if (browse && ImGui::Button("Browse graphs")) browse();
            for (const auto &asset : assets)
                if (asset.ends_with(".shadergraph") && ImGui::Selectable(asset.c_str())) select(asset);
        }
        else Canvas(path);
        ImGui::End();
    }

    bool Editor::DrawShaderGraphAssetInspector(const std::string &_shaderGraphPath)
    {
        ShaderGraphPanel panel{m_shaderGraphStatePath,m_shaderGraphSelectedNodeId,m_assetPaths,m_showShaderGraphPanel,
            [this](const auto& path){ RevealAsset(path); },
            [this](const auto& path){ SelectAsset(path,false,false); }};
        return panel.Inspector(_shaderGraphPath);
    }

    void ShaderGraphPanel::Replace(const std::string &path, ShaderGraphDocument document)
    {
        auto &state = g_shaderGraphEditorViewStates.at(path);
        if (state.dirty || state.gesture || state.error)
            throw std::runtime_error("Finish the active edit or resolve the graph error first");
        std::error_code ec;
        if (std::filesystem::last_write_time(path, ec) != state.stamp || ec)
            throw std::runtime_error("Graph changed externally");
        selectedNode = -1;
        state.selected.clear();
        CommitShaderGraphDocument(path, document, true, true, true);
        if (state.error) throw std::runtime_error(state.status);
    }

    bool ShaderGraphPanel::Snapshot(const std::string &path,ShaderGraphDocument &document,int &revision)
    {
        auto it=g_shaderGraphEditorViewStates.find(path);
        if(it==g_shaderGraphEditorViewStates.end() || !it->second.loaded || it->second.revision==revision) return false;
        document=it->second.cached;
        revision=it->second.revision;
        return true;
    }

    void ShaderGraphPanel::Canvas(const std::string &activeShaderGraphPath)
    {
        MetaFileAsset *meta = nullptr;
        if (!IsShaderGraphAssetPath(activeShaderGraphPath,&meta)) return;
        ShaderGraphDocument document = {};
        if (!PrepareShaderGraphDocument(activeShaderGraphPath, active, selectedNode,
                                        document))
        {
            return;
        }

        ShaderGraphEditorViewState &viewState = g_shaderGraphEditorViewStates[activeShaderGraphPath];
        viewState.options.mDrawIONameOnHover = false;
        viewState.options.mDrawIONameInsideNode = true;
        viewState.options.mNodeSlotRadius = 5.5f;
        viewState.options.mLineThickness = 4.0f;
        bool documentChanged = false;
        bool semanticChanged = false;
        bool manualGenerate = false;
        GraphEditor::FitOnScreen fitRequest = viewState.fitted ? GraphEditor::Fit_None : GraphEditor::Fit_AllNodes;
        viewState.fitted = true;

#include "ShaderGraphToolbar.inl"
        ImGui::BeginGroup();

        const ImVec2 canvasScreenPos = ImGui::GetCursorScreenPos();
        const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        const ImRect canvasRect(canvasScreenPos,
                                ImVec2(canvasScreenPos.x + canvasSize.x, canvasScreenPos.y + canvasSize.y));
        // Preserve the graph point under the canvas center when a panel changes width.
        if (state.previousSize.x > 0 && fitRequest == GraphEditor::Fit_None)
        {
            const float factor = 2.f * state.viewState.mFactor;
            state.viewState.mPosition.x += (canvasSize.x - state.previousSize.x) / factor;
            state.viewState.mPosition.y += (canvasSize.y - state.previousSize.y) / factor;
        }
        state.previousSize = canvasSize;
        if (io.KeyCtrl && key(ImGuiKey_V) && !state.clipboard.empty())
        {
            auto point = canvasRect.Contains(io.MousePos) ? io.MousePos : canvasRect.GetCenter();
            paste(state.clipboard, ScreenToShaderGraphPosition(point, canvasScreenPos, state.viewState) -
                                       state.clipboard.front().position);
        }
        if (state.snap && state.dirty && ImGui::IsMouseReleased(0))
            for (auto &node : document.nodes)
                if (selection.contains(node.id))
                {
                    node.position = glm::round(node.position / options.mGridSize) * options.mGridSize;
                    documentChanged = true;
                }
        // Toolbar edits precede drawing. Inspector and context-menu edits invalidate on commit.
        state.linksDirty |= semanticChanged || state.cached.nodes.size() != document.nodes.size();
        int beforeSelection = selectedNode;
        ShaderGraphGraphDelegate delegate(activeShaderGraphPath, document, selectedNode,
                                          documentChanged, semanticChanged);
        const bool framingSelection = fitRequest == GraphEditor::Fit_SelectedNodes;
        viewState.options.mLinksSelectable = true;
        GraphEditor::Show(delegate, viewState.options, viewState.viewState, true, &fitRequest);

        if (ImGui::BeginDragDropTargetCustom(canvasRect, ImGui::GetID("##parameterDrop")))
        {
            if (auto payload = ImGui::AcceptDragDropPayload("CANIS_GRAPH_PARAM"))
                if (auto p = FindShaderGraphProperty(document, *static_cast<const int *>(payload->Data)))
                {
                    auto pos = ScreenToShaderGraphPosition(io.MousePos, canvasScreenPos, state.viewState);
                    document.nodes.push_back(CreateShaderGraphPropertyNode(*p, document.nextNodeId++, pos));
                    selectOne(document.nodes.back().id);
                    documentChanged = true;
                }
            ImGui::EndDragDropTarget();
        }
        if ((beforeSelection != selectedNode || framingSelection) &&
            selectedNode != -1)
            select(activeShaderGraphPath);
        bool openContextMenu = addRequested;
        ImVec2 popupScreenPos = canvasRect.Contains(io.MousePos) ? io.MousePos : canvasRect.GetCenter();

        ShaderGraphPendingLinkCreate pendingLinkCreate = {};
        if (delegate.ConsumePendingLinkCreate(pendingLinkCreate))
        {
            viewState.pendingLinkCreate = pendingLinkCreate;
            popupScreenPos = ImGui::GetMousePos();
            openContextMenu = true;
        }

        ImVec2 delegatePopupScreenPos = ImVec2(0.0f, 0.0f);
        if (delegate.ConsumeContextMenuRequest(delegatePopupScreenPos))
        {
            popupScreenPos = delegatePopupScreenPos;
            openContextMenu = true;
        }

        if (openContextMenu)
        {
            auto index = delegate.GetContextNodeIndex();
            state.contextId = index < document.nodes.size() ? document.nodes[index].id : -1;
            if (state.contextId >= 0 && !selection.contains(state.contextId)) selectOne(state.contextId);
            state.query.clear();
            viewState.contextMousePos = popupScreenPos;
            ImGui::SetNextWindowPos(viewState.contextMousePos, ImGuiCond_Appearing);
            ImGui::OpenPopup("ShaderGraphContextMenu");
        }

        if (ImGui::BeginPopup("ShaderGraphContextMenu"))
        {
            if (state.contextId >= 0)
            {
                if (ImGui::MenuItem("Duplicate", "Ctrl+D")) duplicate();
                if (ImGui::MenuItem("Copy", "Ctrl+C")) state.clipboard = GraphEditing::copy(document, selection);
                if (ImGui::MenuItem("Delete", "Del")) eraseSelected();
                ImGui::Separator();
            }

            auto getNodeCreatePosition = [&]() -> Vector2 {
                return viewState.pendingLinkCreate.valid
                           ? viewState.pendingLinkCreate.graphPosition
                           : ScreenToShaderGraphPosition(viewState.contextMousePos, canvasScreenPos,
                                                         viewState.viewState);
            };

            auto addNode = [&](ShaderGraphNode node) -> void {
                node.previewExpanded = HasInlinePreview(node);
                if (ApplyPendingLinkCreate(document, viewState.pendingLinkCreate, node)) semanticChanged = true;

                document.nodes.push_back(node);
                selectOne(node.id);
                select(activeShaderGraphPath);
                documentChanged = true;
                semanticChanged = true;
                viewState.pendingLinkCreate = {};
                ImGui::CloseCurrentPopup();
            };

            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(256);
            ImGui::InputTextWithHint("##search", "Search nodes and properties...", &state.query);
            ImGui::BeginChild("##nodePalette", ImVec2(256, 280));
            bool first = true;
            auto choose = [&](const std::string &label) {
                bool clicked = ImGui::Selectable(label.c_str()) || (first && ImGui::IsKeyPressed(ImGuiKey_Enter));
                first = false;
                return clicked;
            };
            auto category = [&](const char *name, std::initializer_list<const char *> types) {
                bool heading = false;
                for (auto type : types)
                {
                    auto label = GetShaderGraphNodeDisplayName(type);
                    if (!MatchesGraphQuery(label, state.query) && !MatchesGraphQuery(name, state.query)) continue;
                    if (!heading)
                    {
                        ImGui::SeparatorText(name);
                        heading = true;
                    }
                    if (choose(label))
                        addNode(CreateShaderGraphNode(type, document.nextNodeId++, getNodeCreatePosition()));
                }
            };
            category("Values", {"Float", "Vector2", "Vector3", "Vector4", "Color", "Texture2D", "PaintedBase", "Time"});
            category("Math", {"Add", "Multiply", "Divide", "Subtract", "Difference", "Dot", "Length", "Saturate",
                              "OneMinus", "Step", "Smoothstep", "SplitXYZ", "Power", "Sine", "Lerp"});
            category("Coordinates",
                     {"UV", "Panner", "ScreenUV", "Position", "LocalPosition", "Normal", "ObjectToWorldPosition"});
            category("Lighting", {"AmbientLight", "ToonLighting", "SpecularLighting", "ProbeReflection", "Fresnel",
                                  "SceneColor", "SceneDepthDifference"});
            category("Effects", {"ValueNoise", "VoronoiNoise", "ColorRamp", "Posterize", "Grayscale"});
            category("Utility", {"StickyNote", "Preview", "Reroute"});
            bool linkedHeading = false;
            for (const auto &path : assets)
            {
                if (!path.ends_with(".shadergraph") || path == activeShaderGraphPath ||
                    !MatchesGraphQuery("Subgraph " + path,state.query)) continue;
                if (!linkedHeading) ImGui::SeparatorText("Linked subgraphs");
                linkedHeading = true;
                ImGui::PushID(path.c_str());
                const auto name = std::filesystem::path(path).stem().string();
                if (choose(name))
                {
                    try
                    {
                        ShaderGraphDocument source;
                        if (!LoadShaderGraphDocument(path,source) || !source.outputColor.IsValid())
                            throw std::runtime_error("Connect the source graph's Color output before linking it.");
                        auto call = CreateShaderGraphNode("Subgraph",document.nextNodeId,getNodeCreatePosition());
                        call.subgraphPath = path;
                        call.subgraphInputs = GraphLinks::inputs(source);
                        call.title = name;
                        ++document.nextNodeId;
                        addNode(call);
                    }
                    catch (const std::exception &e) { state.error = true; state.status = e.what(); }
                }
                ImGui::SetItemTooltip("%s",path.c_str());
                ImGui::PopID();
            }
            bool heading = false;
            for (auto &property : document.properties)
            {
                if (!MatchesGraphQuery(property.name, state.query)) continue;
                if (!heading)
                {
                    ImGui::SeparatorText("Properties");
                    heading = true;
                }
                ImGui::PushID(property.id);
                if (choose(property.name))
                    addNode(
                        CreateShaderGraphPropertyNode(property, document.nextNodeId++, getNodeCreatePosition()));
                ImGui::PopID();
            }
            if (first) ImGui::TextDisabled("No matching nodes");
            ImGui::EndChild();
            ImGui::EndPopup();
        }
        else if (!ImGui::IsPopupOpen("ShaderGraphContextMenu"))
        {
            viewState.pendingLinkCreate = {};
        }

        ImGui::EndGroup();

        CommitShaderGraphDocument(activeShaderGraphPath, document, documentChanged, semanticChanged,
                                  manualGenerate);
    }

    bool ShaderGraphPanel::Inspector(const std::string &_shaderGraphPath)
    {
        MetaFileAsset *meta = nullptr;
        if (!IsShaderGraphAssetPath(_shaderGraphPath, &meta)) return false;

        ShaderGraphDocument document = {};
        if (!PrepareShaderGraphDocument(_shaderGraphPath, active, selectedNode,
                                        document))
            return true;

        bool documentChanged = false;
        bool semanticChanged = false;
        bool manualGenerate = false;

        std::string navigate;
        bool openingSource = false;
        auto &state = g_shaderGraphEditorViewStates.at(_shaderGraphPath);
        const bool selected = selectedNode != -1;
        ImGui::PushID(_shaderGraphPath.c_str());
        if (!state.parentGraph.empty())
        {
            if (ImGui::Button("Back to parent")) navigate = state.parentGraph;
            ImGui::SetItemTooltip("%s",state.parentGraph.c_str());
        }
        if (state.error) ImGui::TextWrapped("%s", state.status.c_str());
        bool changedSelection = state.inspected != selectedNode;
        state.inspected = selectedNode;
        if (ImGui::BeginTabBar("##graphInspector"))
        {
            if (ImGui::BeginTabItem("Graph Settings", nullptr, changedSelection && !selected ? ImGuiTabItemFlags_SetSelected : 0))
            {
                ImGui::TextWrapped("%s", meta->path.c_str());
                ImGui::TextDisabled("%zu node%s    %zu parameter%s    %zu wire%s",
                                    document.nodes.size(), document.nodes.size()==1 ? "" : "s",
                                    document.properties.size(), document.properties.size()==1 ? "" : "s",
                                    state.links.size(), state.links.size()==1 ? "" : "s");
                if (ImGui::Button("Open graph"))
                {
                    visible = true;
                    ImGui::SetWindowFocus("ShaderGraph");
                }
                ImGui::SameLine();
                if (ImGui::Button("Rebuild")) manualGenerate = true;
                ImGui::SameLine();
                ImGui::Checkbox("Live", &state.live);
                if (!state.error && !state.status.empty()) ImGui::TextDisabled("%s", state.status.c_str());
                if (state.prepareMs >= 0)
                    ImGui::TextDisabled("CPU prep %.3f ms    GLSL %.1f KiB", state.prepareMs,
                                        (state.lastVertex.size()+state.lastFragment.size()) / 1024.);
                if (GraphTiming::supported())
                {
                    if (ImGui::Checkbox("GPU timings", &state.complexity) && state.complexity)
                    {
                        state.live = true;
                        for (const auto &node : document.nodes)
                        {
                            auto it = g_shaderGraphRenderedPreviewCache.find(GetShaderGraphPreviewTempGraphPath(_shaderGraphPath,node.id));
                            if (it != g_shaderGraphRenderedPreviewCache.end()) it->second.gpu = {};
                        }
                        g_shaderGraphRenderedPreviewCache[GetShaderGraphPreviewTempGraphPath(_shaderGraphPath,-2)].gpu = {};
                    }
                    ImGui::SetItemTooltip("Median of up to 15 preview draws at 256 x 256, including upstream nodes.\n"
                                          "Green below 50 us, amber below 200 us, red from 200 us.");
                    if (state.complexity)
                    {
                        if (auto timing = PreviewTiming(_shaderGraphPath,-2,state.revision))
                            ImGui::Text("Material GPU  %.1f us  (%d samples)",timing->median(),timing->count);
                        else ImGui::TextDisabled("Expand a live preview to sample");
                        ImGui::TextDisabled("256 x 256 preview draws, including inputs");
                    }
                }
                else ImGui::TextDisabled("GPU timer queries unavailable");
                if (ImGui::CollapsingHeader("Material preview", ImGuiTreeNodeFlags_DefaultOpen))
                {
                    ImGui::SetNextItemWidth(113);
                    bool reset = ImGui::Combo("##mesh", &state.mesh, "Sphere\0Cube\0Plane\0");
                    ImGui::SameLine();
                    if (ImGui::Button("Reset view")) { state.yaw = state.pitch = 0; state.scale = 1; reset = true; }
                    auto preview = CreateShaderGraphNode("Preview", -2, Vector2(0));
                    preview.inputA = document.outputColor;
                    preview.previewMesh = state.mesh == 0 ? "sphere" : state.mesh == 1 ? "cube" : "plane";
                    const auto room = ImGui::GetContentRegionAvail();
                    float side = std::clamp(std::min(room.x, std::max(148.f,room.y-5.f)), 1.f, 288.f);
                    ImGui::InvisibleButton("##orbit", ImVec2(side,side));
                    auto &io = ImGui::GetIO();
                    if (ImGui::IsItemActive())
                    {
                        state.yaw += io.MouseDelta.x * .015f;
                        state.pitch += io.MouseDelta.y * .015f;
                        reset = true;
                    }
                    if (ImGui::IsItemHovered() && io.MouseWheel)
                    {
                        state.scale = std::clamp(state.scale + io.MouseWheel*.1f, .4f, 2.f);
                        reset = true;
                    }
                    if (reset)
                    {
                        auto &target = g_shaderGraphRenderedPreviewCache[GetShaderGraphPreviewTempGraphPath(_shaderGraphPath,-2)];
                        target.lastDraw = -1;
                        target.gpu = {};
                    }
                    ImRect box(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
                    if (!DrawShaderGraphRenderedPreview(ImGui::GetWindowDrawList(),box,_shaderGraphPath,document,preview))
                        ImGui::GetWindowDrawList()->AddText(box.Min,ImGui::GetColorU32(ImGuiCol_TextDisabled),
                                                           preview.inputA.IsValid() ? "Preparing preview..." : "Connect Color to Output");
                    ImGui::SetItemTooltip("Drag to orbit. Scroll to zoom.");
                }
                ImGui::TextWrapped("Material  %s", GetShaderGraphGeneratedMaterialPath(_shaderGraphPath).c_str());
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Node Settings", nullptr, changedSelection && selected ? ImGuiTabItemFlags_SetSelected : 0))
            {
                if (!selected) ImGui::TextDisabled("Select a node on the canvas.");
                if (auto node = FindShaderGraphNode(document, state.inspected))
                {
                    if (node->type == "Subgraph")
                    {
                        ImGui::SetNextItemWidth(-68);
                        if (ImGui::BeginCombo("Source",node->title.c_str()))
                        {
                            for (const auto &path : assets)
                            {
                                if (!path.ends_with(".shadergraph") || path == _shaderGraphPath) continue;
                                if (ImGui::Selectable(path.c_str(),path == node->subgraphPath))
                                {
                                    try
                                    {
                                        ShaderGraphDocument replacement;
                                        if (!LoadShaderGraphDocument(path,replacement) || !replacement.outputColor.IsValid())
                                            throw std::runtime_error("Connect the source graph's Color output first.");
                                        node->subgraphPath = path;
                                        node->title = std::filesystem::path(path).stem().string();
                                        GraphLinks::refreshInputs(*node,replacement);
                                        documentChanged = semanticChanged = true;
                                    }
                                    catch (const std::exception &e) { state.error = true; state.status = e.what(); }
                                }
                            }
                            ImGui::EndCombo();
                        }
                        ImGui::SetItemTooltip("%s\nChanging source keeps matching property IDs and drops other wires.",
                                              node->subgraphPath.c_str());
                        auto source = GraphLinks::stamp(node->subgraphPath);
                        static std::string sourcePath;
                        static std::filesystem::file_time_type sourceStamp;
                        static ShaderGraphDocument linked;
                        if (sourcePath != node->subgraphPath || sourceStamp != source)
                        {
                            sourcePath = node->subgraphPath;
                            sourceStamp = source;
                            linked = {};
                            try { LoadShaderGraphDocument(GraphLinks::pathFor(*node), linked); }
                            catch (const std::exception &) { linked = {}; }
                        }
                        if (!linked.outputColor.IsValid()) ImGui::TextDisabled("Source or Color output missing");
                        else
                        {
                            if (ImGui::Button("Open source"))
                            {
                                navigate = node->subgraphPath;
                                openingSource = true;
                            }
                            ImGui::SameLine();
                            if (ImGui::Button("Refresh inputs"))
                            {
                                GraphLinks::refreshInputs(*node, linked);
                                documentChanged = semanticChanged = true;
                            }
                            ImGui::SetItemTooltip("Match the first four exposed non-texture parameters by ID. Removed inputs lose their wires.");
                            for (size_t i=0;i<4 && node->subgraphInputs[i]>=0;++i)
                            {
                                auto *param = FindShaderGraphProperty(linked,node->subgraphInputs[i]);
                                ImGui::TextDisabled("%c   %s",int('A'+i),param ? param->name.c_str() : "Missing");
                            }
                        }
                    }
                    if (state.complexity)
                        if (auto timing = PreviewTiming(_shaderGraphPath,node->id,state.revision))
                            ImGui::Text("Preview GPU  %.1f us  (%d samples)",timing->median(),timing->count);
                    if (HasInlinePreview(*node) && ImGui::Checkbox("Show preview", &node->previewExpanded))
                        documentChanged = true;
                    if (state.selected.size() > 1 || !node->group.empty())
                    {
                        std::string group = node->group;
                        Vector3 tint = node->groupColor;
                        ImGui::SetNextItemWidth(-65);
                        bool edit = ImGui::InputText("Group", &group);
                        edit |= ImGui::ColorEdit3("Tint", &tint.x, ImGuiColorEditFlags_NoInputs);
                        ImGui::SameLine();
                        if (ImGui::SmallButton("Ungroup")) { group.clear(); edit = true; }
                        if (edit)
                        {
                            const auto previous = node->group;
                            for (auto &n : document.nodes)
                                if (state.selected.contains(n.id) || (!previous.empty() && n.group == previous))
                                {
                                    n.group = group;
                                    n.groupColor = tint;
                                }
                            documentChanged = true;
                        }
                    }
                }
                if (state.selected.size() > 1)
                    ImGui::TextDisabled("%zu selected. Editing the active node.", state.selected.size());
                if (selected) DrawShaderGraphNodeProperties(_shaderGraphPath, document, selectedNode,
                                                            documentChanged, semanticChanged);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::PopID();
        CommitShaderGraphDocument(_shaderGraphPath, document, documentChanged, semanticChanged, manualGenerate);
        // The path argument aliases m_selectedAssetPath until the transaction is complete.
        if (!navigate.empty())
        {
            if (openingSource) g_shaderGraphEditorViewStates[navigate].parentGraph = _shaderGraphPath;
            else state.parentGraph.clear();
            select(navigate);
            visible = true;
            ImGui::SetWindowFocus("ShaderGraph");
        }
        return true;
    }
} // namespace Canis
