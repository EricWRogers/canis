using System.Numerics;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Canis;

public readonly record struct RaycastHit(
    [property: JsonPropertyName("Hit")] bool hit,
    [property: JsonPropertyName("Entity")] Entity? entity,
    [property: JsonPropertyName("Point")] Vector3 point,
    [property: JsonPropertyName("Normal")] Vector3 normal,
    [property: JsonPropertyName("Distance")] float distance);

public static partial class Physics
{
    /// <summary>Nearest collision; optionally exclude an entity and its transform descendants.</summary>
    public static RaycastHit Raycast(Vector3 _origin, Vector3 _direction, float _distance, Entity? _ignoreHierarchy = null)
    {
        if (NativeScene.available)
            return NativeScene.Raycast(_origin, _direction, _distance, _ignoreHierarchy?.handle ?? 0);

        using var result = JsonDocument.Parse(NativeBridge.Call<string>("Physics.Raycast", _origin, _direction, _distance, _ignoreHierarchy?.handle ?? 0));
        var hit = result.RootElement;
        if (hit.ValueKind == JsonValueKind.Null)
            return default;
        static Vector3 Vector(JsonElement _value) => new(_value[0].GetSingle(), _value[1].GetSingle(), _value[2].GetSingle());
        return new(true, Entity.FromHandle(hit.GetProperty("entity").GetUInt64()), Vector(hit.GetProperty("point")),
            Vector(hit.GetProperty("normal")), hit.GetProperty("distance").GetSingle());
    }
}
