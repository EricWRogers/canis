using System.Numerics;
namespace Canis;

public enum TrailMode { Ribbon, Tube }

public sealed class TrailRenderer : NativeComponent
{
    public TrailMode mode { get => (TrailMode)GetField<int>("mode"); set => SetField("mode", (int)value); }
    public bool emitting { get => GetField<bool>("emitting"); set => SetField("emitting", value); }
    public float width { get => GetField<float>("width"); set => SetField("width", value); }
    public float lifetime { get => GetField<float>("lifetime"); set => SetField("lifetime", value); }
    public float minDistance { get => GetField<float>("minDistance"); set => SetField("minDistance", value); }
    public float breakDistance { get => GetField<float>("breakDistance"); set => SetField("breakDistance", value); }
    public int maxPoints { get => GetField<int>("maxPoints"); set => SetField("maxPoints", value); }
    public int tubeSides { get => GetField<int>("tubeSides"); set => SetField("tubeSides", value); }
    public Vector4 color { get => GetField<Vector4>("color"); set => SetField("color", value); }
    public void Clear() { Validate(); NativeBridge.Call("TrailRenderer.Clear", owner!.handle); }
}
