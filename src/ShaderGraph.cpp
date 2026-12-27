#include <Canis/Debug.hpp>
#include "ShaderGraphLinks.hpp"
#include "ShaderGraphPreparation.hpp"
#include <chrono>
#include <Canis/ShaderGraph.hpp>

#include <Canis/Yaml.hpp>
#include <Canis/AssetManager.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace Canis
{
    namespace
    {
        struct ExpressionResult
        {
            ShaderGraphValueType type = ShaderGraphValueType::UNKNOWN;
            std::string expression = {};
        };

        struct TextureUniformInfo
        {
            int nodeId = 0;
            std::string uniformName = {};
            std::string texturePath = {};
        };

        struct PropertyUniformInfo
        {
            int propertyId = 0;
            std::string uniformName = {};
            ShaderGraphProperty property = {};
        };

        enum class ShaderGraphBuildStage
        {
            Vertex = 0,
            Fragment
        };

        struct BuildContext
        {
            const ShaderGraphDocument *document = nullptr;
            std::unordered_map<std::string, ExpressionResult> cache = {};
            std::unordered_set<std::string> visiting = {};
            std::vector<TextureUniformInfo> textureUniforms = {};
            std::vector<PropertyUniformInfo> propertyUniforms = {};
            ShaderGraphBuildStage stage = ShaderGraphBuildStage::Fragment;
            bool wgsl = false;
            bool paintedBase = false;
            std::string statements;
        };

        void WriteValueNoiseHelpers(std::ostringstream &_shader)
        {
            _shader
                << "float sgHash12(vec2 p)\n"
                << "{\n"
                << "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
                << "    p3 += dot(p3, p3.yzx + 33.33);\n"
                << "    return fract((p3.x + p3.y) * p3.z);\n"
                << "}\n\n"
                << "float sgValueNoise(vec2 uv)\n"
                << "{\n"
                << "    vec2 cell = floor(uv);\n"
                << "    vec2 local = fract(uv);\n"
                << "    vec2 smoothLocal = local * local * (3.0 - 2.0 * local);\n"
                << "    float a = sgHash12(cell);\n"
                << "    float b = sgHash12(cell + vec2(1.0, 0.0));\n"
                << "    float c = sgHash12(cell + vec2(0.0, 1.0));\n"
                << "    float d = sgHash12(cell + vec2(1.0, 1.0));\n"
                << "    return mix(mix(a, b, smoothLocal.x), mix(c, d, smoothLocal.x), smoothLocal.y);\n"
                << "}\n\n"
                << "vec2 sgHash22(vec2 p)\n"
                << "{\n"
                << "    return vec2(\n"
                << "        sgHash12(p + vec2(17.17, 91.73)),\n"
                << "        sgHash12(p + vec2(53.31, 11.27)));\n"
                << "}\n\n"
                << "float sgVoronoiNoise(vec2 uv)\n"
                << "{\n"
                << "    vec2 cell = floor(uv);\n"
                << "    vec2 local = fract(uv);\n"
                << "    float nearest = 8.0;\n"
                << "    float secondNearest = 8.0;\n"
                << "    for (int y = -1; y <= 1; ++y)\n"
                << "    {\n"
                << "        for (int x = -1; x <= 1; ++x)\n"
                << "        {\n"
                << "            vec2 offset = vec2(float(x), float(y));\n"
                << "            vec2 point = sgHash22(cell + offset);\n"
                << "            vec2 delta = offset + point - local;\n"
                << "            float distanceSquared = dot(delta, delta);\n"
                << "            secondNearest = min(secondNearest, max(nearest, distanceSquared));\n"
                << "            nearest = min(nearest, distanceSquared);\n"
                << "        }\n"
                << "    }\n"
                << "    float edge = sqrt(max(secondNearest, 0.0)) - sqrt(max(nearest, 0.0));\n"
                << "    return clamp(1.0 - edge * 3.5, 0.0, 1.0);\n"
                << "}\n";
        }

        std::string FormatFloatLiteral(float _value)
        {
            std::ostringstream stream;
            stream.setf(std::ios::fixed, std::ios::floatfield);
            stream << std::setprecision(4) << _value;
            return stream.str();
        }

        std::string FormatVec2Literal(const Vector2 &_value)
        {
            return "vec2(" + FormatFloatLiteral(_value.x) + ", " + FormatFloatLiteral(_value.y) + ")";
        }

        std::string FormatVec3Literal(const Vector3 &_value)
        {
            return "vec3(" + FormatFloatLiteral(_value.x) + ", " + FormatFloatLiteral(_value.y) + ", " + FormatFloatLiteral(_value.z) + ")";
        }

        std::string FormatVec4Literal(const Vector4 &_value)
        {
            return "vec4(" + FormatFloatLiteral(_value.x) + ", " + FormatFloatLiteral(_value.y) + ", " +
                FormatFloatLiteral(_value.z) + ", " + FormatFloatLiteral(_value.w) + ")";
        }

        const char *PropertyTypeToString(ShaderGraphPropertyType _type)
        {
            switch (_type)
            {
                case ShaderGraphPropertyType::FLOAT: return "float";
                case ShaderGraphPropertyType::VEC2: return "vector2";
                case ShaderGraphPropertyType::VEC3: return "vector3";
                case ShaderGraphPropertyType::VEC4: return "vector4";
                case ShaderGraphPropertyType::COLOR: return "color";
                case ShaderGraphPropertyType::TEXTURE: return "texture";
                default: return "float";
            }
        }

        ShaderGraphPropertyType StringToPropertyType(const std::string &_type)
        {
            if (_type == "vector2" || _type == "vec2") return ShaderGraphPropertyType::VEC2;
            if (_type == "vector3" || _type == "vec3") return ShaderGraphPropertyType::VEC3;
            if (_type == "vector4" || _type == "vec4") return ShaderGraphPropertyType::VEC4;
            if (_type == "color") return ShaderGraphPropertyType::COLOR;
            if (_type == "texture" || _type == "sampler2d") return ShaderGraphPropertyType::TEXTURE;
            return ShaderGraphPropertyType::FLOAT;
        }

        std::string SanitizeUniformIdentifier(const std::string &_name)
        {
            std::string result;
            result.reserve(_name.size());

            for (char c : _name)
            {
                const unsigned char ch = static_cast<unsigned char>(c);
                if (std::isalnum(ch) || c == '_')
                    result.push_back(c);
                else if (!result.empty() && result.back() != '_')
                    result.push_back('_');
            }

            while (!result.empty() && result.back() == '_')
                result.pop_back();

            if (result.empty())
                result = "Property";

            if (std::isdigit(static_cast<unsigned char>(result.front())))
                result = "P_" + result;

            return result;
        }

        int ValueTypeRank(ShaderGraphValueType _type)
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

        ShaderGraphValueType MaxValueType(ShaderGraphValueType _a, ShaderGraphValueType _b)
        {
            return (ValueTypeRank(_a) >= ValueTypeRank(_b)) ? _a : _b;
        }

        ExpressionResult MakeZeroValue(ShaderGraphValueType _type)
        {
            switch (_type)
            {
                case ShaderGraphValueType::FLOAT: return { ShaderGraphValueType::FLOAT, "0.0" };
                case ShaderGraphValueType::VEC2: return { ShaderGraphValueType::VEC2, "vec2(0.0)" };
                case ShaderGraphValueType::VEC3: return { ShaderGraphValueType::VEC3, "vec3(0.0)" };
                case ShaderGraphValueType::VEC4: return { ShaderGraphValueType::VEC4, "vec4(0.0)" };
                default: return { ShaderGraphValueType::FLOAT, "0.0" };
            }
        }

        ExpressionResult MakeOneValue(ShaderGraphValueType _type)
        {
            switch (_type)
            {
                case ShaderGraphValueType::FLOAT: return { ShaderGraphValueType::FLOAT, "1.0" };
                case ShaderGraphValueType::VEC2: return { ShaderGraphValueType::VEC2, "vec2(1.0)" };
                case ShaderGraphValueType::VEC3: return { ShaderGraphValueType::VEC3, "vec3(1.0)" };
                case ShaderGraphValueType::VEC4: return { ShaderGraphValueType::VEC4, "vec4(1.0)" };
                default: return { ShaderGraphValueType::FLOAT, "1.0" };
            }
        }

        std::string ConvertExpression(const ExpressionResult &_source, ShaderGraphValueType _targetType, bool _preferAlphaScalar = false)
        {
            if (_targetType == ShaderGraphValueType::UNKNOWN || _source.type == _targetType)
                return _source.expression;

            if (_source.type == ShaderGraphValueType::UNKNOWN)
                return MakeZeroValue(_targetType).expression;

            switch (_targetType)
            {
                case ShaderGraphValueType::FLOAT:
                {
                    switch (_source.type)
                    {
                        case ShaderGraphValueType::VEC2: return "(" + _source.expression + ").x";
                        case ShaderGraphValueType::VEC3: return "(" + _source.expression + ").x";
                        case ShaderGraphValueType::VEC4: return "(" + _source.expression + ")." + std::string(_preferAlphaScalar ? "a" : "x");
                        default: return _source.expression;
                    }
                }
                case ShaderGraphValueType::VEC2:
                {
                    switch (_source.type)
                    {
                        case ShaderGraphValueType::FLOAT: return "vec2(" + _source.expression + ")";
                        case ShaderGraphValueType::VEC3: return "(" + _source.expression + ").xy";
                        case ShaderGraphValueType::VEC4: return "(" + _source.expression + ").xy";
                        default: return _source.expression;
                    }
                }
                case ShaderGraphValueType::VEC3:
                {
                    switch (_source.type)
                    {
                        case ShaderGraphValueType::FLOAT: return "vec3(" + _source.expression + ")";
                        case ShaderGraphValueType::VEC2: return "vec3(" + _source.expression + ", 0.0)";
                        case ShaderGraphValueType::VEC4: return "(" + _source.expression + ").xyz";
                        default: return _source.expression;
                    }
                }
                case ShaderGraphValueType::VEC4:
                {
                    switch (_source.type)
                    {
                        case ShaderGraphValueType::FLOAT: return "vec4(" + _source.expression + ")";
                        case ShaderGraphValueType::VEC2: return "vec4(" + _source.expression + ", 0.0, 1.0)";
                        case ShaderGraphValueType::VEC3: return "vec4(" + _source.expression + ", 1.0)";
                        default: return _source.expression;
                    }
                }
                default:
                    return _source.expression;
            }
        }

        ShaderGraphLink DecodeLink(const YAML::Node &_node)
        {
            ShaderGraphLink link = {};
            if (!_node || !_node.IsMap())
                return link;

            link.nodeId = _node["node"].as<int>(-1);
            link.slot = _node["slot"].as<std::string>("");
            return link;
        }

        YAML::Node EncodeLink(const ShaderGraphLink &_link)
        {
            YAML::Node node(YAML::NodeType::Map);
            if (!_link.IsValid())
                return node;

            node["node"] = _link.nodeId;
            node["slot"] = _link.slot;
            return node;
        }

        std::string GetGeneratedBasePath(const std::string &_graphPath)
        {
            namespace fs = std::filesystem;

            fs::path path(_graphPath);
            fs::path base = path.parent_path() / (path.stem().string() + "_graph");
            return base.generic_string();
        }

        std::string ReadTextFile(const std::filesystem::path &_path)
        {
            std::ifstream input(_path);
            if (!input.is_open())
                return "";

            std::ostringstream stream;
            stream << input.rdbuf();
            return stream.str();
        }

        bool WriteTextFile(const std::string &_path, const std::string &_contents)
        {
            namespace fs = std::filesystem;

            std::error_code ec;
            fs::path path(_path);
            if (!path.parent_path().empty())
                fs::create_directories(path.parent_path(), ec);

            std::ofstream output(_path);
            if (!output.is_open())
                return false;

            output << _contents;
            return true;
        }

        const char *GetStageUvExpression(ShaderGraphBuildStage _stage)
        {
            return _stage == ShaderGraphBuildStage::Vertex ? "vertexUV" : "fragmentUV";
        }

        ExpressionResult GetStagePositionExpression(ShaderGraphBuildStage _stage)
        {
            if (_stage == ShaderGraphBuildStage::Vertex)
                return { ShaderGraphValueType::VEC3, "sgWorldPos.xyz" };

            return { ShaderGraphValueType::VEC3, "fragmentWorldPos" };
        }

        ExpressionResult GetStageNormalExpression(ShaderGraphBuildStage _stage)
        {
            if (_stage == ShaderGraphBuildStage::Vertex)
                return { ShaderGraphValueType::VEC3, "sgWorldNormal" };

            return { ShaderGraphValueType::VEC3, "normalize(fragmentNormal)" };
        }

        ExpressionResult GetAmbientLightExpression()
        {
            return { ShaderGraphValueType::VEC3, "ambientLightLinear" };
        }

        void AppendTextureUniforms(std::vector<TextureUniformInfo> &_target, const std::vector<TextureUniformInfo> &_source)
        {
            for (const TextureUniformInfo &uniform : _source)
            {
                const auto existingIt = std::find_if(
                    _target.begin(),
                    _target.end(),
                    [&](const TextureUniformInfo &_existing)
                    {
                        return _existing.nodeId == uniform.nodeId;
                    });

                if (existingIt == _target.end())
                    _target.push_back(uniform);
                else
                    *existingIt = uniform;
            }
        }

        void AppendPropertyUniforms(std::vector<PropertyUniformInfo> &_target, const std::vector<PropertyUniformInfo> &_source)
        {
            for (const PropertyUniformInfo &uniform : _source)
            {
                const auto existingIt = std::find_if(
                    _target.begin(),
                    _target.end(),
                    [&](const PropertyUniformInfo &_existing)
                    {
                        return _existing.propertyId == uniform.propertyId;
                    });

                if (existingIt == _target.end())
                    _target.push_back(uniform);
                else
                    *existingIt = uniform;
            }
        }

        void WritePropertyUniformDeclaration(std::ostringstream &_shader, const PropertyUniformInfo &_uniform)
        {
            switch (_uniform.property.type)
            {
                case ShaderGraphPropertyType::FLOAT:
                    _shader << "uniform float " << _uniform.uniformName << ";\n";
                    break;
                case ShaderGraphPropertyType::VEC2:
                    _shader << "uniform vec2 " << _uniform.uniformName << ";\n";
                    break;
                case ShaderGraphPropertyType::VEC3:
                    _shader << "uniform vec3 " << _uniform.uniformName << ";\n";
                    break;
                case ShaderGraphPropertyType::VEC4:
                case ShaderGraphPropertyType::COLOR:
                    _shader << "uniform vec4 " << _uniform.uniformName << ";\n";
                    break;
                case ShaderGraphPropertyType::TEXTURE:
                    _shader << "uniform sampler2D " << _uniform.uniformName << ";\n";
                    break;
            }
        }

        ExpressionResult BuildLinkExpression(BuildContext &_context, const ShaderGraphLink &_link, const ExpressionResult &_fallback);

        std::string BuildVertexShaderSource(
            const ShaderGraphDocument &_document,
            std::vector<TextureUniformInfo> &_outTextureUniforms,
            std::vector<PropertyUniformInfo> &_outPropertyUniforms)
        {
            BuildContext context;
            context.document = &_document;
            context.stage = ShaderGraphBuildStage::Vertex;

            ExpressionResult positionExpression = BuildLinkExpression(
                context,
                _document.vertexPosition,
                GetStagePositionExpression(context.stage));
            ExpressionResult normalExpression = BuildLinkExpression(
                context,
                _document.vertexNormal,
                GetStageNormalExpression(context.stage));

            _outTextureUniforms = context.textureUniforms;
            _outPropertyUniforms = context.propertyUniforms;

            std::ostringstream shader;
            shader
                << "[OPENGL VERSION]\n\n"
                << "layout (location = 0) in vec3 vertexPosition;\n"
                << "layout (location = 1) in vec3 vertexNormal;\n"
                << "layout (location = 2) in vec2 vertexUV;\n\n"
                << "layout (location = 3) in mat4 instanceModel;\n"
                << "layout (location = 7) in vec4 instanceColor;\n"
                << "uniform bool useInstanceMatrix;\n"
                << "uniform bool useInstanceColor;\n"
                << "uniform mat4 P;\n"
                << "uniform mat4 V;\n"
                << "uniform mat4 M;\n"
                << "uniform float TIME;\n";

            for (const TextureUniformInfo &uniform : context.textureUniforms)
                shader << "uniform sampler2D " << uniform.uniformName << ";\n";
            for (const PropertyUniformInfo &uniform : context.propertyUniforms)
                WritePropertyUniformDeclaration(shader, uniform);

            shader << "\n";

            WriteValueNoiseHelpers(shader);

            shader
                << "\n"
                << "out vec3 fragmentNormal;\n"
                << "out vec2 fragmentUV;\n"
                << "out vec3 fragmentWorldPos;\n\n"
                << "out vec3 fragmentLocalPos;\n"
                << "out vec4 fragmentInstanceColor;\n"
                << "[CANIS SKINNING]\n"
                << "void main()\n"
                << "{\n"
                << "    mat4 sgModel = useInstanceMatrix ? instanceModel : M;\n"
                << "    fragmentInstanceColor = useInstanceColor ? instanceColor : vec4(1.0);\n"
                << "    vec3 sgPosition = vertexPosition;\n"
                << "    vec3 sgNormal = vertexNormal;\n"
                << "    CanisSkin(sgPosition, sgNormal);\n"
                << "    vec4 sgWorldPos = sgModel * vec4(sgPosition, 1.0);\n"
                << "    mat3 sgNormalMatrix = mat3(transpose(inverse(sgModel)));\n"
                << "    vec3 sgWorldNormal = normalize(sgNormalMatrix * sgNormal);\n"
                << "    vec3 sgFinalWorldPos = " << ConvertExpression(positionExpression, ShaderGraphValueType::VEC3) << ";\n"
                << "    vec3 sgFinalWorldNormal = normalize(" << ConvertExpression(normalExpression, ShaderGraphValueType::VEC3) << ");\n"
                << "    fragmentNormal = sgFinalWorldNormal;\n"
                << "    fragmentUV = vertexUV;\n"
                << "    fragmentLocalPos = sgPosition;\n"
                << "    fragmentWorldPos = sgFinalWorldPos;\n"
                << "    gl_Position = P * V * vec4(sgFinalWorldPos, 1.0);\n"
                << "}\n";

            return shader.str();
        }

        void TrackTextureUniform(BuildContext &_context, int _nodeId, const std::string &_texturePath)
        {
            for (TextureUniformInfo &uniform : _context.textureUniforms)
            {
                if (uniform.nodeId == _nodeId)
                {
                    uniform.texturePath = _texturePath;
                    return;
                }
            }

            TextureUniformInfo info;
            info.nodeId = _nodeId;
            info.uniformName = "sg_texture_" + std::to_string(_nodeId);
            info.texturePath = _texturePath;
            _context.textureUniforms.push_back(info);
        }

        void TrackPropertyUniform(BuildContext &_context, const ShaderGraphProperty &_property)
        {
            for (PropertyUniformInfo &uniform : _context.propertyUniforms)
            {
                if (uniform.propertyId == _property.id)
                {
                    uniform.property = _property;
                    return;
                }
            }

            PropertyUniformInfo info;
            info.propertyId = _property.id;
            info.uniformName = GetShaderGraphPropertyUniformName(_property);
            info.property = _property;
            _context.propertyUniforms.push_back(info);
        }

        ExpressionResult BuildNodeExpression(BuildContext &_context, const ShaderGraphNode &_node, const std::string &_slot);

        ExpressionResult BuildLinkExpression(BuildContext &_context, const ShaderGraphLink &_link, const ExpressionResult &_fallback)
        {
            if (!_link.IsValid())
                return _fallback;

            const ShaderGraphNode *node = FindShaderGraphNode(*_context.document, _link.nodeId);
            if (node == nullptr)
                return _fallback;

            return BuildNodeExpression(_context, *node, _link.slot);
        }

        ShaderGraphValueType ResolveArithmeticType(const ExpressionResult &_a, const ExpressionResult &_b)
        {
            ShaderGraphValueType resultType = MaxValueType(_a.type, _b.type);
            if (resultType == ShaderGraphValueType::UNKNOWN)
                resultType = ShaderGraphValueType::FLOAT;
            return resultType;
        }

        ExpressionResult BuildNodeExpression(BuildContext &_context, const ShaderGraphNode &_node, const std::string &_slot)
        {
            const std::string cacheKey = std::to_string(_node.id) + "|" + _slot;
            if (auto it = _context.cache.find(cacheKey); it != _context.cache.end())
                return it->second;

            if (_context.visiting.contains(cacheKey))
                return { ShaderGraphValueType::VEC4, "vec4(1.0, 0.0, 1.0, 1.0)" };

            _context.visiting.insert(cacheKey);

            ExpressionResult result = {};

            if (_node.type == "ProbeReflection")
            {
                if (_context.stage != ShaderGraphBuildStage::Fragment)
                    throw std::runtime_error("Node #" + std::to_string(_node.id) + " ProbeReflection is only available in the fragment stage.");
                const auto normal = BuildLinkExpression(_context, _node.inputA,
                    {ShaderGraphValueType::VEC3, "fragmentNormal"});
                const auto roughness = BuildLinkExpression(_context, _node.inputB,
                    {ShaderGraphValueType::FLOAT, FormatFloatLiteral(_node.floatValue)});
                const auto reflectance = BuildLinkExpression(_context, _node.inputT,
                    {ShaderGraphValueType::FLOAT, "0.04"});
                result = {ShaderGraphValueType::VEC4,
                    "vec4(CanisProbeLighting(fragmentWorldPos, normalize(" +
                        ConvertExpression(normal, ShaderGraphValueType::VEC3) +
                        "), normalize(cameraPosition - fragmentWorldPos), vec3(0.0), " +
                        ConvertExpression(roughness, ShaderGraphValueType::FLOAT) +
                        ", vec3(clamp(" + ConvertExpression(reflectance, ShaderGraphValueType::FLOAT) +
                        ", 0.0, 1.0)), 0.0), 0.0)"};
            }
            else if (_node.type == "SpecularLighting")
            {
                if (_context.stage != ShaderGraphBuildStage::Fragment)
                    throw std::runtime_error("Node #" + std::to_string(_node.id) + " SpecularLighting is only available in the fragment stage.");
                const auto normal = BuildLinkExpression(_context, _node.inputA,
                    {ShaderGraphValueType::VEC3, "normalize(fragmentNormal)"});
                const auto power = BuildLinkExpression(_context, _node.inputB,
                    {ShaderGraphValueType::FLOAT, FormatFloatLiteral(_node.floatValue)});
                result = {ShaderGraphValueType::VEC4,
                    "vec4(sgSpecularLighting(" + ConvertExpression(normal, ShaderGraphValueType::VEC3) +
                        ", " + ConvertExpression(power, ShaderGraphValueType::FLOAT) + "), 0.0)"};
            }
            else if (_node.type == "ToonLighting" || _node.type == "Fresnel")
            {
                if(_context.stage!=ShaderGraphBuildStage::Fragment)
                    throw std::runtime_error("Node #" + std::to_string(_node.id) + " " + _node.type+" is only available in the fragment stage.");
                auto normal=BuildLinkExpression(_context,_node.inputA,{ShaderGraphValueType::VEC3,"normalize(fragmentNormal)"});
                auto amount=BuildLinkExpression(_context,_node.inputB,{ShaderGraphValueType::FLOAT,FormatFloatLiteral(_node.floatValue)});
                if(_node.type=="ToonLighting")
                {
                    std::string softness = _context.wgsl ? ", 0.0" : "";
                    if (_node.inputT.nodeId > 0) {
                        auto value=BuildLinkExpression(_context,_node.inputT,{ShaderGraphValueType::FLOAT,"0.0"});
                        softness=", "+ConvertExpression(value,ShaderGraphValueType::FLOAT);
                    }
                    result={ShaderGraphValueType::VEC3,"sgToonLighting("+ConvertExpression(normal,ShaderGraphValueType::VEC3)+", "+ConvertExpression(amount,ShaderGraphValueType::FLOAT)+softness+")"};
                }
                else
                    result={ShaderGraphValueType::FLOAT,"pow(1.0 - clamp(dot(normalize("+ConvertExpression(normal,ShaderGraphValueType::VEC3)+"), normalize(cameraPosition - fragmentWorldPos)), 0.0, 1.0), max("+ConvertExpression(amount,ShaderGraphValueType::FLOAT)+", 0.001))"};
            }
            else if (_node.type == "Posterize")
            {
                auto value=BuildLinkExpression(_context,_node.inputA,{ShaderGraphValueType::FLOAT,"0.5"});
                auto steps=BuildLinkExpression(_context,_node.inputB,{ShaderGraphValueType::FLOAT,FormatFloatLiteral(_node.floatValue)});
                auto count="max("+ConvertExpression(steps,ShaderGraphValueType::FLOAT)+", 1.0)";
                result={value.type,"(floor(("+value.expression+") * "+count+") / "+count+")"};
            }
            else if (_node.type == "LocalPosition")
            {
                result = {ShaderGraphValueType::VEC3, _context.stage == ShaderGraphBuildStage::Vertex ? "sgPosition" : "fragmentLocalPos"};
            }
            else if (_node.type == "ScreenUV" || _node.type == "SceneColor" || _node.type == "SceneDepthDifference")
            {
                if (_context.stage != ShaderGraphBuildStage::Fragment)
                    throw std::runtime_error("Node #" + std::to_string(_node.id) + " " + _node.type + " is only available in the fragment stage.");
                if (_node.type == "ScreenUV")
                    result = {ShaderGraphValueType::VEC2, "sgScreenUV()"};
                else if (_node.type == "SceneDepthDifference")
                    result = {ShaderGraphValueType::FLOAT, "sgSceneDepthDifference()"};
                else {
                    auto uv = BuildLinkExpression(_context, _node.inputUV, {ShaderGraphValueType::VEC2, "sgScreenUV()"});
                    result = {ShaderGraphValueType::VEC4, "sgSceneColor(" + ConvertExpression(uv, ShaderGraphValueType::VEC2) + ")"};
                }
            }
            else if (_node.type == "Dot")
            {
                auto a = BuildLinkExpression(_context, _node.inputA, {ShaderGraphValueType::VEC3, "vec3(0.0)"});
                auto b = BuildLinkExpression(_context, _node.inputB, {ShaderGraphValueType::VEC3, "vec3(0.0)"});
                auto type = ResolveArithmeticType(a, b);
                result = {ShaderGraphValueType::FLOAT, type==ShaderGraphValueType::FLOAT ? "("+a.expression+" * "+b.expression+")" : "dot(" + ConvertExpression(a, type) + ", " + ConvertExpression(b, type) + ")"};
            }
            else if (_node.type == "ObjectToWorldPosition")
            {
                if (_context.stage != ShaderGraphBuildStage::Vertex)
                    throw std::runtime_error("Node #" + std::to_string(_node.id) + " ObjectToWorldPosition is only available in the vertex stage.");
                auto p = BuildLinkExpression(_context, _node.inputA, {ShaderGraphValueType::VEC3, "sgPosition"});
                result = {ShaderGraphValueType::VEC3, "(sgModel * vec4(" + ConvertExpression(p, ShaderGraphValueType::VEC3) + ", 1.0)).xyz"};
            }
            else if (_node.type == "Smoothstep" || _node.type == "Power")
            {
                auto scalar = [&](const ShaderGraphLink &link, const char *fallback) {
                    return ConvertExpression(BuildLinkExpression(_context, link,
                        {ShaderGraphValueType::FLOAT, fallback}), ShaderGraphValueType::FLOAT);
                };
                const auto a = scalar(_node.inputA, "0.0"), b = scalar(_node.inputB, "1.0");
                if (_node.type == "Power")
                    result = {ShaderGraphValueType::FLOAT, "pow(max(" + a + ", 0.0), max(" + b + ", 0.00001))"};
                else
                    result = {ShaderGraphValueType::FLOAT, "smoothstep(" + a + ", max(" + b + ", (" + a + ") + 0.00001), " + scalar(_node.inputT, "0.5") + ")"};
            }
            else if (_node.type == "SplitXYZ")
            {
                auto v = BuildLinkExpression(_context, _node.inputA, {ShaderGraphValueType::FLOAT, "0.0"});
                const char *axis = _slot == "z" ? ".z" : _slot == "y" ? ".y" : ".x";
                result = {ShaderGraphValueType::FLOAT, "(" + ConvertExpression(v, ShaderGraphValueType::VEC3) + ")" + axis};
            }
            else if (_node.type == "Length" || _node.type == "Saturate" || _node.type == "OneMinus" || _node.type == "Reroute")
            {
                auto input = BuildLinkExpression(_context, _node.inputA, {ShaderGraphValueType::FLOAT, "0.0"});
                if (_node.type == "Reroute")
                    result = input;
                else if (_node.type == "Length")
                    result = {ShaderGraphValueType::FLOAT, "length(" + input.expression + ")"};
                else if (_node.type == "Saturate")
                    result = {input.type, _context.wgsl ? "saturate(" + input.expression + ")" : "clamp(" + input.expression + ", 0.0, 1.0)"};
                else
                    result = {input.type, "(1.0 - (" + input.expression + "))"};
            }
            else if (_node.type == "Divide" || _node.type == "Step")
            {
                auto a = BuildLinkExpression(_context, _node.inputA, {ShaderGraphValueType::FLOAT, "0.0"});
                auto b = BuildLinkExpression(_context, _node.inputB, {ShaderGraphValueType::FLOAT, "1.0"});
                auto type = ResolveArithmeticType(a, b);
                auto av = ConvertExpression(a, type), bv = ConvertExpression(b, type);
                result = {type, _node.type == "Step" ? "step(" + av + ", " + bv + ")" : "(" + av + " / " + bv + ")"};
            }
            else if (_node.type == "Float")
            {
                result = { ShaderGraphValueType::FLOAT, FormatFloatLiteral(_node.floatValue) };
            }
            else if (_node.type == "Vector2")
            {
                result = { ShaderGraphValueType::VEC2, FormatVec2Literal(_node.vec2Value) };
            }
            else if (_node.type == "Vector3")
            {
                result = { ShaderGraphValueType::VEC3, FormatVec3Literal(_node.vec3Value) };
            }
            else if (_node.type == "Vector4")
            {
                result = { ShaderGraphValueType::VEC4, FormatVec4Literal(_node.vec4Value) };
            }
            else if (_node.type == "Color")
            {
                result = { ShaderGraphValueType::VEC4, FormatVec4Literal(_node.colorValue) };
            }
            else if (_node.type == "UV")
            {
                result = { ShaderGraphValueType::VEC2, GetStageUvExpression(_context.stage) };
            }
            else if (_node.type == "Time")
            {
                result = { ShaderGraphValueType::FLOAT, "TIME" };
            }
            else if (_node.type == "Position")
            {
                result = GetStagePositionExpression(_context.stage);
            }
            else if (_node.type == "Normal")
            {
                result = GetStageNormalExpression(_context.stage);
            }
            else if (_node.type == "AmbientLight")
            {
                result = GetAmbientLightExpression();
            }
            else if (_node.type == "Property")
            {
                const ShaderGraphProperty *property = FindShaderGraphProperty(*_context.document, _node.propertyId);
                if (property == nullptr)
                {
                    result = MakeZeroValue(GetShaderGraphValueType(_node.propertyType));
                }
                else if (property->type == ShaderGraphPropertyType::TEXTURE)
                {
                    TrackPropertyUniform(_context, *property);
                    const ExpressionResult uvExpression = BuildLinkExpression(
                        _context,
                        _node.inputUV,
                        { ShaderGraphValueType::VEC2, GetStageUvExpression(_context.stage) });
                    result =
                    {
                        ShaderGraphValueType::VEC4,
                        "texture(" + GetShaderGraphPropertyUniformName(*property) + ", " + ConvertExpression(uvExpression, ShaderGraphValueType::VEC2) + ")"
                    };
                }
                else
                {
                    TrackPropertyUniform(_context, *property);
                    result = { GetShaderGraphValueType(property->type), GetShaderGraphPropertyUniformName(*property) };
                }
            }
            else if (_node.type == "PaintedBase")
            {
                if (_context.stage != ShaderGraphBuildStage::Fragment)
                    throw std::runtime_error("Painted Base requires the fragment stage");
                _context.paintedBase = true;
                result = {ShaderGraphValueType::VEC4, _context.wgsl
                    ? "textureSample(baseMap,baseSampler,fragmentUV)"
                    : "(sgBindPaint ? tint * (textured ? texture(base, fragmentUV) : vec4(1.0)) : vec4(1.0))"};
            }
            else if (_node.type == "Texture2D")
            {
                TrackTextureUniform(_context, _node.id, _node.texturePath);
                const ExpressionResult uvExpression = BuildLinkExpression(
                    _context,
                    _node.inputUV,
                    { ShaderGraphValueType::VEC2, GetStageUvExpression(_context.stage) });
                const std::string uniformName = "sg_texture_" + std::to_string(_node.id);
                result =
                {
                    ShaderGraphValueType::VEC4,
                    "texture(" + uniformName + ", " + ConvertExpression(uvExpression, ShaderGraphValueType::VEC2) + ")"
                };
            }
            else if (_node.type == "Add")
            {
                ExpressionResult a = BuildLinkExpression(_context, _node.inputA, { ShaderGraphValueType::UNKNOWN, "" });
                ExpressionResult b = BuildLinkExpression(_context, _node.inputB, { ShaderGraphValueType::UNKNOWN, "" });
                ShaderGraphValueType resultType = ResolveArithmeticType(a, b);
                if (a.type == ShaderGraphValueType::UNKNOWN)
                    a = MakeZeroValue(resultType);
                if (b.type == ShaderGraphValueType::UNKNOWN)
                    b = MakeZeroValue(resultType);

                result =
                {
                    resultType,
                    "(" + ConvertExpression(a, resultType) + " + " + ConvertExpression(b, resultType) + ")"
                };
            }
            else if (_node.type == "Multiply")
            {
                ExpressionResult a = BuildLinkExpression(_context, _node.inputA, { ShaderGraphValueType::UNKNOWN, "" });
                ExpressionResult b = BuildLinkExpression(_context, _node.inputB, { ShaderGraphValueType::UNKNOWN, "" });
                ShaderGraphValueType resultType = ResolveArithmeticType(a, b);
                if (a.type == ShaderGraphValueType::UNKNOWN)
                    a = MakeOneValue(resultType);
                if (b.type == ShaderGraphValueType::UNKNOWN)
                    b = MakeOneValue(resultType);

                result =
                {
                    resultType,
                    "(" + ConvertExpression(a, resultType) + " * " + ConvertExpression(b, resultType) + ")"
                };
            }
            else if (_node.type == "Subtract")
            {
                ExpressionResult a = BuildLinkExpression(_context, _node.inputA, { ShaderGraphValueType::UNKNOWN, "" });
                ExpressionResult b = BuildLinkExpression(_context, _node.inputB, { ShaderGraphValueType::UNKNOWN, "" });
                ShaderGraphValueType resultType = ResolveArithmeticType(a, b);
                if (a.type == ShaderGraphValueType::UNKNOWN)
                    a = MakeZeroValue(resultType);
                if (b.type == ShaderGraphValueType::UNKNOWN)
                    b = MakeZeroValue(resultType);

                result =
                {
                    resultType,
                    "(" + ConvertExpression(a, resultType) + " - " + ConvertExpression(b, resultType) + ")"
                };
            }
            else if (_node.type == "Sine")
            {
                ExpressionResult input = BuildLinkExpression(_context, _node.inputA, { ShaderGraphValueType::FLOAT, "TIME" });
                ShaderGraphValueType resultType = input.type;
                if (resultType == ShaderGraphValueType::UNKNOWN)
                    resultType = ShaderGraphValueType::FLOAT;

                result =
                {
                    resultType,
                    "sin(" + ConvertExpression(input, resultType) + ")"
                };
            }
            else if (_node.type == "ColorRamp")
            {
                const auto stops = _node.vec3Value;
                if (!(0.f <= stops.x && stops.x+.0001f <= stops.y && stops.y+.0001f <= stops.z && stops.z <= 1.f))
                    throw std::runtime_error("Color Ramp stops must increase from 0 to 1");
                using T = ShaderGraphValueType;
                auto a = BuildLinkExpression(_context, _node.inputA, {T::VEC4, "vec4(0.0,0.0,0.0,1.0)"});
                auto b = BuildLinkExpression(_context, _node.inputB, {T::VEC4, "vec4(1.0)"});
                auto t = BuildLinkExpression(_context, _node.inputT, {T::FLOAT, "0.5"});
                auto input = ConvertExpression(t, T::FLOAT);
                auto weight = [&](float low, float high) -> std::string {
                    if (_node.floatValue >= .5f)
                        return "smoothstep(" + FormatFloatLiteral(low) + ", " + FormatFloatLiteral(high) + ", " + input + ")";
                    return "clamp(((" + input + ") - " + FormatFloatLiteral(low) + ") / " +
                           FormatFloatLiteral(high - low) + ", 0.0, 1.0)";
                };
                result = {T::VEC4, "mix(mix(" + ConvertExpression(a,T::VEC4) + ", " +
                          FormatVec4Literal(_node.colorValue) + ", " + weight(stops.x,stops.y) + "), " +
                          ConvertExpression(b,T::VEC4) + ", " + weight(stops.y,stops.z) + ")"};
            }
            else if (_node.type == "Lerp")
            {
                ExpressionResult a = BuildLinkExpression(_context, _node.inputA, { ShaderGraphValueType::UNKNOWN, "" });
                ExpressionResult b = BuildLinkExpression(_context, _node.inputB, { ShaderGraphValueType::UNKNOWN, "" });
                ShaderGraphValueType resultType = ResolveArithmeticType(a, b);
                if (a.type == ShaderGraphValueType::UNKNOWN)
                    a = MakeZeroValue(resultType);
                if (b.type == ShaderGraphValueType::UNKNOWN)
                    b = MakeOneValue(resultType);

                ExpressionResult t = BuildLinkExpression(_context, _node.inputT, { ShaderGraphValueType::FLOAT, "0.5" });
                result =
                {
                    resultType,
                    "mix(" + ConvertExpression(a, resultType) + ", " + ConvertExpression(b, resultType) + ", " +
                        ConvertExpression(t, ShaderGraphValueType::FLOAT) + ")"
                };
            }
            else if (_node.type == "Difference")
            {
                ExpressionResult a = BuildLinkExpression(_context, _node.inputA, { ShaderGraphValueType::UNKNOWN, "" });
                ExpressionResult b = BuildLinkExpression(_context, _node.inputB, { ShaderGraphValueType::UNKNOWN, "" });
                ShaderGraphValueType resultType = ResolveArithmeticType(a, b);
                if (a.type == ShaderGraphValueType::UNKNOWN)
                    a = MakeZeroValue(resultType);
                if (b.type == ShaderGraphValueType::UNKNOWN)
                    b = MakeZeroValue(resultType);

                result =
                {
                    resultType,
                    "abs(" + ConvertExpression(a, resultType) + " - " + ConvertExpression(b, resultType) + ")"
                };
            }
            else if (_node.type == "ValueNoise")
            {
                const ExpressionResult uvExpression = BuildLinkExpression(
                    _context,
                    _node.inputUV,
                    { ShaderGraphValueType::VEC2, GetStageUvExpression(_context.stage) });

                result =
                {
                    ShaderGraphValueType::FLOAT,
                    "sgValueNoise(" + ConvertExpression(uvExpression, ShaderGraphValueType::VEC2) + ")"
                };
            }
            else if (_node.type == "VoronoiNoise")
            {
                const ExpressionResult uvExpression = BuildLinkExpression(
                    _context,
                    _node.inputUV,
                    { ShaderGraphValueType::VEC2, GetStageUvExpression(_context.stage) });

                result =
                {
                    ShaderGraphValueType::FLOAT,
                    "sgVoronoiNoise(" + ConvertExpression(uvExpression, ShaderGraphValueType::VEC2) + ")"
                };
            }
            else if (_node.type == "Grayscale")
            {
                const ExpressionResult input = BuildLinkExpression(_context, _node.inputA, { ShaderGraphValueType::FLOAT, "0.0" });
                const std::string scalar = "clamp(" + ConvertExpression(input, ShaderGraphValueType::FLOAT, true) + ", 0.0, 1.0)";

                result =
                {
                    ShaderGraphValueType::VEC4,
                    "vec4(vec3(" + scalar + "), 1.0)"
                };
            }
            else if (_node.type == "Panner")
            {
                const ExpressionResult uvExpression = BuildLinkExpression(
                    _context,
                    _node.inputUV,
                    { ShaderGraphValueType::VEC2, GetStageUvExpression(_context.stage) });
                const ExpressionResult speedExpression = BuildLinkExpression(
                    _context,
                    _node.inputB,
                    { ShaderGraphValueType::VEC2, FormatVec2Literal(_node.speedValue) });

                result =
                {
                    ShaderGraphValueType::VEC2,
                    "(" + ConvertExpression(uvExpression, ShaderGraphValueType::VEC2) + " + " +
                        ConvertExpression(speedExpression, ShaderGraphValueType::VEC2) + " * TIME)"
                };
            }
            else
            {
                result = { ShaderGraphValueType::VEC4, "vec4(1.0, 0.0, 1.0, 1.0)" };
            }

            if (_context.wgsl)
            {
                const auto name = "node" + std::to_string(_context.cache.size());
                _context.statements += "let " + name + " = " + result.expression + ";\n";
                result.expression = name;
            }
            _context.visiting.erase(cacheKey);
            _context.cache[cacheKey] = result;
            return result;
        }

        std::string BuildFragmentShaderSource(
            const ShaderGraphDocument &_document,
            std::vector<TextureUniformInfo> &_outTextureUniforms,
            std::vector<PropertyUniformInfo> &_outPropertyUniforms)
        {
            BuildContext context;
            context.document = &_document;
            context.stage = ShaderGraphBuildStage::Fragment;

            ExpressionResult colorExpression = BuildLinkExpression(
                context,
                _document.outputColor,
                { ShaderGraphValueType::VEC4, "vec4(1.0)" });
            ExpressionResult alphaExpression = BuildLinkExpression(
                context,
                _document.outputAlpha,
                { ShaderGraphValueType::FLOAT, "1.0" });

            _outTextureUniforms = context.textureUniforms;
            _outPropertyUniforms = context.propertyUniforms;

            // Lighting nodes using the mesh normal have the same shadow bias.
            // A linked normal may differ per node and must keep its own sample.
            int lightingNodes = 0;
            bool usesCustomNormal = false;
            for (const auto &node : _document.nodes)
            {
                if (node.type != "ToonLighting" && node.type != "SpecularLighting")
                    continue;
                ++lightingNodes;
                usesCustomNormal |= node.inputA.nodeId > 0;
            }
            const bool shareShadow = lightingNodes > 1 && !usesCustomNormal;

            std::ostringstream shader;
            shader
                << "[OPENGL VERSION]\n\n"
                << "in vec3 fragmentNormal;\n"
                << "in vec2 fragmentUV;\n\n"
                << "in vec3 fragmentWorldPos;\n\n"
                << "in vec3 fragmentLocalPos;\n"
                << "in vec4 fragmentInstanceColor;\n"
                << "uniform vec4 albedoValue;\n"
                << "uniform vec3 ambientLightColor;\n"
                << "uniform float ambientLightIntensity;\n"
                << "uniform float TIME;\n";

            if (context.paintedBase)
                shader << "uniform bool sgBindPaint, textured;\nuniform vec4 tint;\nuniform sampler2D base;\n";

            if (std::any_of(_document.nodes.begin(), _document.nodes.end(), [](const ShaderGraphNode &node) {
                    return node.type == "ProbeReflection";
                }))
                shader << "[CANIS PROBE LIGHTING]\n";

            for (const TextureUniformInfo &uniform : context.textureUniforms)
                shader << "uniform sampler2D " << uniform.uniformName << ";\n";
            for (const PropertyUniformInfo &uniform : context.propertyUniforms)
                WritePropertyUniformDeclaration(shader, uniform);

            shader
                << "\n"
                << "vec3 SRGBToLinear(vec3 value)\n"
                << "{\n"
                << "    return pow(max(value, vec3(0.0)), vec3(2.2));\n"
                << "}\n"
                << "\n";

            if (std::any_of(_document.nodes.begin(), _document.nodes.end(), [](const auto& node) {
                    return node.type == "ScreenUV" || node.type == "SceneColor" || node.type == "SceneDepthDifference";
                }))
                shader << R"GLSL(
uniform sampler2D softSceneDepth;
uniform sampler2D softSceneColor;
uniform bool softDepthAvailable;
uniform bool softColorAvailable;
uniform vec4 softDepthViewport;
uniform mat4 softInverseProjection;
vec2 sgScreenUV() {
    return (gl_FragCoord.xy - softDepthViewport.xy) / max(softDepthViewport.zw, vec2(1.0));
}
float sgEyeDepth(vec2 uv, float depth) {
    vec4 eye = softInverseProjection * vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    return -eye.z / eye.w;
}
float sgSceneDepthDifference() {
    if (!softDepthAvailable) return 10000.0;
    vec2 uv = sgScreenUV();
    return max(0.0, sgEyeDepth(uv, texture(softSceneDepth, uv).r) - sgEyeDepth(uv, gl_FragCoord.z));
}
vec4 sgSceneColor(vec2 uv) {
    if (!softColorAvailable) return vec4(0.8, 0.85, 0.9, 1.0);
    vec2 edge = 0.5 / max(softDepthViewport.zw, vec2(1.0));
    return vec4(texture(softSceneColor, clamp(uv, edge, vec2(1.0) - edge)).rgb, 1.0);
}
)GLSL";

            WriteValueNoiseHelpers(shader);

            shader
                << R"GLSL(
[CANIS DIRECT LIGHTING]
[CANIS SHADOW SAMPLING]
uniform vec3 cameraPosition;
uniform bool useDirectionalLight;
uniform bool useDirectionalShadow;
uniform vec3 directionalLightDirection;
uniform vec3 directionalLightColor;
uniform float directionalLightIntensity;
uniform mat4 directionalLightSpaceMatrix;
uniform sampler2D directionalShadowMap;
uniform int pointLightCount;
uniform vec3 pointLightPositions[CANIS_MAX_POINT_LIGHTS];
uniform vec3 pointLightColors[CANIS_MAX_POINT_LIGHTS];
uniform float pointLightIntensities[CANIS_MAX_POINT_LIGHTS];
uniform float pointLightRanges[CANIS_MAX_POINT_LIGHTS];
float sgSampleShadow(vec3 n, vec3 l) {
    if(!useDirectionalShadow)return 1.0;
    vec4 p=directionalLightSpaceMatrix*vec4(fragmentWorldPos,1.0);
    vec3 q=p.xyz/max(p.w,0.00001)*0.5+0.5;
    float bias=max(0.0008*(1.0-dot(n,l)),0.0006);
    return 1.0-CanisSampleDirectionalShadow(directionalShadowMap,q,bias);
}
)GLSL";
            if (shareShadow)
                shader << "float sgMeshShadow;\nfloat sgShadow(vec3 n, vec3 l) { return sgMeshShadow; }\n";
            else
                shader << "float sgShadow(vec3 n, vec3 l) { return sgSampleShadow(n, l); }\n";
            shader << R"GLSL(
float sgBand(float value,float bands) {
    float steps=max(floor(bands),2.0)-1.0;
    return floor(clamp(value,0.0,1.0)*steps+0.5)/steps;
}
vec3 sgToonLighting(vec3 normal,float bands,float pointSoftness) {
    vec3 n=normalize(normal);
    vec3 light=ambientLightColor*max(ambientLightIntensity,0.0);
    if(useDirectionalLight && CanisDirectLightVisible(directionalLightMode, false)) {
        vec3 l=normalize(-directionalLightDirection);
        light+=directionalLightColor*directionalLightIntensity*sgBand(max(dot(n,l),0.0),bands)*sgShadow(n,l);
    }
    for(int i=0;i<pointLightCount && i<CANIS_MAX_POINT_LIGHTS;++i) {
        vec3 delta=pointLightPositions[i]-fragmentWorldPos;
        float d=length(delta);
        float falloff=max(1.0-d/max(pointLightRanges[i],0.001),0.0);
        if(falloff<=0.0)continue;
        float lambert=max(dot(n,delta/max(d,0.001)),0.0);
        float diffuse=mix(sgBand(lambert,bands),lambert,clamp(pointSoftness,0.0,1.0));
        light+=pointLightColors[i]*pointLightIntensities[i]*falloff*falloff*diffuse*CanisLightAttenuation(i,delta,false);
    }
    return light;
}
vec3 sgToonLighting(vec3 normal,float bands) {
    return sgToonLighting(normal,bands,0.0);
}
)GLSL";

            if (std::any_of(_document.nodes.begin(), _document.nodes.end(), [](const ShaderGraphNode &node) {
                    return node.type == "SpecularLighting";
                }))
                shader << R"GLSL(
float sgSpecularTerm(vec3 n, vec3 viewDir, vec3 lightDir, float power) {
    vec3 halfway = viewDir + lightDir;
    halfway *= inversesqrt(max(dot(halfway, halfway), 0.000001));
    float facingLight = max(dot(n, lightDir), 0.0);
    return pow(max(dot(n, halfway), 0.0), power) * facingLight;
}
vec3 sgSpecularLighting(vec3 normal, float power) {
    vec3 n = normalize(normal);
    vec3 viewDir = normalize(cameraPosition - fragmentWorldPos);
    power = clamp(power, 1.0, 256.0);
    vec3 highlight = vec3(0.0);
    if (useDirectionalLight && CanisDirectLightVisible(directionalLightMode, false)) {
        vec3 l = normalize(-directionalLightDirection);
        highlight += directionalLightColor * directionalLightIntensity *
            sgSpecularTerm(n, viewDir, l, power) * sgShadow(n, l);
    }
    for (int i = 0; i < pointLightCount && i < CANIS_MAX_POINT_LIGHTS; ++i) {
        vec3 delta = pointLightPositions[i] - fragmentWorldPos;
        float distanceToLight = length(delta);
        float falloff = max(1.0 - distanceToLight / max(pointLightRanges[i], 0.001), 0.0);
        if (falloff <= 0.0)
            continue;
        vec3 l = delta / max(distanceToLight, 0.001);
        highlight += pointLightColors[i] * pointLightIntensities[i] * falloff * falloff *
            sgSpecularTerm(n, viewDir, l, power) * CanisLightAttenuation(i, delta, false);
    }
    return highlight;
}
)GLSL";

            shader
                << "\n"
                << "out vec4 color;\n\n"
                << "void main()\n"
                << "{\n"
                << "    vec3 ambientLightLinear = clamp(ambientLightColor, vec3(0.0), vec3(1.0)) * max(ambientLightIntensity, 0.0);\n";
            if (shareShadow)
                shader << "    sgMeshShadow = 1.0;\n"
                       << "    if (useDirectionalLight && CanisDirectLightVisible(directionalLightMode, false))\n"
                       << "        sgMeshShadow = sgSampleShadow(normalize(normalize(fragmentNormal)), normalize(-directionalLightDirection));\n";
            shader
                << "    vec4 sgSurfaceColor = " << ConvertExpression(colorExpression, ShaderGraphValueType::VEC4) << ";\n"
                << "    sgSurfaceColor *= albedoValue * fragmentInstanceColor;\n"
                << "    float sgSurfaceAlpha = clamp(" << ConvertExpression(alphaExpression, ShaderGraphValueType::FLOAT, true) << ", 0.0, 1.0);\n"
                << "    color = vec4(sgSurfaceColor.rgb, clamp(sgSurfaceColor.a * sgSurfaceAlpha, 0.0, 1.0));\n"
                << "}\n";

            return shader.str();
        }

        void RemoveGeneratedTextureUniforms(YAML::Node &_uniformsNode)
        {
            if (!_uniformsNode || !_uniformsNode.IsMap())
                return;

            std::vector<std::string> keysToRemove = {};
            for (const auto &entry : _uniformsNode)
            {
                const std::string key = entry.first.as<std::string>("");
                if (key.rfind("sg_texture_", 0) == 0)
                    keysToRemove.push_back(key);
            }

            for (const std::string &key : keysToRemove)
                _uniformsNode.remove(key);
        }

        void RemoveStaleGeneratedPropertyUniforms(YAML::Node &_uniformsNode, const std::unordered_set<std::string> &_activeUniformNames)
        {
            if (!_uniformsNode || !_uniformsNode.IsMap())
                return;

            std::vector<std::string> keysToRemove = {};
            for (const auto &entry : _uniformsNode)
            {
                const std::string key = entry.first.as<std::string>("");
                if (key.rfind("sgp_", 0) == 0 && !_activeUniformNames.contains(key))
                    keysToRemove.push_back(key);
            }

            for (const std::string &key : keysToRemove)
                _uniformsNode.remove(key);
        }

        YAML::Node MakeAssetPathRefNode(const std::string &_path)
        {
            YAML::Node node(YAML::NodeType::Map);
            node["path"] = _path;
            return node;
        }

        YAML::Node MakePropertyDefaultValueNode(const ShaderGraphProperty &_property)
        {
            switch (_property.type)
            {
                case ShaderGraphPropertyType::FLOAT:
                    return YAML::Node(_property.floatValue);
                case ShaderGraphPropertyType::VEC2:
                    return YAML::Node(_property.vec2Value);
                case ShaderGraphPropertyType::VEC3:
                    return YAML::Node(_property.vec3Value);
                case ShaderGraphPropertyType::VEC4:
                    return YAML::Node(_property.vec4Value);
                case ShaderGraphPropertyType::COLOR:
                    return YAML::Node(_property.colorValue);
                case ShaderGraphPropertyType::TEXTURE:
                    return MakeAssetPathRefNode(_property.texturePath);
            }

            return YAML::Node();
        }

        YAML::Node MakePropertyUniformNode(const ShaderGraphProperty &_property, const YAML::Node &_existingNode)
        {
            YAML::Node uniformNode(YAML::NodeType::Map);
            const std::string materialType = GetShaderGraphPropertyTypeMaterialName(_property.type);
            uniformNode["type"] = materialType;

            bool keepExistingValue = false;
            if (_existingNode && _existingNode.IsMap())
            {
                const std::string existingType = _existingNode["type"].as<std::string>("");
                keepExistingValue = _property.exposed && existingType == materialType && _existingNode["value"];
            }

            uniformNode["value"] = keepExistingValue ? _existingNode["value"] : MakePropertyDefaultValueNode(_property);
            return uniformNode;
        }
    }

    ShaderGraphDocument MakeDefaultShaderGraphDocument()
    {
        ShaderGraphDocument document;
        document.nextNodeId = 2;
        document.nextPropertyId = 1;
        document.nodes.push_back(CreateShaderGraphNode("Color", 1, Vector2(48.0f, 48.0f)));
        document.outputColor = ShaderGraphLink{ .nodeId = 1, .slot = "color" };
        document.outputAlpha = ShaderGraphLink{ .nodeId = 1, .slot = "color" };
        return document;
    }

    ShaderGraphNode CreateShaderGraphNode(const std::string &_type, int _id, const Vector2 &_position)
    {
        ShaderGraphNode node;
        node.id = _id;
        node.type = _type;
        node.position = _position;
        if(_type=="ToonLighting" || _type=="Posterize" || _type=="Fresnel")node.floatValue=3.0f;
        if (_type == "SpecularLighting") node.floatValue = 24.0f;
        if (_type == "ProbeReflection") node.floatValue = 0.2f;
        if (_type == "ColorRamp") {
            node.vec3Value = Vector3(0.f,.5f,1.f);
            node.colorValue = Color(.5f,.5f,.5f,1.f);
        }

        if (_type == "Float")
        {
            node.floatValue = 1.0f;
        }
        else if (_type == "Vector2")
        {
            node.vec2Value = Vector2(1.0f);
        }
        else if (_type == "Vector3")
        {
            node.vec3Value = Vector3(1.0f);
        }
        else if (_type == "Vector4")
        {
            node.vec4Value = Vector4(1.0f);
        }
        else if (_type == "Color")
        {
            node.colorValue = Color(1.0f);
        }
        else if (_type == "Panner")
        {
            node.speedValue = Vector2(0.25f, 0.0f);
        }
        else if (_type == "Property")
        {
            node.propertyType = ShaderGraphPropertyType::FLOAT;
        }
        else if (_type == "StickyNote")
        {
            node.title = "Note";
            node.text = "Add a short explanation for this part of the graph.";
        }
        else if (_type == "Preview")
        {
            node.title = "Preview";
            node.previewExpanded = true;
            node.previewMesh = "sphere";
        }
        else if (_type == "Position")
        {
            node.title = "Position";
        }
        else if (_type == "Normal")
        {
            node.title = "Normal";
        }
        else if (_type == "AmbientLight")
        {
            node.title = "Ambient Light";
        }

        return node;
    }

    ShaderGraphProperty CreateShaderGraphProperty(ShaderGraphPropertyType _type, int _id, const std::string &_name)
    {
        ShaderGraphProperty property;
        property.id = _id;
        property.type = _type;
        property.name = _name.empty() ? std::string(GetShaderGraphPropertyTypeDisplayName(_type)) : _name;

        if (_type == ShaderGraphPropertyType::COLOR)
            property.colorValue = Color(1.0f);
        else if (_type == ShaderGraphPropertyType::TEXTURE)
            property.texturePath.clear();

        return property;
    }

    bool LoadShaderGraphDocument(const std::string &_path, ShaderGraphDocument &_document)
    {
        if (!std::filesystem::exists(_path))
            return false;

        YAML::Node root = YAML::LoadFile(_path);
        if (!root || !root.IsMap())
            return false;

        ShaderGraphDocument document = MakeDefaultShaderGraphDocument();
        document.nodes.clear();
        document.nextNodeId = std::max(root["nextNodeId"].as<int>(1), 1);
        document.nextPropertyId = std::max(root["nextPropertyId"].as<int>(1), 1);
        document.outputColor = DecodeLink(root["outputColor"]);
        document.outputAlpha = DecodeLink(root["outputAlpha"]);
        document.vertexPosition = DecodeLink(root["vertexPosition"]);
        document.vertexNormal = DecodeLink(root["vertexNormal"]);

        YAML::Node propertiesNode = root["properties"];
        if (propertiesNode && propertiesNode.IsSequence())
        {
            for (const YAML::Node &propertyEntry : propertiesNode)
            {
                if (!propertyEntry || !propertyEntry.IsMap())
                    continue;

                ShaderGraphProperty property;
                property.id = propertyEntry["id"].as<int>(document.nextPropertyId);
                property.category = propertyEntry["category"].as<std::string>(property.category);
                property.tooltip = propertyEntry["tooltip"].as<std::string>(property.tooltip);
                property.exposed = propertyEntry["exposed"].as<bool>(property.exposed);
                property.ranged = propertyEntry["ranged"].as<bool>(property.ranged);
                property.hdr = propertyEntry["hdr"].as<bool>(property.hdr);
                property.minimum = propertyEntry["minimum"].as<float>(property.minimum);
                property.maximum = propertyEntry["maximum"].as<float>(property.maximum);
                property.name = propertyEntry["name"].as<std::string>("Property");
                property.type = StringToPropertyType(propertyEntry["type"].as<std::string>("float"));
                property.floatValue = propertyEntry["floatValue"].as<float>(1.0f);
                property.vec2Value = propertyEntry["vec2Value"].as<Vector2>(Vector2(1.0f));
                property.vec3Value = propertyEntry["vec3Value"].as<Vector3>(Vector3(1.0f));
                property.vec4Value = propertyEntry["vec4Value"].as<Vector4>(Vector4(1.0f));
                property.colorValue = propertyEntry["colorValue"].as<Color>(Color(1.0f));
                property.texturePath = propertyEntry["texturePath"].as<std::string>("");
                document.properties.push_back(property);
                document.nextPropertyId = std::max(document.nextPropertyId, property.id + 1);
            }
        }

        YAML::Node nodesNode = root["nodes"];
        if (nodesNode && nodesNode.IsSequence())
        {
            for (const YAML::Node &nodeEntry : nodesNode)
            {
                if (!nodeEntry || !nodeEntry.IsMap())
                    continue;

                ShaderGraphNode node = CreateShaderGraphNode(nodeEntry["type"].as<std::string>("Color"), 0, {});
                node.id = nodeEntry["id"].as<int>(document.nextNodeId);
                node.type = nodeEntry["type"].as<std::string>("Color");
                node.position = nodeEntry["position"].as<Vector2>(Vector2(0.0f));
                node.floatValue = nodeEntry["floatValue"].as<float>(1.0f);
                node.vec2Value = nodeEntry["vec2Value"].as<Vector2>(Vector2(1.0f));
                node.vec3Value = nodeEntry["vec3Value"].as<Vector3>(node.vec3Value);
                node.vec4Value = nodeEntry["vec4Value"].as<Vector4>(Vector4(1.0f));
                node.colorValue = nodeEntry["colorValue"].as<Color>(node.colorValue);
                node.speedValue = nodeEntry["speedValue"].as<Vector2>(Vector2(0.25f, 0.0f));
                node.texturePath = nodeEntry["texturePath"].as<std::string>("");
                node.propertyId = nodeEntry["propertyId"].as<int>(-1);
                node.propertyType = StringToPropertyType(nodeEntry["propertyType"].as<std::string>("float"));
                node.title = nodeEntry["title"].as<std::string>("");
                node.text = nodeEntry["text"].as<std::string>("");
                node.previewMesh = nodeEntry["previewMesh"].as<std::string>("sphere");
                if (node.type == "Subgraph")
                {
                    node.subgraphPath = nodeEntry["subgraphPath"].as<std::string>("");
                    auto ports = nodeEntry["subgraphInputs"];
                    if (ports && ports.IsSequence())
                        for (size_t i = 0; i < std::min(ports.size(), node.subgraphInputs.size()); ++i)
                            node.subgraphInputs[i] = ports[i].as<int>(-1);
                }
                node.previewExpanded = nodeEntry["previewExpanded"].as<bool>(node.type == "Preview");
                node.group = nodeEntry["group"].as<std::string>(node.group);
                node.groupColor = nodeEntry["groupColor"].as<Vector3>(node.groupColor);
                node.previewModelPath = nodeEntry["previewModelPath"].as<std::string>("");
                node.inputA = DecodeLink(nodeEntry["inputA"]);
                node.inputB = DecodeLink(nodeEntry["inputB"]);
                node.inputT = DecodeLink(nodeEntry["inputT"]);
                node.inputUV = DecodeLink(nodeEntry["inputUV"]);
                document.nodes.push_back(node);
                document.nextNodeId = std::max(document.nextNodeId, node.id + 1);
            }
        }

        if (!nodesNode || !nodesNode.IsSequence()) return false;

        _document = document;
        return true;
    }

    bool SaveShaderGraphDocument(const std::string &_path, const ShaderGraphDocument &_document)
    {
        YAML::Node root(YAML::NodeType::Map);
        root["nextNodeId"] = std::max(_document.nextNodeId, 1);
        root["nextPropertyId"] = std::max(_document.nextPropertyId, 1);
        root["outputColor"] = EncodeLink(_document.outputColor);
        root["outputAlpha"] = EncodeLink(_document.outputAlpha);
        root["vertexPosition"] = EncodeLink(_document.vertexPosition);
        root["vertexNormal"] = EncodeLink(_document.vertexNormal);

        YAML::Node propertiesNode(YAML::NodeType::Sequence);
        for (const ShaderGraphProperty &property : _document.properties)
        {
            YAML::Node propertyEntry(YAML::NodeType::Map);
            propertyEntry["id"] = property.id;
            propertyEntry["category"] = property.category;
            propertyEntry["tooltip"] = property.tooltip;
            propertyEntry["exposed"] = property.exposed;
            propertyEntry["ranged"] = property.ranged;
            propertyEntry["hdr"] = property.hdr;
            propertyEntry["minimum"] = property.minimum;
            propertyEntry["maximum"] = property.maximum;
            propertyEntry["name"] = property.name;
            propertyEntry["type"] = PropertyTypeToString(property.type);
            propertyEntry["floatValue"] = property.floatValue;
            propertyEntry["vec2Value"] = property.vec2Value;
            propertyEntry["vec3Value"] = property.vec3Value;
            propertyEntry["vec4Value"] = property.vec4Value;
            propertyEntry["colorValue"] = property.colorValue;
            propertyEntry["texturePath"] = property.texturePath;
            propertiesNode.push_back(propertyEntry);
        }
        root["properties"] = propertiesNode;

        YAML::Node nodesNode(YAML::NodeType::Sequence);
        for (const ShaderGraphNode &node : _document.nodes)
        {
            YAML::Node nodeEntry(YAML::NodeType::Map);
            nodeEntry["id"] = node.id;
            nodeEntry["type"] = node.type;
            nodeEntry["position"] = node.position;
            nodeEntry["floatValue"] = node.floatValue;
            nodeEntry["vec2Value"] = node.vec2Value;
            nodeEntry["vec3Value"] = node.vec3Value;
            nodeEntry["vec4Value"] = node.vec4Value;
            nodeEntry["colorValue"] = node.colorValue;
            nodeEntry["speedValue"] = node.speedValue;
            nodeEntry["texturePath"] = node.texturePath;
            nodeEntry["propertyId"] = node.propertyId;
            nodeEntry["propertyType"] = PropertyTypeToString(node.propertyType);
            nodeEntry["title"] = node.title;
            nodeEntry["text"] = node.text;
            nodeEntry["previewMesh"] = node.previewMesh;
            if (node.type == "Subgraph")
            {
                nodeEntry["subgraphPath"] = node.subgraphPath;
                for (int id : node.subgraphInputs) nodeEntry["subgraphInputs"].push_back(id);
            }
            nodeEntry["previewExpanded"] = node.previewExpanded;
            nodeEntry["group"] = node.group;
            nodeEntry["groupColor"] = node.groupColor;
            nodeEntry["previewModelPath"] = node.previewModelPath;
            nodeEntry["inputA"] = EncodeLink(node.inputA);
            nodeEntry["inputB"] = EncodeLink(node.inputB);
            nodeEntry["inputT"] = EncodeLink(node.inputT);
            nodeEntry["inputUV"] = EncodeLink(node.inputUV);
            nodesNode.push_back(nodeEntry);
        }

        root["nodes"] = nodesNode;

        std::error_code ec;
        std::filesystem::path path(_path);
        if (!path.parent_path().empty())
            std::filesystem::create_directories(path.parent_path(), ec);

        std::ofstream output(_path);
        if (!output.is_open())
            return false;

        output << root;
        output.close();
        return !output.fail();
    }

#ifdef CANIS_WEBGPU_PREVIEW
#include "ShaderGraphWebGPU.inl"
#endif

    YAML::Node ResolveShaderGraphMaterial(const YAML::Node &material)
    {
        ShaderGraphDocument document;
        return ResolveGraphInspector(material, document);
    }

    YAML::Node ResolveGraphInspector(const YAML::Node &material, ShaderGraphDocument &document)
    {
        auto root=YAML::Clone(material);
        auto ref=root["shader"];
        if(!ref)return root;
        std::string path=ref.IsScalar()?ref.as<std::string>():ref["path"].as<std::string>("");
        if(ref.IsMap() && ref["uuid"]) {
            auto resolved=AssetManager::GetPath(UUID(ref["uuid"].as<uint64_t>(0)));
            if(!resolved.empty() && resolved!="Path was not found in AssetLibrary")path=resolved;
        }
        if(std::filesystem::path(path).extension()!=".shadergraph")return root;
        if(!LoadShaderGraphDocument(path,document))return root;
        for(const auto& property:document.properties) {
            auto name=GetShaderGraphPropertyUniformName(property);
            root["uniforms"][name]=MakePropertyUniformNode(property,root["uniforms"][name]);
        }
        std::vector<TextureUniformInfo> textures;std::vector<PropertyUniformInfo> properties;
        std::vector<TextureUniformInfo> fragmentTextures;
        try
        {
            ShaderGraphDocument storage;
            const auto &resolved = GraphLinks::resolve(document, storage);
            BuildVertexShaderSource(resolved,textures,properties);
            BuildFragmentShaderSource(resolved,fragmentTextures,properties);
        }
        catch (const std::exception &e)
        {
            Debug::Warning("%s",e.what());
            return root;
        }
        AppendTextureUniforms(textures,fragmentTextures);
        for(const auto& texture:textures) {
            root["uniforms"][texture.uniformName]["type"]="texture";
            root["uniforms"][texture.uniformName]["value"]["path"]=texture.texturePath;
        }
        return root;
    }

    void BuildShaderGraphSources(const ShaderGraphDocument &document, std::string &vertex, std::string &fragment)
    {
        std::vector<TextureUniformInfo> textures;
        std::vector<PropertyUniformInfo> properties;
        ShaderGraphDocument storage;
        const auto &resolved = GraphLinks::resolve(document, storage);
        vertex=BuildVertexShaderSource(resolved,textures,properties);
        textures.clear();properties.clear();
        fragment=BuildFragmentShaderSource(resolved,textures,properties);
    }

    bool CacheShaderGraphSources(const std::string &path, const std::string &vertex, const std::string &fragment) try
    {
        (void)AssetManager::GetMetaFile(path);
        auto metadata=YAML::LoadFile(path+".meta");
        auto cached=metadata["ShaderGraph"];
        if(cached && cached["generatorVersion"].as<int>(0)==1 &&
            cached["vertexSource"].as<std::string>("")==vertex && cached["fragmentSource"].as<std::string>("")==fragment)return true;
        metadata["ShaderGraph"]["generatorVersion"]=1;
        metadata["ShaderGraph"]["vertexSource"]=vertex;
        metadata["ShaderGraph"]["fragmentSource"]=fragment;
        return WriteTextFile(path+".meta",YAML::Dump(metadata));
    } catch(const std::exception&) { return false; }

    PreparedGraph PrepareGraphSources(const std::string &_graphPath, const ShaderGraphDocument &_document)
    {
        const auto start = std::chrono::steady_clock::now();
        std::vector<TextureUniformInfo> vertexTextureUniforms = {};
        std::vector<PropertyUniformInfo> vertexPropertyUniforms = {};
        std::vector<TextureUniformInfo> fragmentTextureUniforms = {};
        std::vector<PropertyUniformInfo> fragmentPropertyUniforms = {};
        std::vector<TextureUniformInfo> textureUniforms = {};
        std::vector<PropertyUniformInfo> propertyUniforms = {};
        const std::string materialPath = GetShaderGraphGeneratedMaterialPath(_graphPath);

        ShaderGraphDocument storage;
        const auto &resolved = GraphLinks::resolve(_document, storage);
        std::string vertexSource = BuildVertexShaderSource(resolved, vertexTextureUniforms, vertexPropertyUniforms);
        std::string fragmentSource = BuildFragmentShaderSource(resolved, fragmentTextureUniforms, fragmentPropertyUniforms);
        AppendTextureUniforms(textureUniforms, vertexTextureUniforms);
        AppendTextureUniforms(textureUniforms, fragmentTextureUniforms);
        AppendPropertyUniforms(propertyUniforms, vertexPropertyUniforms);
        AppendPropertyUniforms(propertyUniforms, fragmentPropertyUniforms);

        PreparedGraph result;
        result.vertex = std::move(vertexSource);
        result.fragment = std::move(fragmentSource);
        result.publish = [_graphPath, materialPath, textureUniforms = std::move(textureUniforms),
                          propertyUniforms = std::move(propertyUniforms)](const std::string &vertexSource,
                          const std::string &fragmentSource, std::string *_errorMessage) {
            // Generated sources are derived metadata, never independent authored shader assets.
            if(!CacheShaderGraphSources(_graphPath,vertexSource,fragmentSource)) {
                if(_errorMessage)*_errorMessage="Failed to write shader graph metadata.";
                return false;
            }

            YAML::Node materialRoot(YAML::NodeType::Map);
            if (std::filesystem::exists(materialPath))
            {
                YAML::Node loaded = YAML::LoadFile(materialPath);
                if (loaded && loaded.IsMap())
                    materialRoot = loaded;
            }

            YAML::Node shaderNode(YAML::NodeType::Map);
            shaderNode["path"] = _graphPath;
            materialRoot["shader"] = shaderNode;

            if (!materialRoot["color"])
                materialRoot["color"] = Color(1.0f);
            if (!materialRoot["backFaceCulling"])
                materialRoot["backFaceCulling"] = true;

            YAML::Node uniformsNode = materialRoot["uniforms"];
            if (!uniformsNode || !uniformsNode.IsMap())
                uniformsNode = YAML::Node(YAML::NodeType::Map);

            RemoveGeneratedTextureUniforms(uniformsNode);

            std::unordered_set<std::string> activePropertyUniformNames = {};
            for (const PropertyUniformInfo &uniform : propertyUniforms)
                activePropertyUniformNames.insert(uniform.uniformName);
            RemoveStaleGeneratedPropertyUniforms(uniformsNode, activePropertyUniformNames);

            for (const TextureUniformInfo &uniform : textureUniforms)
            {
                YAML::Node uniformNode(YAML::NodeType::Map);
                uniformNode["type"] = "texture";

                YAML::Node valueNode(YAML::NodeType::Map);
                valueNode["path"] = uniform.texturePath;
                uniformNode["value"] = valueNode;
                uniformsNode[uniform.uniformName] = uniformNode;
            }

            for (const PropertyUniformInfo &uniform : propertyUniforms)
            {
                const YAML::Node existingUniform = uniformsNode[uniform.uniformName];
                // Unset values inherit graph defaults on load; only authored overrides persist.
                if(existingUniform)
                    uniformsNode[uniform.uniformName] = MakePropertyUniformNode(uniform.property, existingUniform);
            }

            if (uniformsNode.size() > 0u)
                materialRoot["uniforms"] = uniformsNode;
            else
                materialRoot.remove("uniforms");

            std::ofstream materialFile(materialPath);
            if (!materialFile.is_open())
            {
                if (_errorMessage != nullptr)
                    *_errorMessage = "Failed to write generated companion material.";
                return false;
            }

            materialFile << materialRoot;

            if (_errorMessage != nullptr)
                _errorMessage->clear();
            return true;
        };
        result.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return result;
    }

    bool GenerateShaderGraphAssets(const std::string &_graphPath, const ShaderGraphDocument &_document, std::string *_errorMessage) try
    {
        auto prepared = PrepareGraphSources(_graphPath, _document);
        return prepared.publish(prepared.vertex, prepared.fragment, _errorMessage);
    }
    catch(const std::exception& error) {
        if(_errorMessage)*_errorMessage=error.what();
        return false;
    }

    std::string GetShaderGraphGeneratedVertexPath(const std::string &_graphPath)
    {
        return GetGeneratedBasePath(_graphPath) + ".vs";
    }

    std::string GetShaderGraphGeneratedFragmentPath(const std::string &_graphPath)
    {
        return GetGeneratedBasePath(_graphPath) + ".fs";
    }

    std::string GetShaderGraphGeneratedMaterialPath(const std::string &_graphPath)
    {
        return GetGeneratedBasePath(_graphPath) + ".material";
    }

    const char *GetShaderGraphNodeDisplayName(const std::string &_type)
    {
        if (_type == "Dot") return "Dot Product";
        if (_type == "ObjectToWorldPosition") return "Object To World Position";
        if (_type == "LocalPosition") return "Local Position";
        if (_type == "ScreenUV") return "Screen UV";
        if (_type == "SceneColor") return "Scene Color";
        if (_type == "SceneDepthDifference") return "Scene Depth Difference";
        if (_type == "Length") return "Length";
        if (_type == "Power") return "Power";
        if (_type == "Smoothstep") return "Smoothstep";
        if (_type == "SplitXYZ") return "Split XYZ";
        if (_type == "Saturate") return "Saturate";
        if (_type == "OneMinus") return "One Minus";
        if (_type == "Divide") return "Divide";
        if (_type == "Step") return "Step";
        if (_type == "ToonLighting") return "Toon Lighting";
        if (_type == "SpecularLighting") return "Specular Lighting";
        if (_type == "ProbeReflection") return "Probe Reflection";
        if (_type == "Posterize") return "Posterize";
        if (_type == "Fresnel") return "Fresnel";
        if (_type == "Float") return "Float";
        if (_type == "Vector2") return "Vector2";
        if (_type == "Vector3") return "Vector3";
        if (_type == "Vector4") return "Vector4";
        if (_type == "Color") return "Color";
        if (_type == "UV") return "UV";
        if (_type == "Time") return "Time";
        if (_type == "Position") return "Position";
        if (_type == "Normal") return "Normal";
        if (_type == "AmbientLight") return "Ambient Light";
        if (_type == "Texture2D") return "Texture2D";
        if (_type == "PaintedBase") return "Painted Base";
        if (_type == "Add") return "Add";
        if (_type == "Multiply") return "Multiply";
        if (_type == "Subtract") return "Subtract";
        if (_type == "Sine") return "Sine";
        if (_type == "Lerp") return "Lerp";
        if (_type == "ColorRamp") return "Color Ramp";
        if (_type == "Difference") return "Difference";
        if (_type == "ValueNoise") return "Value Noise";
        if (_type == "VoronoiNoise") return "Voronoi Noise";
        if (_type == "Grayscale") return "Grayscale";
        if (_type == "Panner") return "Panner";
        if (_type == "Property") return "Property";
        if (_type == "StickyNote") return "Sticky Note";
        if (_type == "Subgraph") return "Subgraph";
        if (_type == "Reroute") return "Reroute";
        if (_type == "Preview") return "Preview";
        return "Node";
    }

    const char *GetShaderGraphPropertyTypeDisplayName(ShaderGraphPropertyType _type)
    {
        switch (_type)
        {
            case ShaderGraphPropertyType::FLOAT: return "Float";
            case ShaderGraphPropertyType::VEC2: return "Vector2";
            case ShaderGraphPropertyType::VEC3: return "Vector3";
            case ShaderGraphPropertyType::VEC4: return "Vector4";
            case ShaderGraphPropertyType::COLOR: return "Color";
            case ShaderGraphPropertyType::TEXTURE: return "Texture2D";
            default: return "Float";
        }
    }

    const char *GetShaderGraphPropertyTypeMaterialName(ShaderGraphPropertyType _type)
    {
        return PropertyTypeToString(_type);
    }

    ShaderGraphValueType GetShaderGraphValueType(ShaderGraphPropertyType _type)
    {
        switch (_type)
        {
            case ShaderGraphPropertyType::FLOAT: return ShaderGraphValueType::FLOAT;
            case ShaderGraphPropertyType::VEC2: return ShaderGraphValueType::VEC2;
            case ShaderGraphPropertyType::VEC3: return ShaderGraphValueType::VEC3;
            case ShaderGraphPropertyType::VEC4:
            case ShaderGraphPropertyType::COLOR:
            case ShaderGraphPropertyType::TEXTURE:
                return ShaderGraphValueType::VEC4;
            default: return ShaderGraphValueType::FLOAT;
        }
    }

    std::string GetShaderGraphPropertyUniformName(const ShaderGraphProperty &_property)
    {
        return "sgp_" + SanitizeUniformIdentifier(_property.name) + "_" + std::to_string(std::max(_property.id, 0));
    }

    std::vector<ShaderGraphPinInfo> GetShaderGraphNodeInputPins(const ShaderGraphNode &_node)
    {
        if (_node.type == "Subgraph")
        {
            std::vector<ShaderGraphPinInfo> pins;
            constexpr const char *names[] = {"a","b","c","d"};
            for (size_t i=0; i<4 && _node.subgraphInputs[i]>=0; ++i)
                pins.push_back({names[i], ShaderGraphValueType::UNKNOWN});
            return pins;
        }
        if (_node.type == "ObjectToWorldPosition") return {{"input", ShaderGraphValueType::VEC3}};
        if (_node.type == "Dot") return {{"a", ShaderGraphValueType::UNKNOWN}, {"b", ShaderGraphValueType::UNKNOWN}};
        if (_node.type == "SceneColor") return {{"uv", ShaderGraphValueType::VEC2}};
        if (_node.type == "Power") return {{"a", ShaderGraphValueType::FLOAT}, {"b", ShaderGraphValueType::FLOAT}};
        if (_node.type == "Smoothstep") return {{"a", ShaderGraphValueType::FLOAT}, {"b", ShaderGraphValueType::FLOAT}, {"t", ShaderGraphValueType::FLOAT}};
        if (_node.type == "SplitXYZ") return {{"input", ShaderGraphValueType::VEC3}};
        if (_node.type == "Length" || _node.type == "Saturate" || _node.type == "OneMinus" || _node.type == "Reroute")
            return {{"input", ShaderGraphValueType::UNKNOWN}};
        if (_node.type == "Divide" || _node.type == "Step")
            return {{"a", ShaderGraphValueType::UNKNOWN}, {"b", ShaderGraphValueType::UNKNOWN}};
        if(_node.type=="ToonLighting")
            return {{"a",ShaderGraphValueType::VEC3},{"b",ShaderGraphValueType::FLOAT},{"pointSoftness",ShaderGraphValueType::FLOAT}};
        if (_node.type == "Fresnel" || _node.type == "SpecularLighting")
            return {{"a",ShaderGraphValueType::VEC3},{"b",ShaderGraphValueType::FLOAT}};
        if (_node.type == "ProbeReflection")
            return {{"a", ShaderGraphValueType::VEC3}, {"b", ShaderGraphValueType::FLOAT}, {"t", ShaderGraphValueType::FLOAT}};
        if(_node.type=="Posterize")
            return {{"a",ShaderGraphValueType::UNKNOWN},{"b",ShaderGraphValueType::FLOAT}};
        if (_node.type == "Property" && _node.propertyType == ShaderGraphPropertyType::TEXTURE)
            return { ShaderGraphPinInfo{ .name = "uv", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "Texture2D")
            return { ShaderGraphPinInfo{ .name = "uv", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "Add" || _node.type == "Multiply" || _node.type == "Subtract" || _node.type == "Difference")
            return { ShaderGraphPinInfo{ .name = "a", .type = ShaderGraphValueType::UNKNOWN }, ShaderGraphPinInfo{ .name = "b", .type = ShaderGraphValueType::UNKNOWN } };
        if (_node.type == "Sine")
            return { ShaderGraphPinInfo{ .name = "input", .type = ShaderGraphValueType::UNKNOWN } };
        if (_node.type == "ValueNoise")
            return { ShaderGraphPinInfo{ .name = "uv", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "VoronoiNoise")
            return { ShaderGraphPinInfo{ .name = "uv", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "Grayscale")
            return { ShaderGraphPinInfo{ .name = "input", .type = ShaderGraphValueType::UNKNOWN } };
        if (_node.type == "ColorRamp")
            return {{"a",ShaderGraphValueType::VEC4}, {"b",ShaderGraphValueType::VEC4}, {"t",ShaderGraphValueType::FLOAT}};
        if (_node.type == "Lerp")
            return {
                ShaderGraphPinInfo{ .name = "a", .type = ShaderGraphValueType::UNKNOWN },
                ShaderGraphPinInfo{ .name = "b", .type = ShaderGraphValueType::UNKNOWN },
                ShaderGraphPinInfo{ .name = "t", .type = ShaderGraphValueType::FLOAT }
            };
        if (_node.type == "Panner")
            return { ShaderGraphPinInfo{ .name = "uv", .type = ShaderGraphValueType::VEC2 }, ShaderGraphPinInfo{ .name = "speed", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "Preview")
            return { ShaderGraphPinInfo{ .name = "input", .type = ShaderGraphValueType::UNKNOWN } };

        return {};
    }

    std::vector<ShaderGraphPinInfo> GetShaderGraphNodeOutputPins(const ShaderGraphNode &_node)
    {
        if (_node.type == "Dot") return {{"value", ShaderGraphValueType::FLOAT}};
        if (_node.type == "ObjectToWorldPosition") return {{"value", ShaderGraphValueType::VEC3}};
        if (_node.type == "LocalPosition") return {{"position", ShaderGraphValueType::VEC3}};
        if (_node.type == "ScreenUV") return {{"uv", ShaderGraphValueType::VEC2}};
        if (_node.type == "SceneColor") return {{"color", ShaderGraphValueType::VEC4}};
        if (_node.type == "SplitXYZ") return {{"x", ShaderGraphValueType::FLOAT}, {"y", ShaderGraphValueType::FLOAT}, {"z", ShaderGraphValueType::FLOAT}};
        if (_node.type == "Power" || _node.type == "Smoothstep" || _node.type == "SceneDepthDifference" || _node.type == "Length") return {{"value", ShaderGraphValueType::FLOAT}};
        if(_node.type=="ToonLighting")return {{"value",ShaderGraphValueType::VEC3}};
        if(_node.type=="Fresnel")return {{"value",ShaderGraphValueType::FLOAT}};
        if (_node.type == "SpecularLighting" || _node.type == "ProbeReflection")
            return {{"color", ShaderGraphValueType::VEC4}};
        if (_node.type == "Property")
        {
            if (_node.propertyType == ShaderGraphPropertyType::TEXTURE)
                return { ShaderGraphPinInfo{ .name = "color", .type = ShaderGraphValueType::VEC4 } };
            if (_node.propertyType == ShaderGraphPropertyType::COLOR)
                return { ShaderGraphPinInfo{ .name = "color", .type = ShaderGraphValueType::VEC4 } };
            return { ShaderGraphPinInfo{ .name = "value", .type = GetShaderGraphValueType(_node.propertyType) } };
        }
        if (_node.type == "Float")
            return { ShaderGraphPinInfo{ .name = "value", .type = ShaderGraphValueType::FLOAT } };
        if (_node.type == "Vector2")
            return { ShaderGraphPinInfo{ .name = "value", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "Vector3")
            return { ShaderGraphPinInfo{ .name = "value", .type = ShaderGraphValueType::VEC3 } };
        if (_node.type == "Vector4")
            return { ShaderGraphPinInfo{ .name = "value", .type = ShaderGraphValueType::VEC4 } };
        if (_node.type == "Color" || _node.type == "ColorRamp" || _node.type == "PaintedBase")
            return { ShaderGraphPinInfo{ .name = "color", .type = ShaderGraphValueType::VEC4 } };
        if (_node.type == "UV")
            return { ShaderGraphPinInfo{ .name = "uv", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "Time")
            return { ShaderGraphPinInfo{ .name = "time", .type = ShaderGraphValueType::FLOAT } };
        if (_node.type == "Position")
            return { ShaderGraphPinInfo{ .name = "position", .type = ShaderGraphValueType::VEC3 } };
        if (_node.type == "Normal")
            return { ShaderGraphPinInfo{ .name = "normal", .type = ShaderGraphValueType::VEC3 } };
        if (_node.type == "AmbientLight")
            return { ShaderGraphPinInfo{ .name = "ambient", .type = ShaderGraphValueType::VEC3 } };
        if (_node.type == "Texture2D")
            return { ShaderGraphPinInfo{ .name = "color", .type = ShaderGraphValueType::VEC4 } };
        if (_node.type == "ValueNoise")
            return { ShaderGraphPinInfo{ .name = "value", .type = ShaderGraphValueType::FLOAT } };
        if (_node.type == "VoronoiNoise")
            return { ShaderGraphPinInfo{ .name = "value", .type = ShaderGraphValueType::FLOAT } };
        if (_node.type == "Grayscale")
            return { ShaderGraphPinInfo{ .name = "color", .type = ShaderGraphValueType::VEC4 } };
        if (_node.type == "Panner")
            return { ShaderGraphPinInfo{ .name = "uv", .type = ShaderGraphValueType::VEC2 } };
        if (_node.type == "StickyNote" || _node.type == "Preview")
            return {};

        return { ShaderGraphPinInfo{ .name = "value", .type = ShaderGraphValueType::UNKNOWN } };
    }

    ShaderGraphLink GetShaderGraphNodeInputLink(const ShaderGraphNode &_node, const std::string &_pinName)
    {
        if (_pinName == "a")
            return _node.inputA;
        if (_pinName == "b")
            return _node.inputB;
        if (_pinName == "t" || _pinName == "pointSoftness" || _pinName == "c")
            return _node.inputT;
        if (_pinName == "uv" || _pinName == "d")
            return _node.inputUV;
        if (_pinName == "speed")
            return _node.inputB;
        if (_pinName == "input")
            return _node.inputA;
        return {};
    }

    bool SetShaderGraphNodeInputLink(ShaderGraphNode &_node, const std::string &_pinName, const ShaderGraphLink &_link)
    {
        if (_pinName == "a" || _pinName == "input")
        {
            _node.inputA = _link;
            return true;
        }
        if (_pinName == "b")
        {
            _node.inputB = _link;
            return true;
        }
        if (_pinName == "speed")
        {
            _node.inputB = _link;
            return true;
        }
        if (_pinName == "t" || _pinName == "pointSoftness" || _pinName == "c")
        {
            _node.inputT = _link;
            return true;
        }
        if (_pinName == "uv" || _pinName == "d")
        {
            _node.inputUV = _link;
            return true;
        }
        return false;
    }

    bool ClearShaderGraphNodeInputLink(ShaderGraphNode &_node, const std::string &_pinName)
    {
        return SetShaderGraphNodeInputLink(_node, _pinName, {});
    }

    ShaderGraphNode *FindShaderGraphNode(ShaderGraphDocument &_document, int _nodeId)
    {
        for (ShaderGraphNode &node : _document.nodes)
        {
            if (node.id == _nodeId)
                return &node;
        }

        return nullptr;
    }

    const ShaderGraphNode *FindShaderGraphNode(const ShaderGraphDocument &_document, int _nodeId)
    {
        for (const ShaderGraphNode &node : _document.nodes)
        {
            if (node.id == _nodeId)
                return &node;
        }

        return nullptr;
    }

    ShaderGraphProperty *FindShaderGraphProperty(ShaderGraphDocument &_document, int _propertyId)
    {
        for (ShaderGraphProperty &property : _document.properties)
        {
            if (property.id == _propertyId)
                return &property;
        }

        return nullptr;
    }

    const ShaderGraphProperty *FindShaderGraphProperty(const ShaderGraphDocument &_document, int _propertyId)
    {
        for (const ShaderGraphProperty &property : _document.properties)
        {
            if (property.id == _propertyId)
                return &property;
        }

        return nullptr;
    }

    bool RemoveShaderGraphNode(ShaderGraphDocument &_document, int _nodeId)
    {
        auto eraseIt = std::remove_if(
            _document.nodes.begin(),
            _document.nodes.end(),
            [_nodeId](const ShaderGraphNode &_node)
            {
                return _node.id == _nodeId;
            });

        if (eraseIt == _document.nodes.end())
            return false;

        _document.nodes.erase(eraseIt, _document.nodes.end());

        if (_document.outputColor.nodeId == _nodeId)
            _document.outputColor = {};
        if (_document.outputAlpha.nodeId == _nodeId)
            _document.outputAlpha = {};
        if (_document.vertexPosition.nodeId == _nodeId)
            _document.vertexPosition = {};
        if (_document.vertexNormal.nodeId == _nodeId)
            _document.vertexNormal = {};

        for (ShaderGraphNode &node : _document.nodes)
        {
            if (node.inputA.nodeId == _nodeId)
                node.inputA = {};
            if (node.inputB.nodeId == _nodeId)
                node.inputB = {};
            if (node.inputT.nodeId == _nodeId)
                node.inputT = {};
            if (node.inputUV.nodeId == _nodeId)
                node.inputUV = {};
        }

        return true;
    }

    bool RemoveShaderGraphProperty(ShaderGraphDocument &_document, int _propertyId)
    {
        auto eraseIt = std::remove_if(
            _document.properties.begin(),
            _document.properties.end(),
            [_propertyId](const ShaderGraphProperty &_property)
            {
                return _property.id == _propertyId;
            });

        if (eraseIt == _document.properties.end())
            return false;

        _document.properties.erase(eraseIt, _document.properties.end());

        for (ShaderGraphNode &node : _document.nodes)
        {
            if (node.type == "Property" && node.propertyId == _propertyId)
                node.propertyId = -1;
        }

        return true;
    }
}
