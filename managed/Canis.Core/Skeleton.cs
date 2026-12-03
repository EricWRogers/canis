using System.Numerics;
using System.Text.Json;

namespace Canis;

public readonly record struct BonePose(int index, string name, int parent, Vector3 position, Quaternion rotation);

/// <summary>Per-instance procedural poses. Unspecified bones retain their local animation transforms.</summary>
public static class Skeleton
{
    public static BonePose[] Sample(ModelAnimation _animation, float _advance = 0)
    {
        _animation.Validate();
        using var document = JsonDocument.Parse(NativeBridge.Call<string>("Skeleton.Sample", _animation.entity.handle, _advance));
        return document.RootElement.EnumerateArray().Select((bone, index) =>
        {
            var p = bone.GetProperty("Position"); var q = bone.GetProperty("Rotation");
            return new BonePose(index, bone.GetProperty("Name").GetString()!, bone.GetProperty("Parent").GetInt32(),
                new(p[0].GetSingle(),p[1].GetSingle(),p[2].GetSingle()),
                new(q[0].GetSingle(),q[1].GetSingle(),q[2].GetSingle(),q[3].GetSingle()));
        }).ToArray();
    }
    public static void Apply(ModelAnimation _animation, IEnumerable<BonePose> _bones)
    {
        _animation.Validate();
        string payload = JsonSerializer.Serialize(_bones.Select(bone => new {
            Index = bone.index, Position = new[] { bone.position.X, bone.position.Y, bone.position.Z },
            Rotation = new[] { bone.rotation.X, bone.rotation.Y, bone.rotation.Z, bone.rotation.W }
        }));
        NativeBridge.Call("Skeleton.Apply", _animation.entity.handle, payload);
    }
    public static void Clear(ModelAnimation _animation)
    {
        _animation.Validate();
        NativeBridge.Call("Skeleton.Clear", _animation.entity.handle);
    }
}
