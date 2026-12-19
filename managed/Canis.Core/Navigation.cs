using System.Numerics;
using System.Text.Json;
namespace Canis;

/// <summary>Queries the native editor-authored navigation surface. Empty means no traversable route.</summary>
public static class Navigation
{
    public static void MarkDirty(this NavMeshSurface _surface) =>
        NativeBridge.Call("Navigation.MarkDirty", _surface.entity.handle);

    public static ulong GetRevision(this NavMeshSurface _surface) =>
        NativeBridge.Call<ulong>("Navigation.Revision", _surface.entity.handle);

    public static uint GetCollisionMask(this NavMeshSurface _surface) =>
        (uint)NativeBridge.Call<ulong>("Navigation.CollisionMask", _surface.entity.handle);

    public static Vector3[] FindPath(this NavMeshSurface _surface, Vector3 _start, Vector3 _destination)
    {
        ArgumentNullException.ThrowIfNull(_surface);
        _surface.Validate();
        using var document = JsonDocument.Parse(NativeBridge.Call<string>("Navigation.FindPath", _surface.entity.handle, _start, _destination));
        return document.RootElement.EnumerateArray().Select(point => new Vector3(point[0].GetSingle(), point[1].GetSingle(), point[2].GetSingle())).ToArray();
    }
}
