using System.Numerics;
using System.Runtime.InteropServices;

namespace Canis;

// Desktop scene ABI v1. Match SceneBindings.hpp. The desktop host installs this table.
internal static unsafe class NativeScene
{
    internal enum TransformField { Validate, Position, Rotation, LocalPosition, LocalRotation, LocalScale }
    private enum Result { Error = -1, Missing, Success }
    private const int m_errorCapacity = 256;

    [StructLayout(LayoutKind.Sequential)]
    internal struct TransformValue(float _x, float _y, float _z, float _w = 0)
    {
        public float x = _x, y = _y, z = _z, w = _w;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Vector(float _x, float _y, float _z)
    {
        public float x = _x, y = _y, z = _z;
        public Vector(Vector3 _value) : this(_value.X, _value.Y, _value.Z) { }
        public readonly Vector3 ToVector3() => new(x, y, z);
    }

    [StructLayout(LayoutKind.Sequential, Size = 40)]
    internal struct RaycastRequest
    {
        public ulong ignoreHierarchy;
        public Vector origin, direction;
        public float distance;
    }

    [StructLayout(LayoutKind.Sequential, Size = 40)]
    internal struct RaycastResult
    {
        public ulong entity;
        public Vector point, normal;
        public float distance;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Operations
    {
        public delegate* unmanaged[Cdecl]<ulong, ulong, TransformField, int, TransformValue*, byte*, int, int> transform;
        public delegate* unmanaged[Cdecl]<RaycastRequest*, RaycastResult*, byte*, int, int> raycast;
    }

    internal static Operations bridge;
    internal static bool available => bridge.transform != null && bridge.raycast != null;

    internal static bool TransformIsValid(ulong _handle, ulong _attachment)
    {
        NativeBridge.RequireMainThread();
        return (Result)bridge.transform(_handle, _attachment, TransformField.Validate, 0, null, null, 0) == Result.Success;
    }

    internal static TransformValue ReadTransform(ulong _handle, ulong _attachment, TransformField _field)
    {
        TransformValue value;
        AccessTransform(_handle, _attachment, _field, false, &value);
        return value;
    }

    internal static void WriteTransform(ulong _handle, ulong _attachment, TransformField _field, TransformValue _value)
        => AccessTransform(_handle, _attachment, _field, true, &_value);

    private static void AccessTransform(ulong _handle, ulong _attachment, TransformField _field, bool _write, TransformValue* _value)
    {
        NativeBridge.RequireMainThread();
        byte* error = stackalloc byte[m_errorCapacity];
        var status = (Result)bridge.transform(_handle, _attachment, _field, _write ? 1 : 0, _value, error, m_errorCapacity);
        if (status == Result.Missing)
            throw new MissingObjectException("Transform is detached or its entity no longer exists.");
        if (status == Result.Error)
        {
            var name = _field == TransformField.LocalScale ? "Scale" : _field.ToString();
            throw new InvalidOperationException($"Transform.{(_write ? "Set" : "")}{name}: {Marshal.PtrToStringUTF8((nint)error)}");
        }
    }

    internal static RaycastHit Raycast(Vector3 _origin, Vector3 _direction, float _distance, ulong _ignoreHierarchy)
    {
        NativeBridge.RequireMainThread();
        RaycastRequest request = new()
        {
            ignoreHierarchy = _ignoreHierarchy,
            origin = new(_origin),
            direction = new(_direction),
            distance = _distance
        };
        byte* error = stackalloc byte[m_errorCapacity];
        RaycastResult hit;
        var status = (Result)bridge.raycast(&request, &hit, error, m_errorCapacity);
        if (status == Result.Missing) return default;
        if (status == Result.Error)
            throw new InvalidOperationException($"Physics.Raycast: {Marshal.PtrToStringUTF8((nint)error)}");
        return new(true, Entity.FromHandle(hit.entity), hit.point.ToVector3(), hit.normal.ToVector3(), hit.distance);
    }
}
