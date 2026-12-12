using System.Numerics;

namespace Canis.Tweening;

public enum Ease { Linear, InSine, OutSine, InOutSine, InQuad, OutQuad, InOutQuad, InCubic, OutCubic, InOutCubic }
public enum LoopType { Restart, Yoyo }
public enum UpdateType { Normal, Manual }
public enum LinkBehaviour { KillOnDestroy, PauseOnDisableResumeOnEnable }

/// <summary>Non-owning handle to a scene's native tween scheduler. Main thread only.</summary>
public class Tween
{
    internal readonly ulong handle;
    private readonly int m_registration;
    internal Tween(ulong _handle, int _registration) { handle = _handle; this.m_registration = _registration; }
    public bool isActive => NativeBridge.Call<bool>("Tween.Status", handle, 0);
    public bool isPlaying => NativeBridge.Call<bool>("Tween.Status", handle, 1);
    public bool isComplete => NativeBridge.Call<bool>("Tween.Status", handle, 2);
    public Tween SetEase(Ease _ease) { NativeBridge.Call("Tween.Ease", handle, (int)_ease); return this; }
    public Tween SetDelay(double _seconds) { NativeBridge.Call("Tween.Delay", handle, _seconds); return this; }
    public Tween SetLoops(int _count, LoopType _type = LoopType.Restart) { NativeBridge.Call("Tween.Loops", handle, _count, (int)_type); return this; }
    public Tween SetAutoKill(bool _enabled) { NativeBridge.Call("Tween.AutoKill", handle, _enabled); return this; }
    public Tween SetUpdate(UpdateType _type, bool _independentUpdate = false) { NativeBridge.Call("Tween.Update", handle, (int)_type, _independentUpdate); return this; }
    public Tween SetLink(Entity _owner, LinkBehaviour _behaviour = LinkBehaviour.KillOnDestroy) { NativeBridge.Call("Tween.Link", handle, _owner.handle, (int)_behaviour); return this; }
    public Tween SetPropertyKey(Entity _owner, string _key) { NativeBridge.Call("Tween.PropertyKey", handle, _owner.handle, _key); return this; }
    private Tween On(int _kind, Action _action)
    {
        ArgumentNullException.ThrowIfNull(_action);
        NativeBridge.Call("Tween.On", handle, _kind, m_registration);
        TweenCallbacks.Set(m_registration, _kind, _action);
        return this;
    }
    public Tween OnStart(Action _action) => On(0, _action);
    public Tween OnUpdate(Action _action) => On(1, _action);
    public Tween OnStepComplete(Action _action) => On(2, _action);
    public Tween OnComplete(Action _action) => On(3, _action);
    public Tween OnKill(Action _action) => On(4, _action);
    public void Play() => NativeBridge.Call("Tween.Control", handle, 0);
    public void Pause() => NativeBridge.Call("Tween.Control", handle, 1);
    public void Restart() => NativeBridge.Call("Tween.Control", handle, 2);
    public void Kill() => NativeBridge.Call("Tween.Control", handle, 3);
    public void Complete() => NativeBridge.Call("Tween.Control", handle, 4);
    public static void Kill(Entity _target) => NativeBridge.Call("Tween.KillTarget", _target.handle);
    public static void ManualUpdate(double _delta, double _unscaledDelta) => NativeBridge.Call("Tween.ManualUpdate", _delta, _unscaledDelta);
    public static int activeCount => NativeBridge.Call<int>("Tween.ActiveCount");

    public static Tween To<T>(Func<T> _getter, Action<T> _setter, T _end, double _seconds)
    {
        ArgumentNullException.ThrowIfNull(_getter); ArgumentNullException.ThrowIfNull(_setter);
        var value = Pack(_end);
        int id = TweenCallbacks.Add(() => Write(_getter()), () => _setter(Read<T>()));
        try { return new(NativeBridge.Call<ulong>("Tween.Value", value.kind, value.vector, value.number, _seconds, id), id); }
        catch { TweenCallbacks.Remove(id); throw; }
    }
    public static Sequence Sequence()
    {
        int id = TweenCallbacks.Add();
        try { return new(NativeBridge.Call<ulong>("Tween.Sequence", id), id); }
        catch { TweenCallbacks.Remove(id); throw; }
    }
    internal static Tween Property<T>(NativeComponent _target, int _property, T _end, double _seconds)
    {
        _target.Validate(); var value = Pack(_end);
        int id = TweenCallbacks.Add();
        try { return new(NativeBridge.Call<ulong>("Tween.Property", _target.entity.handle, _property, value.kind, value.vector, value.number, _seconds, id), id); }
        catch { TweenCallbacks.Remove(id); throw; }
    }
    private static (int kind, Vector4 vector, double number) Pack<T>(T _value) => _value switch
    {
        float v => (0, default, v), double v => (0, default, v),
        Vector2 v => (1, new(v, 0, 0), 0), Vector3 v => (2, new(v, 0), 0),
        Vector4 v => (3, v, 0), Quaternion v => (4, new(v.X, v.Y, v.Z, v.W), 0),
        _ => throw new ArgumentException("Tween values must be float, double, Vector2/3/4, or Quaternion.")
    };
    private static void Write<T>(T _value)
    {
        var packed = Pack(_value);
        if (packed.kind == 0) NativeBridge.Call("Tween.WriteNumber", packed.number);
        else NativeBridge.Call("Tween.WriteVector", packed.vector);
    }
    private static T Read<T>()
    {
        if (typeof(T) == typeof(float)) return (T)(object)(float)NativeBridge.Call<double>("Tween.ReadNumber");
        if (typeof(T) == typeof(double)) return (T)(object)NativeBridge.Call<double>("Tween.ReadNumber");
        var v = NativeBridge.Call<Vector4>("Tween.ReadVector");
        if (typeof(T) == typeof(Vector2)) return (T)(object)new Vector2(v.X, v.Y);
        if (typeof(T) == typeof(Vector3)) return (T)(object)new Vector3(v.X, v.Y, v.Z);
        if (typeof(T) == typeof(Quaternion)) return (T)(object)new Quaternion(v.X, v.Y, v.Z, v.W);
        return (T)(object)v;
    }
}

public sealed class Sequence : Tween
{
    internal Sequence(ulong _handle, int _registration) : base(_handle, _registration) { }
    public Sequence Append(Tween _child) { NativeBridge.Call("Tween.Add", handle, _child.handle, 0, 0d); return this; }
    public Sequence Join(Tween _child) { NativeBridge.Call("Tween.Add", handle, _child.handle, 1, 0d); return this; }
    public Sequence Insert(double _at, Tween _child) { NativeBridge.Call("Tween.Add", handle, _child.handle, 2, _at); return this; }
    public Sequence AppendInterval(double _seconds) { NativeBridge.Call("Tween.Add", handle, 0UL, 3, _seconds); return this; }
    public Sequence AppendCallback(Action _action) => Append(Tween.To(() => 0f, _ => { }, 0f, 0).OnComplete(_action));
    public new Sequence SetEase(Ease _value) { base.SetEase(_value); return this; }
    public new Sequence SetDelay(double _value) { base.SetDelay(_value); return this; }
    public new Sequence SetLoops(int _count, LoopType _type = LoopType.Restart) { base.SetLoops(_count, _type); return this; }
    public new Sequence SetAutoKill(bool _value) { base.SetAutoKill(_value); return this; }
    public new Sequence SetUpdate(UpdateType _type, bool _independentUpdate = false) { base.SetUpdate(_type, _independentUpdate); return this; }
    public new Sequence SetLink(Entity _target, LinkBehaviour _behaviour = LinkBehaviour.KillOnDestroy) { base.SetLink(_target, _behaviour); return this; }
    public new Sequence OnStart(Action _action) { base.OnStart(_action); return this; }
    public new Sequence OnUpdate(Action _action) { base.OnUpdate(_action); return this; }
    public new Sequence OnStepComplete(Action _action) { base.OnStepComplete(_action); return this; }
    public new Sequence OnComplete(Action _action) { base.OnComplete(_action); return this; }
    public new Sequence OnKill(Action _action) { base.OnKill(_action); return this; }
}
