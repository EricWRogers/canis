#include "GraphicsBackend.hpp"
#include <Canis/Asset.hpp>
#ifdef CANIS_WEBGPU_PREVIEW
#include "EditorGPU.hpp"
#include "EditorViewport.hpp"
#endif
#include <Canis/CombineModel.hpp>
#include <Canis/RenderMetrics.hpp>
#include <Canis/SkinningGLSL.hpp>
#include <Canis/Audio.hpp>
#include <Canis/Yaml.hpp>
#include <Canis/Debug.hpp>
#include <Canis/OpenGL.hpp>
#include "TextureSamplerBinding.hpp"
#include <Canis/IOManager.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/ShaderGraph.hpp>
#define TINYGLTF_NO_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#include <Canis/External/tinygltf/tiny_gltf.h>
#include <memory>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <cmath>
#include <cstddef>
#include <functional>
#include <sstream>
#include <string.h>
#include <cctype>
#include <cstring>
#include <cstdlib>
#include <chrono>
#include <unordered_map>
#include <unordered_set>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/packing.hpp>
#include <stb_image.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#include <SDL3/SDL.h>
#include <SDL3/SDL_filesystem.h>

#if defined(CANIS_HAS_FREETYPE)
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MODULE_H
#endif

namespace Canis
{

    bool BakedVisibility::Load(const std::string& path,uint32_t crc,size_t count) {
        *this={};
        if(!std::filesystem::exists(path)) return false;
        try {
            auto doc=YAML::LoadFile(path);
            if(doc["version"].as<int>()!=1 || doc["crc32"].as<uint32_t>()!=crc) return false;
            BakedVisibility data;
            data.minimum=doc["minimum"].as<Vector3>();
            data.cellSize=doc["cellSize"].as<float>();
            for(int a=0;a<3;++a) data.dimensions[a]=doc["dimensions"][a].as<int>();
            for(int a=0;a<3;++a)if(!std::isfinite(data.minimum[a]) || data.dimensions[a]>1000000)return false;
            if(!std::isfinite(data.cellSize) || data.cellSize<=0 ||
                data.dimensions.x<=0 || data.dimensions.y<=0 || data.dimensions.z<=0) return false;
            const uint64_t cells=uint64_t(data.dimensions.x)*data.dimensions.y*data.dimensions.z;
            if(cells>1000000 || doc["hidden"].size()!=cells || doc["bounds"].size()!=count) return false;
            for(auto b:doc["bounds"]) {
                Bounds bound{b[0].as<Vector3>(),b[1].as<Vector3>()};
                for(int a=0;a<3;++a) if(!std::isfinite(bound.minimum[a]) || !std::isfinite(bound.maximum[a]) || bound.minimum[a]>bound.maximum[a])return false;
                data.bounds.push_back(bound);
            }
            for(auto c:doc["hidden"]) {
                std::vector<unsigned> ids=c.as<std::vector<unsigned>>();
                for(auto id:ids) if(id>=count) return false;
                std::sort(ids.begin(),ids.end());data.hidden.push_back(std::move(ids));
            }
            if(auto rooms=doc["rooms"]) {
                if(!rooms.IsSequence() || rooms.size()>count)return false;
                std::vector<bool> assigned(count,false);
                for(auto node:rooms) {
                    Room room;room.name=node["name"].as<std::string>();
                    room.primitives=node["primitives"].as<std::vector<unsigned>>();
                    if(room.name.empty() || room.primitives.empty())return false;
                    room.bounds={Vector3(std::numeric_limits<float>::max()),Vector3(std::numeric_limits<float>::lowest())};
                    for(auto id:room.primitives) {
                        if(id>=count || assigned[id])return false;
                        assigned[id]=true;
                        room.bounds.minimum=glm::min(room.bounds.minimum,data.bounds[id].minimum);
                        room.bounds.maximum=glm::max(room.bounds.maximum,data.bounds[id].maximum);
                    }
                    data.rooms.push_back(std::move(room));
                }
                if(std::find(assigned.begin(),assigned.end(),false)!=assigned.end())return false;
            }
            *this=std::move(data);return true;
        } catch(...) { return false; }
    }
    int BakedVisibility::Cell(const Vector3& eye) const {
        if(cellSize<=0) return -1;
        glm::ivec3 c;
        for(int a=0;a<3;++a) {
            const float f=std::floor((eye[a]-minimum[a])/cellSize);
            if(!std::isfinite(f) || f<0 || f>=dimensions[a]) return -1;
            c[a]=int(f);
        }
        return (c.x*dimensions.y+c.y)*dimensions.z+c.z;
    }
    void BakedVisibility::Query(const VisibilityView& view,const Matrix4& model,std::vector<unsigned char>& rejected) const {
        rejected.assign(bounds.size(),0);
        if(bounds.empty() || view.count<1 || view.count>2)return;
        for(int c=0;c<4;++c)for(int r=0;r<4;++r) {
            if(!std::isfinite(model[c][r]))return;
            for(int e=0;e<view.count;++e)if(!std::isfinite(view.clip[e][c][r]))return;
        }
        if(std::abs(glm::determinant(model))<1e-10f)return;
        const Matrix4 inverse=glm::inverse(model);
        const char* disabled=std::getenv("CANIS_DISABLE_BAKED_OCCLUSION");
        Vector4 planes[2][6];const std::vector<unsigned>* occluded[2]{};
        for(int eye=0;eye<view.count;++eye) {
            auto cell=Cell(Vector3(inverse*Vector4(view.eye[eye],1)));
            if(view.occlusionEnabled && (!disabled || std::string(disabled)!="1") && cell>=0)occluded[eye]=&hidden[cell];
            const Matrix4 clip=view.clip[eye]*model;
            for(int p=0;p<6;++p) {
                int axis=p/2;float sign=p%2?1.f:-1.f;
                planes[eye][p]=Vector4(clip[0][3]+sign*clip[0][axis],clip[1][3]+sign*clip[1][axis],
                    clip[2][3]+sign*clip[2][axis],clip[3][3]+sign*clip[3][axis]);
            }
        }
        auto outside=[&](const Bounds& b,int eye) {
            const Vector3 center=(b.minimum+b.maximum)*.5f,extent=(b.maximum-b.minimum)*.5f;
            for(const auto& plane:planes[eye]) {
                const Vector3 normal(plane);
                if(glm::dot(normal,center)+plane.w+glm::dot(glm::abs(normal),extent)<-1e-4f)return true;
            }
            return false;
        };
        auto testPrimitive=[&](size_t primitive,unsigned eyes) {
            bool visible=false;
            for(int eye=0;eye<view.count && !visible;++eye) {
                if(!(eyes&(1u<<eye)))continue;
                if(occluded[eye] && std::binary_search(occluded[eye]->begin(),occluded[eye]->end(),unsigned(primitive)))continue;
                visible=!outside(bounds[primitive],eye);
            }
            rejected[primitive]=!visible;
        };
        const char* disableRooms=std::getenv("CANIS_DISABLE_BAKED_ROOMS");
        if(rooms.empty() || (disableRooms && std::string(disableRooms)=="1")) {
            for(size_t primitive=0;primitive<bounds.size();++primitive)testPrimitive(primitive,(1u<<view.count)-1);
        } else {
            // Room bounds are derived from their complete member bounds, never from
            // a guessed enclosed volume. Either eye keeps the room alive in stereo.
            for(const auto& room:rooms) {
                unsigned eyes=0;
                for(int eye=0;eye<view.count;++eye)if(!outside(room.bounds,eye))eyes|=1u<<eye;
                if(!eyes)for(auto primitive:room.primitives)rejected[primitive]=1;
                else for(auto primitive:room.primitives)testPrimitive(primitive,eyes);
            }
        }
    }
    bool BakedVisibility::Visible(size_t primitive,const VisibilityView& view,const Matrix4& model) const {
        std::vector<unsigned char> rejected;Query(view,model,rejected);
        return primitive>=rejected.size() || !rejected[primitive];
    }
    namespace
    {
        struct AssetLoadTimer
        {
            const char* kind;
            const std::string& path;
            std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
            ~AssetLoadTimer()
            {
                if(const char* enabled=std::getenv("CANIS_PROFILE_ASSET_LOADING");enabled&&std::string(enabled)!="0")
                    Debug::Log("ASSET_LOAD %s %.3f ms %s",kind,
                        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count(),path.c_str());
            }
        };

        bool PrimitiveMatchesNodeFilter(const ModelAsset::Primitive3D &_primitive, i32 _nodeIndex)
        {
            return _nodeIndex < 0 || _primitive.nodeIndex == _nodeIndex;
        }

        std::string ResolveAssetRefPath(const YAML::Node &_node)
        {
            if (!_node)
                return "";

            if (_node.IsMap())
            {
                if (YAML::Node uuidNode = _node["uuid"])
                {
                    UUID uuid = uuidNode.as<uint64_t>(0);
                    if ((uint64_t)uuid != 0)
                    {
                        std::string path = AssetManager::GetPath(uuid);
                        if (path != "Path was not found in AssetLibrary")
                            return path;
                    }
                }

                if (YAML::Node pathNode = _node["path"])
                    return pathNode.as<std::string>("");

                return "";
            }

            if (_node.IsScalar())
            {
                const std::string value = _node.as<std::string>("");
                if (value.empty())
                    return "";

                const bool isNumeric = std::all_of(value.begin(), value.end(), [](unsigned char c)
                    { return std::isdigit(c) != 0; });
                if (isNumeric)
                {
                    UUID uuid = (UUID)std::stoull(value);
                    std::string path = AssetManager::GetPath(uuid);
                    if (path != "Path was not found in AssetLibrary")
                        return path;
                }

                return value;
            }

            return "";
        }

        UUID ResolveAssetRefUUID(const std::string &_path)
        {
            if (_path.empty() || !FileExists(_path.c_str()))
                return UUID(0);

            if (MetaFileAsset *meta = AssetManager::GetMetaFile(_path))
                return meta->uuid;

            return UUID(0);
        }

        std::string ResolveAssetRefPath(const UUID _uuid)
        {
            if (_uuid == UUID(0))
                return "";

            const std::string path = AssetManager::GetPath(_uuid);
            return path == "Path was not found in AssetLibrary" ? "" : path;
        }

        std::string EncodeBase64(const std::vector<unsigned char> &_bytes)
        {
            static constexpr char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
            std::string result;
            result.reserve(((_bytes.size() + 2u) / 3u) * 4u);

            for (size_t i = 0; i < _bytes.size(); i += 3u)
            {
                const unsigned int b0 = _bytes[i];
                const unsigned int b1 = (i + 1u < _bytes.size()) ? _bytes[i + 1u] : 0u;
                const unsigned int b2 = (i + 2u < _bytes.size()) ? _bytes[i + 2u] : 0u;
                const unsigned int packed = (b0 << 16u) | (b1 << 8u) | b2;

                result.push_back(chars[(packed >> 18u) & 0x3Fu]);
                result.push_back(chars[(packed >> 12u) & 0x3Fu]);
                result.push_back((i + 1u < _bytes.size()) ? chars[(packed >> 6u) & 0x3Fu] : '=');
                result.push_back((i + 2u < _bytes.size()) ? chars[packed & 0x3Fu] : '=');
            }

            return result;
        }

        int DecodeBase64Value(char _value)
        {
            if (_value >= 'A' && _value <= 'Z')
                return _value - 'A';
            if (_value >= 'a' && _value <= 'z')
                return _value - 'a' + 26;
            if (_value >= '0' && _value <= '9')
                return _value - '0' + 52;
            if (_value == '+')
                return 62;
            if (_value == '/')
                return 63;
            return -1;
        }

        std::vector<unsigned char> DecodeBase64(const std::string &_text)
        {
            std::vector<unsigned char> result;
            int values[4] = {0, 0, 0, 0};
            int count = 0;
            int padding = 0;

            for (const char c : _text)
            {
                if (std::isspace(static_cast<unsigned char>(c)))
                    continue;

                if (c == '=')
                {
                    values[count++] = 0;
                    padding++;
                }
                else
                {
                    const int value = DecodeBase64Value(c);
                    if (value < 0)
                        continue;
                    values[count++] = value;
                }

                if (count == 4)
                {
                    const unsigned int packed =
                        (static_cast<unsigned int>(values[0]) << 18u) |
                        (static_cast<unsigned int>(values[1]) << 12u) |
                        (static_cast<unsigned int>(values[2]) << 6u) |
                        static_cast<unsigned int>(values[3]);
                    result.push_back(static_cast<unsigned char>((packed >> 16u) & 0xFFu));
                    if (padding < 2)
                        result.push_back(static_cast<unsigned char>((packed >> 8u) & 0xFFu));
                    if (padding < 1)
                        result.push_back(static_cast<unsigned char>(packed & 0xFFu));

                    count = 0;
                    padding = 0;
                }
            }

            return result;
        }

        std::string ToLower(std::string _value)
        {
            std::transform(_value.begin(), _value.end(), _value.begin(), [](unsigned char c)
            {
                return static_cast<char>(std::tolower(c));
            });

            return _value;
        }

        bool ConvertAudioBufferToMixSamples(const SDL_AudioSpec &_sourceSpec, const Uint8 *_sourceData, int _sourceLength, std::vector<float> &_outSamples)
        {
            Uint8 *convertedData = nullptr;
            int convertedLength = 0;
            const SDL_AudioSpec &mixSpec = Audio::GetMixSpec();

            if (!SDL_ConvertAudioSamples(&_sourceSpec, _sourceData, _sourceLength, &mixSpec, &convertedData, &convertedLength))
            {
                Debug::Warning("Failed to convert audio samples: %s", SDL_GetError());
                return false;
            }

            if (convertedData == nullptr || convertedLength <= 0)
            {
                if (convertedData != nullptr)
                    SDL_free(convertedData);

                Debug::Warning("Audio conversion produced no data.");
                return false;
            }

            _outSamples.resize(static_cast<size_t>(convertedLength) / sizeof(float));
            std::memcpy(_outSamples.data(), convertedData, static_cast<size_t>(convertedLength));
            SDL_free(convertedData);
            return true;
        }

        bool LoadWaveAudioSamples(const std::string &_path, std::vector<float> &_outSamples)
        {
            SDL_AudioSpec sourceSpec = {};
            Uint8 *sourceBuffer = nullptr;
            Uint32 sourceLength = 0;

            if (!SDL_LoadWAV(_path.c_str(), &sourceSpec, &sourceBuffer, &sourceLength))
            {
                Debug::Warning("Failed to load WAV audio clip '%s': %s", _path.c_str(), SDL_GetError());
                return false;
            }

            const bool converted = ConvertAudioBufferToMixSamples(
                sourceSpec,
                sourceBuffer,
                static_cast<int>(sourceLength),
                _outSamples);

            SDL_free(sourceBuffer);
            return converted;
        }

        bool LoadOggAudioSamples(const std::string &_path, std::vector<float> &_outSamples)
        {
            int channels = 0;
            int sampleRate = 0;
            short *decodedSamples = nullptr;

            const int sampleFrames = stb_vorbis_decode_filename(_path.c_str(), &channels, &sampleRate, &decodedSamples);
            if (sampleFrames <= 0 || decodedSamples == nullptr)
            {
                if (decodedSamples != nullptr)
                    std::free(decodedSamples);

                Debug::Warning("Failed to load OGG audio clip '%s'.", _path.c_str());
                return false;
            }

            SDL_AudioSpec sourceSpec = { SDL_AUDIO_S16, channels, sampleRate };
            const int sourceLength = sampleFrames * channels * static_cast<int>(sizeof(short));
            const bool converted = ConvertAudioBufferToMixSamples(
                sourceSpec,
                reinterpret_cast<const Uint8 *>(decodedSamples),
                sourceLength,
                _outSamples);

            std::free(decodedSamples);
            return converted;
        }

        struct OBJVertexKey
        {
            int position = -1;
            int texcoord = -1;
            int normal = -1;

            bool operator==(const OBJVertexKey &_other) const
            {
                return position == _other.position &&
                    texcoord == _other.texcoord &&
                    normal == _other.normal;
            }
        };

        struct OBJVertexKeyHash
        {
            std::size_t operator()(const OBJVertexKey &_key) const
            {
                std::size_t hash = std::hash<int>{}(_key.position);
                hash ^= std::hash<int>{}(_key.texcoord) + 0x9e3779b9u + (hash << 6u) + (hash >> 2u);
                hash ^= std::hash<int>{}(_key.normal) + 0x9e3779b9u + (hash << 6u) + (hash >> 2u);
                return hash;
            }
        };

        struct OBJPrimitiveAccumulator
        {
            ModelAsset::PrimitiveBuild3D primitive = {};
            std::unordered_map<OBJVertexKey, unsigned int, OBJVertexKeyHash> vertexMap = {};
            std::vector<bool> hasExplicitNormal = {};
            std::vector<Vector3> generatedNormalSums = {};
        };

        int ResolveOBJIndex(const int _rawIndex, const std::size_t _count)
        {
            if (_rawIndex > 0)
            {
                const int resolved = _rawIndex - 1;
                return (resolved >= 0 && static_cast<std::size_t>(resolved) < _count) ? resolved : -1;
            }

            if (_rawIndex < 0)
            {
                const int resolved = static_cast<int>(_count) + _rawIndex;
                return (resolved >= 0 && static_cast<std::size_t>(resolved) < _count) ? resolved : -1;
            }

            return -1;
        }

        bool ParseOBJInteger(const std::string &_text, int &_value)
        {
            if (_text.empty())
                return false;

            try
            {
                std::size_t parsed = 0;
                const long long raw = std::stoll(_text, &parsed);
                if (parsed != _text.size())
                    return false;

                _value = static_cast<int>(raw);
                return true;
            }
            catch (const std::exception &)
            {
                return false;
            }
        }

        bool ParseOBJVertexToken(
            const std::string &_token,
            const std::size_t _positionCount,
            const std::size_t _texcoordCount,
            const std::size_t _normalCount,
            OBJVertexKey &_outKey)
        {
            _outKey = {};

            const std::size_t firstSlash = _token.find('/');
            const std::size_t secondSlash = (firstSlash == std::string::npos)
                ? std::string::npos
                : _token.find('/', firstSlash + 1u);

            const std::string positionToken = (firstSlash == std::string::npos)
                ? _token
                : _token.substr(0u, firstSlash);
            const std::string texcoordToken = (firstSlash == std::string::npos || secondSlash == std::string::npos)
                ? std::string()
                : _token.substr(firstSlash + 1u, secondSlash - firstSlash - 1u);
            const std::string normalToken = (secondSlash == std::string::npos)
                ? ((firstSlash == std::string::npos) ? std::string() : _token.substr(firstSlash + 1u))
                : _token.substr(secondSlash + 1u);

            int rawIndex = 0;
            if (!ParseOBJInteger(positionToken, rawIndex))
                return false;

            _outKey.position = ResolveOBJIndex(rawIndex, _positionCount);
            if (_outKey.position < 0)
                return false;

            if (firstSlash != std::string::npos && secondSlash == std::string::npos)
            {
                if (!normalToken.empty())
                {
                    if (!ParseOBJInteger(normalToken, rawIndex))
                        return false;

                    _outKey.texcoord = ResolveOBJIndex(rawIndex, _texcoordCount);
                    if (_outKey.texcoord < 0)
                        return false;
                }

                return true;
            }

            if (!texcoordToken.empty())
            {
                if (!ParseOBJInteger(texcoordToken, rawIndex))
                    return false;

                _outKey.texcoord = ResolveOBJIndex(rawIndex, _texcoordCount);
                if (_outKey.texcoord < 0)
                    return false;
            }

            if (!normalToken.empty())
            {
                if (!ParseOBJInteger(normalToken, rawIndex))
                    return false;

                _outKey.normal = ResolveOBJIndex(rawIndex, _normalCount);
                if (_outKey.normal < 0)
                    return false;
            }

            return true;
        }

        void FinalizeOBJPrimitive(OBJPrimitiveAccumulator &_accumulator)
        {
            if (_accumulator.primitive.vertices.empty() || _accumulator.primitive.indices.empty())
                return;

            bool needsGeneratedNormals = false;
            for (bool hasExplicitNormal : _accumulator.hasExplicitNormal)
            {
                if (!hasExplicitNormal)
                {
                    needsGeneratedNormals = true;
                    break;
                }
            }

            if (!needsGeneratedNormals)
                return;

            for (std::size_t index = 0; index + 2u < _accumulator.primitive.indices.size(); index += 3u)
            {
                const unsigned int index0 = _accumulator.primitive.indices[index + 0u];
                const unsigned int index1 = _accumulator.primitive.indices[index + 1u];
                const unsigned int index2 = _accumulator.primitive.indices[index + 2u];

                if (index0 >= _accumulator.primitive.vertices.size() ||
                    index1 >= _accumulator.primitive.vertices.size() ||
                    index2 >= _accumulator.primitive.vertices.size())
                    continue;

                const Vector3 &position0 = _accumulator.primitive.vertices[index0].position;
                const Vector3 &position1 = _accumulator.primitive.vertices[index1].position;
                const Vector3 &position2 = _accumulator.primitive.vertices[index2].position;

                Vector3 faceNormal = glm::cross(position1 - position0, position2 - position0);
                const float faceNormalLength = glm::length(faceNormal);
                if (faceNormalLength <= 1e-6f)
                    continue;

                faceNormal /= faceNormalLength;

                if (!_accumulator.hasExplicitNormal[index0])
                    _accumulator.generatedNormalSums[index0] += faceNormal;
                if (!_accumulator.hasExplicitNormal[index1])
                    _accumulator.generatedNormalSums[index1] += faceNormal;
                if (!_accumulator.hasExplicitNormal[index2])
                    _accumulator.generatedNormalSums[index2] += faceNormal;
            }

            for (std::size_t vertexIndex = 0; vertexIndex < _accumulator.primitive.vertices.size(); ++vertexIndex)
            {
                if (_accumulator.hasExplicitNormal[vertexIndex])
                    continue;

                Vector3 normal = _accumulator.generatedNormalSums[vertexIndex];
                const float normalLength = glm::length(normal);
                if (normalLength > 1e-6f)
                    normal /= normalLength;
                else
                    normal = Vector3(0.0f, 1.0f, 0.0f);

                _accumulator.primitive.vertices[vertexIndex].normal = normal;
            }
        }

        bool LoadOBJPrimitives(
            const std::string &_path,
            std::vector<ModelAsset::PrimitiveBuild3D> &_outPrimitives,
            std::vector<std::string> &_outMaterialSlotNames)
        {
            std::ifstream file(_path);
            if (!file.is_open())
            {
                Debug::Warning("Failed to open OBJ mesh '%s'.", _path.c_str());
                return false;
            }

            std::vector<Vector3> positions = {};
            std::vector<Vector2> texcoords = {};
            std::vector<Vector3> normals = {};
            std::vector<OBJPrimitiveAccumulator> accumulators = { OBJPrimitiveAccumulator{} };
            std::unordered_map<std::string, int> materialToAccumulator = {};
            int currentAccumulatorIndex = 0;

            auto getAccumulatorIndex = [&](const std::string &_materialName) -> int
            {
                if (_materialName.empty())
                    return 0;

                if (const auto existing = materialToAccumulator.find(_materialName); existing != materialToAccumulator.end())
                    return existing->second;

                const int slotIndex = static_cast<int>(_outMaterialSlotNames.size());
                _outMaterialSlotNames.push_back(_materialName);

                OBJPrimitiveAccumulator accumulator = {};
                accumulator.primitive.materialSlot = slotIndex;
                accumulators.push_back(std::move(accumulator));

                const int accumulatorIndex = static_cast<int>(accumulators.size()) - 1;
                materialToAccumulator[_materialName] = accumulatorIndex;
                return accumulatorIndex;
            };

            auto getOrCreateVertexIndex = [&](OBJPrimitiveAccumulator &_accumulator, const OBJVertexKey &_key) -> unsigned int
            {
                if (const auto existing = _accumulator.vertexMap.find(_key); existing != _accumulator.vertexMap.end())
                    return existing->second;

                ModelAsset::RenderVertex3D vertex = {};
                vertex.position = positions[_key.position];
                if (_key.texcoord >= 0)
                    vertex.uv = texcoords[_key.texcoord];
                if (_key.normal >= 0)
                    vertex.normal = normals[_key.normal];

                const unsigned int index = static_cast<unsigned int>(_accumulator.primitive.vertices.size());
                _accumulator.primitive.vertices.push_back(vertex);
                _accumulator.vertexMap.emplace(_key, index);
                _accumulator.hasExplicitNormal.push_back(_key.normal >= 0);
                _accumulator.generatedNormalSums.push_back(Vector3(0.0f));
                return index;
            };

            std::string line;
            while (std::getline(file, line))
            {
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();

                std::istringstream lineStream(line);
                std::string prefix;
                lineStream >> prefix;
                if (prefix.empty() || prefix[0] == '#')
                    continue;

                if (prefix == "v")
                {
                    float x = 0.0f;
                    float y = 0.0f;
                    float z = 0.0f;
                    if (lineStream >> x >> y >> z)
                        positions.emplace_back(x, y, z);
                }
                else if (prefix == "vt")
                {
                    float u = 0.0f;
                    float v = 0.0f;
                    if (lineStream >> u >> v)
                    {
                        // OBJ UVs use a bottom-left origin, while Canis uploads
                        // image rows from the top. Flip V once during import so
                        // converted OBJ textures retain their authored layout.
                        texcoords.emplace_back(u, 1.0f - v);
                    }
                }
                else if (prefix == "vn")
                {
                    float x = 0.0f;
                    float y = 0.0f;
                    float z = 0.0f;
                    if (lineStream >> x >> y >> z)
                        normals.emplace_back(x, y, z);
                }
                else if (prefix == "usemtl")
                {
                    std::string materialName;
                    lineStream >> materialName;
                    currentAccumulatorIndex = getAccumulatorIndex(materialName);
                }
                else if (prefix == "f")
                {
                    std::vector<OBJVertexKey> faceVertices = {};
                    std::string token;
                    while (lineStream >> token)
                    {
                        OBJVertexKey key;
                        if (!ParseOBJVertexToken(token, positions.size(), texcoords.size(), normals.size(), key))
                        {
                            Debug::Warning("Failed to parse OBJ face token '%s' in '%s'.", token.c_str(), _path.c_str());
                            faceVertices.clear();
                            break;
                        }

                        faceVertices.push_back(key);
                    }

                    if (faceVertices.size() < 3u)
                        continue;

                    OBJPrimitiveAccumulator &accumulator = accumulators[currentAccumulatorIndex];
                    const unsigned int rootIndex = getOrCreateVertexIndex(accumulator, faceVertices[0]);
                    for (std::size_t vertexIndex = 1u; vertexIndex + 1u < faceVertices.size(); ++vertexIndex)
                    {
                        accumulator.primitive.indices.push_back(rootIndex);
                        accumulator.primitive.indices.push_back(getOrCreateVertexIndex(accumulator, faceVertices[vertexIndex]));
                        accumulator.primitive.indices.push_back(getOrCreateVertexIndex(accumulator, faceVertices[vertexIndex + 1u]));
                    }
                }
            }

            for (OBJPrimitiveAccumulator &accumulator : accumulators)
            {
                if (accumulator.primitive.vertices.empty() || accumulator.primitive.indices.empty())
                    continue;

                FinalizeOBJPrimitive(accumulator);
                _outPrimitives.push_back(std::move(accumulator.primitive));
            }

            if (_outPrimitives.empty())
            {
                Debug::Warning("OBJ mesh '%s' did not contain any triangle geometry.", _path.c_str());
                return false;
            }

            return true;
        }
    } // namespace

    bool ModelAsset::ReadOBJGeometry(const std::string& path,
                                     std::vector<PrimitiveBuild3D>& primitives,
                                     std::vector<std::string>& materialSlotNames)
    {
        primitives.clear();
        materialSlotNames.clear();
        return LoadOBJPrimitives(path, primitives, materialSlotNames);
    }

    Asset::Asset() {}

    Asset::~Asset() {}

    namespace
    {
        DecodedImage DecodeTextureOnRenderThread(const std::string &path)
        {
            // The worker decoder deliberately installs a thread-local stb flip
            // override. Do not install that override on the render thread: model
            // preview captures still switch stb's global orientation explicitly.
            struct RestoreFlip
            {
                ~RestoreFlip() { stbi_set_flip_vertically_on_load(true); }
            } restore;
            stbi_set_flip_vertically_on_load(false);
            DecodedImage image;
            size_t length = 0;
            std::unique_ptr<void, decltype(&SDL_free)> encoded(
                SDL_LoadFile(path.c_str(), &length), SDL_free);
            if (!encoded || length == 0)
            {
                image.error = SDL_GetError();
                if (image.error.empty()) image.error = "image read failed";
                return image;
            }
            if (length > static_cast<size_t>(std::numeric_limits<int>::max()))
            {
                image.error = "encoded image is too large to decode";
                return image;
            }
            int channels = 0;
            std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
                stbi_load_from_memory(static_cast<const stbi_uc *>(encoded.get()), static_cast<int>(length),
                                      &image.width, &image.height, &channels, 4), stbi_image_free);
            if (pixels)
                image.pixels.assign(pixels.get(), pixels.get() + static_cast<size_t>(image.width) * image.height * 4);
            else
                image.error = stbi_failure_reason() ? stbi_failure_reason() : "image decode failed";
            return image;
        }

        GLint TextureWrapParameter(TextureWrap wrap)
        {
            switch (wrap)
            {
            case TextureWrap::Clamp: return GL_CLAMP_TO_EDGE;
            case TextureWrap::Mirror: return GL_MIRRORED_REPEAT;
            default: return GL_REPEAT;
            }
        }

        // Sprite and font components store a stable 32-bit asset handle.
        // In a native session it indexes the WebGPU image registry only.
        unsigned NextImageHandle()
        {
            static unsigned next = 1;
            return next++;
        }

        bool UploadImportedTexture(GLTexture &texture, const DecodedImage &source,
                                   const TextureImportSettings &settings)
        {
            if (source.width <= 0 || source.height <= 0 ||
                static_cast<size_t>(source.width) > std::numeric_limits<size_t>::max() / static_cast<size_t>(source.height) / 4 ||
                source.pixels.size() != static_cast<size_t>(source.width) * source.height * 4)
                return false;

            if (GraphicsBackend::webGPUOnly)
            {
                if (!texture.id) texture.id = NextImageHandle();
                texture.width = source.width;
                texture.height = source.height;
                return true;
            }
            DecodedImage padded;
            const DecodedImage *image = &source;
            if (settings.alphaBleed)
            {
                padded = source;
                ApplyTextureAlphaBleed(padded);
                image = &padded;
            }

            // Imports can happen during a frame or while an editor preview is
            // bound. Neither pixel-store state nor the current sampler binding
            // belongs to this asset, including an unrelated upload PBO.
            GLint previousTexture = 0, unpackBuffer = 0, alignment = 0;
            GLint rowLength = 0, skipRows = 0, skipPixels = 0;
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousTexture);
            glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpackBuffer);
            glGetIntegerv(GL_UNPACK_ALIGNMENT, &alignment);
            glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rowLength);
            glGetIntegerv(GL_UNPACK_SKIP_ROWS, &skipRows);
            glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &skipPixels);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
            glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);

            if (!texture.id) glGenTextures(1, &texture.id);
            glBindTexture(GL_TEXTURE_2D, texture.id);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image->width, image->height,
                         0, GL_RGBA, GL_UNSIGNED_BYTE, image->pixels.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, TextureWrapParameter(settings.wrapU));
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, TextureWrapParameter(settings.wrapV));

            GLint minimum = settings.mipmaps ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR;
            GLint maximum = GL_NEAREST; // Legacy assets intentionally keep this.
            switch (settings.filter)
            {
            case TextureFilter::Point:
                minimum = settings.mipmaps ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST;
                break;
            case TextureFilter::Bilinear:
                maximum = GL_LINEAR;
                break;
            case TextureFilter::Trilinear:
                minimum = settings.mipmaps ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR;
                maximum = GL_LINEAR;
                break;
            default: break;
            }
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minimum);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, maximum);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, settings.mipmaps ? 1000 : 0);
#if !defined(__EMSCRIPTEN__)
            GLfloat maximumBias = 0;
            glGetFloatv(GL_MAX_TEXTURE_LOD_BIAS, &maximumBias);
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_LOD_BIAS,
                            std::clamp(settings.mipBias, -maximumBias, maximumBias));
#endif
            if (settings.mipmaps) glGenerateMipmap(GL_TEXTURE_2D);

            glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previousTexture));
            glPixelStorei(GL_UNPACK_ALIGNMENT, alignment);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, rowLength);
            glPixelStorei(GL_UNPACK_SKIP_ROWS, skipRows);
            glPixelStorei(GL_UNPACK_SKIP_PIXELS, skipPixels);
            glBindBuffer(GL_PIXEL_UNPACK_BUFFER, static_cast<GLuint>(unpackBuffer));
            texture.width = image->width;
            texture.height = image->height;
            return texture.id != 0;
        }
    }

#ifdef CANIS_WEBGPU_PREVIEW
    static std::shared_ptr<WebGPU::MaterialImage> UploadNativeTexture(
        WGPUDevice device, const DecodedImage &source, const TextureImportSettings &options)
    {
        DecodedImage padded;
        const auto *image = &source;
        if (options.alphaBleed)
        {
            padded = source;
            ApplyTextureAlphaBleed(padded);
            image = &padded;
        }
        auto wrap = [](TextureWrap value) {
            if (value == TextureWrap::Clamp) return WebGPU::Address::Clamp;
            if (value == TextureWrap::Mirror) return WebGPU::Address::Mirror;
            return WebGPU::Address::Repeat;
        };
        WebGPU::ImageSettings settings;
        settings.u = wrap(options.wrapU);
        settings.v = wrap(options.wrapV);
        settings.mips = options.mipmaps;
        switch (options.filter)
        {
        case TextureFilter::Point: settings.filter = WebGPU::Filter::Point; break;
        case TextureFilter::Bilinear: settings.filter = WebGPU::Filter::Bilinear; break;
        case TextureFilter::Trilinear: settings.filter = WebGPU::Filter::Trilinear; break;
        default: break;
        }
        return WebGPU::uploadMaterialImage(device, image->width, image->height, image->pixels.data(), settings);
    }

    static std::unordered_map<unsigned,TextureAsset *> spriteTextures;
    static std::unordered_map<unsigned,std::weak_ptr<WebGPU::MaterialImage>> spriteFonts;

    static std::unordered_map<unsigned,std::shared_ptr<WebGPU::MaterialImage>> uploads;
    unsigned WebGPU::uploadSpriteImage(unsigned w, unsigned h, const uint8_t *pixels)
    {
        auto image = uploadMaterialImage(editorDevice(),w,h,pixels);
        if (!image) return 0;
        const auto id = NextImageHandle();
        uploads.emplace(id,std::move(image));
        return id;
    }
    void WebGPU::releaseSpriteImage(unsigned id) { uploads.erase(id); }
    void WebGPU::clearSpriteImages() { uploads.clear(); }

    std::shared_ptr<WebGPU::MaterialImage> WebGPU::spriteImage(unsigned id)
    {
        if (auto it=uploads.find(id); it!=uploads.end()) return it->second;
        if (auto it=spriteTextures.find(id); it!=spriteTextures.end()) return it->second->GetInspectionImage();
        if (auto it=spriteFonts.find(id); it!=spriteFonts.end()) return it->second.lock();
        return {};
    }
#endif
    bool TextureAsset::Load(std::string _path)
    {
        AssetLoadTimer timing{"texture", _path};
        return LoadDecoded(_path, DecodeTextureOnRenderThread(_path));
    }

    bool TextureAsset::LoadDecoded(const std::string &path, const DecodedImage &image)
    {
        AssetLoadTimer timing{"texture-upload", path};
        const TextureImportSettings settings = LoadTextureImportSettings(path);
        auto nextTexture = m_texture;
        if (!UploadImportedTexture(nextTexture, image, settings))
        {
            Debug::Warning("Failed to load texture '%s'%s%s", path.c_str(),
                           image.error.empty() ? "" : ": ", image.error.c_str());
            return false;
        }
#ifdef CANIS_WEBGPU_PREVIEW
        // Worker-decoded pixels can come from memory alone. Upload while
        // they are available and preserve the previous image if that fails.
        std::shared_ptr<WebGPU::MaterialImage> native;
        if (GraphicsBackend::webGPUOnly && WebGPU::editorDevice())
        {
            native = UploadNativeTexture(WebGPU::editorDevice(), image, settings);
            if (!native) return false;
        }
        m_inspectionImage = std::move(native);
        spriteTextures[nextTexture.id] = this;
#endif
        // Existing sprites and material slots retain the same handle on reload.
        m_texture = nextTexture;
        m_path = path;
        m_importSettings = settings;
        return true;
    }

    bool TextureAsset::Reload(std::string _path)
    {
        // Decode before touching the existing resource. A missing/corrupt source
        // must not replace the currently visible texture with an empty image.
        return LoadDecoded(_path, DecodeTextureOnRenderThread(_path));
    }

#ifdef CANIS_WEBGPU_PREVIEW
    std::shared_ptr<WebGPU::MaterialImage> TextureAsset::GetInspectionImage()
    {
        auto device = WebGPU::editorDevice();
        if (!device) return {};
        if (m_inspectionImage && m_inspectionImage->device == device) return m_inspectionImage;
        // Decode lazily so ordinary editor sessions do not retain CPU copies
        // or duplicate the project's texture library on the GPU.
        auto image = DecodeTextureOnRenderThread(m_path);
        if (image.pixels.empty()) return {};
        m_inspectionImage = UploadNativeTexture(device, image, m_importSettings);
        return m_inspectionImage;
    }
#endif

    bool TextureAsset::Free()
    {
#ifdef CANIS_WEBGPU_PREVIEW
        spriteTextures.erase(m_texture.id);
#endif
        m_inspectionImage.reset();
        if (!GraphicsBackend::webGPUOnly && m_texture.id != 0)
            glDeleteTextures(1, &m_texture.id);
        m_texture = {};
        m_importSettings = {};
        return true;
    }

    // Both backends consume the same face ordering and authored rotations.
    template<class Upload>
    static bool DecodeSkyFaces(const std::string &_path, Upload upload)
    {
        if (!FileExists(_path.c_str()))
        {
            Debug::Warning("Skybox file not found: %s", _path.c_str());
            return false;
        }

        YAML::Node root = YAML::LoadFile(_path);

        static const char *faceNames[] = { "right", "left", "top", "bottom", "front", "back" };
        std::string facePaths[6];
        for (int i = 0; i < 6; i++)
        {
            facePaths[i] = ResolveAssetRefPath(root[faceNames[i]]);
            if (facePaths[i].empty())
            {
                Debug::Warning("Skybox '%s' is missing '%s' texture.", _path.c_str(), faceNames[i]);
                return false;
            }
        }

        stbi_set_flip_vertically_on_load(false);
        bool loadedAllFaces = true;

        for (int i = 0; i < 6; i++)
        {
            int width = 0;
            int height = 0;
            int channels = 0;
            stbi_uc *data = stbi_load(facePaths[i].c_str(), &width, &height, &channels, 4);
            if (!data)
            {
                Debug::Warning("Failed to load skybox face texture: %s", facePaths[i].c_str());
                loadedAllFaces = false;
                break;
            }

            // Face orientation is authored independently of the cube face order.
            // Unity six-sided skies need half turns on the two pole faces after
            // the scene's handedness conversion; ordinary Canis skies default to zero.
            const auto face = root[faceNames[i]];
            int rotation = face.IsMap() ? face["rotation"].as<int>(0) : 0;
            rotation = (rotation % 360 + 360) % 360;
            if (rotation % 90 != 0)
            {
                Debug::Warning("Skybox face rotation must be a multiple of 90 degrees: %s", faceNames[i]);
                stbi_image_free(data);
                loadedAllFaces = false;
                break;
            }
            std::vector<stbi_uc> rotated;
            const stbi_uc* pixels = data;
            int outputWidth = width, outputHeight = height;
            if (rotation)
            {
                if (rotation != 180)
                    std::swap(outputWidth, outputHeight);
                rotated.resize(size_t(width) * height * 4);
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < width; ++x)
                    {
                        int destX = rotation == 90 ? height-1-y : rotation == 180 ? width-1-x : y;
                        int destY = rotation == 90 ? x : rotation == 180 ? height-1-y : width-1-x;
                        std::copy_n(data+(size_t(y)*width+x)*4,4,
                                    rotated.data()+(size_t(destY)*outputWidth+destX)*4);
                    }
                pixels = rotated.data();
            }

            loadedAllFaces = upload(i, outputWidth, outputHeight, pixels);
            stbi_image_free(data);
            if (!loadedAllFaces) break;
        }
        stbi_set_flip_vertically_on_load(true);
        return loadedAllFaces;
    }

#ifdef CANIS_WEBGPU_PREVIEW
    std::shared_ptr<WebGPU::MaterialImage> WebGPU::inspectionSky(const std::string &path)
    {
        auto &cached = cachedSky(path);
        if (cached) return cached;
        int side = 0;
        std::vector<uint8_t> faces;
        if (!DecodeSkyFaces(path, [&](int i, int w, int h, const uint8_t *pixels) {
            if (w != h || w < 1 || w > 8192 || (i && w != side)) return false;
            side = w;
            if (!i) faces.reserve(size_t(w) * h * 24);
            faces.insert(faces.end(), pixels, pixels + size_t(w) * h * 4);
            return true;
        })) return {};
        cached = uploadSky(editorDevice(), side, faces.data());
        return cached;
    }
#endif

    bool SkyboxAsset::Load(std::string _path)
    {
        Free();
#ifdef CANIS_WEBGPU_PREVIEW
        if (GraphicsBackend::webGPUOnly) return bool(WebGPU::inspectionSky(_path));
#endif
        glGenTextures(1, &m_cubemapTexture);
        glBindTexture(GL_TEXTURE_CUBE_MAP, m_cubemapTexture);

        const bool loadedAllFaces = DecodeSkyFaces(_path, [](int i, int outputWidth, int outputHeight,
                                                             const unsigned char *pixels) {
            glTexImage2D(
                GL_TEXTURE_CUBE_MAP_POSITIVE_X + i,
                0,
                GL_RGBA,
                outputWidth,
                outputHeight,
                0,
                GL_RGBA,
                GL_UNSIGNED_BYTE,
                pixels);
            return true;
        });
        if (!loadedAllFaces)
        {
            glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
            Free();
            return false;
        }

        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

        m_loaded = true;
        return true;
    }

    bool SkyboxAsset::Free()
    {
        if (m_cubemapTexture != 0)
            glDeleteTextures(1, &m_cubemapTexture);

        m_cubemapTexture = 0;
        m_loaded = false;
        return true;
    }

    void ShaderAsset::LoadGraphSources(const std::string &path, const std::string &vertex,
                                        const std::string &fragment, bool instancing, bool deformation)
    {
        m_shader->CompileSource(vertex, fragment, path);
        m_shaderGraph = true;
        m_graphInstancing = instancing;
        m_vertexDeformation = deformation;
    }

    bool ShaderAsset::Load(std::string _path)
    {
        m_graphInstancing=false;m_vertexDeformation=true;
        m_shaderGraph=std::filesystem::path(_path).extension()==".shadergraph";
        if(m_shaderGraph) try {
            ShaderGraphDocument document;
            if(!LoadShaderGraphDocument(_path,document))return false;
            std::string vertex,fragment;
            BuildShaderGraphSources(document,vertex,fragment);
            LoadGraphSources(_path, vertex, fragment, document.outputAlpha.nodeId<=0, document.vertexPosition.nodeId>0);
#if CANIS_EDITOR
            (void)CacheShaderGraphSources(_path,vertex,fragment);
#endif
            return true;
        } catch(const std::exception& error) {
            Debug::Warning("Shader graph '%s': %s",_path.c_str(),error.what());
            return false;
        }
        m_shader->Compile(
            _path + ".vs",
            _path + ".fs");

        return true;
    }

    bool ShaderAsset::Free()
    {
        delete m_shader;
        return true;
    }

    bool PostProcessAsset::Load(std::string _path)
    {
        Free();

        if (!FileExists(_path.c_str()))
        {
            Debug::Warning("PostProcess file not found: %s", _path.c_str());
            return false;
        }

        m_path = _path;
        YAML::Node root = YAML::LoadFile(_path);
        YAML::Node passesNode = root["passes"];
        if (!passesNode || !passesNode.IsSequence())
            passesNode = root;

        if (!passesNode || !passesNode.IsSequence())
            return true;

        m_passes.reserve(passesNode.size());
        for (const auto &passEntry : passesNode)
        {
            YAML::Node passNode = passEntry;
            if (!passNode || !passNode.IsMap())
                continue;

            PostProcessPass pass = {};
            pass.name = passNode["name"].as<std::string>("");
            pass.enabled = passNode["enabled"].as<bool>(true);

            YAML::Node settingsNode = passNode["settings"];
            if (!settingsNode || !settingsNode.IsMap())
                settingsNode = passNode;

            pass.exposure = settingsNode["exposure"].as<float>(pass.exposure);
            pass.contrast = settingsNode["contrast"].as<float>(pass.contrast);
            pass.saturation = settingsNode["saturation"].as<float>(pass.saturation);
            pass.bloomThreshold = settingsNode["bloomThreshold"].as<float>(pass.bloomThreshold);
            pass.bloomIntensity = settingsNode["bloomIntensity"].as<float>(pass.bloomIntensity);
            pass.bloomRadius = glm::clamp(settingsNode["bloomRadius"].as<float>(pass.bloomRadius), 1.0f, 64.0f);
            pass.ssaoRadius = settingsNode["ssaoRadius"].as<float>(pass.ssaoRadius);
            pass.ssaoBias = settingsNode["ssaoBias"].as<float>(pass.ssaoBias);
            pass.ssaoStrength = settingsNode["ssaoStrength"].as<float>(pass.ssaoStrength);
            pass.ssaoDistance = settingsNode["ssaoDistance"].as<float>(pass.ssaoDistance);
            pass.fogClearDistance = std::max(0.0f, settingsNode["fogClearDistance"].as<float>(pass.fogClearDistance));
            pass.fogDensity = std::max(0.0f, settingsNode["fogDensity"].as<float>(pass.fogDensity));
            pass.fogHeight = settingsNode["fogHeight"].as<float>(pass.fogHeight);
            pass.fogHeightFalloff = std::max(0.001f, settingsNode["fogHeightFalloff"].as<float>(pass.fogHeightFalloff));
            pass.fogMaxOpacity = glm::clamp(settingsNode["fogMaxOpacity"].as<float>(pass.fogMaxOpacity),0.0f,1.0f);
            pass.fogColor = settingsNode["fogColor"].as<Vector3>(pass.fogColor);
            pass.blurStartDistance = std::max(0.0f, settingsNode["blurStartDistance"].as<float>(pass.blurStartDistance));
            pass.blurEndDistance = std::max(pass.blurStartDistance+1.0f,settingsNode["blurEndDistance"].as<float>(pass.blurEndDistance));
            pass.distanceBlurRadius = glm::clamp(settingsNode["distanceBlurRadius"].as<float>(pass.distanceBlurRadius),0.0f,32.0f);
            pass.distanceBlurStrength = glm::clamp(settingsNode["distanceBlurStrength"].as<float>(pass.distanceBlurStrength),0.0f,1.0f);

            const std::string rawShaderPath = ResolveAssetRefPath(passNode["shader"]);
            if (rawShaderPath.empty())
            {
                m_passes.push_back(pass);
                continue;
            }

            std::string shaderPath = rawShaderPath;
            if (shaderPath.size() > 3 && shaderPath.ends_with(".vs"))
                shaderPath = shaderPath.substr(0, shaderPath.size() - 3);
            else if (shaderPath.size() > 3 && shaderPath.ends_with(".fs"))
                shaderPath = shaderPath.substr(0, shaderPath.size() - 3);

            if (pass.name.empty())
                pass.name = GetFileName(shaderPath);
            pass.shaderPath = shaderPath;
            pass.shaderId = AssetManager::LoadShader(shaderPath);

            if (pass.shaderId >= 0)
            {
                if (ShaderAsset *shaderAsset = AssetManager::Get<ShaderAsset>(pass.shaderId))
                {
                    Shader *shader = shaderAsset->GetShader();
                    if (!shader->IsLinked())
                    {
                        shader->AddAttribute("vertexPosition");
                        shader->AddAttribute("vertexUV");
                        shader->Link();
                    }
                }
            }

            m_passes.push_back(pass);
        }

        return true;
    }

    bool PostProcessAsset::Free()
    {
        m_path.clear();
        m_passes.clear();
        m_passes.shrink_to_fit();
        return true;
    }

    struct TextAsset::FontAtlas
    {
        unsigned int texture = 0;
        unsigned int pixelSize = 64;
        bool sdf = true;
        bool fixedStrike = false;
        Character characters[127] = {};
        std::shared_ptr<WebGPU::MaterialImage> image;
        ~FontAtlas() {
#ifdef CANIS_WEBGPU_PREVIEW
            spriteFonts.erase(texture);
#endif
            if (!GraphicsBackend::webGPUOnly && texture != 0) glDeleteTextures(1, &texture);
        }
    };

    bool TextAsset::UsesFixedStrike() const
    {
        return m_atlas && m_atlas->fixedStrike;
    }

    bool TextAsset::Load(std::string _path)
    {
        Free();
        m_path = _path;

#if defined(CANIS_HAS_FREETYPE)
        static constexpr int kGlyphPadding = 2;
        static constexpr unsigned int kSdfPixelSize = 64;
        static std::unordered_map<std::string, std::weak_ptr<FontAtlas>> atlasCache;
        static std::unordered_set<std::string> bitmapFonts;

        FT_Library fontLibrary;
        if (FT_Init_FreeType(&fontLibrary))
        {
            Debug::Error("ERROR::FREETYPE: Could not init FreeType Library");
            return false;
        }

        FT_Face fontFace;
        if (FT_New_Face(fontLibrary, _path.c_str(), 0, &fontFace))
        {
            Debug::Error("ERROR::FREETYPE: Failed to load font: %s", _path.c_str());
            FT_Done_FreeType(fontLibrary);
            return false;
        }

        unsigned int spread = 8;
        FT_Property_Set(fontLibrary, "bsdf", "spread", &spread);
        const bool fixedStrike = !FT_IS_SCALABLE(fontFace) && FT_HAS_FIXED_SIZES(fontFace);
        unsigned int strikePixels = m_fontSize;
        if (fixedStrike)
        {
            const FT_Pos requested = static_cast<FT_Pos>(m_fontSize) * 64;
            const auto* sizes = fontFace->available_sizes;
            const auto* closest = std::min_element(sizes, sizes + fontFace->num_fixed_sizes,
                [requested](const FT_Bitmap_Size& a, const FT_Bitmap_Size& b) {
                    return std::abs(a.y_ppem - requested) < std::abs(b.y_ppem - requested);
                });
            if (FT_Select_Size(fontFace, static_cast<FT_Int>(closest - sizes)))
            {
                FT_Done_Face(fontFace);
                FT_Done_FreeType(fontLibrary);
                return false;
            }
            strikePixels = Max(1u, static_cast<unsigned int>(fontFace->size->metrics.y_ppem));
        }
        auto buildAtlas = [&](bool sdf, unsigned int pixelSize) -> std::shared_ptr<FontAtlas>
        {
            auto atlas = std::make_shared<FontAtlas>();
            atlas->pixelSize = pixelSize; atlas->sdf = sdf;
            atlas->fixedStrike = fixedStrike;
            if (!fixedStrike && FT_Set_Pixel_Sizes(fontFace, 0, pixelSize)) return {};
            int currentX = 0, currentY = 0, maxHeightInRow = 0;
            std::vector<unsigned char> pixels(atlasWidth * atlasHeight * 4, 0);
            for (unsigned char c = 32; c < 127; ++c)
            {
                if (FT_Load_Char(fontFace, c, FT_LOAD_RENDER | (sdf ? FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP : 0))) return {};
                auto& bitmap = fontFace->glyph->bitmap;
                if (bitmap.width == 0 || bitmap.rows == 0) continue;
                // Bitmap-to-SDF also handles overlapping contours in ordinary UI fonts.
                if (sdf && FT_Render_Glyph(fontFace->glyph, FT_RENDER_MODE_SDF)) return {};
                if (bitmap.pixel_mode != FT_PIXEL_MODE_GRAY && bitmap.pixel_mode != FT_PIXEL_MODE_MONO &&
                    bitmap.pixel_mode != FT_PIXEL_MODE_GRAY2 && bitmap.pixel_mode != FT_PIXEL_MODE_GRAY4) return {};
                const int width = static_cast<int>(bitmap.width), height = static_cast<int>(bitmap.rows);
                const int packedWidth = width + kGlyphPadding * 2, packedHeight = height + kGlyphPadding * 2;
                if (currentX + packedWidth > atlasWidth) { currentX = 0; currentY += maxHeightInRow; maxHeightInRow = 0; }
                if (currentY + packedHeight > atlasHeight) return {};
                for (int y = 0; y < height; ++y)
                {
                    const int sourceRow = bitmap.pitch >= 0 ? y : height - 1 - y;
                    const auto* row = bitmap.buffer + sourceRow * std::abs(bitmap.pitch);
                    for (int x = 0; x < width; ++x)
                    {
                        const int index = ((currentY + kGlyphPadding + y) * atlasWidth + currentX + kGlyphPadding + x) * 4;
                        pixels[index] = pixels[index + 1] = pixels[index + 2] = 255;
                        switch (bitmap.pixel_mode)
                        {
                            case FT_PIXEL_MODE_MONO: pixels[index + 3] = ((row[x / 8] >> (7 - x % 8)) & 1) * 255; break;
                            case FT_PIXEL_MODE_GRAY2: pixels[index + 3] = ((row[x / 4] >> (6 - 2 * (x % 4))) & 3) * 85; break;
                            case FT_PIXEL_MODE_GRAY4: pixels[index + 3] = ((row[x / 2] >> (4 - 4 * (x % 2))) & 15) * 17; break;
                            default: pixels[index + 3] = row[x]; break;
                        }
                    }
                }
                auto& character = atlas->characters[c];
                character.imageSize = Vector2(width, height);
                character.imageBearing = Vector2(fontFace->glyph->bitmap_left, fontFace->glyph->bitmap_top);
                character.atlasPos = Vector2(float(currentX + kGlyphPadding) / atlasWidth, float(currentY + kGlyphPadding) / atlasHeight);
                character.atlasSize = Vector2(float(width) / atlasWidth, float(height) / atlasHeight);
                currentX += packedWidth; maxHeightInRow = std::max(maxHeightInRow, packedHeight);
            }
            if (GraphicsBackend::webGPUOnly) atlas->texture = NextImageHandle();
            else
            {
            glGenTextures(1, &atlas->texture); glBindTexture(GL_TEXTURE_2D, atlas->texture);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, atlasWidth, atlasHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            const GLint filter = fixedStrike ? GL_NEAREST : GL_LINEAR;
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter); glBindTexture(GL_TEXTURE_2D, 0);
            }
#ifdef CANIS_WEBGPU_PREVIEW
            if (auto device = WebGPU::editorDevice())
            {
                WebGPU::ImageSettings settings;
                settings.u=settings.v=WebGPU::Address::Clamp;
                settings.filter=fixedStrike ? WebGPU::Filter::Point : WebGPU::Filter::Bilinear;
                settings.mips=false;
                atlas->image=WebGPU::uploadMaterialImage(device,atlasWidth,atlasHeight,pixels.data(),settings);
                spriteFonts[atlas->texture]=atlas->image;
            }
#endif
            Debug::Log("FONT_ATLAS mode=%s base=%u font=%s", sdf ? "sdf" : "bitmap", pixelSize, _path.c_str());
            return atlas;
        };
        const bool useSdf = !fixedStrike && !bitmapFonts.contains(_path);
        const unsigned int atlasSize = useSdf ? kSdfPixelSize : strikePixels;
        std::string key = _path + (useSdf ? ":sdf" : ":bitmap:" + std::to_string(atlasSize));
        m_atlas = atlasCache[key].lock();
        if (!m_atlas)
        {
            m_atlas = buildAtlas(useSdf, atlasSize);
            if (!m_atlas && useSdf)
            {
                Debug::Warning("SDF rendering unavailable for '%s'; using bitmap text", _path.c_str());
                bitmapFonts.insert(_path); key = _path + ":bitmap:" + std::to_string(m_fontSize);
                m_atlas = buildAtlas(false, m_fontSize);
            }
            if (m_atlas) atlasCache[key] = m_atlas;
        }
        if (!m_atlas) { FT_Done_Face(fontFace); FT_Done_FreeType(fontLibrary); return false; }
        m_texture = m_atlas->texture; m_sdf = m_atlas->sdf;
        if (!fixedStrike) FT_Set_Pixel_Sizes(fontFace, 0, m_fontSize);
        const float imageScale = float(m_fontSize) / m_atlas->pixelSize;
        for (unsigned char c = 32; c < 127; ++c)
        {
            // Preserve hinted advance/line metrics; only the glyph image is rescaled.
            if (FT_Load_Char(fontFace, c, FT_LOAD_RENDER)) continue;
            Character character = m_atlas->characters[c];
            character.sizeX = fontFace->glyph->bitmap.width; character.sizeY = fontFace->glyph->bitmap.rows;
            character.bearingX = fontFace->glyph->bitmap_left; character.bearingY = fontFace->glyph->bitmap_top;
            character.advance = static_cast<unsigned int>(fontFace->glyph->advance.x);
            if (fixedStrike && imageScale != 1.0f)
            {
                character.sizeX = std::lround(character.sizeX * imageScale);
                character.sizeY = std::lround(character.sizeY * imageScale);
                character.bearingX = std::lround(character.bearingX * imageScale);
                character.bearingY = std::lround(character.bearingY * imageScale);
                character.advance = std::lround(character.advance * imageScale);
            }
            character.imageSize *= imageScale; character.imageBearing *= imageScale;
            characters[c] = character;
        }

        FT_Done_Face(fontFace);
        FT_Done_FreeType(fontLibrary);

        if (GraphicsBackend::webGPUOnly) return true;
        glGenVertexArrays(1, &m_vao);
        glGenBuffers(1, &m_vbo);
        glBindVertexArray(m_vao);
        glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(float) * 6 * 4, NULL, GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 4 * sizeof(float), 0);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(0);

        return true;
#else
        Debug::Error("TextAsset::Load called but engine was built without FreeType support.");
        return false;
#endif
    }

    bool TextAsset::Free()
    {
        if (m_vbo != 0)
            glDeleteBuffers(1, &m_vbo);

        if (m_vao != 0)
            glDeleteVertexArrays(1, &m_vao);

        m_vbo = m_vao = m_texture = 0;
        m_atlas.reset(); m_sdf = false;

        return true;
    }

    bool AudioClipAsset::Load(std::string _path)
    {
        Free();

        const std::string extension = ToLower(GetFileExtension(_path));
        std::vector<float> samples;
        bool loaded = false;

        if (extension == "wav")
        {
            loaded = LoadWaveAudioSamples(_path, samples);
        }
        else if (extension == "ogg")
        {
            loaded = LoadOggAudioSamples(_path, samples);
        }
        else
        {
            Debug::Warning("Unsupported audio format '%s' for clip '%s'. Supported formats: .wav, .ogg", extension.c_str(), _path.c_str());
        }

        if (!loaded)
        {
            Free();
            return false;
        }

        m_path = _path;
        m_samples = std::make_shared<const std::vector<float>>(std::move(samples));
        m_sampleRate = Audio::GetMixSpec().freq;
        m_channels = Audio::GetMixSpec().channels;
        return true;
    }

    bool AudioClipAsset::Free()
    {
        m_path.clear();
        m_samples.reset();
        m_sampleRate = 0;
        m_channels = 0;
        return true;
    }

    std::string FileTypeToString(MetaFileAsset::FileType _type)
    {
        switch (_type)
        {
            case MetaFileAsset::FileType::FRAGMENT:
                return "FRAGMENT";
            case MetaFileAsset::FileType::VERTEX:
                return "VERTEX";
            case MetaFileAsset::FileType::TEXTURE:
                return "TEXTURE";
            case MetaFileAsset::FileType::AUDIO:
                return "AUDIO";
            case MetaFileAsset::FileType::SCENE:
                return "SCENE";
            case MetaFileAsset::FileType::ANIMATIONCLIP2D:
                return "ANIMATIONCLIP2D";
            case MetaFileAsset::FileType::ANIMATIONCLIP:
                return "ANIMATIONCLIP";
            case MetaFileAsset::FileType::ANIMATORCONTROLLER:
                return "ANIMATORCONTROLLER";
            case MetaFileAsset::FileType::MODEL:
                return "MODEL";
            case MetaFileAsset::FileType::MATERIAL:
                return "MATERIAL";
            case MetaFileAsset::FileType::SKYBOX:
                return "SKYBOX";
            case MetaFileAsset::FileType::POSTPROCESS:
                return "POSTPROCESS";
            case MetaFileAsset::FileType::SHADERGRAPH:
                return "SHADERGRAPH";
            case MetaFileAsset::FileType::CSHARP:
                return "CSHARP";
            case MetaFileAsset::FileType::TERRAIN:
                return "TERRAIN";
            case MetaFileAsset::FileType::TILETERRAIN:
                return "TILETERRAIN";
            default:
                return "FILE_UNKNOWN";
        }
    }

    MetaFileAsset::FileType StringToFileType(std::string _type)
    {
        if (_type == "FRAGMENT")
            return MetaFileAsset::FileType::FRAGMENT;
        else if (_type == "VERTEX")
            return MetaFileAsset::FileType::VERTEX;
        else if (_type == "TEXTURE")
            return MetaFileAsset::FileType::TEXTURE;
        else if (_type == "AUDIO")
            return MetaFileAsset::FileType::AUDIO;
        else if (_type == "SCENE")
            return MetaFileAsset::FileType::SCENE;
        else if (_type == "ANIMATIONCLIP2D")
            return MetaFileAsset::FileType::ANIMATIONCLIP2D;
        else if (_type == "ANIMATIONCLIP")
            return MetaFileAsset::FileType::ANIMATIONCLIP;
        else if (_type == "ANIMATORCONTROLLER")
            return MetaFileAsset::FileType::ANIMATORCONTROLLER;
        else if (_type == "MODEL")
            return MetaFileAsset::FileType::MODEL;
        else if (_type == "MATERIAL")
            return MetaFileAsset::FileType::MATERIAL;
        else if (_type == "SKYBOX")
            return MetaFileAsset::FileType::SKYBOX;
        else if (_type == "POSTPROCESS")
            return MetaFileAsset::FileType::POSTPROCESS;
        else if (_type == "SHADERGRAPH")
            return MetaFileAsset::FileType::SHADERGRAPH;
        else if (_type == "CSHARP")
            return MetaFileAsset::FileType::CSHARP;
        else if (_type == "TERRAIN")
            return MetaFileAsset::FileType::TERRAIN;
        else if (_type == "TILETERRAIN")
            return MetaFileAsset::FileType::TILETERRAIN;
        else
            return MetaFileAsset::FileType::FILE_UNKNOWN;
    }
    
    void MetaFileAsset::CreateMetaFile(std::string _path)
    {
        SDL_PathInfo info;

        if (SDL_GetPathInfo(_path.c_str(), &info))
        {
            path = _path;
            name = GetFileName(_path);
            extension = ToLower(GetFileExtension(_path));

            if (extension == "png" || extension == "jpg" || extension == "jpeg" || extension == "bmp" || extension == "tga")
                type = FileType::TEXTURE;
            else if (extension == "wav" || extension == "ogg")
                type = FileType::AUDIO;
            else if (extension == "scene")
                type = FileType::SCENE;
            else if (extension == "fs")
                type = FileType::FRAGMENT;
            else if (extension == "vs")
                type = FileType::VERTEX;
            else if (extension == "ac2d" || extension == "anim")
                type = FileType::ANIMATIONCLIP2D;
            else if (extension == "animclip")
                type = FileType::ANIMATIONCLIP;
            else if (extension == "animator")
                type = FileType::ANIMATORCONTROLLER;
            else if (extension == "gltf" || extension == "glb" || extension == "obj")
                type = FileType::MODEL;
            else if (extension == "material")
                type = FileType::MATERIAL;
            else if (extension == "skybox")
                type = FileType::SKYBOX;
            else if (extension == "postprocess")
                type = FileType::POSTPROCESS;
            else if (extension == "shadergraph")
                type = FileType::SHADERGRAPH;
            else if (extension == "cs")
                type = FileType::CSHARP;
            else if (extension == "terrain")
                type = FileType::TERRAIN;
            else if (extension == "tileterrain")
                type = FileType::TILETERRAIN;
            else
                type = FileType::FILE_UNKNOWN;

            size = info.size;
            modified = info.modify_time;

            Save();
        }
    }

    void MetaFileAsset::Save()
    {
        YAML::Node node;
        if (std::filesystem::exists(path + ".meta"))
        {
            try
            {
                node = YAML::LoadFile(path + ".meta");
                if (!node.IsMap()) throw std::runtime_error("metadata must be a map");
            }
            catch (const std::exception &error)
            {
                // A scan/refresh must not discard authored import fields or
                // replace damaged metadata (and its UUID) with a fresh document.
                Debug::Warning("Cannot refresh metadata '%s': %s", (path + ".meta").c_str(), error.what());
                return;
            }
        }
        node["FileType"] = FileTypeToString(type);
        node["UUID"] = std::to_string(uuid);
        node["name"] = name;
        node["extension"] = extension;
        node["size"] = size;
        node["modified"] = modified;

        std::ofstream fout(path + ".meta");
        fout << node;
    }

    bool MetaFileAsset::LoadExisting(const std::string &_path)
    {
        YAML::Node root = YAML::LoadFile(_path+".meta");
        type = StringToFileType(root["FileType"].as<std::string>());
        uuid = root["UUID"].as<uint64_t>(0);
        path = _path;
        name = root["name"].as<std::string>();
        extension = ToLower(root["extension"].as<std::string>(GetFileExtension(_path)));
        // Older sidecars may omit scanner fields. Keep the UUID and let
        // the next import refresh the file statistics.
        size = root["size"].as<u64>(0);
        modified = root["modified"].as<i64>(0);
        if (type == FileType::FILE_UNKNOWN && extension == "cs") type = FileType::CSHARP;
        if (type == FileType::FILE_UNKNOWN && (extension == "gltf" || extension == "glb" || extension == "obj"))
            type = FileType::MODEL;
        return true;
    }

    bool MetaFileAsset::Load(std::string _path)
    {
        if (FileExists((_path + ".meta").c_str()))LoadExisting(_path);
        else CreateMetaFile(_path);
        return false;
    }

    namespace
    {
        bool LoadTinyGLTFImageData(
            tinygltf::Image *_image,
            const int /*_imageIndex*/,
            std::string *_error,
            std::string* /*_warning*/,
            int /*_reqWidth*/,
            int /*_reqHeight*/,
            const unsigned char *_bytes,
            int _size,
            void* /*_userPointer*/)
        {
            if (_image == nullptr || _bytes == nullptr || _size <= 0)
            {
                if (_error != nullptr)
                    *_error += "Invalid glTF image payload.\n";
                return false;
            }

            // External textures are loaded through AssetManager when a rendered
            // primitive needs them. Decoding every image here repeats that work
            // (including unused materials) and retains a second RGBA copy per model.
            // Embedded/data-URI images still need decoding for texture extraction.
            if (!_image->uri.empty() && _image->uri.rfind("data:", 0) != 0)
                return true;

            int width = 0;
            int height = 0;
            int channels = 0;
            // glTF UVs use the image's top-left origin. Other texture loads
            // leave stb's vertical-flip flag enabled; do not inherit it here.
            stbi_set_flip_vertically_on_load(false);
            stbi_uc* decoded = stbi_load_from_memory(_bytes, _size, &width, &height, &channels, 4);
            stbi_set_flip_vertically_on_load(true);
            if (decoded == nullptr)
            {
                if (_error != nullptr)
                {
                    *_error += "Failed to decode glTF image data";
                    if (const char* reason = stbi_failure_reason())
                    {
                        *_error += ": ";
                        *_error += reason;
                    }
                    *_error += "\n";
                }
                return false;
            }

            _image->width = width;
            _image->height = height;
            _image->component = 4;
            _image->bits = 8;
            _image->pixel_type = TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE;
            _image->image.assign(decoded, decoded + (width * height * 4));

            stbi_image_free(decoded);
            return true;
        }

        float ReadScalarAsFloat(const unsigned char *_data, int _componentType, bool _normalized)
        {
            switch (_componentType)
            {
                case TINYGLTF_COMPONENT_TYPE_FLOAT:
                    return *reinterpret_cast<const float*>(_data);
                case TINYGLTF_COMPONENT_TYPE_DOUBLE:
                    return static_cast<float>(*reinterpret_cast<const double*>(_data));
                case TINYGLTF_COMPONENT_TYPE_BYTE:
                {
                    const int8_t value = *reinterpret_cast<const int8_t*>(_data);
                    if (_normalized)
                        return std::fmax(-1.0f, value / 127.0f);
                    return static_cast<float>(value);
                }
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE:
                {
                    const uint8_t value = *reinterpret_cast<const uint8_t*>(_data);
                    if (_normalized)
                        return value / 255.0f;
                    return static_cast<float>(value);
                }
                case TINYGLTF_COMPONENT_TYPE_SHORT:
                {
                    const int16_t value = *reinterpret_cast<const int16_t*>(_data);
                    if (_normalized)
                        return std::fmax(-1.0f, value / 32767.0f);
                    return static_cast<float>(value);
                }
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT:
                {
                    const uint16_t value = *reinterpret_cast<const uint16_t*>(_data);
                    if (_normalized)
                        return value / 65535.0f;
                    return static_cast<float>(value);
                }
                case TINYGLTF_COMPONENT_TYPE_INT:
                    return static_cast<float>(*reinterpret_cast<const int32_t*>(_data));
                case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT:
                    return static_cast<float>(*reinterpret_cast<const uint32_t*>(_data));
                default:
                    return 0.0f;
            }
        }

        bool ReadAccessorFloats(const tinygltf::Model &_model, const tinygltf::Accessor &_accessor, std::vector<float> &_values);

        // Zeros or a full base, with some elements replaced. Shape keys are usually written like this.
        bool ReadSparseAccessorFloats(const tinygltf::Model &_model, const tinygltf::Accessor &_accessor, std::vector<float> &_values)
        {
            const int components = tinygltf::GetNumComponentsInType(_accessor.type);
            if (components <= 0 || _accessor.count > (size_t(1) << 28) / size_t(components))
                return false;
            if (_accessor.bufferView >= 0)
            {
                tinygltf::Accessor base = _accessor;
                base.sparse.isSparse = false;
                if (!ReadAccessorFloats(_model, base, _values)) return false;
            }
            else
                _values.assign(_accessor.count * size_t(components), 0.0f);
            if (!_accessor.sparse.isSparse) return true;
            tinygltf::Accessor ids, values;
            ids.count = values.count = size_t(std::max(_accessor.sparse.count, 0));
            ids.type = TINYGLTF_TYPE_SCALAR;
            ids.componentType = _accessor.sparse.indices.componentType;
            ids.bufferView = _accessor.sparse.indices.bufferView;
            ids.byteOffset = _accessor.sparse.indices.byteOffset;
            values.type = _accessor.type;
            values.componentType = _accessor.componentType;
            values.normalized = _accessor.normalized;
            values.bufferView = _accessor.sparse.values.bufferView;
            values.byteOffset = _accessor.sparse.values.byteOffset;
            std::vector<float> at, with;
            if (ids.bufferView < 0 || values.bufferView < 0 || !ReadAccessorFloats(_model, ids, at) ||
                !ReadAccessorFloats(_model, values, with))
                return false;
            for (size_t i = 0; i < at.size(); ++i)
            {
                if (at[i] < 0 || size_t(at[i]) >= _accessor.count) return false;
                std::copy_n(with.begin() + i * components, components, _values.begin() + size_t(at[i]) * components);
            }
            return true;
        }

        bool ReadAccessorFloats(const tinygltf::Model &_model, const tinygltf::Accessor &_accessor, std::vector<float> &_values)
        {
            if (_accessor.sparse.isSparse || _accessor.bufferView < 0)
                return ReadSparseAccessorFloats(_model, _accessor, _values);
            if (_accessor.bufferView >= (int)_model.bufferViews.size())
                return false;

            const tinygltf::BufferView &bufferView = _model.bufferViews[_accessor.bufferView];
            if (bufferView.buffer < 0 || bufferView.buffer >= (int)_model.buffers.size())
                return false;

            const tinygltf::Buffer &buffer = _model.buffers[bufferView.buffer];
            const int componentsPerElement = tinygltf::GetNumComponentsInType(_accessor.type);
            const int componentSize = tinygltf::GetComponentSizeInBytes(_accessor.componentType);
            if (componentsPerElement <= 0 || componentSize <= 0)
                return false;

            int stride = _accessor.ByteStride(bufferView);
            if (stride <= 0)
                stride = componentsPerElement * componentSize;

            const size_t byteOffset = static_cast<size_t>(bufferView.byteOffset) + static_cast<size_t>(_accessor.byteOffset);
            if (byteOffset >= buffer.data.size())
                return false;

            if (_accessor.count && byteOffset + (_accessor.count - 1) * size_t(stride) +
                    size_t(componentsPerElement * componentSize) > buffer.data.size())
                return false;
            const unsigned char *base = buffer.data.data() + byteOffset;
            _values.resize(static_cast<size_t>(_accessor.count) * static_cast<size_t>(componentsPerElement));

            for (size_t i = 0; i < _accessor.count; ++i)
            {
                const unsigned char *element = base + i * static_cast<size_t>(stride);
                for (int c = 0; c < componentsPerElement; ++c)
                {
                    const unsigned char *component = element + c * static_cast<size_t>(componentSize);
                    _values[i * static_cast<size_t>(componentsPerElement) + static_cast<size_t>(c)] =
                        ReadScalarAsFloat(component, _accessor.componentType, _accessor.normalized);
                }
            }

            return true;
        }

        bool ReadAccessorIndices(const tinygltf::Model &_model, const tinygltf::Accessor &_accessor, std::vector<unsigned int> &_indices)
        {
            std::vector<float> values;
            if (!ReadAccessorFloats(_model, _accessor, values))
                return false;

            _indices.resize(values.size());
            for (size_t i = 0; i < values.size(); ++i)
            {
                const float value = values[i];
                _indices[i] = (value < 0.0f) ? 0u : static_cast<unsigned int>(value);
            }

            return true;
        }

        std::vector<Vector4> ConvertToVec4(const std::vector<float> &_values, int _components)
        {
            std::vector<Vector4> out;
            if (_components <= 0)
                return out;

            out.resize(_values.size() / static_cast<size_t>(_components));
            for (size_t i = 0; i < out.size(); ++i)
            {
                const size_t base = i * static_cast<size_t>(_components);
                Vector4 value = Vector4(0.0f);
                if (_components > 0) value.x = _values[base + 0];
                if (_components > 1) value.y = _values[base + 1];
                if (_components > 2) value.z = _values[base + 2];
                if (_components > 3) value.w = _values[base + 3];
                out[i] = value;
            }

            return out;
        }

        Matrix4 MatrixFromNode(const tinygltf::Node &_node)
        {
            Matrix4 matrix = Matrix4(1.0f);

            if (_node.matrix.size() == 16)
            {
                for (size_t i = 0; i < 16; ++i)
                    matrix[i / 4][i % 4] = static_cast<float>(_node.matrix[i]);
                return matrix;
            }

            Vector3 translation = Vector3(0.0f);
            Vector4 rotation = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
            Vector3 scale = Vector3(1.0f);

            if (_node.translation.size() == 3)
                translation = Vector3(
                    static_cast<float>(_node.translation[0]),
                    static_cast<float>(_node.translation[1]),
                    static_cast<float>(_node.translation[2]));

            if (_node.rotation.size() == 4)
                rotation = Vector4(
                    static_cast<float>(_node.rotation[0]),
                    static_cast<float>(_node.rotation[1]),
                    static_cast<float>(_node.rotation[2]),
                    static_cast<float>(_node.rotation[3]));

            if (_node.scale.size() == 3)
                scale = Vector3(
                    static_cast<float>(_node.scale[0]),
                    static_cast<float>(_node.scale[1]),
                    static_cast<float>(_node.scale[2]));

            const glm::quat q = glm::normalize(glm::quat(rotation.w, rotation.x, rotation.y, rotation.z));
            return glm::translate(Matrix4(1.0f), translation) * glm::mat4_cast(q) * glm::scale(Matrix4(1.0f), scale);
        }

        std::string SanitizeEmbeddedTextureName(std::string _name)
        {
            if (_name.empty())
                return "embedded_texture";

            for (char &c : _name)
            {
                const bool valid =
                    (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') ||
                    c == '_' ||
                    c == '-';

                if (!valid)
                    c = '_';
            }

            return _name;
        }

        bool WriteRgbaTga(
            const std::filesystem::path &_path,
            int _width,
            int _height,
            const std::vector<unsigned char> &_rgbaPixels)
        {
            if (_width <= 0 || _height <= 0 || _rgbaPixels.size() < static_cast<std::size_t>(_width * _height * 4))
                return false;

            std::ofstream out(_path, std::ios::binary);
            if (!out.is_open())
                return false;

            unsigned char header[18] = {};
            header[2] = 2;
            header[12] = static_cast<unsigned char>(_width & 0xFF);
            header[13] = static_cast<unsigned char>((_width >> 8) & 0xFF);
            header[14] = static_cast<unsigned char>(_height & 0xFF);
            header[15] = static_cast<unsigned char>((_height >> 8) & 0xFF);
            header[16] = 32;
            header[17] = 0x20;
            out.write(reinterpret_cast<const char *>(header), sizeof(header));

            for (int y = 0; y < _height; ++y)
            {
                for (int x = 0; x < _width; ++x)
                {
                    const std::size_t offset = static_cast<std::size_t>((y * _width + x) * 4);
                    const unsigned char bgra[4] = {
                        _rgbaPixels[offset + 2],
                        _rgbaPixels[offset + 1],
                        _rgbaPixels[offset + 0],
                        _rgbaPixels[offset + 3]
                    };
                    out.write(reinterpret_cast<const char *>(bgra), sizeof(bgra));
                }
            }

            return out.good();
        }

        std::string ExtractEmbeddedTexture(
            const tinygltf::Image &_image,
            int _imageIndex,
            const std::filesystem::path &_modelPath)
        {
            if (_image.image.empty() || _image.width <= 0 || _image.height <= 0)
                return "";

            if (_image.component != 4)
            {
                Debug::Warning("Embedded texture has %d channels. Only RGBA embedded textures are supported for extraction.", _image.component);
                return "";
            }

            const std::filesystem::path modelDirectory = _modelPath.parent_path();
            const std::string modelStem = _modelPath.stem().string().empty() ? "model" : _modelPath.stem().string();
            const std::filesystem::path textureDirectory = modelDirectory / (modelStem + "_textures");

            std::string textureName = _image.name;
            if (textureName.empty())
                textureName = "embedded_texture_" + std::to_string(_imageIndex);
            textureName = SanitizeEmbeddedTextureName(textureName);

            const std::filesystem::path texturePath = textureDirectory / (textureName + ".tga");

            std::error_code ec;
            std::filesystem::create_directories(textureDirectory, ec);
            if (ec)
            {
                Debug::Warning("Failed to create embedded texture directory '%s': %s", textureDirectory.generic_string().c_str(), ec.message().c_str());
                return "";
            }

            if (!std::filesystem::exists(texturePath))
            {
                if (!WriteRgbaTga(texturePath, _image.width, _image.height, _image.image))
                {
                    Debug::Warning("Failed to write embedded texture '%s'.", texturePath.generic_string().c_str());
                    return "";
                }
            }

            const std::string outputPath = texturePath.generic_string();
            (void)AssetManager::GetMetaFile(outputPath);
            return outputPath;
        }

        std::string ResolveTexturePath(
            const tinygltf::Model &_gltfModel,
            const tinygltf::Primitive &_primitive,
            const std::filesystem::path &_modelPath)
        {
            if (_primitive.material < 0 || _primitive.material >= (int)_gltfModel.materials.size())
                return "";

            const tinygltf::Material &material = _gltfModel.materials[_primitive.material];
            const int textureIndex = material.pbrMetallicRoughness.baseColorTexture.index;
            if (textureIndex < 0 || textureIndex >= (int)_gltfModel.textures.size())
                return "";

            const tinygltf::Texture &texture = _gltfModel.textures[textureIndex];
            if (texture.source < 0 || texture.source >= (int)_gltfModel.images.size())
                return "";

            const tinygltf::Image &image = _gltfModel.images[texture.source];
            if (image.uri.empty() || image.uri.rfind("data:", 0) == 0)
            {
                return ExtractEmbeddedTexture(image, texture.source, _modelPath);
            }

            const std::filesystem::path modelDirectory = _modelPath.parent_path();
            std::string decodedUri;tinygltf::URIDecode(image.uri,&decodedUri,nullptr);
            std::filesystem::path texturePath = modelDirectory / decodedUri;
            // Match material-file paths so the shared texture cache can reuse
            // assets referenced through a model-relative ../ path.
            return texturePath.lexically_normal().generic_string();
        }

        Vector4 EvaluateAnimationSampler(const ModelAsset::AnimationSampler3D &_sampler, float _time, bool _rotation)
        {
            if (_sampler.inputs.empty() || _sampler.outputs.empty())
                return _rotation ? Vector4(0.0f, 0.0f, 0.0f, 1.0f) : Vector4(0.0f);

            const size_t keyCount = _sampler.inputs.size();
            const size_t step = _sampler.cubicSpline ? 3u : 1u;

            auto valueAt = [&](size_t _index) -> Vector4
            {
                const size_t outputIndex = _sampler.cubicSpline ? (_index * 3u + 1u) : _index;
                if (outputIndex < _sampler.outputs.size())
                    return _sampler.outputs[outputIndex];
                return _rotation ? Vector4(0.0f, 0.0f, 0.0f, 1.0f) : Vector4(0.0f);
            };

            if (keyCount == 1 || _time <= _sampler.inputs.front())
            {
                if (!_rotation)
                    return valueAt(0u);

                const Vector4 value = valueAt(0u);
                const glm::quat q = glm::normalize(glm::quat(value.w, value.x, value.y, value.z));
                return Vector4(q.x, q.y, q.z, q.w);
            }

            if (_time >= _sampler.inputs.back())
            {
                if (!_rotation)
                    return valueAt(keyCount - 1u);

                const Vector4 value = valueAt(keyCount - 1u);
                const glm::quat q = glm::normalize(glm::quat(value.w, value.x, value.y, value.z));
                return Vector4(q.x, q.y, q.z, q.w);
            }

            size_t rightKey = 1u;
            while (rightKey < keyCount && _time > _sampler.inputs[rightKey])
                ++rightKey;

            const size_t leftKey = rightKey - 1u;
            const float startTime = _sampler.inputs[leftKey];
            const float endTime = _sampler.inputs[rightKey];
            const float segmentDuration = endTime - startTime;
            const float t = (segmentDuration > 0.0f) ? ((_time - startTime) / segmentDuration) : 0.0f;

            const Vector4 v0 = valueAt(leftKey);
            const Vector4 v1 = valueAt(rightKey);

            if (_sampler.interpolation == "STEP")
            {
                if (!_rotation)
                    return v0;

                const glm::quat q = glm::normalize(glm::quat(v0.w, v0.x, v0.y, v0.z));
                return Vector4(q.x, q.y, q.z, q.w);
            }

            if (_sampler.cubicSpline)
            {
                const size_t leftBase = leftKey * step;
                const size_t rightBase = rightKey * step;

                const Vector4 outTangent = _sampler.outputs[leftBase + 2u] * segmentDuration;
                const Vector4 inTangent = _sampler.outputs[rightBase + 0u] * segmentDuration;

                const float t2 = t * t;
                const float t3 = t2 * t;
                const float h00 = 2.0f * t3 - 3.0f * t2 + 1.0f;
                const float h10 = t3 - 2.0f * t2 + t;
                const float h01 = -2.0f * t3 + 3.0f * t2;
                const float h11 = t3 - t2;

                const Vector4 value = (v0 * h00) + (outTangent * h10) + (v1 * h01) + (inTangent * h11);
                if (!_rotation)
                    return value;

                const glm::quat q = glm::normalize(glm::quat(value.w, value.x, value.y, value.z));
                return Vector4(q.x, q.y, q.z, q.w);
            }

            if (_rotation)
            {
                const glm::quat q0 = glm::normalize(glm::quat(v0.w, v0.x, v0.y, v0.z));
                const glm::quat q1 = glm::normalize(glm::quat(v1.w, v1.x, v1.y, v1.z));
                const glm::quat q = glm::normalize(glm::slerp(q0, q1, t));
                return Vector4(q.x, q.y, q.z, q.w);
            }

            return v0 + ((v1 - v0) * t);
        }

        // glTF writes all weights of the first key time, then of the second. Cubic curves have
        // the in-tangents, the values and the out-tangents of each.
        void SampleShapeWeights(const ModelAsset::AnimationSampler3D &_sampler, float _time, size_t _count, float *_weights)
        {
            const size_t keys = _sampler.inputs.size();
            const size_t block = _sampler.cubicSpline ? 3 : 1;
            if (!keys || !_count) return;
            // A mesh with more keys than the engine keeps still has them all in its curves.
            const size_t stride = _sampler.weights.size() / (keys * block);
            if (stride < _count) return;
            auto row = [&](size_t key, size_t part) { return &_sampler.weights[(key * block + part) * stride]; };
            const size_t value = _sampler.cubicSpline ? 1 : 0;
            const size_t right = std::upper_bound(_sampler.inputs.begin(), _sampler.inputs.end(), _time) - _sampler.inputs.begin();
            if (right == 0 || right == keys || _sampler.interpolation == "STEP")
            {
                std::copy_n(row(right ? right - 1 : 0, value), _count, _weights);
                return;
            }
            const float start = _sampler.inputs[right - 1], length = _sampler.inputs[right] - start;
            const float t = length > 0 ? (_time - start) / length : 0.0f;
            const float *a = row(right - 1, value), *b = row(right, value);
            if (!_sampler.cubicSpline)
            {
                for (size_t k = 0; k < _count; ++k) _weights[k] = a[k] + (b[k] - a[k]) * t;
                return;
            }
            const float *out = row(right - 1, 2), *in = row(right, 0);
            const float t2 = t * t, t3 = t2 * t;
            for (size_t k = 0; k < _count; ++k)
                _weights[k] = a[k] * (2 * t3 - 3 * t2 + 1) + out[k] * length * (t3 - 2 * t2 + t) +
                              b[k] * (3 * t2 - 2 * t3) + in[k] * length * (t3 - t2);
        }
    } // namespace

    bool ModelAsset::Load(std::string _path)
    {
        AssetLoadTimer timing{"model",_path};
        m_path = _path;
        FreePrimitives();
        m_nodes.clear();
        m_sceneRoots.clear();
        m_skins.clear();
        m_shapeKeys.clear(); m_hasDetails = false;
        m_animations.clear();
        m_materialSlotNames.clear();
        m_bindTranslations.clear();
        m_bindRotations.clear();
        m_bindScales.clear();
        m_bindLocalMatrices.clear();

        const std::string extension = ToLower(GetFileExtension(_path));
        if (extension == "obj" || extension == "cmodel")
        {
            std::vector<PrimitiveBuild3D> primitives = {};
            std::vector<std::string> materialSlotNames = {};
            if (!(extension == "obj" ? LoadOBJPrimitives(_path, primitives, materialSlotNames)
                                     : ReadCombinedModelGeometry(_path, primitives, materialSlotNames)))
                return false;

            if (!SetRuntimePrimitives(primitives, materialSlotNames))
                return false;

            m_path = _path;
            return true;
        }

        if (extension != "gltf" && extension != "glb")
        {
            Debug::Warning("Unsupported model format '%s' for '%s'.", extension.c_str(), _path.c_str());
            return false;
        }

        tinygltf::TinyGLTF loader;
        loader.SetImageLoader(LoadTinyGLTFImageData, nullptr);
        tinygltf::Model gltfModel;
        std::string error;
        std::string warning;

        bool loaded = false;
        if (extension == "glb")
            loaded = loader.LoadBinaryFromFile(&gltfModel, &error, &warning, _path);
        else
            loaded = loader.LoadASCIIFromFile(&gltfModel, &error, &warning, _path);

        if (!warning.empty())
            Debug::Warning("tinygltf: %s", warning.c_str());

        if (!loaded)
        {
            Debug::Warning("Failed to load glTF mesh %s. Error: %s", _path.c_str(), error.c_str());
            return false;
        }

        m_nodes.resize(gltfModel.nodes.size());
        m_bindTranslations.resize(gltfModel.nodes.size(), Vector3(0.0f));
        m_bindRotations.resize(gltfModel.nodes.size(), Vector4(0.0f, 0.0f, 0.0f, 1.0f));
        m_bindScales.resize(gltfModel.nodes.size(), Vector3(1.0f));
        m_bindLocalMatrices.resize(gltfModel.nodes.size(), Matrix4(1.0f));

        for (size_t i = 0; i < gltfModel.nodes.size(); ++i)
        {
            const tinygltf::Node &gltfNode = gltfModel.nodes[i];
            Node3D node;
            node.name = gltfNode.name;
            node.mesh = gltfNode.mesh;
            node.skin = gltfNode.skin;
            node.hasMatrix = (gltfNode.matrix.size() == 16);

            if (gltfNode.translation.size() == 3)
            {
                node.translation = Vector3(
                    static_cast<float>(gltfNode.translation[0]),
                    static_cast<float>(gltfNode.translation[1]),
                    static_cast<float>(gltfNode.translation[2]));
            }

            if (gltfNode.rotation.size() == 4)
            {
                node.rotation = Vector4(
                    static_cast<float>(gltfNode.rotation[0]),
                    static_cast<float>(gltfNode.rotation[1]),
                    static_cast<float>(gltfNode.rotation[2]),
                    static_cast<float>(gltfNode.rotation[3]));
            }

            if (gltfNode.scale.size() == 3)
            {
                node.scale = Vector3(
                    static_cast<float>(gltfNode.scale[0]),
                    static_cast<float>(gltfNode.scale[1]),
                    static_cast<float>(gltfNode.scale[2]));
            }

            for (int child : gltfNode.children)
                node.children.push_back(child);

            node.localMatrix = MatrixFromNode(gltfNode);
            node.globalMatrix = node.localMatrix;

            m_bindTranslations[i] = node.translation;
            m_bindRotations[i] = node.rotation;
            m_bindScales[i] = node.scale;
            m_bindLocalMatrices[i] = node.localMatrix;
            if (node.mesh >= 0 && node.mesh < (int)gltfModel.meshes.size())
            {
                const auto &mesh = gltfModel.meshes[node.mesh];
                size_t count = 0;
                for (const auto &primitive : mesh.primitives) count = std::max(count, primitive.targets.size());
                if (count > MaxShapeKeys)
                {
                    Debug::Warning("%s: mesh %s has %d shape keys. The first %d are used.", _path.c_str(),
                                   mesh.name.c_str(), int(count), int(MaxShapeKeys));
                    count = MaxShapeKeys;
                }
                if (count)
                {
                    node.firstShapeKey = static_cast<i32>(m_shapeKeys.size());
                    node.shapeKeyCount = static_cast<i32>(count);
                    const auto &weights = gltfNode.weights.empty() ? mesh.weights : gltfNode.weights;
                    const bool named = mesh.extras.IsObject() && mesh.extras.Has("targetNames") &&
                                       mesh.extras.Get("targetNames").IsArray();
                    for (size_t k = 0; k < count; ++k)
                    {
                        ShapeKey3D key;
                        key.node = static_cast<i32>(i);
                        if (named && k < mesh.extras.Get("targetNames").ArrayLen() &&
                            mesh.extras.Get("targetNames").Get(int(k)).IsString())
                            key.name = mesh.extras.Get("targetNames").Get(int(k)).Get<std::string>();
                        else
                            key.name = "Key " + std::to_string(k);
                        if (k < weights.size() && std::isfinite(weights[k])) key.weight = float(weights[k]);
                        m_shapeKeys.push_back(std::move(key));
                    }
                }
            }
            m_nodes[i] = node;
        }

        for (size_t i = 0; i < m_nodes.size(); ++i)
        {
            for (int child : m_nodes[i].children)
            {
                if (child >= 0 && child < (int)m_nodes.size())
                    m_nodes[child].parent = static_cast<i32>(i);
            }
        }

        if (gltfModel.defaultScene >= 0 && gltfModel.defaultScene < (int)gltfModel.scenes.size())
        {
            for (int rootNode : gltfModel.scenes[gltfModel.defaultScene].nodes)
                m_sceneRoots.push_back(rootNode);
        }
        else if (!gltfModel.scenes.empty())
        {
            for (int rootNode : gltfModel.scenes[0].nodes)
                m_sceneRoots.push_back(rootNode);
        }

        if (m_sceneRoots.empty())
        {
            for (size_t i = 0; i < m_nodes.size(); ++i)
            {
                if (m_nodes[i].parent < 0)
                    m_sceneRoots.push_back(static_cast<i32>(i));
            }
        }

        m_skins.resize(gltfModel.skins.size());
        for (size_t i = 0; i < gltfModel.skins.size(); ++i)
        {
            const tinygltf::Skin &skin = gltfModel.skins[i];
            Skin3D localSkin;
            for (int joint : skin.joints)
                localSkin.joints.push_back(joint);

            localSkin.inverseBindMatrices.resize(localSkin.joints.size(), Matrix4(1.0f));
            if (skin.inverseBindMatrices >= 0 && skin.inverseBindMatrices < (int)gltfModel.accessors.size())
            {
                const tinygltf::Accessor &accessor = gltfModel.accessors[skin.inverseBindMatrices];
                std::vector<float> matrixData;
                if (ReadAccessorFloats(gltfModel, accessor, matrixData) && matrixData.size() >= accessor.count * 16u)
                {
                    const size_t matrixCount = std::min<size_t>(accessor.count, localSkin.inverseBindMatrices.size());
                    for (size_t matrixIndex = 0; matrixIndex < matrixCount; ++matrixIndex)
                    {
                        Matrix4 matrix = Matrix4(1.0f);
                        for (size_t c = 0; c < 16; ++c)
                            matrix[c / 4][c % 4] = matrixData[matrixIndex * 16u + c];
                        localSkin.inverseBindMatrices[matrixIndex] = matrix;
                    }
                }
            }

            m_skins[i] = localSkin;
        }

        m_animations.resize(gltfModel.animations.size());
        for (size_t i = 0; i < gltfModel.animations.size(); ++i)
        {
            const tinygltf::Animation &gltfAnimation = gltfModel.animations[i];
            AnimationClip3D clip;
            clip.name = gltfAnimation.name;
            clip.duration = 0.0f;
            clip.samplers.resize(gltfAnimation.samplers.size());
            std::vector<bool> weightSampler(gltfAnimation.samplers.size());
            for (const auto &channel : gltfAnimation.channels)
                if (channel.target_path == "weights" && channel.sampler >= 0 && channel.sampler < (int)weightSampler.size())
                    weightSampler[channel.sampler] = true;

            for (size_t samplerIndex = 0; samplerIndex < gltfAnimation.samplers.size(); ++samplerIndex)
            {
                const tinygltf::AnimationSampler &gltfSampler = gltfAnimation.samplers[samplerIndex];
                AnimationSampler3D sampler;
                sampler.interpolation = gltfSampler.interpolation.empty() ? "LINEAR" : gltfSampler.interpolation;
                sampler.cubicSpline = (sampler.interpolation == "CUBICSPLINE");

                if (gltfSampler.input >= 0 && gltfSampler.input < (int)gltfModel.accessors.size())
                {
                    const tinygltf::Accessor &inputAccessor = gltfModel.accessors[gltfSampler.input];
                    ReadAccessorFloats(gltfModel, inputAccessor, sampler.inputs);
                    if (!sampler.inputs.empty())
                        clip.duration = std::max(clip.duration, sampler.inputs.back());
                }

                if (gltfSampler.output >= 0 && gltfSampler.output < (int)gltfModel.accessors.size())
                {
                    const tinygltf::Accessor &outputAccessor = gltfModel.accessors[gltfSampler.output];
                    std::vector<float> outputFloats;
                    if (ReadAccessorFloats(gltfModel, outputAccessor, outputFloats))
                    {
                        const int componentCount = tinygltf::GetNumComponentsInType(outputAccessor.type);
                        if (weightSampler[samplerIndex]) sampler.weights = std::move(outputFloats);
                        else sampler.outputs = ConvertToVec4(outputFloats, componentCount);
                    }
                }

                clip.samplers[samplerIndex] = sampler;
            }

            for (const tinygltf::AnimationChannel &gltfChannel : gltfAnimation.channels)
            {
                AnimationChannel3D channel;
                channel.sampler = gltfChannel.sampler;
                channel.targetNode = gltfChannel.target_node;

                if (gltfChannel.target_path == "translation")
                    channel.path = AnimationPath3D::TRANSLATION;
                else if (gltfChannel.target_path == "rotation")
                    channel.path = AnimationPath3D::ROTATION;
                else if (gltfChannel.target_path == "scale")
                    channel.path = AnimationPath3D::SCALE;
                else if (gltfChannel.target_path == "weights")
                    channel.path = AnimationPath3D::WEIGHTS;
                else
                    continue;

                clip.channels.push_back(channel);
            }

            m_animations[i] = clip;
        }

        std::unordered_map<int, int> gltfMaterialToSlot = {};
        auto getMaterialSlot = [&](int _gltfMaterialIndex) -> int
        {
            if (_gltfMaterialIndex < 0 || _gltfMaterialIndex >= (int)gltfModel.materials.size())
                return -1;

            auto it = gltfMaterialToSlot.find(_gltfMaterialIndex);
            if (it != gltfMaterialToSlot.end())
                return it->second;

            const int slot = static_cast<int>(m_materialSlotNames.size());
            gltfMaterialToSlot[_gltfMaterialIndex] = slot;

            std::string slotName = gltfModel.materials[_gltfMaterialIndex].name;
            if (slotName.empty())
                slotName = "Material " + std::to_string(slot);
            m_materialSlotNames.push_back(slotName);
            return slot;
        };

        bool skinningWarningPrinted = false;
        for (size_t nodeIndex = 0; nodeIndex < m_nodes.size(); ++nodeIndex)
        {
            const Node3D &node = m_nodes[nodeIndex];
            if (node.mesh < 0 || node.mesh >= (int)gltfModel.meshes.size())
                continue;

            const tinygltf::Mesh &mesh = gltfModel.meshes[node.mesh];
            for (const tinygltf::Primitive &primitive : mesh.primitives)
            {
                if (primitive.mode != TINYGLTF_MODE_TRIANGLES)
                    continue;

                auto positionIt = primitive.attributes.find("POSITION");
                if (positionIt == primitive.attributes.end())
                    continue;

                if (positionIt->second < 0 || positionIt->second >= (int)gltfModel.accessors.size())
                    continue;

                const tinygltf::Accessor &positionAccessor = gltfModel.accessors[positionIt->second];
                std::vector<float> positions;
                if (!ReadAccessorFloats(gltfModel, positionAccessor, positions))
                    continue;

                Primitive3D outputPrimitive;
                outputPrimitive.bakedLighting = primitive.extras.IsObject() &&
                    primitive.extras.Has("canisBakedLighting") && primitive.extras.Get("canisBakedLighting").Get<bool>();
                outputPrimitive.nodeIndex = static_cast<i32>(nodeIndex);
                outputPrimitive.skinIndex = node.skin;
                outputPrimitive.materialSlot = getMaterialSlot(primitive.material);
                if (outputPrimitive.materialSlot >= 0)
                {
                    const auto &surface = m_materialSlotNames[size_t(outputPrimitive.materialSlot)];
                    outputPrimitive.skin = surface == "human_skin" || surface == "human_lips" || surface.starts_with("human_face");
                }
                if (primitive.material >= 0 && primitive.material < static_cast<int>(gltfModel.materials.size()))
                {
                    const std::vector<double>& factor =
                        gltfModel.materials[primitive.material].pbrMetallicRoughness.baseColorFactor;
                    if (factor.size() >= 4u)
                    {
                        outputPrimitive.baseColor = Color(
                            static_cast<float>(factor[0]),
                            static_cast<float>(factor[1]),
                            static_cast<float>(factor[2]),
                            static_cast<float>(factor[3]));
                    }
                }

                const size_t vertexCount = positionAccessor.count;
                if (primitive.extras.IsObject() && primitive.extras.Has("canisLightingScenarios"))
                {
                    const auto& channels = primitive.extras.Get("canisLightingScenarios");
                    if (channels.IsObject()) for (const auto& id : channels.Keys())
                    {
                        const auto& value = channels.Get(id);
                        if (!value.IsInt()) continue;
                        const int accessorIndex = value.Get<int>();
                        if (accessorIndex < 0 || accessorIndex >= int(gltfModel.accessors.size())) continue;
                        const auto& accessor = gltfModel.accessors[accessorIndex];
                        std::vector<float> colors;
                        if (accessor.type != TINYGLTF_TYPE_VEC3 || accessor.count != vertexCount ||
                            !ReadAccessorFloats(gltfModel, accessor, colors)) continue;
                        auto& output = outputPrimitive.lightingScenarios[id];
                        output.reserve(vertexCount);
                        for (size_t i=0;i<vertexCount;++i)
                            output.emplace_back(colors[i*3], colors[i*3+1], colors[i*3+2]);
                    }
                }
                outputPrimitive.bindVertices.resize(vertexCount);
                outputPrimitive.skinnedVertices.resize(vertexCount);

                for (size_t v = 0; v < vertexCount; ++v)
                {
                    outputPrimitive.bindVertices[v].position = Vector3(
                        positions[v * 3u + 0u],
                        positions[v * 3u + 1u],
                        positions[v * 3u + 2u]);
                }

                auto normalIt = primitive.attributes.find("NORMAL");
                if (normalIt != primitive.attributes.end() && normalIt->second >= 0 && normalIt->second < (int)gltfModel.accessors.size())
                {
                    const tinygltf::Accessor &normalAccessor = gltfModel.accessors[normalIt->second];
                    std::vector<float> normals;
                    if (ReadAccessorFloats(gltfModel, normalAccessor, normals) && normalAccessor.count == vertexCount)
                    {
                        for (size_t v = 0; v < vertexCount; ++v)
                        {
                            outputPrimitive.bindVertices[v].normal = Vector3(
                                normals[v * 3u + 0u],
                                normals[v * 3u + 1u],
                                normals[v * 3u + 2u]);
                        }
                    }
                }

                auto uvIt = primitive.attributes.find("TEXCOORD_0");
                if (uvIt != primitive.attributes.end() && uvIt->second >= 0 && uvIt->second < (int)gltfModel.accessors.size())
                {
                    const tinygltf::Accessor &uvAccessor = gltfModel.accessors[uvIt->second];
                    std::vector<float> uvs;
                    if (ReadAccessorFloats(gltfModel, uvAccessor, uvs) && uvAccessor.count == vertexCount)
                    {
                        for (size_t v = 0; v < vertexCount; ++v)
                        {
                            outputPrimitive.bindVertices[v].uv = Vector2(
                                uvs[v * 2u + 0u],
                                uvs[v * 2u + 1u]);
                        }
                    }
                }

                auto colorIt = primitive.attributes.find("COLOR_0");
                if (colorIt != primitive.attributes.end() && colorIt->second >= 0 && colorIt->second < (int)gltfModel.accessors.size())
                {
                    const tinygltf::Accessor &colorAccessor = gltfModel.accessors[colorIt->second];
                    std::vector<float> colors;
                    const int colorComponents = tinygltf::GetNumComponentsInType(colorAccessor.type);
                    if (ReadAccessorFloats(gltfModel, colorAccessor, colors) &&
                        colorAccessor.count == vertexCount && colorComponents >= 3)
                    {
                        for (size_t v = 0; v < vertexCount; ++v)
                        {
                            outputPrimitive.bindVertices[v].color = Color(
                                colors[v * static_cast<size_t>(colorComponents) + 0u],
                                colors[v * static_cast<size_t>(colorComponents) + 1u],
                                colors[v * static_cast<size_t>(colorComponents) + 2u],
                                colorComponents >= 4
                                    ? colors[v * static_cast<size_t>(colorComponents) + 3u]
                                    : 1.0f);
                        }
                    }
                }

                auto jointsIt = primitive.attributes.find("JOINTS_0");
                auto weightsIt = primitive.attributes.find("WEIGHTS_0");
                if (jointsIt != primitive.attributes.end() && weightsIt != primitive.attributes.end() && node.skin >= 0)
                {
                    if (jointsIt->second >= 0 && jointsIt->second < (int)gltfModel.accessors.size() &&
                        weightsIt->second >= 0 && weightsIt->second < (int)gltfModel.accessors.size())
                    {
                        const tinygltf::Accessor &jointsAccessor = gltfModel.accessors[jointsIt->second];
                        const tinygltf::Accessor &weightsAccessor = gltfModel.accessors[weightsIt->second];

                        std::vector<float> joints;
                        std::vector<float> weights;
                        if (ReadAccessorFloats(gltfModel, jointsAccessor, joints) &&
                            ReadAccessorFloats(gltfModel, weightsAccessor, weights) &&
                            jointsAccessor.count == vertexCount &&
                            weightsAccessor.count == vertexCount)
                        {
                            outputPrimitive.hasSkinning = true;
                            outputPrimitive.dynamicVertices = true;
                            outputPrimitive.skinVertices.resize(vertexCount);
                            for (size_t v = 0; v < vertexCount; ++v)
                            {
                                outputPrimitive.skinVertices[v].joints = Vector4(
                                    joints[v * 4u + 0u],
                                    joints[v * 4u + 1u],
                                    joints[v * 4u + 2u],
                                    joints[v * 4u + 3u]);
                                outputPrimitive.skinVertices[v].weights = Vector4(
                                    weights[v * 4u + 0u],
                                    weights[v * 4u + 1u],
                                    weights[v * 4u + 2u],
                                    weights[v * 4u + 3u]);
                            }
                        }
                    }
                }

                if (node.shapeKeyCount && !primitive.targets.empty())
                {
                    auto shapes = std::make_shared<PrimitiveShapes3D>();
                    shapes->firstKey = node.firstShapeKey;
                    u32 low = std::numeric_limits<u32>::max(), high = 0;
                    std::vector<float> moves, turns;
                    for (size_t k = 0; k < std::min(primitive.targets.size(), size_t(node.shapeKeyCount)); ++k)
                    {
                        auto read = [&](const char *name, std::vector<float> &values)
                        {
                            values.clear();
                            const auto it = primitive.targets[k].find(name);
                            if (it == primitive.targets[k].end() || it->second < 0 ||
                                it->second >= (int)gltfModel.accessors.size()) return;
                            const auto &accessor = gltfModel.accessors[it->second];
                            // An accessor without any data is all zero. Do not write it out for every key.
                            if (accessor.bufferView < 0 && !accessor.sparse.isSparse) return;
                            if (accessor.count != vertexCount || accessor.type != TINYGLTF_TYPE_VEC3 ||
                                !ReadAccessorFloats(gltfModel, accessor, values)) values.clear();
                        };
                        read("POSITION", moves);
                        read("NORMAL", turns);
                        auto &key = shapes->keys.emplace_back();
                        bool moved = false;
                        for (size_t v = 0; v < vertexCount && (!moves.empty() || !turns.empty()); ++v)
                        {
                            Vector3 move(0.0f), turn(0.0f);
                            if (!moves.empty()) move = {moves[v*3], moves[v*3+1], moves[v*3+2]};
                            if (!turns.empty()) turn = {turns[v*3], turns[v*3+1], turns[v*3+2]};
                            const float length = glm::length(move);
                            if (!std::isfinite(length) || !std::isfinite(glm::length(turn))) continue;
                            if (length < 1e-6f && glm::length(turn) < 1e-4f) continue;
                            moved |= length > 0;
                            key.reach = std::max(key.reach, length);
                            key.vertices.push_back(u32(v));
                            key.positions.push_back(move);
                            key.normals.push_back(turn);
                            low = std::min(low, u32(v));
                            high = std::max(high, u32(v));
                        }
                        if (!moved) key.positions = {};
                        key.vertices.shrink_to_fit(); key.positions.shrink_to_fit(); key.normals.shrink_to_fit();
                    }
                    if (low <= high)
                    {
                        shapes->first = low;
                        shapes->count = high - low + 1;
                        outputPrimitive.shapes = std::move(shapes);
                    }
                }

                if (!outputPrimitive.hasSkinning &&
                    jointsIt != primitive.attributes.end() &&
                    weightsIt != primitive.attributes.end() &&
                    !skinningWarningPrinted)
                {
                    Debug::Warning("glTF mesh %s contains JOINTS_0/WEIGHTS_0. Rendering as static mesh (skinning ignored).", _path.c_str());
                    skinningWarningPrinted = true;
                }

                if (primitive.indices >= 0 && primitive.indices < (int)gltfModel.accessors.size())
                {
                    const tinygltf::Accessor &indexAccessor = gltfModel.accessors[primitive.indices];
                    ReadAccessorIndices(gltfModel, indexAccessor, outputPrimitive.indices);
                    if (primitive.extras.IsObject() && primitive.extras.Has("canisDetails") && primitive.extras.Get("canisDetails").IsArray())
                    {
                        const auto &details = primitive.extras.Get("canisDetails");
                        for (int k = 0; k < int(details.ArrayLen()); ++k)
                        {
                            const auto &source = details.Get(k);
                            if (!source.IsObject() || !source.Get("error").IsNumber()) break;
                            Primitive3D::Detail3D detail;
                            detail.error = float(source.Get("error").GetNumberAsDouble());
                            detail.first = u32(outputPrimitive.indices.size() + outputPrimitive.detailIndices.size());
                            std::vector<unsigned int> list;
                            // Without indices, the primitive is too small to see from there.
                            if (source.Has("indices"))
                            {
                                const int at = source.Get("indices").IsInt() ? source.Get("indices").Get<int>() : -1;
                                if (at < 0 || at >= int(gltfModel.accessors.size())) break;
                                ReadAccessorIndices(gltfModel, gltfModel.accessors[at], list);
                                if (list.empty() || list.size() % 3) break;
                                detail.vertices = *std::max_element(list.begin(), list.end()) + 1;
                                if (detail.vertices > vertexCount) break;
                            }
                            // Each must be coarser than the last, or picking one by its error would go wrong.
                            if (!(detail.error > (outputPrimitive.details.empty() ? 0.f : outputPrimitive.details.back().error))) break;
                            detail.count = u32(list.size());
                            outputPrimitive.details.push_back(detail);
                            outputPrimitive.detailIndices.insert(outputPrimitive.detailIndices.end(), list.begin(), list.end());
                        }
                        m_hasDetails |= !outputPrimitive.details.empty();
                    }
                }
                else
                {
                    outputPrimitive.indices.resize(vertexCount);
                    for (size_t i = 0; i < vertexCount; ++i)
                        outputPrimitive.indices[i] = static_cast<unsigned int>(i);
                }

                outputPrimitive.skinnedVertices = outputPrimitive.bindVertices;
                std::string texturePath = ResolveTexturePath(gltfModel, primitive, std::filesystem::path(_path));
                if (!texturePath.empty())
                    outputPrimitive.textureId = AssetManager::LoadTexture(texturePath);

                if (primitive.material>=0 && primitive.material<int(gltfModel.materials.size())) {
                    const auto& material=gltfModel.materials[primitive.material];
                    auto loadMap=[&](int index) -> int {
                        if(index<0||index>=int(gltfModel.textures.size()))return -1;
                        int image=gltfModel.textures[index].source;if(image<0||image>=int(gltfModel.images.size()))return -1;
                        const auto& data=gltfModel.images[image];
                        std::string decodedUri;tinygltf::URIDecode(data.uri,&decodedUri,nullptr);
                        auto path=data.uri.empty()?ExtractEmbeddedTexture(data,image,std::filesystem::path(_path)):
                            (std::filesystem::path(_path).parent_path()/decodedUri).lexically_normal().string();
                        return path.empty()?-1:AssetManager::LoadTexture(path);
                    };
                    outputPrimitive.normalTextureId=loadMap(material.normalTexture.index);
                    outputPrimitive.emissionTextureId=loadMap(material.emissiveTexture.index);
                    if (!outputPrimitive.skin && material.name.starts_with("human_"))
                        outputPrimitive.roughnessTextureId = loadMap(material.pbrMetallicRoughness.metallicRoughnessTexture.index);
                    const auto groom = primitive.attributes.find("_CANIS_GROOM");
                    std::vector<float> chart;
                    if (material.name == "human_hair" && groom != primitive.attributes.end() && groom->second >= 0 &&
                        groom->second < int(gltfModel.accessors.size()) &&
                        gltfModel.accessors[groom->second].type == TINYGLTF_TYPE_VEC3 &&
                        ReadAccessorFloats(gltfModel, gltfModel.accessors[groom->second], chart) &&
                        chart.size() == outputPrimitive.bindVertices.size() * 3)
                    {
                        outputPrimitive.groom = true;
                        for (size_t v = 0; v < outputPrimitive.bindVertices.size(); ++v)
                        {
                            const float role = std::clamp(std::round(chart[3 * v + 2]), 1.0f, 4.0f);
                            outputPrimitive.bindVertices[v].color.a =
                                role + (role > 1.5f ? 0.5f * std::clamp(chart[3 * v], 0.0f, 1.0f) : 0.0f);
                        }
                        outputPrimitive.skinnedVertices = outputPrimitive.bindVertices;
                    }
                    if(material.emissiveFactor.size()>=3)outputPrimitive.emissionFactor={material.emissiveFactor[0],material.emissiveFactor[1],material.emissiveFactor[2]};
                }
                if (!UploadPrimitive(outputPrimitive))
                    continue;

                m_primitives.push_back(outputPrimitive);
            }
        }

        ResetPose();
        // Static geometry queries need the complete bind-pose hierarchy,
        // including imported parent scale/rotation, rather than local matrices.
        // Keep this snapshot separate from animation poses so static colliders
        // and model bounds do not change when an animation is sampled.
        for (size_t nodeIndex = 0; nodeIndex < m_nodes.size(); ++nodeIndex)
            m_nodes[nodeIndex].globalMatrix = m_sharedPose.globalNodeMatrices[nodeIndex];
        ++m_geometryRevision;
        if(std::filesystem::exists(_path+".visibility")) {
            std::ifstream file(_path,std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(file)),std::istreambuf_iterator<char>());
            auto updateCrc=[](uint32_t crc,const void* bytes,size_t size) -> uint32_t {
                return SDL_crc32(crc,bytes,size);
            };
            uint32_t crc=updateCrc(0,text.data(),text.size());
            for(const auto& buffer:gltfModel.buffers) crc=updateCrc(crc,buffer.data.data(),buffer.data.size());
            if(!m_bakedVisibility.Load(_path+".visibility",crc,m_primitives.size()))
                Debug::Warning("Invalid/stale visibility bake; rendering all primitives: %s",_path.c_str());
        }
        return true;
    }

    bool ModelAsset::SetRuntimePrimitives(
        const std::vector<PrimitiveBuild3D> &_primitives,
        const std::vector<std::string> &_materialSlotNames)
    {
        FreePrimitives();

        m_path.clear();
        m_nodes.clear();
        m_sceneRoots.clear();
        m_skins.clear();
        m_shapeKeys.clear(); m_hasDetails = false;
        m_animations.clear();
        m_materialSlotNames = _materialSlotNames;
        m_bindTranslations.clear();
        m_bindRotations.clear();
        m_bindScales.clear();
        m_bindLocalMatrices.clear();
        m_sharedPose = {};

        m_primitives.reserve(_primitives.size());
        for (const PrimitiveBuild3D &buildPrimitive : _primitives)
        {
            Primitive3D primitive;
            primitive.bindVertices = buildPrimitive.vertices;
            primitive.skinnedVertices = buildPrimitive.vertices;
            primitive.skinVertices = buildPrimitive.skinVertices;
            primitive.indices = buildPrimitive.indices;
            primitive.nodeIndex = buildPrimitive.nodeIndex;
            primitive.skinIndex = buildPrimitive.skinIndex;
            primitive.materialSlot = buildPrimitive.materialSlot;
            primitive.textureId = buildPrimitive.textureId;
            primitive.baseColor = buildPrimitive.baseColor;
            primitive.hasSkinning = !primitive.skinVertices.empty() &&
                primitive.skinVertices.size() == primitive.bindVertices.size();
            primitive.dynamicVertices = buildPrimitive.dynamicVertices || primitive.hasSkinning;
            primitive.bakedLighting = buildPrimitive.bakedLighting;
            primitive.lightingScenarios = buildPrimitive.lightingScenarios;
            std::erase_if(primitive.lightingScenarios,[&](const auto& channel) { return channel.second.size()!=primitive.bindVertices.size(); });
            primitive.skin = buildPrimitive.skin;
            primitive.groom = buildPrimitive.groom;
            primitive.normalTextureId = buildPrimitive.normalTextureId;
            primitive.emissionTextureId = buildPrimitive.emissionTextureId;
            primitive.roughnessTextureId = buildPrimitive.roughnessTextureId;
            primitive.emissionFactor = buildPrimitive.emissionFactor;

            if (!UploadPrimitive(primitive))
            {
                FreePrimitives();
                return false;
            }

            m_primitives.push_back(std::move(primitive));
        }

        ++m_geometryRevision;
        return true;
    }

    bool ModelAsset::ExportStaticPrimitives(std::vector<PrimitiveBuild3D>& output,
                                             i32 nodeIndex, bool applyNodeTransform) const
    {
        output.clear();
        if (HasDeformingGeometry()) return false;
        // Authoring caches still only accept opaque primitives.
        for (const auto &part : m_primitives)
            if (PrimitiveMatchesNodeFilter(part, nodeIndex) && part.baseColor.a < .999f)
                return false;
        return ExportInspectionPrimitives(output, nullptr, nodeIndex, applyNodeTransform);
    }

    bool ModelAsset::ExportInspectionPrimitives(std::vector<PrimitiveBuild3D>& output,
                                                const Pose3D* pose, i32 nodeIndex,
                                                bool applyNodeTransform) const
    {
        output.clear();
        if (!pose && HasDeformingGeometry())
            pose = &m_sharedPose;
        if (pose)
        {
            if (pose->globalNodeMatrices.size() != m_nodes.size() ||
                pose->skinMatricesScratch.size() != m_skins.size())
                return false;
            EnsureCpuSkinning(*pose);
        }
        for (size_t index = 0; index < m_primitives.size(); ++index)
        {
            const auto& source = m_primitives[index];
            if (!PrimitiveMatchesNodeFilter(source, nodeIndex)) continue;
            if (source.dynamicVertices && !source.hasSkinning)
                return false;
            if (source.hasSkinning && (!pose || source.skinIndex < 0 ||
                size_t(source.skinIndex) >= pose->skinMatricesScratch.size() ||
                pose->skinMatricesScratch[source.skinIndex].empty() ||
                source.skinVertices.size() != source.bindVertices.size() ||
                pose->skinnedVertices[index].size() != source.bindVertices.size()))
                return false;
            PrimitiveBuild3D primitive;
            const bool shaped = source.shapes && pose && pose->skinnedVertices[index].size() == source.bindVertices.size();
            primitive.vertices = source.hasSkinning || shaped ? pose->skinnedVertices[index] : source.bindVertices;
            primitive.indices = source.indices;
            primitive.materialSlot = source.materialSlot;
            primitive.textureId = source.textureId;
            primitive.baseColor = source.baseColor;
            primitive.bakedLighting = source.bakedLighting;
            primitive.lightingScenarios = source.lightingScenarios;
            primitive.skin = source.skin;
            primitive.groom = source.groom;
            primitive.normalTextureId = source.normalTextureId;
            primitive.emissionTextureId = source.emissionTextureId;
            primitive.roughnessTextureId = source.roughnessTextureId;
            primitive.emissionFactor = source.emissionFactor;
            // Joint palettes include the mesh transform. Only rigid parts need
            // a node transform, including rigid attachments on an animated rig.
            if (!source.hasSkinning && (nodeIndex < 0 || applyNodeTransform) && source.nodeIndex >= 0 &&
                source.nodeIndex < static_cast<i32>(m_nodes.size()))
            {
                const auto& matrix = pose ? pose->globalNodeMatrices[source.nodeIndex]
                                          : m_nodes[source.nodeIndex].globalMatrix;
                const float determinant = glm::determinant(glm::mat3(matrix));
                if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f)
                    return false;
                const auto normalMatrix = glm::transpose(glm::inverse(glm::mat3(matrix)));
                for (auto& vertex : primitive.vertices)
                {
                    vertex.position = Vector3(matrix * Vector4(vertex.position, 1));
                    const auto normal = normalMatrix * vertex.normal;
                    if (glm::dot(normal, normal) > 1e-12f) vertex.normal = glm::normalize(normal);
                }
                if (determinant < 0)
                    for (size_t i = 0; i + 2 < primitive.indices.size(); i += 3)
                        std::swap(primitive.indices[i + 1], primitive.indices[i + 2]);
            }
            output.push_back(std::move(primitive));
        }
        return !output.empty();
    }

    bool ModelAsset::BuildStaticBatch(const std::vector<StaticSource3D>& sources,
                                      std::vector<DrawRanges3D>& sourceRanges)
    {
        std::vector<PrimitiveBuild3D> groups;
        sourceRanges.assign(sources.size(), {});
        for (size_t sourceIndex = 0; sourceIndex < sources.size(); ++sourceIndex)
        {
            const auto& source = sources[sourceIndex];
            if (!source.model || source.model->HasDeformingGeometry()) return false;
            for (const auto& primitive : source.model->m_primitives)
            {
                if (!PrimitiveMatchesNodeFilter(primitive, source.nodeIndex)) continue;
                if (primitive.dynamicVertices || primitive.baseColor.a < .999f) return false;
                auto found = std::find_if(groups.begin(), groups.end(), [&](const auto& group) {
                    return group.textureId == primitive.textureId && group.baseColor == primitive.baseColor &&
                        group.bakedLighting == primitive.bakedLighting &&
                        group.normalTextureId == primitive.normalTextureId &&
                        group.emissionTextureId == primitive.emissionTextureId &&
                        group.emissionFactor == primitive.emissionFactor;
                });
                if (found == groups.end())
                {
                    groups.emplace_back();
                    found = std::prev(groups.end());
                    found->textureId = primitive.textureId;
                    found->baseColor = primitive.baseColor;
                    found->bakedLighting = primitive.bakedLighting;
                    found->normalTextureId = primitive.normalTextureId;
                    found->emissionTextureId = primitive.emissionTextureId;
                    found->emissionFactor = primitive.emissionFactor;
                }
                auto& group = *found;
                const auto groupIndex = static_cast<size_t>(found - groups.begin());
                Matrix4 matrix = source.matrix;
                if ((source.nodeIndex < 0 || source.applyNodeTransform) && primitive.nodeIndex >= 0 &&
                    primitive.nodeIndex < static_cast<i32>(source.model->m_nodes.size()))
                    matrix *= source.model->m_nodes[primitive.nodeIndex].globalMatrix;
                if (matrix[0][3] != 0 || matrix[1][3] != 0 || matrix[2][3] != 0 || matrix[3][3] != 1)
                    return false;
                const float determinant = glm::determinant(glm::mat3(matrix));
                if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f) return false;
                const auto normalMatrix = glm::transpose(glm::inverse(glm::mat3(matrix)));
                const auto firstVertex = static_cast<unsigned int>(group.vertices.size());
                const auto firstIndex = static_cast<unsigned int>(group.indices.size());
                for (auto vertex : primitive.bindVertices)
                {
                    vertex.position = Vector3(matrix * Vector4(vertex.position, 1));
                    vertex.normal = normalMatrix * vertex.normal;
                    group.vertices.push_back(vertex);
                }
                // Channels share the same vertices and draw ranges as their geometry.
                // A source missing a scenario retains its legacy irradiance.
                for (const auto& [id, values] : primitive.lightingScenarios)
                    if (!group.lightingScenarios.contains(id)) {
                        auto& output=group.lightingScenarios[id];
                        output.reserve(group.vertices.size());
                        for (unsigned int i=0;i<firstVertex;++i) output.emplace_back(group.vertices[i].color);
                    }
                for (auto& [id, output] : group.lightingScenarios) {
                    const auto channel=primitive.lightingScenarios.find(id);
                    for (size_t i=0;i<primitive.bindVertices.size();++i)
                        output.push_back(channel!=primitive.lightingScenarios.end() ? channel->second[i] : Vector3(primitive.bindVertices[i].color));
                }
                for (auto index : primitive.indices) group.indices.push_back(firstVertex + index);
                auto& ranges = sourceRanges[sourceIndex];
                ranges.resize(groups.size());
                ranges[groupIndex].push_back({firstIndex, static_cast<unsigned int>(primitive.indices.size())});
            }
        }
        for (auto& ranges : sourceRanges) ranges.resize(groups.size());
        return !groups.empty() && SetRuntimePrimitives(groups);
    }

    struct ModelAsset::PoseGPUCache
    {
        struct Entry {
            unsigned int vao=0, vbo=0; u64 revision=0; bool uploaded=false;
            unsigned int shapeVao=0, shapeVbo=0; u64 shapeId=0;
        };
        struct Palette { unsigned int buffer=0; u64 revision=0; bool uploaded=false; };
        const ModelAsset* model=nullptr;
        u64 geometryRevision=0;
        std::vector<Entry> entries;
        std::vector<Palette> palettes;
        void Clear()
        {
            // Scene poses can outlive a window at shutdown. Context destruction
            // already releases resources when there is no current GL context.
            if (SDL_GL_GetCurrentContext()) {
                for (auto& entry : entries) {
                    if (entry.vao) glDeleteVertexArrays(1,&entry.vao);
                    if (entry.vbo) glDeleteBuffers(1,&entry.vbo);
                    if (entry.shapeVao) glDeleteVertexArrays(1,&entry.shapeVao);
                    if (entry.shapeVbo) glDeleteBuffers(1,&entry.shapeVbo);
                }
                for (auto& palette : palettes)
                    if (palette.buffer) glDeleteBuffers(1, &palette.buffer);
            }
            entries.clear();
            palettes.clear();
        }
        ~PoseGPUCache() { Clear(); }
    };

    ModelAsset::PoseGPUCache& ModelAsset::GetPoseGpuCache(const Pose3D& pose)
    {
        if (!pose.gpuCache || pose.gpuCache->model!=this ||
            pose.gpuCache->geometryRevision!=m_geometryRevision) {
            pose.gpuCache=std::make_shared<PoseGPUCache>();
            pose.gpuCache->model=this;
            pose.gpuCache->geometryRevision=m_geometryRevision;
            pose.gpuCache->entries.resize(m_primitives.size());
            std::erase_if(m_poseGPUCaches,[](const auto& cache){ return cache.expired(); });
            m_poseGPUCaches.push_back(pose.gpuCache);
        }
        auto& cache=*pose.gpuCache;
        // Asset reload/free clears buffers even when an entity retains its pose.
        if (cache.entries.size()!=m_primitives.size())
            cache.entries.resize(m_primitives.size());
        cache.palettes.resize(m_skins.size());
        return cache;
    }

    bool ModelAsset::BindSkinPalette(Shader& shader, const Pose3D& pose, size_t skinIndex)
    {
        static const bool enabled = [] {
            const char* disabled = std::getenv("CANIS_DISABLE_GPU_SKINNING");
            return !disabled || std::string(disabled) != "1";
        }();
        if (!enabled || !shader.SupportsGpuSkinning() || skinIndex >= pose.skinMatricesScratch.size())
            return false;
        const auto& matrices = pose.skinMatricesScratch[skinIndex];
        if (matrices.empty() || matrices.size() > MaxSkinningJoints) return false;
        auto& palette = GetPoseGpuCache(pose).palettes[skinIndex];
        if (!palette.buffer) glGenBuffers(1, &palette.buffer);
        if (!palette.uploaded || palette.revision != pose.skinRevision)
        {
            glBindBuffer(GL_UNIFORM_BUFFER, palette.buffer);
            // Allocate the complete std140 block, upload only this skeleton's bones.
            glBufferData(GL_UNIFORM_BUFFER, MaxSkinningJoints * sizeof(Matrix4), nullptr, GL_DYNAMIC_DRAW);
            glBufferSubData(GL_UNIFORM_BUFFER, 0, matrices.size() * sizeof(Matrix4), matrices.data());
            palette.uploaded = true;
            palette.revision = pose.skinRevision;
            RenderMetrics::SkinUpload(matrices.size() * sizeof(Matrix4));
        }
        else RenderMetrics::SkinCacheHit();
        glBindBufferBase(GL_UNIFORM_BUFFER, SkinningBufferBinding, palette.buffer);
        shader.SetInt("canisSkinJointCount", static_cast<int>(matrices.size()));
        return true;
    }

    static void BindVertexLayout(const ModelAsset::Primitive3D& primitive)
    {
        using Vertex = ModelAsset::RenderVertex3D;
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,position)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,normal)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,uv)));
        // Locations 3-6 are reserved for the instanced model matrix.
        glEnableVertexAttribArray(7);
        glVertexAttribPointer(7,4,GL_FLOAT,GL_FALSE,sizeof(Vertex),reinterpret_cast<void*>(offsetof(Vertex,color)));
        if (!primitive.skinVbo) return;
        using Skin = ModelAsset::SkinVertex3D;
        glBindBuffer(GL_ARRAY_BUFFER,primitive.skinVbo);
        glEnableVertexAttribArray(8);
        glVertexAttribPointer(8,4,GL_FLOAT,GL_FALSE,sizeof(Skin),reinterpret_cast<void*>(offsetof(Skin,joints)));
        glEnableVertexAttribArray(9);
        glVertexAttribPointer(9,4,GL_FLOAT,GL_FALSE,sizeof(Skin),reinterpret_cast<void*>(offsetof(Skin,weights)));
    }

    // The shared bind geometry plus this pose's own offsets. A mesh at rest is drawn with its plain
    // vertex array instead, where the two offset attributes read as the constant zero.
    unsigned int ModelAsset::ShapeVertexArray(const Pose3D& pose, size_t primitiveIndex, const ShapeBlock3D& block)
    {
        const auto& primitive=m_primitives[primitiveIndex];
        auto& entry=GetPoseGpuCache(pose).entries[primitiveIndex];
        using Offset=ShapeBlock3D::Offset;
        const size_t start=block.first*sizeof(Offset), bytes=block.offsets.size()*sizeof(Offset);
        if (!entry.shapeVao) {
            glGenVertexArrays(1,&entry.shapeVao);glGenBuffers(1,&entry.shapeVbo);
            glBindVertexArray(entry.shapeVao);
            glBindBuffer(GL_ARRAY_BUFFER,primitive.vbo);
            BindVertexLayout(primitive);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,primitive.ebo);
            glBindBuffer(GL_ARRAY_BUFFER,entry.shapeVbo);
            const std::vector<Offset> zeros(primitive.bindVertices.size());
            glBufferData(GL_ARRAY_BUFFER,zeros.size()*sizeof(Offset),zeros.data(),GL_DYNAMIC_DRAW);
            glEnableVertexAttribArray(ShapePositionLocation);
            glVertexAttribPointer(ShapePositionLocation,3,GL_FLOAT,GL_FALSE,sizeof(Offset),reinterpret_cast<void*>(offsetof(Offset,position)));
            glEnableVertexAttribArray(ShapeNormalLocation);
            glVertexAttribPointer(ShapeNormalLocation,3,GL_FLOAT,GL_FALSE,sizeof(Offset),reinterpret_cast<void*>(offsetof(Offset,normal)));
        }
        if (entry.shapeId!=block.id) {
            glBindBuffer(GL_ARRAY_BUFFER,entry.shapeVbo);
            glBufferSubData(GL_ARRAY_BUFFER,start,bytes,block.offsets.data());
            entry.shapeId=block.id;
            RenderMetrics::SkinUpload(bytes);
        } else RenderMetrics::SkinCacheHit();
        return entry.shapeVao;
    }

    unsigned int ModelAsset::PoseVertexArray(const Pose3D& pose, size_t primitiveIndex)
    {
        static const bool cacheEnabled = [] {
            const char* disabled = std::getenv("CANIS_DISABLE_SKIN_CACHE");
            return !disabled || std::string(disabled) != "1";
        }();
        EnsureCpuSkinning(pose);
        auto& entry=GetPoseGpuCache(pose).entries[primitiveIndex];
        if (!entry.vao) {
            glGenVertexArrays(1,&entry.vao);glGenBuffers(1,&entry.vbo);
            glBindVertexArray(entry.vao);glBindBuffer(GL_ARRAY_BUFFER,entry.vbo);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,m_primitives[primitiveIndex].ebo);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0,3,GL_FLOAT,GL_FALSE,sizeof(RenderVertex3D),reinterpret_cast<void*>(offsetof(RenderVertex3D,position)));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1,3,GL_FLOAT,GL_FALSE,sizeof(RenderVertex3D),reinterpret_cast<void*>(offsetof(RenderVertex3D,normal)));
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2,2,GL_FLOAT,GL_FALSE,sizeof(RenderVertex3D),reinterpret_cast<void*>(offsetof(RenderVertex3D,uv)));
            glEnableVertexAttribArray(7);
            glVertexAttribPointer(7,4,GL_FLOAT,GL_FALSE,sizeof(RenderVertex3D),reinterpret_cast<void*>(offsetof(RenderVertex3D,color)));
        }
        if (!cacheEnabled || !entry.uploaded || entry.revision!=pose.skinRevision) {
            const auto& vertices=pose.skinnedVertices[primitiveIndex];
            glBindBuffer(GL_ARRAY_BUFFER,entry.vbo);
            // Replace storage to avoid waiting on the previous frame's draw.
            glBufferData(GL_ARRAY_BUFFER,vertices.size()*sizeof(RenderVertex3D),vertices.data(),GL_DYNAMIC_DRAW);
            entry.uploaded=true;entry.revision=pose.skinRevision;
            RenderMetrics::SkinUpload(vertices.size()*sizeof(RenderVertex3D));
        } else RenderMetrics::SkinCacheHit();
        return entry.vao;
    }

    void ModelAsset::FreePrimitives()
    {
        ++m_geometryRevision;
        m_boundsCache.clear();
        m_animationBoundsCache.clear();
        m_jointBounds.clear();
        for (auto& cached : m_poseGPUCaches) if (auto cache=cached.lock()) cache->Clear();
        m_poseGPUCaches.clear();
        m_bakedVisibility={};
        for (Primitive3D &primitive : m_primitives)
        {
            for(auto& entry:primitive.instanceCache)
                if(entry.buffer)glDeleteBuffers(1,&entry.buffer);
            primitive.instanceCache.clear();
            if (primitive.instanceVbo != 0)
                glDeleteBuffers(1, &primitive.instanceVbo);
            if (primitive.skinVbo != 0)
                glDeleteBuffers(1, &primitive.skinVbo);
            if (primitive.lightingScenarioBuffer) glDeleteBuffers(1, &primitive.lightingScenarioBuffer);
            if (primitive.lightingScenarioTexture) glDeleteTextures(1, &primitive.lightingScenarioTexture);
            if (primitive.ebo != 0)
                glDeleteBuffers(1, &primitive.ebo);
            if (primitive.vbo != 0)
                glDeleteBuffers(1, &primitive.vbo);
            if (primitive.vao != 0)
                glDeleteVertexArrays(1, &primitive.vao);

            primitive.instanceVbo = 0;
            primitive.skinVbo = 0;
            primitive.ebo = 0;
            primitive.vbo = 0;
            primitive.vao = 0;
        }

        m_primitives.clear();
    }

    bool ModelAsset::UploadPrimitive(Primitive3D &_primitive) const
    {
        if (_primitive.bindVertices.empty() || _primitive.indices.empty())
            return false;

        if (_primitive.skinnedVertices.size() != _primitive.bindVertices.size())
            _primitive.skinnedVertices = _primitive.bindVertices;

        if (GraphicsBackend::webGPUOnly) return true;
        if (_primitive.vao == 0)
            glGenVertexArrays(1, &_primitive.vao);
        if (_primitive.vbo == 0)
            glGenBuffers(1, &_primitive.vbo);
        if (_primitive.ebo == 0)
            glGenBuffers(1, &_primitive.ebo);

        glBindVertexArray(_primitive.vao);

        glBindBuffer(GL_ARRAY_BUFFER, _primitive.vbo);
        glBufferData(
            GL_ARRAY_BUFFER,
            _primitive.skinnedVertices.size() * sizeof(RenderVertex3D),
            _primitive.skinnedVertices.data(),
            _primitive.dynamicVertices ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);

        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _primitive.ebo);
        const size_t base = _primitive.indices.size() * sizeof(unsigned int);
        const size_t extra = _primitive.detailIndices.size() * sizeof(unsigned int);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, base + extra, extra ? nullptr : _primitive.indices.data(), GL_STATIC_DRAW);
        if (extra)
        {
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, base, _primitive.indices.data());
            glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, base, extra, _primitive.detailIndices.data());
        }

        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(RenderVertex3D), (void*)offsetof(RenderVertex3D, position));

        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(RenderVertex3D), (void*)offsetof(RenderVertex3D, normal));

        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(RenderVertex3D), (void*)offsetof(RenderVertex3D, uv));

        // Locations 3-6 are reserved for the instanced model matrix.
        glEnableVertexAttribArray(7);
        glVertexAttribPointer(7, 4, GL_FLOAT, GL_FALSE, sizeof(RenderVertex3D), (void*)offsetof(RenderVertex3D, color));

        if (_primitive.hasSkinning)
        {
            if (!_primitive.skinVbo) glGenBuffers(1, &_primitive.skinVbo);
            glBindBuffer(GL_ARRAY_BUFFER, _primitive.skinVbo);
            glBufferData(GL_ARRAY_BUFFER, _primitive.skinVertices.size() * sizeof(SkinVertex3D),
                         _primitive.skinVertices.data(), GL_STATIC_DRAW);
            glEnableVertexAttribArray(8);
            glVertexAttribPointer(8, 4, GL_FLOAT, GL_FALSE, sizeof(SkinVertex3D),
                                  reinterpret_cast<void*>(offsetof(SkinVertex3D, joints)));
            glEnableVertexAttribArray(9);
            glVertexAttribPointer(9, 4, GL_FLOAT, GL_FALSE, sizeof(SkinVertex3D),
                                  reinterpret_cast<void*>(offsetof(SkinVertex3D, weights)));
        }

#if !defined(__EMSCRIPTEN__)
        if (!_primitive.lightingScenarios.empty())
        {
            std::vector<uint16_t> packed;
            for (const auto& [id, values] : _primitive.lightingScenarios)
            {
                if (values.size()!=_primitive.bindVertices.size()) continue;
                _primitive.lightingScenarioOffsets[id]=int(packed.size()/4);
                for (const auto& value : values) {
                    for(int c=0;c<3;++c)packed.push_back(glm::packHalf1x16(glm::clamp(std::isfinite(value[c])?value[c]:0.f,0.f,65504.f)));
                    packed.push_back(glm::packHalf1x16(1));
                }
            }
            if (!packed.empty()) {
                glGenBuffers(1, &_primitive.lightingScenarioBuffer);
                glBindBuffer(GL_TEXTURE_BUFFER, _primitive.lightingScenarioBuffer);
                glBufferData(GL_TEXTURE_BUFFER, packed.size()*sizeof(uint16_t), packed.data(), GL_STATIC_DRAW);
                glGenTextures(1, &_primitive.lightingScenarioTexture);
                glActiveTexture(GL_TEXTURE14);
                glBindTexture(GL_TEXTURE_BUFFER, _primitive.lightingScenarioTexture);
                glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA16F, _primitive.lightingScenarioBuffer);
                glBindBuffer(GL_TEXTURE_BUFFER, 0);
                glActiveTexture(GL_TEXTURE0);
            }
        }
#endif
        glBindVertexArray(0);
        return true;
    }

    void ModelAsset::SetLightingScenarioBlend(const std::string& from, const std::string& to, float blend)
    {
        m_lightingScenarioFrom=from; m_lightingScenarioTo=to;
        m_lightingScenarioBlend=glm::clamp(blend,0.f,1.f);
    }

    void ModelAsset::BindLightingScenarios(Shader& shader, const Primitive3D& primitive) const
    {
        const auto from=primitive.lightingScenarioOffsets.find(m_lightingScenarioFrom);
        const auto to=primitive.lightingScenarioOffsets.find(m_lightingScenarioTo);
        const bool enabled=primitive.lightingScenarioTexture && from!=primitive.lightingScenarioOffsets.end() &&
                           to!=primitive.lightingScenarioOffsets.end();
        shader.SetBool("canisUseScenarioLighting", enabled);
        // Sampler types must have distinct units even when their branch is disabled.
        shader.SetInt("canisLightingScenarioData",14);
        if (!enabled) return;
        shader.SetInt("canisLightingScenarioFrom",from->second);
        shader.SetInt("canisLightingScenarioTo",to->second);
        shader.SetFloat("canisLightingScenarioBlend",m_lightingScenarioBlend);
#if !defined(__EMSCRIPTEN__)
        glActiveTexture(GL_TEXTURE14);
        glBindSampler(14,0);
        glBindTexture(GL_TEXTURE_BUFFER,primitive.lightingScenarioTexture);
        glActiveTexture(GL_TEXTURE0);
#endif
    }

    bool ModelAsset::Free()
    {
        FreePrimitives();
        m_nodes.clear();
        m_sceneRoots.clear();
        m_skins.clear();
        m_shapeKeys.clear(); m_hasDetails = false;
        m_animations.clear();
        m_materialSlotNames.clear();
        m_bindTranslations.clear();
        m_bindRotations.clear();
        m_bindScales.clear();
        m_bindLocalMatrices.clear();
        m_sharedPose.gpuCache.reset();
        m_sharedPose.localNodeMatrices.clear();
        m_sharedPose.globalNodeMatrices.clear();
        m_sharedPose.skinnedVertices.clear();
        m_sharedPose.skinMatricesScratch.clear();
        m_sharedPose.translationsScratch.clear();
        m_sharedPose.rotationsScratch.clear();
        m_sharedPose.scalesScratch.clear();
        m_sharedPose.trsChangedScratch.clear();
        m_sharedPose.visitedScratch.clear();
        m_sharedPose.shapeWeights.clear();
        m_sharedPose.shapeCache.reset();

        return true;
    }

    bool ModelAsset::UpdateAnimation(i32 _clipIndex, float _timeSeconds)
    {
        return UpdateAnimation(m_sharedPose, _clipIndex, _timeSeconds);
    }

    bool ModelAsset::UpdateAnimation(
        Pose3D &_pose,
        i32 _clipIndex,
        float _timeSeconds,
        const Vector3 &_rootMotionMask) const
    {
        if (_clipIndex < 0 || _clipIndex >= (i32)m_animations.size())
            return false;

        if (m_nodes.empty())
            return false;

        EnsurePose(_pose);

        const AnimationClip3D &clip = m_animations[_clipIndex];
        std::vector<Vector3> &translations = _pose.translationsScratch;
        std::vector<Vector4> &rotations = _pose.rotationsScratch;
        std::vector<Vector3> &scales = _pose.scalesScratch;
        std::vector<bool> &trsChanged = _pose.trsChangedScratch;

        if (translations.size() != m_bindTranslations.size())
            translations.resize(m_bindTranslations.size());
        if (rotations.size() != m_bindRotations.size())
            rotations.resize(m_bindRotations.size());
        if (scales.size() != m_bindScales.size())
            scales.resize(m_bindScales.size());
        if (trsChanged.size() != m_nodes.size())
            trsChanged.resize(m_nodes.size(), false);
        else
            std::fill(trsChanged.begin(), trsChanged.end(), false);

        std::copy(m_bindTranslations.begin(), m_bindTranslations.end(), translations.begin());
        std::copy(m_bindRotations.begin(), m_bindRotations.end(), rotations.begin());
        std::copy(m_bindScales.begin(), m_bindScales.end(), scales.begin());

        const Vector3 rootMotionMask = glm::clamp(
            _rootMotionMask, Vector3(0.0f), Vector3(1.0f));
        std::vector<bool> &skeletonRoots = _pose.rootMotionRootsScratch;
        if (skeletonRoots.size() != m_nodes.size())
            skeletonRoots.resize(m_nodes.size(), false);
        else
            std::fill(skeletonRoots.begin(), skeletonRoots.end(), false);
        if (glm::dot(rootMotionMask, rootMotionMask) > 0.0f)
        {
            for (const Skin3D &skin : m_skins)
            {
                for (const i32 joint : skin.joints)
                {
                    if (joint < 0 || joint >= static_cast<i32>(m_nodes.size()))
                        continue;
                    const i32 parent = m_nodes[joint].parent;
                    if (std::find(skin.joints.begin(), skin.joints.end(), parent) ==
                        skin.joints.end())
                    {
                        skeletonRoots[joint] = true;
                    }
                }
            }
        }

        if (!m_shapeKeys.empty())
            for (size_t key = 0; key < m_shapeKeys.size(); ++key)
                _pose.shapeWeights[key] = m_shapeKeys[key].weight;

        for (const AnimationChannel3D &channel : clip.channels)
        {
            if (channel.targetNode < 0 || channel.targetNode >= (i32)m_nodes.size())
                continue;

            if (channel.sampler < 0 || channel.sampler >= (i32)clip.samplers.size())
                continue;

            const AnimationSampler3D &sampler = clip.samplers[channel.sampler];
            if (channel.path == AnimationPath3D::WEIGHTS)
            {
                const Node3D &node = m_nodes[channel.targetNode];
                if (node.shapeKeyCount)
                    SampleShapeWeights(sampler, _timeSeconds, size_t(node.shapeKeyCount), &_pose.shapeWeights[node.firstShapeKey]);
                continue;
            }
            const bool isRotation = (channel.path == AnimationPath3D::ROTATION);
            const Vector4 sampled = EvaluateAnimationSampler(sampler, _timeSeconds, isRotation);

            switch (channel.path)
            {
                case AnimationPath3D::TRANSLATION:
                {
                    Vector3 translation(sampled.x, sampled.y, sampled.z);
                    if (skeletonRoots[channel.targetNode])
                    {
                        const Vector4 firstFrame =
                            EvaluateAnimationSampler(sampler, 0.0f, false);
                        const Vector3 rootOrigin(
                            firstFrame.x, firstFrame.y, firstFrame.z);
                        translation = glm::mix(
                            translation, rootOrigin, rootMotionMask);
                    }
                    translations[channel.targetNode] = translation;
                    trsChanged[channel.targetNode] = true;
                    break;
                }
                case AnimationPath3D::ROTATION:
                {
                    const glm::quat q = glm::normalize(glm::quat(sampled.w, sampled.x, sampled.y, sampled.z));
                    rotations[channel.targetNode] = Vector4(q.x, q.y, q.z, q.w);
                    trsChanged[channel.targetNode] = true;
                    break;
                }
                case AnimationPath3D::SCALE:
                    scales[channel.targetNode] = Vector3(sampled.x, sampled.y, sampled.z);
                    trsChanged[channel.targetNode] = true;
                    break;
                case AnimationPath3D::WEIGHTS: // sampled above
                    break;
            }
        }

        for (size_t nodeIndex = 0; nodeIndex < m_nodes.size(); ++nodeIndex)
        {
            if (m_nodes[nodeIndex].hasMatrix && !trsChanged[nodeIndex])
            {
                _pose.localNodeMatrices[nodeIndex] = m_bindLocalMatrices[nodeIndex];
            }
            else
            {
                const glm::quat q = glm::normalize(glm::quat(
                    rotations[nodeIndex].w,
                    rotations[nodeIndex].x,
                    rotations[nodeIndex].y,
                    rotations[nodeIndex].z));
                _pose.localNodeMatrices[nodeIndex] = glm::translate(Matrix4(1.0f), translations[nodeIndex]) *
                    glm::mat4_cast(q) *
                    glm::scale(Matrix4(1.0f), scales[nodeIndex]);
            }
        }

        UpdateGlobalMatrices(_pose);
        UpdateSkinning(_pose);
        return true;
    }

    bool ModelAsset::BlendPoseFromLocalMatrices(
        Pose3D &_pose,
        const std::vector<Matrix4> &_sourceLocalMatrices,
        float _targetWeight,
        const std::vector<float> *_sourceShapeWeights) const
    {
        if (_sourceLocalMatrices.size() != m_nodes.size() ||
            _pose.localNodeMatrices.size() != m_nodes.size())
            return false;

        const float weight = glm::clamp(_targetWeight, 0.0f, 1.0f);
        // Full pose replacement must preserve affine matrices exactly. Inverse-parent
        // transforms can contain shear beneath nonuniform import scale; decomposing
        // these as TRS changes bone scale and compounds on subsequent pose updates.
        const bool blendShapes = _sourceShapeWeights && !m_shapeKeys.empty() &&
            _sourceShapeWeights->size() == m_shapeKeys.size() && _pose.shapeWeights.size() == m_shapeKeys.size();
        const bool sameShapes = !blendShapes || *_sourceShapeWeights == _pose.shapeWeights;
        if (blendShapes)
            for (size_t key = 0; key < m_shapeKeys.size(); ++key)
                _pose.shapeWeights[key] = glm::mix((*_sourceShapeWeights)[key], _pose.shapeWeights[key], weight);
        if (weight == 0.0f)
        {
            // Tracking/ragdoll poses may be supplied again between physics ticks.
            // A rendered pose with unchanged matrices and geometry already has
            // valid CPU skin data; keep its GPU revision instead of reskinning it.
            if (sameShapes && _pose.gpuCache && _pose.gpuCache->model==this &&
                _pose.gpuCache->geometryRevision==m_geometryRevision &&
                _pose.localNodeMatrices==_sourceLocalMatrices)
                return true;
            _pose.localNodeMatrices = _sourceLocalMatrices;
            UpdateGlobalMatrices(_pose);
            UpdateSkinning(_pose);
            return true;
        }
        if (weight == 1.0f)
        {
            UpdateGlobalMatrices(_pose);
            UpdateSkinning(_pose);
            return true;
        }
        auto decomposeTrs = [](
            const Matrix4 &_matrix,
            Vector3 &_scale,
            glm::quat &_rotation,
            Vector3 &_translation) -> bool
        {
            _translation = Vector3(_matrix[3]);
            Vector3 xAxis(_matrix[0]);
            Vector3 yAxis(_matrix[1]);
            Vector3 zAxis(_matrix[2]);
            _scale = Vector3(
                glm::length(xAxis),
                glm::length(yAxis),
                glm::length(zAxis));
            if (_scale.x <= 0.000001f ||
                _scale.y <= 0.000001f ||
                _scale.z <= 0.000001f)
                return false;
            xAxis /= _scale.x;
            yAxis /= _scale.y;
            zAxis /= _scale.z;
            if (glm::dot(glm::cross(xAxis, yAxis), zAxis) < 0.0f)
            {
                _scale.x = -_scale.x;
                xAxis = -xAxis;
            }
            glm::mat3 rotationMatrix(1.0f);
            rotationMatrix[0] = xAxis;
            rotationMatrix[1] = yAxis;
            rotationMatrix[2] = zAxis;
            _rotation = glm::normalize(glm::quat_cast(rotationMatrix));
            return true;
        };
        for (std::size_t index = 0; index < m_nodes.size(); ++index)
        {
            Vector3 sourceScale(1.0f);
            glm::quat sourceRotation(1.0f, 0.0f, 0.0f, 0.0f);
            Vector3 sourceTranslation(0.0f);
            Vector3 targetScale(1.0f);
            glm::quat targetRotation(1.0f, 0.0f, 0.0f, 0.0f);
            Vector3 targetTranslation(0.0f);
            if (!decomposeTrs(
                    _sourceLocalMatrices[index],
                    sourceScale,
                    sourceRotation,
                    sourceTranslation) ||
                !decomposeTrs(
                    _pose.localNodeMatrices[index],
                    targetScale,
                    targetRotation,
                    targetTranslation))
                return false;

            sourceRotation = glm::normalize(sourceRotation);
            targetRotation = glm::normalize(targetRotation);
            const Vector3 translation =
                glm::mix(sourceTranslation, targetTranslation, weight);
            const Vector3 scale =
                glm::mix(sourceScale, targetScale, weight);
            const glm::quat rotation =
                glm::normalize(glm::slerp(
                    sourceRotation,
                    targetRotation,
                    weight));
            _pose.localNodeMatrices[index] =
                glm::translate(Matrix4(1.0f), translation) *
                glm::mat4_cast(rotation) *
                glm::scale(Matrix4(1.0f), scale);
        }

        UpdateGlobalMatrices(_pose);
        UpdateSkinning(_pose);
        return true;
    }

    bool ModelAsset::BlendPoseLayer(
        Pose3D &_pose,
        const std::vector<Matrix4> &_layerLocalMatrices,
        float _weight,
        const std::vector<std::string> &_maskRoots,
        const std::vector<std::string> &_maskBones,
        const std::vector<AnimatorMaskBoneWeight> &_maskWeights,
        bool _additive,
        const std::vector<float> *_layerShapeWeights) const
    {
        if (_layerLocalMatrices.size() != m_nodes.size() ||
            _pose.localNodeMatrices.size() != m_nodes.size())
            return false;

        const float weight = glm::clamp(_weight, 0.0f, 1.0f);
        if (weight <= 0.0f)
            return true;

        const bool unmasked = _maskRoots.empty() && _maskBones.empty() && _maskWeights.empty();
        std::vector<float> nodeWeights(m_nodes.size(), unmasked ? 1.0f : 0.0f);
        if (!unmasked)
        {
            for (std::size_t index = 0; index < m_nodes.size(); ++index)
            {
                if (std::find(_maskBones.begin(), _maskBones.end(), m_nodes[index].name) != _maskBones.end())
                    nodeWeights[index] = 1.0f;
                i32 cursor = static_cast<i32>(index);
                while (cursor >= 0 && cursor < static_cast<i32>(m_nodes.size()))
                {
                    if (std::find(_maskRoots.begin(), _maskRoots.end(), m_nodes[cursor].name) != _maskRoots.end())
                    {
                        nodeWeights[index] = 1.0f;
                        break;
                    }
                    cursor = m_nodes[cursor].parent;
                }
            }
            for (const AnimatorMaskBoneWeight& weightedBone : _maskWeights)
            {
                for (std::size_t index = 0; index < m_nodes.size(); ++index)
                    if (m_nodes[index].name == weightedBone.boneName)
                        nodeWeights[index] = glm::clamp(weightedBone.weight, 0.0f, 1.0f);
            }
        }

        auto decompose = [](const Matrix4& matrix, Vector3& scale, glm::quat& rotation, Vector3& translation)
        {
            translation = Vector3(matrix[3]);
            Vector3 x(matrix[0]), y(matrix[1]), z(matrix[2]);
            scale = Vector3(glm::length(x), glm::length(y), glm::length(z));
            if (scale.x <= 0.000001f || scale.y <= 0.000001f || scale.z <= 0.000001f)
                return false;
            x /= scale.x; y /= scale.y; z /= scale.z;
            if (glm::dot(glm::cross(x, y), z) < 0.0f) { scale.x = -scale.x; x = -x; }
            glm::mat3 matrix3(1.0f); matrix3[0] = x; matrix3[1] = y; matrix3[2] = z;
            rotation = glm::normalize(glm::quat_cast(matrix3));
            return true;
        };

        for (std::size_t index = 0; index < m_nodes.size(); ++index)
        {
            const float nodeWeight = weight * nodeWeights[index];
            if (nodeWeight <= 0.0f)
                continue;
            Vector3 baseScale, layerScale, bindScale, baseTranslation, layerTranslation, bindTranslation;
            glm::quat baseRotation, layerRotation, bindRotation;
            if (!decompose(_pose.localNodeMatrices[index], baseScale, baseRotation, baseTranslation) ||
                !decompose(_layerLocalMatrices[index], layerScale, layerRotation, layerTranslation))
                continue;

            Vector3 translation;
            Vector3 scale;
            glm::quat rotation;
            if (_additive)
            {
                if (!decompose(m_bindLocalMatrices[index], bindScale, bindRotation, bindTranslation))
                    continue;
                translation = baseTranslation + ((layerTranslation - bindTranslation) * nodeWeight);
                const glm::quat delta = glm::normalize(glm::inverse(bindRotation) * layerRotation);
                rotation = glm::normalize(baseRotation * glm::slerp(glm::quat(1.0f, 0.0f, 0.0f, 0.0f), delta, nodeWeight));
                const Vector3 ratio = layerScale / glm::max(glm::abs(bindScale), Vector3(0.000001f));
                scale = baseScale * glm::mix(Vector3(1.0f), ratio, nodeWeight);
            }
            else
            {
                translation = glm::mix(baseTranslation, layerTranslation, nodeWeight);
                rotation = glm::normalize(glm::slerp(baseRotation, layerRotation, nodeWeight));
                scale = glm::mix(baseScale, layerScale, nodeWeight);
            }
            _pose.localNodeMatrices[index] = glm::translate(Matrix4(1.0f), translation) *
                glm::mat4_cast(rotation) * glm::scale(Matrix4(1.0f), scale);
        }
        // Shape keys belong to the node of their mesh. A masked layer leaves them alone unless its mask names that node.
        if (_layerShapeWeights && _layerShapeWeights->size() == m_shapeKeys.size() &&
            _pose.shapeWeights.size() == m_shapeKeys.size())
            for (size_t key = 0; key < m_shapeKeys.size(); ++key)
            {
                const float amount = weight * nodeWeights[m_shapeKeys[key].node];
                float &current = _pose.shapeWeights[key];
                const float layer = (*_layerShapeWeights)[key];
                current += amount * (layer - (_additive ? m_shapeKeys[key].weight : current));
            }

        UpdateGlobalMatrices(_pose);
        UpdateSkinning(_pose);
        return true;
    }

    void ModelAsset::ResetPose()
    {
        ResetPose(m_sharedPose);
    }

    void ModelAsset::ResetPose(Pose3D &_pose) const
    {
        if (m_nodes.empty())
            return;

        EnsurePose(_pose);
        ResetShapeWeights(_pose);

        for (size_t nodeIndex = 0; nodeIndex < m_nodes.size(); ++nodeIndex)
        {
            if (m_nodes[nodeIndex].hasMatrix)
                _pose.localNodeMatrices[nodeIndex] = m_bindLocalMatrices[nodeIndex];
            else
            {
                const glm::quat q = glm::normalize(glm::quat(
                    m_bindRotations[nodeIndex].w,
                    m_bindRotations[nodeIndex].x,
                    m_bindRotations[nodeIndex].y,
                    m_bindRotations[nodeIndex].z));
                _pose.localNodeMatrices[nodeIndex] = glm::translate(Matrix4(1.0f), m_bindTranslations[nodeIndex]) *
                    glm::mat4_cast(q) *
                    glm::scale(Matrix4(1.0f), m_bindScales[nodeIndex]);
            }
        }

        UpdateGlobalMatrices(_pose);
        UpdateSkinning(_pose);
    }

    // The 3D renderer supplies a shared smooth sampler for legacy materials.
    // Authored texture sampling opts out per map, without changing that shared
    // sampler or leaving an override behind for the next model. The scope spans
    // all primitives so existing per-model texture binding caches remain valid.
    class ImportedSamplerScope
    {
        struct Binding { GLint previous = 0; bool captured = false, overridden = false; };
        Binding m_bindings[8]{};

    public:
        void Apply(GLuint unit, const TextureAsset *texture)
        {
            const auto *settings = texture ? &texture->GetImportSettings() : nullptr;
            const bool custom = settings && (settings->filter != TextureFilter::Legacy ||
                settings->wrapU != TextureWrap::Repeat || settings->wrapV != TextureWrap::Repeat ||
                !settings->mipmaps || settings->mipBias != 0.0f);
            auto &binding = m_bindings[unit];
            if (custom)
            {
                if (!binding.captured)
                {
                    binding.previous = TextureSamplerBinding(unit);
                    binding.captured = true;
                }
                if (binding.previous && !binding.overridden)
                {
                    glBindSampler(unit, 0);
                    binding.overridden = true;
                }
            }
            else if (binding.overridden)
            {
                glBindSampler(unit, static_cast<GLuint>(binding.previous));
                binding.overridden = false;
            }
        }

        void ApplyMaterial(const MaterialAsset *material)
        {
            if (!material) return;
            const i32 ids[] = {material->specularId, material->roughnessId,
                               material->metallicId, material->emissionId};
            for (GLuint index = 0; index < 4; ++index)
                Apply(index + 1, ids[index] >= 0 ? AssetManager::GetTexture(ids[index]) : nullptr);
        }

        ~ImportedSamplerScope()
        {
            for (GLuint unit = 0; unit < 8; ++unit)
                if (m_bindings[unit].overridden)
                    glBindSampler(unit, static_cast<GLuint>(m_bindings[unit].previous));
        }
    };

    static void BindSurfaceDetails(Shader& shader, i32 embeddedNormalId, const MaterialAsset* material,
                                   ImportedSamplerScope &samplers)
    {
        shader.SetInt("roughnessChannel",material?std::clamp(material->roughnessChannel,0,3):0);
        if(shader.GetUniformLocation("useNormalMap",0)<0)return;
        const bool materialNormal=material && material->normalId>=0;
        const i32 normalId=materialNormal?material->normalId:embeddedNormalId;
        auto* texture=normalId>=0?AssetManager::GetTexture(normalId):nullptr;
        const float scale=materialNormal && std::isfinite(material->normalScale)
            ? std::clamp(material->normalScale,0.f,4.f) : 1.f;
        shader.SetBool("useNormalMap",texture!=nullptr);
        shader.SetFloat("normalScale",scale);shader.SetInt("normalMap",5);
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D,texture?texture->GetGLTexture().id:0);
        samplers.Apply(5, texture);
    }

    bool ModelAsset::WarmTransparentShader(Shader &shader) const
    {
        // Some drivers specialize linked programs on the first draw with a real
        // vertex layout. Submit one triangle with an empty scissor during loading.
        if (!shader.IsLinked() || m_primitives.empty())
            return false;
        const auto &primitive = m_primitives.front();
        if (!primitive.vao || primitive.indices.size() < 3)
            return false;

        GLint program, vao, box[4], srcRgb, dstRgb, srcAlpha, dstAlpha;
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_SCISSOR_BOX, box);
        glGetIntegerv(GL_BLEND_SRC_RGB, &srcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &dstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
        const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
        const bool blend = glIsEnabled(GL_BLEND);

        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 0, 0);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glUseProgram(shader.GetProgramID());
        glBindVertexArray(primitive.vao);
        glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr);

        glBindVertexArray(vao);
        glUseProgram(program);
        glBlendFuncSeparate(srcRgb, dstRgb, srcAlpha, dstAlpha);
        if (!blend)
            glDisable(GL_BLEND);
        glScissor(box[0], box[1], box[2], box[3]);
        if (!scissor)
            glDisable(GL_SCISSOR_TEST);
        return true;
    }

    void ModelAsset::Draw(
        Shader &_shader,
        const Matrix4 &_modelMatrix,
        const Pose3D *_pose,
        i32 _overrideTextureId,
        const Color &_baseColor,
        const std::vector<MaterialAsset*> *_slotMaterialOverrides,
        i32 _nodeIndex,
        bool _applyNodeTransform,
        const MaterialAsset *_baseMaterial,
        const VisibilityView *_visibility,
        const DrawRanges3D* ranges,
        float _detailScale)
    {
        const Pose3D *pose = (_pose == nullptr) ? &m_sharedPose : _pose;
        const bool applyPrimitiveNodeTransform = (_nodeIndex < 0) ? true : _applyNodeTransform;
        const bool applyBake=_visibility && !_pose && _nodeIndex<0 && !HasDeformingGeometry();
        if(applyBake)m_bakedVisibility.Query(*_visibility,_modelMatrix,m_bakedRejected);
        const MaterialAsset* lastSlot=nullptr;
        bool slotBound=false,matrixBound=false,colorBound=false;
        Matrix4 lastMatrix(1);Color lastColor(1);
        i32 lastTexture=std::numeric_limits<i32>::min();
        i32 boundSkin = -1;
        ImportedSamplerScope samplers;
        samplers.ApplyMaterial(_baseMaterial);
        _shader.SetBool("useInstanceMatrix",false);_shader.SetBool("useInstanceColor",false);
        _shader.SetInt("albedoMap",0);

        for (size_t primitiveIndex = 0; primitiveIndex < m_primitives.size(); ++primitiveIndex)
        {
            Primitive3D &primitive = m_primitives[primitiveIndex];
            if (ranges && (primitiveIndex >= ranges->size() || (*ranges)[primitiveIndex].empty())) continue;
            if (applyBake && primitiveIndex<m_bakedRejected.size() && m_bakedRejected[primitiveIndex]) {
                RenderMetrics::Cull(false);continue;
            }
            if (!PrimitiveMatchesNodeFilter(primitive, _nodeIndex))
                continue;
            const auto* detail = PoseDetail(_pose, primitive, _detailScale);
            if (detail && !detail->count) continue; // too small to see
            Matrix4 model = _modelMatrix;
            const bool hasSkinnedPose =
                primitive.hasSkinning &&
                pose != nullptr &&
                pose->globalNodeMatrices.size() == m_nodes.size() &&
                pose->skinMatricesScratch.size() == m_skins.size();
            // CPU-skinned vertices are already in the model's global node
            // space. Applying the mesh node transform a second time moves
            // animated characters away from their entity/collider.
            if (!hasSkinnedPose &&
                applyPrimitiveNodeTransform &&
                primitive.nodeIndex >= 0 &&
                primitive.nodeIndex < (i32)m_nodes.size())
            {
                if (pose != nullptr && pose->globalNodeMatrices.size() == m_nodes.size())
                    model = _modelMatrix * pose->globalNodeMatrices[primitive.nodeIndex];
                else
                    model = _modelMatrix * m_nodes[primitive.nodeIndex].globalMatrix;
            }

            MaterialAsset *slotMaterial = nullptr;
            if (_slotMaterialOverrides != nullptr && primitive.materialSlot >= 0 &&
                primitive.materialSlot < static_cast<i32>(_slotMaterialOverrides->size()))
            {
                slotMaterial = (*_slotMaterialOverrides)[primitive.materialSlot];
            }

            // Material slots are also PBR slots, not only albedo overrides.
            // Apply their surface/emission values per primitive so a single
            // imported model can mix metal armor and emissive details.
            const MaterialAsset* primitiveMaterial=slotMaterial ? slotMaterial : _baseMaterial;
            if (_slotMaterialOverrides != nullptr && (!slotBound || primitiveMaterial!=lastSlot))
            {
                slotBound=true;lastSlot=primitiveMaterial;
                if(primitiveMaterial && (primitiveMaterial->info&MATERIAL_BACK_FACE_CULLING)) {
                    glEnable(GL_CULL_FACE);glCullFace(GL_BACK);
                } else if(primitiveMaterial && (primitiveMaterial->info&MATERIAL_FRONT_FACE_CULLING)) {
                    glEnable(GL_CULL_FACE);glCullFace(GL_FRONT);
                } else glDisable(GL_CULL_FACE);
                const float specular = primitiveMaterial != nullptr
                    ? primitiveMaterial->specularValue : 0.5f;
                const float roughness = primitiveMaterial != nullptr
                    ? primitiveMaterial->roughnessValue : 0.5f;
                const float metallic = primitiveMaterial != nullptr
                    ? primitiveMaterial->metallicValue : 0.0f;
                const Color emissionColor = primitiveMaterial != nullptr
                    ? primitiveMaterial->emissionColor : Color(1.0f);
                const float emissionIntensity = primitiveMaterial != nullptr
                    ? primitiveMaterial->emissionIntensity : 0.0f;

                _shader.SetFloat("specularValue", specular);
                _shader.SetFloat("roughnessValue", roughness);
                _shader.SetFloat("metallicValue", metallic);
                _shader.SetVec4("emissionColor", emissionColor);
                _shader.SetFloat("emissionIntensity", emissionIntensity);

                const i32 specularId = primitiveMaterial != nullptr
                    ? primitiveMaterial->specularId : -1;
                const i32 roughnessId = primitiveMaterial != nullptr
                    ? primitiveMaterial->roughnessId : -1;
                const i32 metallicId = primitiveMaterial != nullptr
                    ? primitiveMaterial->metallicId : -1;
                const i32 emissionId = primitiveMaterial != nullptr
                    ? primitiveMaterial->emissionId : -1;
                const i32 textureIds[] = {
                    specularId, roughnessId, metallicId, emissionId
                };
                const char *useMapUniforms[] = {
                    "useSpecularMap", "useRoughnessMap",
                    "useMetallicMap", "useEmissionMap"
                };
                for (int mapIndex = 0; mapIndex < 4; ++mapIndex)
                {
                    _shader.SetBool(useMapUniforms[mapIndex], textureIds[mapIndex] >= 0);
                    glActiveTexture(GL_TEXTURE1 + mapIndex);
                    TextureAsset *texture = textureIds[mapIndex] >= 0
                        ? AssetManager::GetTexture(textureIds[mapIndex]) : nullptr;
                    glBindTexture(GL_TEXTURE_2D, texture != nullptr
                        ? texture->GetGLTexture().id : 0);
                    samplers.Apply(1 + mapIndex, texture);
                }
                glActiveTexture(GL_TEXTURE0);
            }

            Color drawColor = _baseColor * primitive.baseColor;
            i32 textureId = primitive.textureId;
            if (slotMaterial != nullptr)
            {
                // An explicit material slot override replaces the imported
                // glTF base-color factor for that primitive.
                drawColor = _baseColor;
                if ((slotMaterial->info & MATERIAL_HAS_COLOR) != 0u)
                    drawColor *= slotMaterial->color;

                if (slotMaterial->albedoId >= 0)
                    textureId = slotMaterial->albedoId;
                else if (_overrideTextureId >= 0)
                    textureId = _overrideTextureId;
            }
            else if (_overrideTextureId >= 0)
            {
                textureId = _overrideTextureId;
            }

            if(!matrixBound || lastMatrix!=model) {_shader.SetMat4("M",model);lastMatrix=model;matrixBound=true;}
            if(!colorBound || lastColor!=drawColor) {_shader.SetVec4("albedoValue",drawColor);lastColor=drawColor;colorBound=true;}
            _shader.SetFloat("alphaCutoff",drawColor.a<.999f?0.f:.5f);
            if(lastTexture!=textureId) {
                _shader.SetBool("useAlbedoMap",textureId>=0);glActiveTexture(GL_TEXTURE0);
                auto* texture=textureId>=0?AssetManager::GetTexture(textureId):nullptr;
                glBindTexture(GL_TEXTURE_2D,texture?texture->GetGLTexture().id:0);lastTexture=textureId;
                samplers.Apply(0, texture);
            }

            unsigned int vertexArray=primitive.vao;
            const bool gpuSkinned = hasSkinnedPose && primitive.skinIndex >= 0 &&
                (boundSkin == primitive.skinIndex || BindSkinPalette(_shader, *pose, primitive.skinIndex));
            if (gpuSkinned) boundSkin = primitive.skinIndex;
            _shader.SetBool("canisUseSkinning", gpuSkinned);
            _shader.SetBool("canisSkinSurface", primitive.skin && !slotMaterial);
            const bool worn = primitive.roughnessTextureId >= 0 && !primitiveMaterial;
            _shader.SetBool("canisPersonPart", worn);
            if (worn && _shader.GetUniformLocation("canisPersonPart", 0) >= 0)
            {
                auto *texture = AssetManager::GetTexture(primitive.roughnessTextureId);
                glActiveTexture(GL_TEXTURE2);
                glBindTexture(GL_TEXTURE_2D, texture ? texture->GetGLTexture().id : 0);
                samplers.Apply(2, texture);
                glActiveTexture(GL_TEXTURE0);
            }
            GLint samples = 0;
            if (worn && primitive.groom) glGetIntegerv(GL_SAMPLES, &samples);
            const int groom = worn && primitive.groom && _shader.GetUniformLocation("canisGroom", 0) >= 0 ? samples > 1 ? 2 : 1 : 0;
            _shader.SetInt("canisGroom", groom);
            // Hair covers a part of a pixel by leaving some of its samples alone, which needs no order.
            struct CoverageScope {
                bool on, blend;
                explicit CoverageScope(bool _on) : on(_on), blend(_on && glIsEnabled(GL_BLEND)) {
                    if (!on) return;
                    glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
                    glDisable(GL_BLEND);
                    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
                }
                ~CoverageScope() {
                    if (!on) return;
                    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
                    if (blend) glEnable(GL_BLEND);
                    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
                }
            } coverage(groom == 2);
            const auto* shape = primitive.shapes && pose ? PoseShapes(*pose,primitiveIndex).get() : nullptr;
            if (shape && (primitive.hasSkinning ? gpuSkinned : _shader.SupportsGpuSkinning()))
                vertexArray=ShapeVertexArray(*pose,primitiveIndex,*shape);
            else if ((hasSkinnedPose && !gpuSkinned) || shape) {
                // Custom shaders use private pose buffers too; never overwrite
                // the bind geometry subsequently consumed by a GPU-skinned pass.
                vertexArray=PoseVertexArray(*pose,primitiveIndex);
            }

            BindSurfaceDetails(_shader,primitive.normalTextureId,primitiveMaterial,samplers);
            if(_shader.GetUniformLocation("useEmbeddedEmissionMap",0)>=0) {
                _shader.SetBool("useEmbeddedEmissionMap",primitive.emissionTextureId>=0);
                auto* emission=primitive.emissionTextureId>=0?AssetManager::GetTexture(primitive.emissionTextureId):nullptr;
                samplers.Apply(7,emission);
                if(primitive.emissionTextureId>=0) {
                    _shader.SetInt("embeddedEmissionMap",7);glActiveTexture(GL_TEXTURE7);
                    glBindTexture(GL_TEXTURE_2D,emission?emission->GetGLTexture().id:0);
                }
                _shader.SetVec3("embeddedEmissionFactor",primitive.emissionFactor);
            }
            glActiveTexture(GL_TEXTURE0);
            _shader.SetBool("useBakedVertexLighting", primitive.bakedLighting);
            BindLightingScenarios(_shader, primitive);
            glBindVertexArray(vertexArray);
            if (ranges)
            {
                std::vector<GLsizei> counts;
                std::vector<const void*> offsets;
                size_t triangles = 0;
                for (const auto& range : (*ranges)[primitiveIndex])
                {
                    counts.push_back(static_cast<GLsizei>(range.count));
                    offsets.push_back(reinterpret_cast<const void*>(size_t(range.first) * sizeof(unsigned int)));
                    triangles += range.count / 3;
                }
#ifndef __EMSCRIPTEN__
                glMultiDrawElements(GL_TRIANGLES, counts.data(), GL_UNSIGNED_INT, offsets.data(), static_cast<GLsizei>(counts.size()));
                RenderMetrics::Draw(triangles);
#else
                for (size_t i = 0; i < counts.size(); ++i) {
                    glDrawElements(GL_TRIANGLES, counts[i], GL_UNSIGNED_INT, offsets[i]);
                    RenderMetrics::Draw(counts[i] / 3);
                }
#endif
            }
            else
            {
                const size_t count = detail ? detail->count : primitive.indices.size();
                glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(count), GL_UNSIGNED_INT,
                               reinterpret_cast<const void*>(size_t(detail ? detail->first : 0) * sizeof(unsigned int)));
                RenderMetrics::Draw(count/3);
            }
        }

        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(0);
    }

    void ModelAsset::DrawInstanced(
        Shader &_shader,
        const std::vector<Matrix4> &_modelMatrices,
        i32 _overrideTextureId,
        const Color &_baseColor,
        i32 _nodeIndex,
        bool _applyNodeTransform,
        const std::vector<Color>* _instanceColors,
        const MaterialAsset* _baseMaterial)
    {
        if (_modelMatrices.empty())
            return;
        _shader.SetBool("canisUseSkinning", false);

        const bool applyPrimitiveNodeTransform = (_nodeIndex < 0) ? true : _applyNodeTransform;
        struct Instance { Matrix4 matrix; Color color; };
        std::vector<Instance> primitiveMatrices = {};
        ImportedSamplerScope samplers;
        samplers.ApplyMaterial(_baseMaterial);

        for (Primitive3D &primitive : m_primitives)
        {
            if (!PrimitiveMatchesNodeFilter(primitive, _nodeIndex) || primitive.hasSkinning)
                continue;

            Primitive3D::InstanceBuffer* cached=nullptr;
            static const std::vector<Color> noColors;
            const auto& colors=_instanceColors ? *_instanceColors : noColors;
            if(RenderMetrics::BatchCacheEnabled()) {
                for(auto& entry:primitive.instanceCache)
                    if(entry.applyNodeTransform==applyPrimitiveNodeTransform && entry.matrices==_modelMatrices && entry.colors==colors) {
                        cached=&entry;RenderMetrics::InstanceCacheHit();break;
                    }
            }
            const bool upload=cached==nullptr;
            if(upload && RenderMetrics::BatchCacheEnabled()) {
                if(primitive.instanceCache.size()<64)primitive.instanceCache.emplace_back();
                cached=&*std::min_element(primitive.instanceCache.begin(),primitive.instanceCache.end(),[](const auto& a,const auto& b){return a.used<b.used;});
                cached->matrices=_modelMatrices;cached->colors=colors;cached->applyNodeTransform=applyPrimitiveNodeTransform;
                if(!cached->buffer)glGenBuffers(1,&cached->buffer);
            }
            if(cached)cached->used=++primitive.instanceSequence;
            primitiveMatrices.clear();
            if(upload)primitiveMatrices.reserve(_modelMatrices.size());
            if(upload)
            for (const Matrix4 &modelMatrix : _modelMatrices)
            {
                Matrix4 model = modelMatrix;
                if (applyPrimitiveNodeTransform && primitive.nodeIndex >= 0 && primitive.nodeIndex < (i32)m_nodes.size())
                    model = modelMatrix * m_nodes[primitive.nodeIndex].globalMatrix;

                const size_t index=primitiveMatrices.size();
                primitiveMatrices.push_back({model,(_instanceColors && index<_instanceColors->size()) ? (*_instanceColors)[index] : Color(1.f)});
            }

            i32 textureId = (_overrideTextureId >= 0) ? _overrideTextureId : primitive.textureId;
            _shader.SetBool("useInstanceMatrix", true);
            _shader.SetBool("useInstanceColor", _instanceColors!=nullptr);
            _shader.SetBool("useAlbedoMap", textureId >= 0);
            _shader.SetInt("albedoMap", 0);
            _shader.SetVec4("albedoValue", _baseColor * primitive.baseColor);
            _shader.SetFloat("alphaCutoff",(_baseColor * primitive.baseColor).a<.999f?0.f:.5f);

            glActiveTexture(GL_TEXTURE0);
            auto* texture=textureId>=0?AssetManager::GetTexture(textureId):nullptr;
            glBindTexture(GL_TEXTURE_2D,texture?texture->GetGLTexture().id:0);
            samplers.Apply(0,texture);

            if (primitive.instanceVbo == 0)
                glGenBuffers(1, &primitive.instanceVbo);

            glBindVertexArray(primitive.vao);
            glBindBuffer(GL_ARRAY_BUFFER, cached ? cached->buffer : primitive.instanceVbo);
            if(upload) {
            glBufferData(
                GL_ARRAY_BUFFER,
                primitiveMatrices.size() * sizeof(Instance),
                primitiveMatrices.data(),
                GL_DYNAMIC_DRAW);
            RenderMetrics::InstanceUpload(primitiveMatrices.size()*sizeof(Instance));
            }

            const GLsizei matrixStride = static_cast<GLsizei>(sizeof(Instance));
            for (unsigned int column = 0; column < 4; ++column)
            {
                const unsigned int attribute = 3u + column;
                glEnableVertexAttribArray(attribute);
                glVertexAttribPointer(
                    attribute,
                    4,
                    GL_FLOAT,
                    GL_FALSE,
                    matrixStride,
                    reinterpret_cast<void*>(sizeof(float) * 4u * column));
                glVertexAttribDivisor(attribute, 1);
            }
            glEnableVertexAttribArray(7);
            glVertexAttribPointer(7,4,GL_FLOAT,GL_FALSE,matrixStride,reinterpret_cast<void*>(offsetof(Instance,color)));
            glVertexAttribDivisor(7,1);

            if (primitive.bakedLighting && !_instanceColors) {
                glBindBuffer(GL_ARRAY_BUFFER, primitive.vbo);
                glVertexAttribPointer(7,4,GL_FLOAT,GL_FALSE,sizeof(RenderVertex3D),reinterpret_cast<void*>(offsetof(RenderVertex3D,color)));
                glVertexAttribDivisor(7,0);
            }
            BindSurfaceDetails(_shader,primitive.normalTextureId,_baseMaterial,samplers);
            if(_shader.GetUniformLocation("useEmbeddedEmissionMap",0)>=0) {
                _shader.SetBool("useEmbeddedEmissionMap",primitive.emissionTextureId>=0);
                auto* emission=primitive.emissionTextureId>=0?AssetManager::GetTexture(primitive.emissionTextureId):nullptr;
                samplers.Apply(7,emission);
                if(primitive.emissionTextureId>=0) {
                    _shader.SetInt("embeddedEmissionMap",7);glActiveTexture(GL_TEXTURE7);
                    glBindTexture(GL_TEXTURE_2D,emission?emission->GetGLTexture().id:0);
                }
                _shader.SetVec3("embeddedEmissionFactor",primitive.emissionFactor);
            }
            glActiveTexture(GL_TEXTURE0);
            _shader.SetBool("useBakedVertexLighting", primitive.bakedLighting);
            BindLightingScenarios(_shader, primitive);
            glDrawElementsInstanced(
                GL_TRIANGLES,
                static_cast<GLsizei>(primitive.indices.size()),
                GL_UNSIGNED_INT,
                nullptr,
                static_cast<GLsizei>(_modelMatrices.size()));
            RenderMetrics::Draw(primitive.indices.size()/3,_modelMatrices.size());
            // Attribute 7 is shared by graph instance colors and imported vertex
            // colors. Restore the mesh stream for the following non-instanced pass
            // (in particular baked irradiance after an instanced shadow draw).
            glBindBuffer(GL_ARRAY_BUFFER,primitive.vbo);
            glVertexAttribPointer(7,4,GL_FLOAT,GL_FALSE,sizeof(RenderVertex3D),reinterpret_cast<void*>(offsetof(RenderVertex3D,color)));
            glVertexAttribDivisor(7,0);
        }

        _shader.SetBool("useInstanceMatrix", false);
        _shader.SetBool("useInstanceColor", false);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(0);
    }

    const ModelAsset::Node3D* ModelAsset::GetNode(i32 _index) const
    {
        if (_index < 0 || _index >= static_cast<i32>(m_nodes.size()))
            return nullptr;

        return &m_nodes[_index];
    }

    std::string ModelAsset::GetNodeName(i32 _index) const
    {
        if (const Node3D *node = GetNode(_index))
            return node->name;

        return "";
    }

    bool ModelAsset::NodeHasPrimitives(i32 _index) const
    {
        if (_index < 0)
            return !m_primitives.empty();

        for (const Primitive3D &primitive : m_primitives)
        {
            if (primitive.nodeIndex == _index)
                return true;
        }

        return false;
    }

    std::string ModelAsset::GetMaterialSlotName(i32 _index) const
    {
        if (_index < 0 || _index >= static_cast<i32>(m_materialSlotNames.size()))
            return "";

        return m_materialSlotNames[_index];
    }

    std::string ModelAsset::GetAnimationName(i32 _index) const
    {
        if (_index < 0 || _index >= (i32)m_animations.size())
            return "";

        if (m_animations[_index].name.empty())
            return "Animation " + std::to_string(_index);

        return m_animations[_index].name;
    }

    float ModelAsset::GetAnimationDuration(i32 _index) const
    {
        if (_index < 0 || _index >= (i32)m_animations.size())
            return 0.0f;

        return m_animations[_index].duration;
    }

    void ModelAsset::EnsurePose(Pose3D &_pose) const
    {
        if (_pose.localNodeMatrices.size() != m_nodes.size())
            _pose.localNodeMatrices.resize(m_nodes.size(), Matrix4(1.0f));

        if (_pose.globalNodeMatrices.size() != m_nodes.size())
            _pose.globalNodeMatrices.resize(m_nodes.size(), Matrix4(1.0f));

        if (_pose.skinnedVertices.size() != m_primitives.size())
            _pose.skinnedVertices.resize(m_primitives.size());

        if (_pose.skinMatricesScratch.size() != m_skins.size())
            _pose.skinMatricesScratch.resize(m_skins.size());

        if (_pose.shapeWeights.size() != m_shapeKeys.size())
            ResetShapeWeights(_pose);
    }

    void ModelAsset::VisitNodeRecursive(i32 _nodeIndex, const Matrix4 &_parentMatrix, Pose3D &_pose, std::vector<bool> &_visited) const
    {
        if (_nodeIndex < 0 || _nodeIndex >= (i32)m_nodes.size())
            return;

        const Node3D &node = m_nodes[_nodeIndex];
        _pose.globalNodeMatrices[_nodeIndex] = _parentMatrix * _pose.localNodeMatrices[_nodeIndex];
        _visited[_nodeIndex] = true;

        for (i32 child : node.children)
            VisitNodeRecursive(child, _pose.globalNodeMatrices[_nodeIndex], _pose, _visited);
    }

    void ModelAsset::UpdateGlobalMatrices(Pose3D &_pose) const
    {
        if (m_nodes.empty())
            return;

        EnsurePose(_pose);

        std::vector<bool> &visited = _pose.visitedScratch;
        if (visited.size() != m_nodes.size())
            visited.resize(m_nodes.size(), false);
        else
            std::fill(visited.begin(), visited.end(), false);

        Matrix4 identity = Matrix4(1.0f);

        for (i32 root : m_sceneRoots)
            VisitNodeRecursive(root, identity, _pose, visited);

        for (size_t nodeIndex = 0; nodeIndex < m_nodes.size(); ++nodeIndex)
        {
            if (!visited[nodeIndex])
                VisitNodeRecursive(static_cast<i32>(nodeIndex), identity, _pose, visited);
        }
    }

    void ModelAsset::UpdateSkinning(Pose3D &_pose) const
    {
        if (_pose.gpuCache && _pose.gpuCache.use_count() > 1) _pose.gpuCache.reset();
        ++_pose.skinRevision;
        EnsurePose(_pose);
        // One palette per skeleton, shared by every material section of the body.
        for (size_t index = 0; index < m_skins.size(); ++index)
        {
            const auto& skin = m_skins[index];
            auto& matrices = _pose.skinMatricesScratch[index];
            matrices.assign(skin.joints.size(), Matrix4(1.0f));
            for (size_t joint = 0; joint < skin.joints.size(); ++joint)
            {
                const auto node = skin.joints[joint];
                if (node >= 0 && node < static_cast<i32>(_pose.globalNodeMatrices.size()) &&
                    joint < skin.inverseBindMatrices.size())
                    matrices[joint] = _pose.globalNodeMatrices[node] * skin.inverseBindMatrices[joint];
            }
        }
    }

    void ModelAsset::EnsureCpuSkinning(const Pose3D &_pose) const
    {
        if (_pose.cpuSkinRevision == _pose.skinRevision && _pose.skinnedVertices.size() == m_primitives.size())
            return;
        _pose.skinnedVertices.resize(m_primitives.size());
        for (size_t primitiveIndex = 0; primitiveIndex < m_primitives.size(); ++primitiveIndex)
        {
            const auto& primitive = m_primitives[primitiveIndex];
            if (!primitive.hasSkinning && !primitive.shapes) continue;
            // The vertices made here serve every view and every query, so they never go by the detail of one view.
            std::shared_ptr<const ShapeBlock3D> shape;
            if (primitive.shapes && _pose.shapeWeights.size() == m_shapeKeys.size())
                shape = _pose.detailError > 0 ? SumShapes(primitive, _pose.shapeWeights, ~u32(0)) : PoseShapes(_pose, primitiveIndex);
            auto& poseVertices = _pose.skinnedVertices[primitiveIndex];
            auto shaped = [&](size_t index)
            {
                auto vertex = primitive.bindVertices[index];
                if (shape && index - shape->first < shape->offsets.size())
                {
                    const auto& offset = shape->offsets[index - shape->first];
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        vertex.position[axis] += offset.position[axis];
                        vertex.normal[axis] += offset.normal[axis];
                    }
                }
                return vertex;
            };
            if (!primitive.hasSkinning)
            {
                // Still in the space of its node, unlike skinned vertices.
                poseVertices.clear();
                if (shape)
                    for (size_t index = 0; index < primitive.bindVertices.size(); ++index)
                    {
                        poseVertices.push_back(shaped(index));
                        auto& normal = poseVertices.back().normal;
                        if (glm::dot(normal, normal) > 1e-12f) normal = glm::normalize(normal);
                    }
                continue;
            }
            if (poseVertices.size() != primitive.bindVertices.size()) poseVertices = primitive.bindVertices;
            if (primitive.skinVertices.size() != primitive.bindVertices.size() || primitive.skinIndex < 0 ||
                primitive.skinIndex >= static_cast<i32>(_pose.skinMatricesScratch.size())) continue;
            const auto& skinMatrices = _pose.skinMatricesScratch[primitive.skinIndex];
            if (skinMatrices.empty()) continue;
            for (size_t vertexIndex = 0; vertexIndex < primitive.bindVertices.size(); ++vertexIndex)
            {
                const RenderVertex3D bindVertex = shaped(vertexIndex);
                const SkinVertex3D &skinVertex = primitive.skinVertices[vertexIndex];
                RenderVertex3D &skinnedVertex = poseVertices[vertexIndex];
                skinnedVertex = bindVertex;

                const float weights[4] = {skinVertex.weights.x, skinVertex.weights.y, skinVertex.weights.z, skinVertex.weights.w};
                const int joints[4] = {
                    static_cast<int>(skinVertex.joints.x),
                    static_cast<int>(skinVertex.joints.y),
                    static_cast<int>(skinVertex.joints.z),
                    static_cast<int>(skinVertex.joints.w),
                };

                float totalWeight = weights[0] + weights[1] + weights[2] + weights[3];
                if (totalWeight <= 1e-6f)
                    continue;

                const float weightScale = 1.0f / totalWeight;
                Vector4 position(0.0f);
                Vector4 normal(0.0f);
                for (size_t i = 0; i < 4; ++i)
                {
                    const int jointIndex = joints[i];
                    if (jointIndex < 0 || jointIndex >= (int)skinMatrices.size())
                        continue;

                    const float weight = weights[i] * weightScale;
                    if (weight <= 0.0f)
                        continue;

                    const Matrix4 &jointMatrix = skinMatrices[jointIndex];
                    const Vector4 weightedPosition = jointMatrix * Vector4(
                        bindVertex.position.x,
                        bindVertex.position.y,
                        bindVertex.position.z,
                        1.0f);
                    const Vector4 weightedNormal = jointMatrix * Vector4(
                        bindVertex.normal.x,
                        bindVertex.normal.y,
                        bindVertex.normal.z,
                        0.0f);

                    position += weightedPosition * weight;
                    normal += weightedNormal * weight;
                }

                skinnedVertex.position = Vector3(position.x, position.y, position.z);

                const Vector3 normal3(normal.x, normal.y, normal.z);
                const float normalLength = glm::length(normal3);
                if (normalLength > 0.0f)
                    skinnedVertex.normal = normal3 / normalLength;
                else
                    skinnedVertex.normal = Vector3(0.0f, 1.0f, 0.0f);
            }
        }
        _pose.cpuSkinRevision = _pose.skinRevision;
    }

    bool ModelAsset::BuildTriangleMesh(std::vector<Vector3> &_vertices, std::vector<u32> &_indices, i32 _nodeIndex, bool _applyNodeTransform) const
    {
        _vertices.clear();
        _indices.clear();

        size_t totalVertexCount = 0;
        size_t totalIndexCount = 0;
        for (const Primitive3D &primitive : m_primitives)
        {
            if (!PrimitiveMatchesNodeFilter(primitive, _nodeIndex))
                continue;

            totalVertexCount += primitive.bindVertices.size();
            totalIndexCount += primitive.indices.size();
        }

        if (totalVertexCount == 0 || totalIndexCount == 0)
            return false;

        _vertices.reserve(totalVertexCount);
        _indices.reserve(totalIndexCount);

        for (const Primitive3D &primitive : m_primitives)
        {
            if (!PrimitiveMatchesNodeFilter(primitive, _nodeIndex))
                continue;

            if (primitive.bindVertices.empty() || primitive.indices.empty())
                continue;

            const u32 vertexOffset = static_cast<u32>(_vertices.size());
            Matrix4 nodeMatrix = Matrix4(1.0f);
            if ((_nodeIndex < 0 || _applyNodeTransform) &&
                primitive.nodeIndex >= 0 &&
                primitive.nodeIndex < static_cast<i32>(m_nodes.size()))
            {
                nodeMatrix = m_nodes[primitive.nodeIndex].globalMatrix;
            }

            for (const RenderVertex3D &vertex : primitive.bindVertices)
            {
                const Vector4 transformed = nodeMatrix * Vector4(vertex.position, 1.0f);
                _vertices.push_back(Vector3(transformed.x, transformed.y, transformed.z));
            }

            for (unsigned int index : primitive.indices)
                _indices.push_back(vertexOffset + static_cast<u32>(index));
        }

        return !_vertices.empty() && !_indices.empty();
    }

    bool ModelAsset::GetLocalBounds(Vector3 &_min, Vector3 &_max, i32 _nodeIndex, bool _applyNodeTransform) const
    {
        const auto key=std::make_pair(_nodeIndex,_applyNodeTransform);
        if(auto found=m_boundsCache.find(key);found!=m_boundsCache.end()) { _min=found->second.first;_max=found->second.second;return true; }
        bool hasBounds = false;
        Vector3 minBounds(0.0f);
        Vector3 maxBounds(0.0f);

        for (const Primitive3D &primitive : m_primitives)
        {
            if (!PrimitiveMatchesNodeFilter(primitive, _nodeIndex))
                continue;

            Matrix4 nodeMatrix = Matrix4(1.0f);
            if ((_nodeIndex < 0 || _applyNodeTransform) &&
                primitive.nodeIndex >= 0 &&
                primitive.nodeIndex < static_cast<i32>(m_nodes.size()))
            {
                nodeMatrix = m_nodes[primitive.nodeIndex].globalMatrix;
            }

            for (const RenderVertex3D &vertex : primitive.bindVertices)
            {
                const Vector4 transformed = nodeMatrix * Vector4(vertex.position, 1.0f);
                const Vector3 point(transformed.x, transformed.y, transformed.z);

                if (!hasBounds)
                {
                    minBounds = point;
                    maxBounds = point;
                    hasBounds = true;
                    continue;
                }

                minBounds = glm::min(minBounds, point);
                maxBounds = glm::max(maxBounds, point);
            }
        }

        if (!hasBounds)
            return false;

        _min = minBounds;
        _max = maxBounds;
        m_boundsCache[key]={_min,_max};
        return true;
    }

    // How much a matrix can lengthen a direction, never too little.
    static float MatrixReach(const Matrix4 &matrix)
    {
        float sum = 0;
        for (int axis = 0; axis < 3; ++axis) sum += glm::dot(Vector3(matrix[axis]), Vector3(matrix[axis]));
        return std::sqrt(sum);
    }

    bool ModelAsset::GetAnimationBounds(Vector3 &_min, Vector3 &_max, i32 _nodeIndex, bool _applyNodeTransform) const
    {
        const auto key = std::make_pair(_nodeIndex, _applyNodeTransform);
        if (auto found = m_animationBoundsCache.find(key); found != m_animationBoundsCache.end())
        {
            _min = found->second.first;
            _max = found->second.second;
            return true;
        }

        // Bound each node's distance and scale from the model origin. Rotations
        // preserve radius, so this contains poses between keys as well as keys.
        // It is intentionally wider than the resting mesh's bounding box.
        std::vector<float> translations(m_nodes.size()), scales(m_nodes.size());
        for (size_t index = 0; index < m_nodes.size(); ++index)
        {
            const auto &node = m_nodes[index];
            translations[index] = glm::length(node.translation);
            scales[index] = std::max({std::abs(node.scale.x), std::abs(node.scale.y), std::abs(node.scale.z)});
            if (node.hasMatrix)
            {
                translations[index] = std::max(translations[index], glm::length(Vector3(node.localMatrix[3])));
                // sqrt(||A||1 * ||A||inf) bounds the spectral norm, including shear.
                float columnNorm = 0.0f, rowNorm = 0.0f;
                for (int axis = 0; axis < 3; ++axis)
                {
                    float columnSum = 0.0f, rowSum = 0.0f;
                    for (int other = 0; other < 3; ++other)
                    {
                        columnSum += std::abs(node.localMatrix[axis][other]);
                        rowSum += std::abs(node.localMatrix[other][axis]);
                    }
                    columnNorm = std::max(columnNorm, columnSum);
                    rowNorm = std::max(rowNorm, rowSum);
                }
                scales[index] = std::max(scales[index], std::sqrt(columnNorm * rowNorm));
            }
        }
        for (const auto &clip : m_animations)
            for (const auto &channel : clip.channels)
            {
                if (channel.targetNode < 0 || channel.targetNode >= int(m_nodes.size()) ||
                    channel.sampler < 0 || channel.sampler >= int(clip.samplers.size()))
                    continue;
                const auto &sampler = clip.samplers[channel.sampler];
                if (channel.path == AnimationPath3D::ROTATION || channel.path == AnimationPath3D::WEIGHTS) continue;
                // Hermite curves can overshoot their keys. Keep the old fail-open
                // behavior until a conservative tangent envelope is available.
                if (sampler.cubicSpline) return false;
                for (const auto &value : sampler.outputs)
                {
                    if (channel.path == AnimationPath3D::TRANSLATION)
                        translations[channel.targetNode] = std::max(translations[channel.targetNode], glm::length(Vector3(value)));
                    else if (channel.path == AnimationPath3D::SCALE)
                        scales[channel.targetNode] = std::max({scales[channel.targetNode], std::abs(value.x), std::abs(value.y), std::abs(value.z)});
                }
            }

        std::vector<float> globalTranslations(m_nodes.size()), globalScales(m_nodes.size());
        std::vector<unsigned char> visited(m_nodes.size());
        auto resolve = [&](auto &&self, int index) -> bool
        {
            if (visited[index] == 2) return true;
            if (visited[index] == 1) return false;
            visited[index] = 1;
            const int parent = m_nodes[index].parent;
            globalTranslations[index] = translations[index];
            globalScales[index] = scales[index];
            if (parent >= 0 && parent < int(m_nodes.size()))
            {
                if (!self(self, parent)) return false;
                globalTranslations[index] += globalScales[parent] * translations[index];
                globalScales[index] *= globalScales[parent];
            }
            visited[index] = 2;
            return true;
        };
        for (int index = 0; index < int(m_nodes.size()); ++index)
            if (!resolve(resolve, index)) return false;

        // The largest weight every shape key gets, at rest and in any clip.
        std::vector<float> shapeWeights(m_shapeKeys.size());
        for (size_t key = 0; key < m_shapeKeys.size(); ++key) shapeWeights[key] = std::abs(m_shapeKeys[key].weight);
        for (const auto &clip : m_animations)
            for (const auto &channel : clip.channels)
            {
                if (channel.path != AnimationPath3D::WEIGHTS || channel.targetNode < 0 || channel.targetNode >= int(m_nodes.size()) ||
                    channel.sampler < 0 || channel.sampler >= int(clip.samplers.size())) continue;
                const auto &sampler = clip.samplers[channel.sampler];
                const auto &node = m_nodes[channel.targetNode];
                if (!node.shapeKeyCount || sampler.inputs.empty()) continue;
                const size_t keys = sampler.inputs.size(), block = sampler.cubicSpline ? 3 : 1;
                const size_t stride = sampler.weights.size() / (keys * block);
                if (stride < size_t(node.shapeKeyCount)) continue;
                for (size_t key = 0; key < keys; ++key)
                    for (int k = 0; k < node.shapeKeyCount; ++k)
                    {
                        auto &weight = shapeWeights[node.firstShapeKey + k];
                        const float *value = &sampler.weights[key * block * stride + k];
                        const float here = value[sampler.cubicSpline ? stride : 0];
                        weight = std::max(weight, std::abs(here));
                        if (!sampler.cubicSpline) continue;
                        // A Hermite curve stays between the control points of the same curve in Bezier form.
                        if (key > 0)
                            weight = std::max(weight, std::abs(here - value[0] * (sampler.inputs[key] - sampler.inputs[key - 1]) / 3));
                        if (key + 1 < keys)
                            weight = std::max(weight, std::abs(here + value[2 * stride] * (sampler.inputs[key + 1] - sampler.inputs[key]) / 3));
                    }
            }

        float radius = 0.0f;
        bool hasBounds = false;
        for (const auto &primitive : m_primitives)
        {
            if (!PrimitiveMatchesNodeFilter(primitive, _nodeIndex)) continue;
            if (primitive.dynamicVertices && !primitive.hasSkinning) return false;
            float reach = 0.0f;
            if (primitive.shapes)
                for (size_t key = 0; key < primitive.shapes->keys.size(); ++key)
                    reach += shapeWeights[primitive.shapes->firstKey + key] * primitive.shapes->keys[key].reach;
            const bool skinned = primitive.hasSkinning && primitive.skinIndex >= 0 &&
                primitive.skinIndex < int(m_skins.size()) && primitive.skinVertices.size() == primitive.bindVertices.size();
            for (size_t index = 0; index < primitive.bindVertices.size(); ++index)
            {
                const auto position = primitive.bindVertices[index].position;
                float vertexRadius = glm::length(position) + reach;
                if (skinned)
                {
                    const auto &skin = m_skins[primitive.skinIndex];
                    const auto &vertex = primitive.skinVertices[index];
                    for (int influence = 0; influence < 4; ++influence)
                    {
                        if (vertex.weights[influence] <= 0.0f) continue;
                        const int joint = int(vertex.joints[influence]);
                        if (joint < 0 || joint >= int(skin.joints.size()) || joint >= int(skin.inverseBindMatrices.size())) continue;
                        const int node = skin.joints[joint];
                        if (node < 0 || node >= int(m_nodes.size())) continue;
                        const float jointRadius = glm::length(Vector3(skin.inverseBindMatrices[joint] * Vector4(position, 1)));
                        vertexRadius = std::max(vertexRadius, globalTranslations[node] + globalScales[node] *
                            (jointRadius + (reach > 0 ? reach * MatrixReach(skin.inverseBindMatrices[joint]) : 0.0f)));
                    }
                    // Normalized nonnegative skin weights form a convex combination
                    // of joint-transformed positions, contained by the largest radius.
                }
                else if ((_nodeIndex < 0 || _applyNodeTransform) && primitive.nodeIndex >= 0 && primitive.nodeIndex < int(m_nodes.size()))
                    vertexRadius = globalTranslations[primitive.nodeIndex] + globalScales[primitive.nodeIndex] * vertexRadius;
                if (!std::isfinite(vertexRadius)) return false;
                radius = std::max(radius, vertexRadius);
                hasBounds = true;
            }
        }
        if (!hasBounds) return false;
        _min = Vector3(-radius - 0.01f);
        _max = Vector3(radius + 0.01f);
        m_animationBoundsCache[key] = {_min, _max};
        return true;
    }

    // A vertex blended with nonnegative normalized weights lies inside the
    // union's enclosing box. Cache bind-space boxes once, then transform
    // one box per influencing joint instead of skinning every vertex on CPU.
    bool ModelAsset::GetPoseVisibilityBounds(const Pose3D &pose, Vector3 &minimum, Vector3 &maximum,
                                             i32 node, bool applyNodeTransform) const
    {
        auto exact = [&] { return GetPoseBounds(pose, minimum, maximum, node, applyNodeTransform); };
        if (m_jointBounds.empty())
            m_jointBounds.resize(m_primitives.size());

        bool found = false;
        for (size_t i = 0; i < m_primitives.size(); ++i)
        {
            const auto &part = m_primitives[i];
            if (!PrimitiveMatchesNodeFilter(part, node)) continue;
            if (!part.hasSkinning || part.skinIndex < 0 ||
                size_t(part.skinIndex) >= pose.skinMatricesScratch.size() ||
                part.skinVertices.size() != part.bindVertices.size()) return exact();
            const auto &palette = pose.skinMatricesScratch[part.skinIndex];
            const float reach = ShapeReach(pose, part);
            auto &boxes = m_jointBounds[i];
            if (boxes.empty())
            {
                std::vector<JointBounds> pending(palette.size());
                for (size_t v = 0; v < part.skinVertices.size(); ++v)
                {
                    const auto &skin = part.skinVertices[v];
                    const auto &point = part.bindVertices[v].position;
                    float sum = 0;
                    for (int k = 0; k < 4; ++k)
                    {
                        const float weight = skin.weights[k];
                        if (weight == 0) continue;
                        const float joint = skin.joints[k];
                        if (!(weight > 0 && joint >= 0 && joint < palette.size())) return exact();
                        auto &box = pending[size_t(joint)];
                        box.low = box.used ? glm::min(box.low, point) : point;
                        box.high = box.used ? glm::max(box.high, point) : point;
                        box.used = true;
                        sum += weight;
                    }
                    if (!std::isfinite(sum) || sum <= 1e-6f) return exact();
                }
                boxes = std::move(pending);
            }
            if (boxes.size() != palette.size()) return exact();
            for (size_t j = 0; j < boxes.size(); ++j)
            {
                const auto &box = boxes[j];
                if (!box.used) continue;
                const auto &matrix = palette[j];
                const Vector3 center(matrix * Vector4((box.low + box.high) * .5f, 1));
                const Vector3 half = (box.high - box.low) * .5f + Vector3(reach);
                const Vector3 extent = glm::abs(Vector3(matrix[0])) * half.x +
                                       glm::abs(Vector3(matrix[1])) * half.y +
                                       glm::abs(Vector3(matrix[2])) * half.z;
                if (!std::isfinite(glm::dot(center, center) + glm::dot(extent, extent))) return false;
                minimum = found ? glm::min(minimum, center - extent) : center - extent;
                maximum = found ? glm::max(maximum, center + extent) : center + extent;
                found = true;
            }
        }
        if (!found) return false;
        minimum -= Vector3(.011f);
        maximum += Vector3(.011f);
        return true;
    }

    bool ModelAsset::GetPoseBounds(const Pose3D &_pose, Vector3 &_min, Vector3 &_max, i32 _nodeIndex, bool _applyNodeTransform) const
    {
        EnsureCpuSkinning(_pose);
        if (_pose.boundsRevision != _pose.skinRevision)
        {
            _pose.boundsCache.clear();
            _pose.boundsRevision = _pose.skinRevision;
        }
        const auto key = std::make_pair(_nodeIndex, _applyNodeTransform);
        if (auto found = _pose.boundsCache.find(key); found != _pose.boundsCache.end())
        {
            _min = found->second.first; _max = found->second.second;
            return true;
        }
        Vector3 low(std::numeric_limits<float>::max()), high(std::numeric_limits<float>::lowest());
        bool hasBounds = false;
        for (size_t index = 0; index < m_primitives.size(); ++index)
        {
            const auto &primitive = m_primitives[index];
            if (!PrimitiveMatchesNodeFilter(primitive, _nodeIndex)) continue;
            const bool skinned = primitive.hasSkinning && index < _pose.skinnedVertices.size() &&
                _pose.skinnedVertices[index].size() == primitive.bindVertices.size();
            Matrix4 matrix(1);
            if (!skinned && (_nodeIndex < 0 || _applyNodeTransform) && primitive.nodeIndex >= 0)
            {
                if (primitive.nodeIndex >= int(_pose.globalNodeMatrices.size())) return false;
                matrix = _pose.globalNodeMatrices[primitive.nodeIndex];
            }
            const bool shaped = primitive.shapes && index < _pose.skinnedVertices.size() &&
                _pose.skinnedVertices[index].size() == primitive.bindVertices.size();
            for (const auto &vertex : skinned || shaped ? _pose.skinnedVertices[index] : primitive.bindVertices)
            {
                const Vector3 point(matrix * Vector4(vertex.position, 1));
                if (!std::isfinite(point.x) || !std::isfinite(point.y) || !std::isfinite(point.z)) return false;
                low = glm::min(low, point); high = glm::max(high, point); hasBounds = true;
            }
        }
        if (!hasBounds) return false;
        _min = low - Vector3(.01f); _max = high + Vector3(.01f);
        _pose.boundsCache[key] = {_min, _max};
        return true;
    }

    bool ModelAsset::HasDeformingGeometry() const
    {
        return !m_animations.empty() || std::any_of(m_primitives.begin(),m_primitives.end(),[](const auto& p){return p.hasSkinning || p.dynamicVertices || p.shapes;});
    }

    bool SpriteAnimationAsset::Load(std::string _path)
    {
        return true;
    }

    bool SpriteAnimationAsset::Free()
    {
        return true;
    }

    namespace
    {
        const char *AnimationValueTypeToString(AnimationValueType _type)
        {
            switch (_type)
            {
                case AnimationValueType::FLOAT: return "float";
                case AnimationValueType::INT: return "int";
                case AnimationValueType::BOOL: return "bool";
                case AnimationValueType::VEC2: return "vec2";
                case AnimationValueType::VEC3: return "vec3";
                case AnimationValueType::VEC4: return "vec4";
                default: return "none";
            }
        }

        AnimationValueType AnimationValueTypeFromString(const std::string &_type)
        {
            if (_type == "float") return AnimationValueType::FLOAT;
            if (_type == "int" || _type == "integer") return AnimationValueType::INT;
            if (_type == "bool" || _type == "boolean") return AnimationValueType::BOOL;
            if (_type == "vec2" || _type == "vector2") return AnimationValueType::VEC2;
            if (_type == "vec3" || _type == "vector3") return AnimationValueType::VEC3;
            if (_type == "vec4" || _type == "vector4" || _type == "color") return AnimationValueType::VEC4;
            return AnimationValueType::NONE;
        }

        const char *AnimationInterpolationToString(AnimationInterpolation _interpolation)
        {
            switch (_interpolation)
            {
                case AnimationInterpolation::STEP: return "step";
                case AnimationInterpolation::LINEAR:
                default:
                    return "linear";
            }
        }

        AnimationInterpolation AnimationInterpolationFromString(const std::string &_value)
        {
            return _value == "step" ? AnimationInterpolation::STEP : AnimationInterpolation::LINEAR;
        }

        const char *AnimatorParameterTypeToString(AnimatorParameterType _type)
        {
            switch (_type)
            {
                case AnimatorParameterType::INT: return "int";
                case AnimatorParameterType::BOOL: return "bool";
                case AnimatorParameterType::TRIGGER: return "trigger";
                case AnimatorParameterType::FLOAT:
                default:
                    return "float";
            }
        }

        AnimatorParameterType AnimatorParameterTypeFromString(const std::string &_type)
        {
            if (_type == "int" || _type == "integer") return AnimatorParameterType::INT;
            if (_type == "bool" || _type == "boolean") return AnimatorParameterType::BOOL;
            if (_type == "trigger") return AnimatorParameterType::TRIGGER;
            return AnimatorParameterType::FLOAT;
        }

        AnimationValueType AnimatorParameterValueType(AnimatorParameterType _type)
        {
            switch (_type)
            {
                case AnimatorParameterType::INT: return AnimationValueType::INT;
                case AnimatorParameterType::BOOL:
                case AnimatorParameterType::TRIGGER:
                    return AnimationValueType::BOOL;
                case AnimatorParameterType::FLOAT:
                default:
                    return AnimationValueType::FLOAT;
            }
        }

        const char *AnimatorConditionModeToString(AnimatorConditionMode _mode)
        {
            switch (_mode)
            {
                case AnimatorConditionMode::LESS: return "less";
                case AnimatorConditionMode::EQUAL: return "equal";
                case AnimatorConditionMode::NOT_EQUAL: return "not_equal";
                case AnimatorConditionMode::IF_TRUE: return "if_true";
                case AnimatorConditionMode::IF_FALSE: return "if_false";
                case AnimatorConditionMode::TRIGGERED: return "triggered";
                case AnimatorConditionMode::GREATER:
                default:
                    return "greater";
            }
        }

        AnimatorConditionMode AnimatorConditionModeFromString(const std::string &_mode)
        {
            if (_mode == "less") return AnimatorConditionMode::LESS;
            if (_mode == "equal") return AnimatorConditionMode::EQUAL;
            if (_mode == "not_equal") return AnimatorConditionMode::NOT_EQUAL;
            if (_mode == "if_true") return AnimatorConditionMode::IF_TRUE;
            if (_mode == "if_false") return AnimatorConditionMode::IF_FALSE;
            if (_mode == "triggered") return AnimatorConditionMode::TRIGGERED;
            return AnimatorConditionMode::GREATER;
        }

        YAML::Node EncodeAnimationValue(const AnimationValue &_value)
        {
            switch (_value.type)
            {
                case AnimationValueType::FLOAT: return YAML::Node(_value.AsFloat());
                case AnimationValueType::INT: return YAML::Node(_value.AsInt());
                case AnimationValueType::BOOL: return YAML::Node(_value.AsBool());
                case AnimationValueType::VEC2: return YAML::Node(_value.AsVec2());
                case AnimationValueType::VEC3: return YAML::Node(_value.AsVec3());
                case AnimationValueType::VEC4: return YAML::Node(_value.AsVec4());
                case AnimationValueType::NONE:
                default:
                    return YAML::Node();
            }
        }

        AnimationValue DecodeAnimationValue(AnimationValueType _type, const YAML::Node &_node)
        {
            switch (_type)
            {
                case AnimationValueType::FLOAT: return AnimationValue::Float(_node.as<float>(0.0f));
                case AnimationValueType::INT: return AnimationValue::Int(_node.as<int>(0));
                case AnimationValueType::BOOL: return AnimationValue::Bool(_node.as<bool>(false));
                case AnimationValueType::VEC2: return AnimationValue::Vec2(_node.as<Vector2>(Vector2(0.0f)));
                case AnimationValueType::VEC3: return AnimationValue::Vec3(_node.as<Vector3>(Vector3(0.0f)));
                case AnimationValueType::VEC4: return AnimationValue::Vec4(_node.as<Vector4>(Vector4(0.0f)));
                case AnimationValueType::NONE:
                default:
                    return {};
            }
        }
    }

    bool AnimationClipAsset::Load(std::string _path)
    {
        Free();

        YAML::Node root;
        try
        {
            root = YAML::LoadFile(_path);
        }
        catch (const YAML::Exception &)
        {
            return false;
        }

        m_path = _path;
        length = root["length"].as<float>(1.0f);
        tracks.clear();
        events.clear();

        if (YAML::Node tracksNode = root["tracks"]; tracksNode && tracksNode.IsSequence())
        {
            for (const YAML::Node &trackNode : tracksNode)
            {
                AnimationTrack track = {};
                track.path = trackNode["path"].as<std::string>("");
                track.component = trackNode["component"].as<std::string>("");
                track.property = trackNode["property"].as<std::string>("");
                track.type = AnimationValueTypeFromString(trackNode["type"].as<std::string>("none"));
                track.interpolation = AnimationInterpolationFromString(trackNode["interpolation"].as<std::string>("linear"));

                if (YAML::Node keysNode = trackNode["keys"]; keysNode && keysNode.IsSequence())
                {
                    for (const YAML::Node &keyNode : keysNode)
                    {
                        AnimationKeyframe keyframe = {};
                        keyframe.time = keyNode["time"].as<float>(0.0f);
                        keyframe.value = DecodeAnimationValue(track.type, keyNode["value"]);
                        track.keys.push_back(keyframe);
                    }
                }

                std::sort(track.keys.begin(), track.keys.end(), [](const AnimationKeyframe &_left, const AnimationKeyframe &_right)
                {
                    return _left.time < _right.time;
                });

                tracks.push_back(track);
            }
        }

        if (YAML::Node eventsNode = root["events"]; eventsNode && eventsNode.IsSequence())
        {
            for (const YAML::Node &eventNode : eventsNode)
            {
                AnimationEvent event = {};
                event.time = eventNode["time"].as<float>(0.0f);
                event.path = eventNode["path"].as<std::string>("");
                event.script = eventNode["script"].as<std::string>("");
                event.name = eventNode["name"].as<std::string>("");
                event.stringPayload = eventNode["stringPayload"].as<std::string>("");
                event.floatPayload = eventNode["floatPayload"].as<float>(0.0f);
                event.intPayload = eventNode["intPayload"].as<int>(0);
                events.push_back(event);
            }
        }

        std::sort(events.begin(), events.end(), [](const AnimationEvent &_left, const AnimationEvent &_right)
        {
            return _left.time < _right.time;
        });

        return true;
    }

    bool AnimationClipAsset::Free()
    {
        m_path.clear();
        length = 1.0f;
        tracks.clear();
        events.clear();
        return true;
    }

    bool AnimationClipAsset::Save(const std::string &_path) const
    {
        const std::string targetPath = _path.empty() ? m_path : _path;
        if (targetPath.empty())
            return false;

        YAML::Node root(YAML::NodeType::Map);
        root["length"] = length;

        YAML::Node tracksNode(YAML::NodeType::Sequence);
        for (const AnimationTrack &track : tracks)
        {
            YAML::Node trackNode(YAML::NodeType::Map);
            trackNode["path"] = track.path;
            trackNode["component"] = track.component;
            trackNode["property"] = track.property;
            trackNode["type"] = AnimationValueTypeToString(track.type);
            trackNode["interpolation"] = AnimationInterpolationToString(track.interpolation);

            YAML::Node keysNode(YAML::NodeType::Sequence);
            for (const AnimationKeyframe &key : track.keys)
            {
                YAML::Node keyNode(YAML::NodeType::Map);
                keyNode["time"] = key.time;
                keyNode["value"] = EncodeAnimationValue(key.value);
                keysNode.push_back(keyNode);
            }

            trackNode["keys"] = keysNode;
            tracksNode.push_back(trackNode);
        }

        root["tracks"] = tracksNode;

        YAML::Node eventsNode(YAML::NodeType::Sequence);
        for (const AnimationEvent &event : events)
        {
            YAML::Node eventNode(YAML::NodeType::Map);
            eventNode["time"] = event.time;
            eventNode["path"] = event.path;
            eventNode["script"] = event.script;
            eventNode["name"] = event.name;
            eventNode["stringPayload"] = event.stringPayload;
            eventNode["floatPayload"] = event.floatPayload;
            eventNode["intPayload"] = event.intPayload;
            eventsNode.push_back(eventNode);
        }

        root["events"] = eventsNode;

        std::ofstream out(targetPath);
        if (!out.is_open())
            return false;

        out << root;
        return true;
    }

    namespace
    {
        AnimatorState DecodeAnimatorStateNode(
            const YAML::Node& _stateNode,
            const std::vector<AnimatorParameterDefinition>& _parameters)
        {
            AnimatorState state = {};
            state.name = _stateNode["name"].as<std::string>(state.name);
            state.parentMachine = _stateNode["parentMachine"].as<std::string>("");
            state.isMachine = _stateNode["isMachine"].as<bool>(false);
            state.childEntry = _stateNode["childEntry"].as<std::string>("");
            state.blendParameterY = _stateNode["blendParameterY"].as<std::string>("");
            state.blendParameter = _stateNode["blendParameter"].as<std::string>("");
            if (auto motions = _stateNode["motions"]; motions && motions.IsSequence())
                for (auto motion : motions)
                    state.motions.push_back({motion["threshold"].as<float>(0), motion["animationIndex"].as<i32>(0),
                        motion["modelPath"].as<std::string>(""), motion["thresholdY"].as<float>(0)});
            state.clip = _stateNode["clip"].as<AnimationClipAssetHandle>(state.clip);
            state.modelPath = _stateNode["modelPath"].as<std::string>("");
            state.modelAnimationIndex = _stateNode["modelAnimationIndex"].as<i32>(0);
            state.loop = _stateNode["loop"].as<bool>(true);
            state.speed = _stateNode["speed"].as<float>(1.0f);
            state.speedParameter = _stateNode["speedParameter"].as<std::string>("");
            state.rootMotionMask = _stateNode["rootMotionMask"].as<Vector3>(Vector3(0.0f));
            if (YAML::Node position = _stateNode["editorPosition"])
                state.editorPosition = position.as<Vector2>(state.editorPosition);

            if (YAML::Node transitions = _stateNode["transitions"];
                transitions && transitions.IsSequence())
            {
                for (const YAML::Node& transitionNode : transitions)
                {
                    AnimatorTransition transition = {};
                    transition.toState = transitionNode["toState"].as<std::string>("");
                    transition.hasExitTime = transitionNode["hasExitTime"].as<bool>(false);
                    transition.exitTimeNormalized = transitionNode["exitTimeNormalized"].as<float>(1.0f);
                    transition.duration = std::max(transitionNode["duration"].as<float>(0.15f), 0.0f);
                    transition.preserveNormalizedTime = transitionNode["preserveNormalizedTime"].as<bool>(false);
                    if (YAML::Node conditions = transitionNode["conditions"];
                        conditions && conditions.IsSequence())
                    {
                        for (const YAML::Node& conditionNode : conditions)
                        {
                            AnimatorTransitionCondition condition = {};
                            condition.parameter = conditionNode["parameter"].as<std::string>("");
                            condition.mode = AnimatorConditionModeFromString(conditionNode["mode"].as<std::string>("greater"));
                            AnimatorParameterType type = AnimatorParameterType::FLOAT;
                            for (const AnimatorParameterDefinition& parameter : _parameters)
                                if (parameter.name == condition.parameter) { type = parameter.type; break; }
                            condition.value = DecodeAnimationValue(
                                AnimatorParameterValueType(type), conditionNode["value"]);
                            transition.conditions.push_back(condition);
                        }
                    }
                    state.transitions.push_back(transition);
                }
            }
            return state;
        }

        YAML::Node EncodeAnimatorStateNode(const AnimatorState& _state)
        {
            YAML::Node node(YAML::NodeType::Map);
            node["name"] = _state.name;
            if (!_state.parentMachine.empty()) node["parentMachine"] = _state.parentMachine;
            if (_state.isMachine) node["isMachine"] = true;
            if (!_state.childEntry.empty()) node["childEntry"] = _state.childEntry;
            if (!_state.blendParameterY.empty()) node["blendParameterY"] = _state.blendParameterY;
            if (!_state.blendParameter.empty()) node["blendParameter"] = _state.blendParameter;
            for (auto motion : _state.motions)
            {
                YAML::Node child;
                child["threshold"] = motion.threshold;
                child["animationIndex"] = motion.animationIndex;
                if (!motion.modelPath.empty()) child["modelPath"] = motion.modelPath;
                if (motion.thresholdY != 0) child["thresholdY"] = motion.thresholdY;
                node["motions"].push_back(child);
            }
            node["clip"] = _state.clip;
            if (!_state.modelPath.empty()) node["modelPath"] = _state.modelPath;
            node["modelAnimationIndex"] = _state.modelAnimationIndex;
            node["loop"] = _state.loop;
            node["speed"] = _state.speed;
            if (!_state.speedParameter.empty()) node["speedParameter"] = _state.speedParameter;
            node["rootMotionMask"] = _state.rootMotionMask;
            node["editorPosition"] = _state.editorPosition;
            YAML::Node transitions(YAML::NodeType::Sequence);
            for (const AnimatorTransition& transition : _state.transitions)
            {
                YAML::Node transitionNode(YAML::NodeType::Map);
                transitionNode["toState"] = transition.toState;
                transitionNode["hasExitTime"] = transition.hasExitTime;
                transitionNode["exitTimeNormalized"] = transition.exitTimeNormalized;
                transitionNode["duration"] = transition.duration;
                transitionNode["preserveNormalizedTime"] = transition.preserveNormalizedTime;
                YAML::Node conditions(YAML::NodeType::Sequence);
                for (const AnimatorTransitionCondition& condition : transition.conditions)
                {
                    YAML::Node conditionNode(YAML::NodeType::Map);
                    conditionNode["parameter"] = condition.parameter;
                    conditionNode["mode"] = AnimatorConditionModeToString(condition.mode);
                    conditionNode["value"] = EncodeAnimationValue(condition.value);
                    conditions.push_back(conditionNode);
                }
                transitionNode["conditions"] = conditions;
                transitions.push_back(transitionNode);
            }
            node["transitions"] = transitions;
            return node;
        }
    }

    bool AnimatorControllerAsset::Load(std::string _path)
    {
        Free();

        YAML::Node root;
        try
        {
            root = YAML::LoadFile(_path);
        }
        catch (const YAML::Exception &)
        {
            return false;
        }

        if (auto profiles=root["rigProfiles"]; profiles && profiles.IsSequence())
            for (auto node:profiles)
            {
                AnimatorRigProfile profile;
                profile.targetPath=node["target"].as<std::string>("");
                profile.sourcePath=node["source"].as<std::string>("");
                if (auto pairs=node["overrides"]; pairs && pairs.IsMap())
                    for (auto pair:pairs)
                        profile.overrides[pair.first.as<std::string>("")]=pair.second.as<std::string>("");
                if (!profile.targetPath.empty() && !profile.sourcePath.empty())
                    rigProfiles.push_back(std::move(profile));
            }
        if (auto settings=root["footContacts"]; settings && settings.IsMap())
            for (auto entry:settings)
            {
                auto &config=contacts[entry.first.as<std::string>("")];
                auto node=entry.second;
                config.enabled=node["enabled"].as<bool>(true);
                config.strength=std::clamp(node["strength"].as<float>(1),0.f,1.f);
                config.groundOffset=node["groundOffset"].as<float>(0);
                if (auto feet=node["feet"]; feet && feet.IsMap())
                    for (auto foot:feet)
                        config.feet[foot.first.as<std::string>("")]=foot.second.as<bool>(false);
            }
        m_path = _path;
        entryState = root["entryState"].as<std::string>("");
        parameters.clear();
        states.clear();
        layers.clear();

        if (YAML::Node parametersNode = root["parameters"]; parametersNode && parametersNode.IsSequence())
        {
            for (const YAML::Node &parameterNode : parametersNode)
            {
                AnimatorParameterDefinition parameter = {};
                parameter.name = parameterNode["name"].as<std::string>("");
                parameter.type = AnimatorParameterTypeFromString(parameterNode["type"].as<std::string>("float"));
                parameter.defaultValue = DecodeAnimationValue(
                    AnimatorParameterValueType(parameter.type),
                    parameterNode["defaultValue"]);
                parameters.push_back(parameter);
            }
        }

        if (YAML::Node statesNode = root["states"]; statesNode && statesNode.IsSequence())
        {
            for (const YAML::Node &stateNode : statesNode)
                states.push_back(DecodeAnimatorStateNode(stateNode, parameters));
        }

        if (YAML::Node layersNode = root["layers"]; layersNode && layersNode.IsSequence())
        {
            for (const YAML::Node& layerNode : layersNode)
            {
                AnimatorLayer layer = {};
                layer.name = layerNode["name"].as<std::string>(layer.name);
                layer.blendMode = layerNode["blendMode"].as<std::string>("override") == "additive"
                    ? AnimatorLayerBlendMode::ADDITIVE : AnimatorLayerBlendMode::OVERRIDE;
                layer.weight = glm::clamp(layerNode["weight"].as<float>(1.0f), 0.0f, 1.0f);
                layer.weightParameter = layerNode["weightParameter"].as<std::string>("");
                layer.entryState = layerNode["entryState"].as<std::string>("");
                if (YAML::Node mask = layerNode["maskRoots"]; mask && mask.IsSequence())
                    for (const YAML::Node& rootNode : mask)
                        layer.maskRoots.push_back(rootNode.as<std::string>(""));
                if (YAML::Node mask = layerNode["maskBones"]; mask && mask.IsSequence())
                    for (const YAML::Node& boneNode : mask)
                        layer.maskBones.push_back(boneNode.as<std::string>(""));
                if (YAML::Node weights = layerNode["maskWeights"]; weights && weights.IsSequence())
                {
                    for (const YAML::Node& weightNode : weights)
                    {
                        AnimatorMaskBoneWeight weightedBone = {};
                        weightedBone.boneName = weightNode["bone"].as<std::string>("");
                        weightedBone.weight = glm::clamp(weightNode["weight"].as<float>(1.0f), 0.0f, 1.0f);
                        if (!weightedBone.boneName.empty()) layer.maskWeights.push_back(weightedBone);
                    }
                }
                if (YAML::Node layerStates = layerNode["states"]; layerStates && layerStates.IsSequence())
                    for (const YAML::Node& stateNode : layerStates)
                        layer.states.push_back(DecodeAnimatorStateNode(stateNode, parameters));
                if (layer.entryState.empty() && !layer.states.empty()) layer.entryState = layer.states.front().name;
                layers.push_back(layer);
            }
        }

        if (entryState.empty() && !states.empty())
            entryState = states.front().name;

        return true;
    }

    bool AnimatorControllerAsset::Free()
    {
        m_path.clear();
        entryState.clear();
        rigProfiles.clear();
        contacts.clear();
        parameters.clear();
        states.clear();
        layers.clear();
        return true;
    }

    bool AnimatorControllerAsset::Save(const std::string &_path) const
    {
        const std::string targetPath = _path.empty() ? m_path : _path;
        if (targetPath.empty())
            return false;

        YAML::Node root(YAML::NodeType::Map);
        root["entryState"] = entryState;
        for (const auto &profile:rigProfiles)
        {
            if (profile.overrides.empty()) continue;
            YAML::Node node;
            node["target"]=profile.targetPath;
            node["source"]=profile.sourcePath;
            for (const auto &[target,source]:profile.overrides) node["overrides"][target]=source;
            root["rigProfiles"].push_back(node);
        }
        for (const auto &[path,config]:contacts)
        {
            if (config==AnimatorContactSettings{}) continue;
            auto node=root["footContacts"][path];
            node["enabled"]=config.enabled;
            node["strength"]=config.strength;
            node["groundOffset"]=config.groundOffset;
            for (const auto &[name,enabled]:config.feet) node["feet"][name]=enabled;
        }

        YAML::Node parametersNode(YAML::NodeType::Sequence);
        for (const AnimatorParameterDefinition &parameter : parameters)
        {
            YAML::Node parameterNode(YAML::NodeType::Map);
            parameterNode["name"] = parameter.name;
            parameterNode["type"] = AnimatorParameterTypeToString(parameter.type);
            parameterNode["defaultValue"] = EncodeAnimationValue(parameter.defaultValue);
            parametersNode.push_back(parameterNode);
        }
        root["parameters"] = parametersNode;

        YAML::Node statesNode(YAML::NodeType::Sequence);
        for (const AnimatorState &state : states)
            statesNode.push_back(EncodeAnimatorStateNode(state));

        root["states"] = statesNode;

        YAML::Node layersNode(YAML::NodeType::Sequence);
        for (const AnimatorLayer& layer : layers)
        {
            YAML::Node layerNode(YAML::NodeType::Map);
            layerNode["name"] = layer.name;
            layerNode["blendMode"] = layer.blendMode == AnimatorLayerBlendMode::ADDITIVE ? "additive" : "override";
            layerNode["weight"] = layer.weight;
            if (!layer.weightParameter.empty()) layerNode["weightParameter"] = layer.weightParameter;
            layerNode["entryState"] = layer.entryState;
            YAML::Node mask(YAML::NodeType::Sequence);
            for (const std::string& rootName : layer.maskRoots) mask.push_back(rootName);
            layerNode["maskRoots"] = mask;
            YAML::Node maskBones(YAML::NodeType::Sequence);
            for (const std::string& boneName : layer.maskBones) maskBones.push_back(boneName);
            layerNode["maskBones"] = maskBones;
            YAML::Node maskWeights(YAML::NodeType::Sequence);
            for (const AnimatorMaskBoneWeight& weightedBone : layer.maskWeights)
            {
                YAML::Node weightNode(YAML::NodeType::Map);
                weightNode["bone"] = weightedBone.boneName;
                weightNode["weight"] = glm::clamp(weightedBone.weight, 0.0f, 1.0f);
                maskWeights.push_back(weightNode);
            }
            layerNode["maskWeights"] = maskWeights;
            YAML::Node layerStates(YAML::NodeType::Sequence);
            for (const AnimatorState& state : layer.states) layerStates.push_back(EncodeAnimatorStateNode(state));
            layerNode["states"] = layerStates;
            layersNode.push_back(layerNode);
        }
        root["layers"] = layersNode;

        std::ofstream out(targetPath);
        if (!out.is_open())
            return false;

        out << root;
        return true;
    }

    bool RemoveAnimatorState(
        AnimatorControllerAsset& _controller,
        std::size_t _stateIndex)
    {
        if (_stateIndex >= _controller.states.size())
            return false;

        const std::string parent = _controller.states[_stateIndex].parentMachine;
        const std::string removedStateName =
            _controller.states[_stateIndex].name;
        _controller.states.erase(
            _controller.states.begin() +
            static_cast<std::ptrdiff_t>(_stateIndex));

        for (AnimatorState& state : _controller.states)
        {
            if (state.parentMachine == removedStateName) state.parentMachine = parent;
            if (state.childEntry == removedStateName) state.childEntry.clear();
            state.transitions.erase(
                std::remove_if(
                    state.transitions.begin(),
                    state.transitions.end(),
                    [&](const AnimatorTransition& _transition)
                    {
                        return _transition.toState == removedStateName;
                    }),
                state.transitions.end());
        }

        if (_controller.entryState == removedStateName)
        {
            _controller.entryState.clear();
            for (auto &state : _controller.states)
                if (state.parentMachine.empty()) { _controller.entryState = state.name; break; }
        }

        return true;
    }

    int TerrainAsset::GetSampleWidth() const
    {
        return std::max(2, static_cast<int>(std::round(std::max(size.x, cellSize) / std::max(cellSize, 0.01f))) + 1);
    }

    int TerrainAsset::GetSampleDepth() const
    {
        return std::max(2, static_cast<int>(std::round(std::max(size.y, cellSize) / std::max(cellSize, 0.01f))) + 1);
    }

    int TerrainAsset::GetHeightIndex(int _x, int _z) const
    {
        const int width = GetSampleWidth();
        const int depth = GetSampleDepth();
        _x = std::clamp(_x, 0, width - 1);
        _z = std::clamp(_z, 0, depth - 1);
        return _z * width + _x;
    }

    int TerrainAsset::GetSplatIndex(int _x, int _z) const
    {
        _x = std::clamp(_x, 0, std::max(0, m_splatmapWidth - 1));
        _z = std::clamp(_z, 0, std::max(0, m_splatmapHeight - 1));
        return (_z * m_splatmapWidth + _x) * 4;
    }

    void TerrainAsset::SetSplatmapSize(int _width, int _height)
    {
        m_splatmapWidth = std::max(2, _width);
        m_splatmapHeight = std::max(2, _height);
        MarkSplatmapDirty();
    }

    float TerrainAsset::GetHeight(int _x, int _z) const
    {
        const int index = GetHeightIndex(_x, _z);
        if (index < 0 || index >= static_cast<int>(heights.size()))
            return 0.0f;
        return heights[index];
    }

    void TerrainAsset::SetHeight(int _x, int _z, float _height)
    {
        const int index = GetHeightIndex(_x, _z);
        if (index < 0 || index >= static_cast<int>(heights.size()))
            return;
        heights[index] = _height;
        MarkHeightmapDirty();
    }

    Vector3 TerrainAsset::GetLocalPosition(int _x, int _z) const
    {
        const int width = GetSampleWidth();
        const int depth = GetSampleDepth();
        const float minX = -static_cast<float>(width - 1) * cellSize * 0.5f;
        const float minZ = -static_cast<float>(depth - 1) * cellSize * 0.5f;
        return Vector3(
            minX + static_cast<float>(_x) * cellSize,
            GetHeight(_x, _z),
            minZ + static_cast<float>(_z) * cellSize);
    }

    bool TerrainAsset::SampleHeightBilinear(float _localX, float _localZ, float &_height) const
    {
        const int width = GetSampleWidth();
        const int depth = GetSampleDepth();
        if (width < 2 || depth < 2)
            return false;

        const float minX = -static_cast<float>(width - 1) * cellSize * 0.5f;
        const float minZ = -static_cast<float>(depth - 1) * cellSize * 0.5f;
        const float gx = (_localX - minX) / cellSize;
        const float gz = (_localZ - minZ) / cellSize;
        if (gx < 0.0f || gz < 0.0f || gx > static_cast<float>(width - 1) || gz > static_cast<float>(depth - 1))
            return false;

        const int x0 = std::clamp(static_cast<int>(std::floor(gx)), 0, width - 1);
        const int z0 = std::clamp(static_cast<int>(std::floor(gz)), 0, depth - 1);
        const int x1 = std::min(x0 + 1, width - 1);
        const int z1 = std::min(z0 + 1, depth - 1);
        const float tx = std::clamp(gx - static_cast<float>(x0), 0.0f, 1.0f);
        const float tz = std::clamp(gz - static_cast<float>(z0), 0.0f, 1.0f);
        const float h00 = GetHeight(x0, z0);
        const float h10 = GetHeight(x1, z0);
        const float h01 = GetHeight(x0, z1);
        const float h11 = GetHeight(x1, z1);
        _height = glm::mix(glm::mix(h00, h10, tx), glm::mix(h01, h11, tx), tz);
        return true;
    }

    bool TerrainAsset::EnsureDefaults()
    {
        cellSize = std::max(cellSize, 0.01f);
        size.x = std::max(size.x, cellSize);
        size.y = std::max(size.y, cellSize);
        const int width = GetSampleWidth();
        const int depth = GetSampleDepth();
        const int sampleCount = width * depth;
        if (static_cast<int>(heights.size()) != sampleCount)
        {
            heights.assign(sampleCount, 0.0f);
            MarkHeightmapDirty();
        }

        m_splatmapWidth = std::max(2, m_splatmapWidth);
        m_splatmapHeight = std::max(2, m_splatmapHeight);
        const int splatBytes = m_splatmapWidth * m_splatmapHeight * 4;
        if (static_cast<int>(splatmap.size()) != splatBytes)
        {
            splatmap.assign(splatBytes, 0);
            for (int i = 0; i < splatBytes; i += 4)
                splatmap[i] = 255;
            MarkSplatmapDirty();
        }

        selectedTool = std::clamp(selectedTool, 0, 4);
        selectedLayer = std::clamp(selectedLayer, 0, MaxLayers - 1);
        brushRadius = std::max(0.05f, brushRadius);
        brushStrength = std::max(0.0f, brushStrength);
        return true;
    }

    GLTexture TerrainAsset::GetHeightmapTexture() const
    {
        const int width = GetSampleWidth();
        const int depth = GetSampleDepth();
        if (width < 2 || depth < 2 || heights.size() != size_t(width) * depth)
            return {};

        if (!m_heightmapDirty && m_heightmapTexture.width == width && m_heightmapTexture.height == depth)
            return m_heightmapTexture;

        GLint previous = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        if (!m_heightmapTexture.id)
            glGenTextures(1, &m_heightmapTexture.id);

        glBindTexture(GL_TEXTURE_2D, m_heightmapTexture.id);
        if (m_heightmapTexture.width != width || m_heightmapTexture.height != depth)
        {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, width, depth, 0, GL_RED, GL_FLOAT, heights.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            m_heightmapTexture.width = width;
            m_heightmapTexture.height = depth;
        }
        else
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, depth, GL_RED, GL_FLOAT, heights.data());

        glBindTexture(GL_TEXTURE_2D, previous);
        m_heightmapDirty = false;
        return m_heightmapTexture;
    }

    bool TerrainAsset::Free()
    {
        if (m_heightmapTexture.id)
            glDeleteTextures(1, &m_heightmapTexture.id);
        m_heightmapTexture = {};
        MarkHeightmapDirty();
        if (m_splatmapTexture.id != 0)
            glDeleteTextures(1, &m_splatmapTexture.id);
        m_splatmapTexture = {};
        MarkSplatmapDirty();
        return true;
    }

    #ifdef CANIS_WEBGPU_PREVIEW
    std::shared_ptr<WebGPU::MaterialImage> TerrainAsset::GetInspectionSplatmap() const
    {
        auto device = WebGPU::editorDevice();
        if (!device || m_splatmapWidth <= 0 || m_splatmapHeight <= 0 ||
            splatmap.size() != size_t(m_splatmapWidth) * m_splatmapHeight * 4) return {};
        if (m_inspectionSplatmap && m_inspectionSplatmap->device == device)
            return m_inspectionSplatmap;

        // All resident tiles share one weight map, including both editor cameras.
        WebGPU::ImageSettings settings;
        settings.u = settings.v = WebGPU::Address::Clamp;
        settings.filter = WebGPU::Filter::Bilinear;
        settings.mips = false;
        m_inspectionSplatmap = WebGPU::uploadMaterialImage(device, m_splatmapWidth,
                                                          m_splatmapHeight, splatmap.data(), settings);
        return m_inspectionSplatmap;
    }
#endif

    void TerrainAsset::MarkSplatmapDirty() const
    {
        m_inspectionSplatmap.reset();
        m_splatmapTextureDirty = true;
    }

    GLTexture TerrainAsset::GetSplatmapTexture() const
    {
        if (splatmap.empty() || m_splatmapWidth <= 0 || m_splatmapHeight <= 0)
            return {};

        if (m_splatmapTexture.id == 0)
        {
            glGenTextures(1, &m_splatmapTexture.id);
            m_splatmapTextureDirty = true;
        }

        if (m_splatmapTextureDirty ||
            m_splatmapTexture.width != m_splatmapWidth ||
            m_splatmapTexture.height != m_splatmapHeight)
        {
            glBindTexture(GL_TEXTURE_2D, m_splatmapTexture.id);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(
                GL_TEXTURE_2D,
                0,
                GL_RGBA,
                m_splatmapWidth,
                m_splatmapHeight,
                0,
                GL_RGBA,
                GL_UNSIGNED_BYTE,
                splatmap.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
            glBindTexture(GL_TEXTURE_2D, 0);

            m_splatmapTexture.width = m_splatmapWidth;
            m_splatmapTexture.height = m_splatmapHeight;
            m_splatmapTextureDirty = false;
        }

        return m_splatmapTexture;
    }

    bool TerrainAsset::Save(const std::string &_path) const
    {
        const std::string targetPath = _path.empty() ? m_path : _path;
        if (targetPath.empty())
            return false;

        YAML::Node root(YAML::NodeType::Map);
        root["version"] = version;
        root["size"] = size;
        root["cellSize"] = cellSize;
        root["selectedTool"] = selectedTool;
        root["selectedLayer"] = selectedLayer;
        root["brushRadius"] = brushRadius;
        root["brushStrength"] = brushStrength;
        root["flattenHeight"] = flattenHeight;
        root["splatmapWidth"] = m_splatmapWidth;
        root["splatmapHeight"] = m_splatmapHeight;
        root["splatWeightsEncoding"] = "base64";
        if (!splatmap.empty())
        {
            root["splatWeights"] = EncodeBase64(splatmap);
        }

        YAML::Node heightsNode(YAML::NodeType::Sequence);
        heightsNode.SetStyle(YAML::EmitterStyle::Flow);
        for (const float height : heights)
            heightsNode.push_back(height);
        root["heights"] = heightsNode;

        YAML::Node layersNode(YAML::NodeType::Sequence);
        for (int i = 0; i < MaxLayers; ++i)
        {
            YAML::Node layerNode(YAML::NodeType::Map);
            const UUID textureUUID = layers[i].textureUUID != UUID(0)
                ? layers[i].textureUUID
                : ResolveAssetRefUUID(layers[i].texturePath);
            if (textureUUID != UUID(0))
                layerNode["uuid"] = static_cast<uint64_t>(textureUUID);
            layersNode.push_back(layerNode);
        }
        root["layers"] = layersNode;

        YAML::Node materialNode(YAML::NodeType::Map);
        const UUID savedMaterialUUID = materialUUID != UUID(0)
            ? materialUUID
            : ResolveAssetRefUUID(materialPath);
        if (savedMaterialUUID != UUID(0))
            materialNode["uuid"] = static_cast<uint64_t>(savedMaterialUUID);
        root["material"] = materialNode;

        std::ofstream out(targetPath);
        if (!out.is_open())
            return false;

        out << root;
        out.close();
        return out.good();
    }

    bool TerrainAsset::Load(std::string _path)
    {
        m_path = _path;
        version = 1;
        size = Vector2(32.0f, 32.0f);
        cellSize = 0.5f;
        SetSplatmapSize(DefaultSplatmapResolution, DefaultSplatmapResolution);
        heights.clear();
        MarkHeightmapDirty();
        splatmap.clear();
        materialPath.clear();
        materialUUID = UUID(0);
        for (Layer &layer : layers)
            layer = Layer{};
        UUID legacySplatmapUUID = UUID(0);
        std::string legacySplatmapPath = "";

        if (FileExists(_path.c_str()))
        {
            YAML::Node root = YAML::LoadFile(_path);
            version = root["version"].as<int>(1);
            size = root["size"].as<Vector2>(Vector2(32.0f, 32.0f));
            cellSize = root["cellSize"].as<float>(0.5f);
            selectedTool = root["selectedTool"].as<int>(0);
            selectedLayer = root["selectedLayer"].as<int>(0);
            brushRadius = root["brushRadius"].as<float>(1.5f);
            brushStrength = root["brushStrength"].as<float>(0.35f);
            flattenHeight = root["flattenHeight"].as<float>(0.0f);
            SetSplatmapSize(
                root["splatmapWidth"].as<int>(DefaultSplatmapResolution),
                root["splatmapHeight"].as<int>(DefaultSplatmapResolution));

            if (YAML::Node heightsNode = root["heights"]; heightsNode && heightsNode.IsSequence())
            {
                heights.reserve(heightsNode.size());
                for (const YAML::Node &heightNode : heightsNode)
                    heights.push_back(heightNode.as<float>(0.0f));
            }

            if (YAML::Node splatWeightsNode = root["splatWeights"]; splatWeightsNode && splatWeightsNode.IsScalar())
            {
                const std::string encoding = root["splatWeightsEncoding"].as<std::string>("base64");
                if (encoding == "base64")
                {
                    const std::vector<unsigned char> decoded = DecodeBase64(splatWeightsNode.as<std::string>(""));
                    const size_t expectedSize = static_cast<size_t>(m_splatmapWidth) * static_cast<size_t>(m_splatmapHeight) * 4u;
                    if (decoded.size() == expectedSize)
                        splatmap.assign(decoded.begin(), decoded.end());
                }
            }

            if (YAML::Node layersNode = root["layers"]; layersNode && layersNode.IsSequence())
            {
                for (int i = 0; i < MaxLayers && i < static_cast<int>(layersNode.size()); ++i)
                {
                    YAML::Node layerNode = layersNode[i];
                    if (layerNode.IsMap())
                    {
                        layers[i].textureUUID = layerNode["uuid"].as<uint64_t>(0);
                        layers[i].texturePath = layerNode["path"].as<std::string>("");
                    }
                    else if (layerNode.IsScalar())
                    {
                        layers[i].texturePath = layerNode.as<std::string>("");
                    }

                    if (layers[i].textureUUID != UUID(0))
                    {
                        const std::string resolvedPath = ResolveAssetRefPath(layers[i].textureUUID);
                        if (!resolvedPath.empty())
                            layers[i].texturePath = resolvedPath;
                    }
                    else
                    {
                        layers[i].textureUUID = ResolveAssetRefUUID(layers[i].texturePath);
                    }
                }
            }

            if (YAML::Node splatNode = root["splatmap"])
            {
                if (splatNode.IsMap())
                {
                    legacySplatmapUUID = splatNode["uuid"].as<uint64_t>(0);
                    legacySplatmapPath = splatNode["path"].as<std::string>("");
                }
                else if (splatNode.IsScalar())
                {
                    legacySplatmapPath = splatNode.as<std::string>("");
                }
            }

            if (YAML::Node materialNode = root["material"])
            {
                if (materialNode.IsMap())
                {
                    materialUUID = materialNode["uuid"].as<uint64_t>(0);
                    materialPath = materialNode["path"].as<std::string>("");
                }
                else if (materialNode.IsScalar())
                {
                    materialPath = materialNode.as<std::string>("");
                }
            }
        }

        if (legacySplatmapPath.empty() && legacySplatmapUUID != UUID(0))
        {
            std::string resolvedPath = AssetManager::GetPath(legacySplatmapUUID);
            if (resolvedPath != "Path was not found in AssetLibrary")
                legacySplatmapPath = resolvedPath;
        }

        if (materialUUID != UUID(0))
        {
            const std::string resolvedPath = ResolveAssetRefPath(materialUUID);
            if (!resolvedPath.empty())
                materialPath = resolvedPath;
        }
        else
        {
            materialUUID = ResolveAssetRefUUID(materialPath);
        }

        const bool hasBakedSplatmap = static_cast<int>(splatmap.size()) == (m_splatmapWidth * m_splatmapHeight * 4);
        EnsureDefaults();
        if (hasBakedSplatmap)
        {
            MarkSplatmapDirty();
            return true;
        }

        if (!legacySplatmapPath.empty() && FileExists(legacySplatmapPath.c_str()))
        {
            int imageWidth = 0;
            int imageHeight = 0;
            int channels = 0;
            unsigned char *pixels = stbi_load(legacySplatmapPath.c_str(), &imageWidth, &imageHeight, &channels, 4);
            if (pixels != nullptr && imageWidth == m_splatmapWidth && imageHeight == m_splatmapHeight)
            {
                splatmap.assign(pixels, pixels + (imageWidth * imageHeight * 4));
                MarkSplatmapDirty();
            }
            else if (pixels != nullptr && imageWidth > 0 && imageHeight > 0)
            {
                const int targetBytes = m_splatmapWidth * m_splatmapHeight * 4;
                splatmap.assign(targetBytes, 0);
                for (int z = 0; z < m_splatmapHeight; ++z)
                {
                    const int sourceZ = std::clamp(
                        static_cast<int>(std::round((static_cast<float>(z) / static_cast<float>(std::max(1, m_splatmapHeight - 1))) * static_cast<float>(imageHeight - 1))),
                        0,
                        imageHeight - 1);
                    for (int x = 0; x < m_splatmapWidth; ++x)
                    {
                        const int sourceX = std::clamp(
                            static_cast<int>(std::round((static_cast<float>(x) / static_cast<float>(std::max(1, m_splatmapWidth - 1))) * static_cast<float>(imageWidth - 1))),
                            0,
                            imageWidth - 1);
                        const int sourceIndex = (sourceZ * imageWidth + sourceX) * 4;
                        const int targetIndex = (z * m_splatmapWidth + x) * 4;
                        splatmap[targetIndex + 0] = pixels[sourceIndex + 0];
                        splatmap[targetIndex + 1] = pixels[sourceIndex + 1];
                        splatmap[targetIndex + 2] = pixels[sourceIndex + 2];
                        splatmap[targetIndex + 3] = pixels[sourceIndex + 3];
                    }
                }
                MarkSplatmapDirty();
            }
            if (pixels != nullptr)
                stbi_image_free(pixels);
        }
        return true;
    }

    int MaterialFields::Use(Shader &_shader, int _firstTextureUnit) const
    {
        for (const IntUniformData &uniform : m_intUniformData)
            _shader.SetInt(uniform.name, uniform.value);

        for (const FloatUniformData &uniform : m_floatUniformData)
            _shader.SetFloat(uniform.name, uniform.value);

        for (const Vec2UniformData &uniform : m_vec2UniformData)
            _shader.SetVec2(uniform.name, uniform.value);

        for (const Vec3UniformData &uniform : m_vec3UniformData)
            _shader.SetVec3(uniform.name, uniform.value);

        for (const Vec4UniformData &uniform : m_vec4UniformData)
            _shader.SetVec4(uniform.name, uniform.value);

        for (const ColorUniformData &uniform : m_colorUniformData)
            _shader.SetVec4(uniform.name, uniform.value);

        int textureUnit = std::max(_firstTextureUnit, 0);
        for (const TextureUniformData &uniform : m_textureUniformData)
        {
            _shader.SetInt(uniform.name, textureUnit);

            GLuint glTexture = 0;
            if (uniform.textureId >= 0)
            {
                if (TextureAsset *textureAsset = AssetManager::GetTexture(uniform.textureId))
                    glTexture = textureAsset->GetGLTexture().id;
            }

            glActiveTexture(GL_TEXTURE0 + textureUnit);
            glBindTexture(GL_TEXTURE_2D, glTexture);
            textureUnit++;
        }

        glActiveTexture(GL_TEXTURE0);
        return textureUnit;
    }

    void MaterialFields::SetInt(const std::string &_name, int _value)
    {
        for (IntUniformData &uniform : m_intUniformData)
        {
            if (uniform.name == _name)
            {
                uniform.value = _value;
                RemoveFloat(_name);
                RemoveVec2(_name);
                RemoveVec3(_name);
                RemoveVec4(_name);
                RemoveColor(_name);
                RemoveTexture(_name);
                return;
            }
        }

        RemoveFloat(_name);
        RemoveVec2(_name);
        RemoveVec3(_name);
        RemoveVec4(_name);
        RemoveColor(_name);
        RemoveTexture(_name);
        m_intUniformData.push_back(IntUniformData{.name = _name, .value = _value});
    }

    bool MaterialFields::TryGetInt(const std::string &_name, int &_outValue) const
    {
        for (const IntUniformData &uniform : m_intUniformData)
        {
            if (uniform.name == _name)
            {
                _outValue = uniform.value;
                return true;
            }
        }

        return false;
    }

    void MaterialFields::RemoveInt(const std::string &_name)
    {
        m_intUniformData.erase(
            std::remove_if(
                m_intUniformData.begin(),
                m_intUniformData.end(),
                [&](const IntUniformData &_uniform)
                {
                    return _uniform.name == _name;
                }),
            m_intUniformData.end());
    }

    void MaterialFields::SetFloat(const std::string &_name, float _value)
    {
        for (FloatUniformData &uniform : m_floatUniformData)
        {
            if (uniform.name == _name)
            {
                uniform.value = _value;
                RemoveInt(_name);
                RemoveVec2(_name);
                RemoveVec3(_name);
                RemoveVec4(_name);
                RemoveColor(_name);
                RemoveTexture(_name);
                return;
            }
        }

        RemoveInt(_name);
        RemoveVec2(_name);
        RemoveVec3(_name);
        RemoveVec4(_name);
        RemoveColor(_name);
        RemoveTexture(_name);
        m_floatUniformData.push_back(FloatUniformData{.name = _name, .value = _value});
    }

    bool MaterialFields::TryGetFloat(const std::string &_name, float &_outValue) const
    {
        for (const FloatUniformData &uniform : m_floatUniformData)
        {
            if (uniform.name == _name)
            {
                _outValue = uniform.value;
                return true;
            }
        }

        return false;
    }

    void MaterialFields::RemoveFloat(const std::string &_name)
    {
        m_floatUniformData.erase(
            std::remove_if(
                m_floatUniformData.begin(),
                m_floatUniformData.end(),
                [&](const FloatUniformData &_uniform)
                {
                    return _uniform.name == _name;
                }),
            m_floatUniformData.end());
    }

    void MaterialFields::SetVec2(const std::string &_name, const Vector2 &_value)
    {
        for (Vec2UniformData &uniform : m_vec2UniformData)
        {
            if (uniform.name == _name)
            {
                uniform.value = _value;
                RemoveInt(_name);
                RemoveFloat(_name);
                RemoveVec3(_name);
                RemoveVec4(_name);
                RemoveColor(_name);
                RemoveTexture(_name);
                return;
            }
        }

        RemoveInt(_name);
        RemoveFloat(_name);
        RemoveVec3(_name);
        RemoveVec4(_name);
        RemoveColor(_name);
        RemoveTexture(_name);
        m_vec2UniformData.push_back(Vec2UniformData{.name = _name, .value = _value});
    }

    bool MaterialFields::TryGetVec2(const std::string &_name, Vector2 &_outValue) const
    {
        for (const Vec2UniformData &uniform : m_vec2UniformData)
        {
            if (uniform.name == _name)
            {
                _outValue = uniform.value;
                return true;
            }
        }

        return false;
    }

    void MaterialFields::RemoveVec2(const std::string &_name)
    {
        m_vec2UniformData.erase(
            std::remove_if(
                m_vec2UniformData.begin(),
                m_vec2UniformData.end(),
                [&](const Vec2UniformData &_uniform)
                {
                    return _uniform.name == _name;
                }),
            m_vec2UniformData.end());
    }

    void MaterialFields::SetVec3(const std::string &_name, const Vector3 &_value)
    {
        for (Vec3UniformData &uniform : m_vec3UniformData)
        {
            if (uniform.name == _name)
            {
                uniform.value = _value;
                RemoveInt(_name);
                RemoveFloat(_name);
                RemoveVec2(_name);
                RemoveVec4(_name);
                RemoveColor(_name);
                RemoveTexture(_name);
                return;
            }
        }

        RemoveInt(_name);
        RemoveFloat(_name);
        RemoveVec2(_name);
        RemoveVec4(_name);
        RemoveColor(_name);
        RemoveTexture(_name);
        m_vec3UniformData.push_back(Vec3UniformData{.name = _name, .value = _value});
    }

    bool MaterialFields::TryGetVec3(const std::string &_name, Vector3 &_outValue) const
    {
        for (const Vec3UniformData &uniform : m_vec3UniformData)
        {
            if (uniform.name == _name)
            {
                _outValue = uniform.value;
                return true;
            }
        }

        return false;
    }

    void MaterialFields::RemoveVec3(const std::string &_name)
    {
        m_vec3UniformData.erase(
            std::remove_if(
                m_vec3UniformData.begin(),
                m_vec3UniformData.end(),
                [&](const Vec3UniformData &_uniform)
                {
                    return _uniform.name == _name;
                }),
            m_vec3UniformData.end());
    }

    void MaterialFields::SetVec4(const std::string &_name, const Vector4 &_value)
    {
        for (Vec4UniformData &uniform : m_vec4UniformData)
        {
            if (uniform.name == _name)
            {
                uniform.value = _value;
                RemoveInt(_name);
                RemoveFloat(_name);
                RemoveVec2(_name);
                RemoveVec3(_name);
                RemoveColor(_name);
                RemoveTexture(_name);
                return;
            }
        }

        RemoveInt(_name);
        RemoveFloat(_name);
        RemoveVec2(_name);
        RemoveVec3(_name);
        RemoveColor(_name);
        RemoveTexture(_name);
        m_vec4UniformData.push_back(Vec4UniformData{.name = _name, .value = _value});
    }

    bool MaterialFields::TryGetVec4(const std::string &_name, Vector4 &_outValue) const
    {
        for (const Vec4UniformData &uniform : m_vec4UniformData)
        {
            if (uniform.name == _name)
            {
                _outValue = uniform.value;
                return true;
            }
        }

        return false;
    }

    void MaterialFields::RemoveVec4(const std::string &_name)
    {
        m_vec4UniformData.erase(
            std::remove_if(
                m_vec4UniformData.begin(),
                m_vec4UniformData.end(),
                [&](const Vec4UniformData &_uniform)
                {
                    return _uniform.name == _name;
                }),
            m_vec4UniformData.end());
    }

    void MaterialFields::SetColor(const std::string &_name, const Color &_value)
    {
        for (ColorUniformData &uniform : m_colorUniformData)
        {
            if (uniform.name == _name)
            {
                uniform.value = _value;
                RemoveInt(_name);
                RemoveFloat(_name);
                RemoveVec2(_name);
                RemoveVec3(_name);
                RemoveVec4(_name);
                RemoveTexture(_name);
                return;
            }
        }

        RemoveInt(_name);
        RemoveFloat(_name);
        RemoveVec2(_name);
        RemoveVec3(_name);
        RemoveVec4(_name);
        RemoveTexture(_name);
        m_colorUniformData.push_back(ColorUniformData{.name = _name, .value = _value});
    }

    bool MaterialFields::TryGetColor(const std::string &_name, Color &_outValue) const
    {
        for (const ColorUniformData &uniform : m_colorUniformData)
        {
            if (uniform.name == _name)
            {
                _outValue = uniform.value;
                return true;
            }
        }

        return false;
    }

    void MaterialFields::RemoveColor(const std::string &_name)
    {
        m_colorUniformData.erase(
            std::remove_if(
                m_colorUniformData.begin(),
                m_colorUniformData.end(),
                [&](const ColorUniformData &_uniform)
                {
                    return _uniform.name == _name;
                }),
            m_colorUniformData.end());
    }

    void MaterialFields::SetTexture(const std::string &_name, i32 _textureId)
    {
        for (TextureUniformData &uniform : m_textureUniformData)
        {
            if (uniform.name == _name)
            {
                uniform.textureId = _textureId;
                RemoveInt(_name);
                RemoveFloat(_name);
                RemoveVec2(_name);
                RemoveVec3(_name);
                RemoveVec4(_name);
                RemoveColor(_name);
                return;
            }
        }

        RemoveInt(_name);
        RemoveFloat(_name);
        RemoveVec2(_name);
        RemoveVec3(_name);
        RemoveVec4(_name);
        RemoveColor(_name);
        m_textureUniformData.push_back(TextureUniformData{.name = _name, .textureId = _textureId});
    }

    bool MaterialFields::TryGetTexture(const std::string &_name, i32 &_outTextureId) const
    {
        for (const TextureUniformData &uniform : m_textureUniformData)
        {
            if (uniform.name == _name)
            {
                _outTextureId = uniform.textureId;
                return true;
            }
        }

        return false;
    }

    void MaterialFields::RemoveTexture(const std::string &_name)
    {
        m_textureUniformData.erase(
            std::remove_if(
                m_textureUniformData.begin(),
                m_textureUniformData.end(),
                [&](const TextureUniformData &_uniform)
                {
                    return _uniform.name == _name;
                }),
            m_textureUniformData.end());
    }

    void MaterialFields::Clear()
    {
        m_intUniformData.clear();
        m_floatUniformData.clear();
        m_vec2UniformData.clear();
        m_vec3UniformData.clear();
        m_vec4UniformData.clear();
        m_colorUniformData.clear();
        m_textureUniformData.clear();
    }
}
