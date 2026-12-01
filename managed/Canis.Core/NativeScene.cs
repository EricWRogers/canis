using System.Numerics;
using System.Runtime.InteropServices;

namespace Canis;

// Desktop scene ABI v1. Match SceneBindings.hpp. The desktop host installs this table.
internal static unsafe class NativeScene
{
    internal enum TransformField { Validate, Position, Rotation, LocalPosition, LocalRotation, LocalScale }
    private enum Result { Error = -1, Missing, Success }
    private const int ErrorCapacity = 256;

    [StructLayout(LayoutKind.Sequential)]
    internal struct TransformValue(float x, float y, float z, float w = 0)
    {
        public float X = x, Y = y, Z = z, W = w;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Vector(float x, float y, float z)
    {
        public float X = x, Y = y, Z = z;
        public Vector(Vector3 value) : this(value.X, value.Y, value.Z) { }
        public readonly Vector3 ToVector3() => new(X, Y, Z);
    }

    [StructLayout(LayoutKind.Sequential, Size = 40)]
    internal struct RaycastRequest
    {
        public ulong IgnoreHierarchy;
        public Vector Origin, Direction;
        public float Distance;
    }

    [StructLayout(LayoutKind.Sequential, Size = 40)]
    internal struct RaycastResult
    {
        public ulong Entity;
        public Vector Point, Normal;
        public float Distance;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Operations
    {
        public delegate* unmanaged[Cdecl]<ulong, ulong, TransformField, int, TransformValue*, byte*, int, int> Transform;
        public delegate* unmanaged[Cdecl]<RaycastRequest*, RaycastResult*, byte*, int, int> Raycast;
    }

    internal static Operations Bridge;
    internal static bool Available => Bridge.Transform != null && Bridge.Raycast != null;

    internal static bool TransformIsValid(ulong handle, ulong attachment)
    {
        NativeBridge.RequireMainThread();
        return (Result)Bridge.Transform(handle, attachment, TransformField.Validate, 0, null, null, 0) == Result.Success;
    }

    internal static TransformValue ReadTransform(ulong handle, ulong attachment, TransformField field)
    {
        TransformValue value;
        AccessTransform(handle, attachment, field, false, &value);
        return value;
    }

    internal static void WriteTransform(ulong handle, ulong attachment, TransformField field, TransformValue value)
        => AccessTransform(handle, attachment, field, true, &value);

    private static void AccessTransform(ulong handle, ulong attachment, TransformField field, bool write, TransformValue* value)
    {
        NativeBridge.RequireMainThread();
        byte* error = stackalloc byte[ErrorCapacity];
        var status = (Result)Bridge.Transform(handle, attachment, field, write ? 1 : 0, value, error, ErrorCapacity);
        if (status == Result.Missing)
            throw new MissingObjectException("Transform is detached or its entity no longer exists.");
        if (status == Result.Error)
        {
            var name = field == TransformField.LocalScale ? "Scale" : field.ToString();
            throw new InvalidOperationException($"Transform.{(write ? "Set" : "")}{name}: {Marshal.PtrToStringUTF8((nint)error)}");
        }
    }

    internal static RaycastHit Raycast(Vector3 origin, Vector3 direction, float distance, ulong ignoreHierarchy)
    {
        NativeBridge.RequireMainThread();
        RaycastRequest request = new()
        {
            IgnoreHierarchy = ignoreHierarchy,
            Origin = new(origin),
            Direction = new(direction),
            Distance = distance
        };
        byte* error = stackalloc byte[ErrorCapacity];
        RaycastResult hit;
        var status = (Result)Bridge.Raycast(&request, &hit, error, ErrorCapacity);
        if (status == Result.Missing) return default;
        if (status == Result.Error)
            throw new InvalidOperationException($"Physics.Raycast: {Marshal.PtrToStringUTF8((nint)error)}");
        return new(true, Entity.FromHandle(hit.Entity), hit.Point.ToVector3(), hit.Normal.ToVector3(), hit.Distance);
    }
}
