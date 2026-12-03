using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;

namespace Canis;

/// <summary>Typed generated bindings use this checked native dispatcher. Main thread only.</summary>
public static unsafe class NativeBridge
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct Value { public int kind, length; public ulong data; public double x, y, z, w; }
    internal static delegate* unmanaged[Cdecl]<byte*, int, Value*, int, Value*, byte*, int, int> dispatch;
    internal static int mainThread;
    internal static bool metadataMode;
    internal static Func<string, object[], object?>? browserDispatch;
    private static readonly Dictionary<string, byte[]> m_names = [];

    public static void Call(string _name, params object[] _arguments) => Invoke(_name, _arguments);
    public static T Call<T>(string _name, params object[] _arguments) => (T)Invoke(_name, _arguments)!;
    internal static void RequireMainThread()
    {
        if (metadataMode) throw new InvalidOperationException("Constructors and field initializers cannot call engine APIs; use Awake/OnCreate.");
        if (Environment.CurrentManagedThreadId != mainThread) throw new InvalidOperationException("Canis engine access is main-thread only.");
    }

    private static object? Invoke(string _name, object[] _arguments)
    {
        RequireMainThread();
        if (_arguments.Length > 32) throw new ArgumentException("Too many native arguments.");
        if (browserDispatch is not null) return browserDispatch(_name, _arguments);
        if (dispatch == null) throw new InvalidOperationException("Native bindings are unavailable.");
        if (!m_names.TryGetValue(_name, out var bytes)) m_names[_name] = bytes = Encoding.UTF8.GetBytes(_name);
        Span<Value> values = stackalloc Value[_arguments.Length]; values.Clear();
        Span<byte> error = stackalloc byte[2048]; error.Clear();
        try
        {
            for (int i = 0; i < _arguments.Length; ++i) values[i] = Encode(_arguments[i]);
            Value result;
            fixed (byte* binding = bytes, message = error)
            fixed (Value* args = values)
                if (dispatch(binding, bytes.Length, args, values.Length, &result, message, error.Length) != 0)
                    throw new InvalidOperationException($"{_name}: {Marshal.PtrToStringUTF8((nint)message)}");
            return result.kind switch
            {
                0 => null, 1 => result.x != 0, 2 => (int)result.x, 3 => (float)result.x, 4 => result.x,
                5 => result.data, 6 => new Vector3((float)result.x,(float)result.y,(float)result.z),
                7 => new Quaternion((float)result.x,(float)result.y,(float)result.z,(float)result.w),
                8 => new Vector4((float)result.x,(float)result.y,(float)result.z,(float)result.w),
                9 => Marshal.PtrToStringUTF8((nint)result.data, result.length) ?? "",
                _ => throw new InvalidOperationException("Unknown native result type.")
            };
        }
        finally { foreach (var value in values) if (value.kind == 9) Marshal.FreeCoTaskMem((nint)value.data); }
    }
    private static Value Encode(object _argument) => _argument switch
    {
        bool v => new() { kind=1, x=v ? 1 : 0 }, int v => new() { kind=2, x=v },
        float v => new() { kind=3, x=v }, double v => new() { kind=4, x=v }, ulong v => new() { kind=5, data=v },
        Vector3 v => new() { kind=6, x=v.X, y=v.Y, z=v.Z }, Quaternion v => new() { kind=7, x=v.X, y=v.Y, z=v.Z, w=v.W },
        Vector4 v => new() { kind=8, x=v.X, y=v.Y, z=v.Z, w=v.W },
        string v => new() { kind=9, data=(ulong)Marshal.StringToCoTaskMemUTF8(v), length=Encoding.UTF8.GetByteCount(v) },
        _ => throw new ArgumentException($"Unsupported native argument: {_argument?.GetType().FullName ?? "null"}")
    };
}
