#pragma once
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <array>
#include <cstddef>
//#include <glm/glm.hpp>
#include <Canis/Math.hpp>
#include <unordered_map>

namespace Canis
{
    class Shader
    {
    public:
        Shader();
        Shader(const std::string &_vertexShaderFilePath, const std::string &_fragmentShaderFilePath);
        ~Shader();

        void Compile(const std::string &_vertexShaderFilePath, const std::string &_fragmentShaderFilePath);
        void CompileSource(const std::string &vertex, const std::string &fragment, const std::string &name);
        void Link();
        // Experimental opaque stereo: one vertex submission, two geometry invocations.
        // Returns null for unsupported shader interfaces; never replaces the mono program.
        Shader* StereoVariant();
        // The same shader with DistanceHaze over its colour, by the distance of each pixel, for blended materials.
        // Null when its source has no single vec4 output to change.
        Shader* HazedVariant();
        void SetDistanceHaze(const struct DistanceHaze &haze, const Matrix4 &projection, const Matrix4 &view, const Vector4 &viewport) const;
        void AddAttribute(const std::string &_attributeName);
        void Use();
        void UnUse();
        void SetBool(std::string_view _name, bool _value) const;
        void SetInt(std::string_view _name, int value) const;
        void SetFloat(std::string_view _name, float _value) const;
        void SetVec2(std::string_view _name, const Vector2 &_value) const;
        void SetVec2(std::string_view _name, float _x, float _y) const;
        void SetVec3(std::string_view _name, const Vector3 &_value) const;
        void SetVec3(std::string_view _name, float _x, float _y, float _z) const;
        void SetVec4(std::string_view _name, const Vector4 &_value) const;
        void SetVec4(std::string_view _name, float _x, float _y, float _z, float _w);
        //void SetMat2(const std::string &_name, const glm::mat2 &_mat) const;
        //void SetMat3(const std::string &_name, const glm::mat3 &_mat) const;
        void SetMat4(std::string_view _name, const Matrix4 &_mat) const;

        bool IsLinked() { return m_isLinked; }
        int GetUniformLocation(std::string_view uniformName, const size_t _valueHash) const;
        unsigned int GetUniformType(const std::string &uniformName) const;
        bool SupportsGpuSkinning() const { return m_gpuSkinning; }
        // Opt-in contract: ordinary P/V/M transforms, no vertex displacement or
        // object-space shading dependencies; instanceM is available at location 3.
        bool SupportsStaticBatching() const { return m_staticBatching; }
        int GetProgramID() { return m_programId; }

    private:
        bool m_isLinked = false;

        unsigned int m_programId = 0;
        unsigned int m_vertexShaderId = 0;
        unsigned int m_fragmentShaderId = 0;

        int m_numberOfAttributes = 0;
        std::vector<std::string> m_attributes = {};

        // Names from literals and string slices can be looked up without
        // allocating. The map still owns its keys across calls and reloads.
        struct UniformNameHash
        {
            using is_transparent = void;
            std::size_t operator()(std::string_view name) const noexcept
            {
                return std::hash<std::string_view>{}(name);
            }
        };
        mutable std::unordered_map<std::string, int, UniformNameHash, std::equal_to<>> m_uniformLocations;
        struct UniformValue
        {
            std::array<unsigned char, sizeof(Matrix4)> bytes{};
            std::size_t size = 0;
            unsigned int type = 0;
        };
        // Explicit locations can be sparse. Bound the dense fast path so a
        // driver-assigned high location cannot trigger a huge allocation.
        mutable std::vector<UniformValue> m_uniformValues;
        mutable std::unordered_map<int, UniformValue> m_sparseUniformValues;
        bool UpdateUniformValue(int location, unsigned int type, const void* data, std::size_t size) const;
        std::unordered_map<std::string, unsigned int> m_uniformTypes;

        std::string m_path = "";
        std::string m_vertexSource, m_fragmentSource;
        bool m_stereoAttempted = false, m_hazedAttempted = false;
        bool m_gpuSkinning = false;
        bool m_staticBatching = false;
        bool m_clipDistance0 = false;
        unsigned int m_defaultSkinPalette = 0;
#if defined(__APPLE__)
        unsigned int m_defaultScenarioBuffer = 0;
        unsigned int m_defaultScenarioTexture = 0;
#endif
        std::unique_ptr<Shader> m_stereoVariant, m_hazedVariant;

        void CompileShaderSource(std::string source, const std::string &name, unsigned int &id);
        void InitializeSkinning();
    };

} // end of Canis namespace
