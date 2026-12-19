using System.Numerics;
using System.Text.Json;

namespace Canis;

public enum ContactPhase { Entered, Stayed, Exited }

public static partial class Physics
{
    public static RaycastHit Linecast(Vector3 _start, Vector3 _end, Entity? _ignoreHierarchy = null)
    {
        Vector3 delta = _end - _start;
        float length = delta.Length();
        return length > 1e-6f ? Raycast(_start, delta, length, _ignoreHierarchy) : default;
    }

    /// <summary>Move a sphere in the XZ plane, sliding the remaining step along blocking walls.
    /// The caller supplies a clear starting position and handles ground height separately.</summary>
    public static Vector3 MoveAndSlideXZ(Vector3 _origin, Vector3 _step, float _radius,
        Entity? _ignoreHierarchy = null, float _skin = 0.02f, uint _mask = uint.MaxValue)
    {
        ArgumentOutOfRangeException.ThrowIfNegative(_skin);
        ArgumentOutOfRangeException.ThrowIfNegative(_radius);
        _step.Y = 0;
        for (int i = 0; i < 3; ++i)
        {
            float length = _step.Length();
            if (length < 1e-6f) break;
            var direction = _step / length;
            var hit = _radius > 0
                ? SphereCast(_origin, _radius, direction, length + _skin, _mask, _ignoreHierarchy)
                : Raycast(_origin, direction, length + _skin, _mask, _ignoreHierarchy);
            if (!hit.hit) return _origin + _step;

            float travel = Math.Clamp(hit.distance - _skin, 0, length);
            _origin += direction * travel;
            var normal = new Vector3(hit.normal.X, 0, hit.normal.Z);
            if (normal.LengthSquared() < 1e-8f) break;
            normal = Vector3.Normalize(normal);
            _step -= direction * travel;
            float inward = Vector3.Dot(_step, normal);
            if (inward >= 0) break;
            _step -= normal * inward;
        }
        return _origin;
    }

    public static RaycastHit Raycast(Vector3 _origin, Vector3 _direction, float _distance,
        uint _mask, Entity? _ignoreHierarchy = null) =>
        Cast(_origin, _direction, _distance, 0, 0, _mask, _ignoreHierarchy, false).FirstOrDefault();

    public static RaycastHit[] RaycastAll(Vector3 _origin, Vector3 _direction, float _distance,
        uint _mask = uint.MaxValue, Entity? _ignoreHierarchy = null) =>
        Cast(_origin, _direction, _distance, 0, 0, _mask, _ignoreHierarchy, true);

    /// <summary>Distance is measured along the sphere center's path. The hit point lies on the obstacle.</summary>
    public static RaycastHit SphereCast(Vector3 _origin, float _radius, Vector3 _direction, float _distance,
        uint _mask = uint.MaxValue, Entity? _ignoreHierarchy = null) =>
        CapsuleCast(_origin, _radius, 0, _direction, _distance, _mask, _ignoreHierarchy);

    /// <summary>Cast an upright capsule. Half-segment is half the distance between cap centers.</summary>
    public static RaycastHit CapsuleCast(Vector3 _center, float _radius, float _halfSegment,
        Vector3 _direction, float _distance, uint _mask = uint.MaxValue, Entity? _ignoreHierarchy = null)
    {
        ArgumentOutOfRangeException.ThrowIfNegativeOrZero(_radius);
        return Cast(_center, _direction, _distance, _radius, _halfSegment, _mask, _ignoreHierarchy, false).FirstOrDefault();
    }

    private static RaycastHit[] Cast(Vector3 _origin, Vector3 _direction, float _distance, float _radius,
        float _halfSegment, uint _mask, Entity? _ignoreHierarchy, bool _all)
    {
        string json = NativeBridge.Call<string>("Physics.Cast", _origin, _direction, _distance, _radius,
            _halfSegment, (ulong)_mask, _ignoreHierarchy?.handle ?? 0, _all);
        if (json == "[]") return [];
        using var document = JsonDocument.Parse(json);
        var hits = new RaycastHit[document.RootElement.GetArrayLength()];
        int i = 0;
        foreach (var h in document.RootElement.EnumerateArray())
        {
            hits[i++] = new(true, Entity.FromHandle(h[0].GetUInt64()),
                new(h[1].GetSingle(), h[2].GetSingle(), h[3].GetSingle()),
                new(h[4].GetSingle(), h[5].GetSingle(), h[6].GetSingle()), h[7].GetSingle());
        }
        return hits;
    }

    /// <summary>Snapshot of live entities in the collider's most recent physics frame.</summary>
    public static Entity[] GetContacts(this NativeComponent _collider, ContactPhase _phase)
    {
        if (_collider is not (BoxCollider or SphereCollider or CapsuleCollider or MeshCollider or ConvexMeshCollider or CombineMeshCollider))
            throw new ArgumentException("Expected a 3D collider.", nameof(_collider));
        var json = NativeBridge.Call<string>(_collider.nativeName + ".Contacts", _collider.entity.handle, (int)_phase);
        return JsonSerializer.Deserialize<ulong[]>(json)!.Select(id => Entity.FromHandle(id)!).ToArray();
    }

    /// <summary>Returns world height and triangle normal on an upright terrain, including shared triangle edges.</summary>
    public static bool TrySampleSurface(this Terrain _terrain, Vector3 _point, out float _height, out Vector3 _normal)
    {
        Vector4 sample = NativeBridge.Call<Vector4>("Terrain.SampleSurface", _terrain.entity.handle, _point);
        _height = sample.W;
        _normal = new(sample.X, sample.Y, sample.Z);
        return _normal != Vector3.Zero;
    }
}

/// <summary>Geometry for gameplay volumes that do not have rigidbodies. The sweep parameter t
/// runs from zero to maxT along origin + direction * t. Direction need not be normalized.</summary>
public static class Geometry
{
    public static bool ContainsXZ(Vector3 _center, Vector3 _halfSize, Vector3 _point) =>
        MathF.Abs(_point.X - _center.X) <= _halfSize.X && MathF.Abs(_point.Z - _center.Z) <= _halfSize.Z;

    public static bool RaycastCircleXZ(Vector3 _origin, Vector3 _direction, float _maxT,
        Vector3 _center, float _radius, out float _t)
    {
        _t = 0;
        if (_maxT < 0 || _radius < 0) return false;
        var delta = new Vector2(_center.X - _origin.X, _center.Z - _origin.Z);
        var direction = new Vector2(_direction.X, _direction.Z);
        float c = delta.LengthSquared() - _radius * _radius;
        if (c <= 0) return true;
        float a = direction.LengthSquared();
        float b = Vector2.Dot(delta, direction);
        float discriminant = b * b - a * c;
        if (a == 0 || b <= 0 || discriminant < 0) return false;
        float entry = c / (b + MathF.Sqrt(discriminant));
        if (entry > _maxT) return false;
        _t = entry;
        return true;
    }

    public static bool RaycastCylinder(Vector3 _origin, Vector3 _direction, float _maxT,
        Vector3 _base, float _radius, float _height, out float _t)
    {
        _t = 0;
        if (_height < 0) return false;
        float start = 0;
        if (_direction.Y == 0)
        {
            if (_origin.Y < _base.Y || _origin.Y > _base.Y + _height) return false;
        }
        else
        {
            float bottom = (_base.Y - _origin.Y) / _direction.Y;
            float top = (_base.Y + _height - _origin.Y) / _direction.Y;
            start = MathF.Max(0, MathF.Min(bottom, top));
            _maxT = MathF.Min(_maxT, MathF.Max(bottom, top));
        }
        if (!RaycastCircleXZ(_origin + _direction * start, _direction, _maxT - start, _base, _radius, out float offset))
            return false;
        _t = start + offset;
        return true;
    }

    /// <summary>Orient local negative Z toward the direction, keeping zero roll.</summary>
    public static Quaternion LookRotation(Vector3 _direction)
    {
        if (_direction.LengthSquared() == 0) return Quaternion.Identity;
        float yaw = MathF.Atan2(-_direction.X, -_direction.Z);
        float pitch = MathF.Atan2(_direction.Y, new Vector2(_direction.X, _direction.Z).Length());
        return Quaternion.CreateFromYawPitchRoll(yaw, pitch, 0);
    }
}
