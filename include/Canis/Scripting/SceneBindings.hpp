#pragma once
#include <cstdint>

namespace Canis { class App; }
namespace Canis::Scripting
{
    void RegisterSceneBindings(App& app);
    void UnregisterSceneBindings();

    // Desktop scene ABI v1. Match NativeScene.cs. Only plain data crosses the boundary.
    enum class TransformField : int32_t { Validate, Position, Rotation, LocalPosition, LocalRotation, LocalScale };
    enum class SceneCallResult : int32_t { Error = -1, Missing = 0, Success = 1 };
    struct SceneVector3 { float x, y, z; };
    struct SceneTransformValue { float x, y, z, w; };
    struct alignas(8) SceneRaycastRequest
    {
        uint64_t ignoreHierarchy;
        SceneVector3 origin, direction;
        float distance;
    };
    struct alignas(8) SceneRaycastResult
    {
        uint64_t entity;
        SceneVector3 point, normal;
        float distance;
    };
    struct SceneOperations
    {
        SceneCallResult (*transform)(uint64_t handle, uint64_t attachment, TransformField field, int32_t write,
                                     SceneTransformValue* value, char* error, int32_t capacity) noexcept;
        SceneCallResult (*raycast)(const SceneRaycastRequest* request, SceneRaycastResult* result,
                                   char* error, int32_t capacity) noexcept;
    };
    const SceneOperations& GetSceneOperations();
}
