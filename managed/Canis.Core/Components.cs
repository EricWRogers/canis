using System.Numerics;
namespace Canis;

// Emitted by the asset compiler; gameplay scripts do not need identity attributes.
[AttributeUsage(AttributeTargets.Assembly, AllowMultiple=true)]
public sealed class ScriptAssetAttribute(Type _type, string _id, string _legacyId = "") : Attribute
{
    public Type type { get; } = _type;
    public string id { get; } = _id;
    public string legacyId { get; } = _legacyId;
}

[AttributeUsage(AttributeTargets.Class, Inherited=false)]
public sealed class ScriptIdAttribute(string _id) : Attribute { public string id { get; }=_id; }
[AttributeUsage(AttributeTargets.Class, AllowMultiple=true, Inherited=false)]
public sealed class ScriptAliasAttribute(string _id) : Attribute { public string id { get; }=_id; }
[AttributeUsage(AttributeTargets.Field)] public sealed class SerializeFieldAttribute : Attribute { }
[AttributeUsage(AttributeTargets.Field, AllowMultiple=true)]
public sealed class FormerlySerializedAsAttribute(string _name) : Attribute { public string name { get; }=_name; }
public readonly record struct AssetReference(ulong uuid)
{
    public string path => uuid==0 ? "" : NativeBridge.Call<string>("Assets.Path",uuid);
}
public class MissingObjectException(string _message) : InvalidOperationException(_message);

public abstract class Component
{
    internal Entity? owner;
    internal ulong attachment;
    internal bool detached;
    public bool restoredFromReload {get;internal set;}
    public Entity entity { get { Validate(); return owner!; } }
    public Transform transform => entity.transform;
    public virtual bool isValid => !detached && owner is not null && owner.isValid && NativeBridge.Call<bool>("Managed.Valid",owner.handle,attachment);
    internal void Validate() { if(!isValid)throw new MissingObjectException($"{GetType().Name} is detached or its entity no longer exists."); }
    public T? GetComponent<T>() where T:Component => entity.GetComponent<T>();
    public T AddComponent<T>() where T:Component,new() => entity.AddComponent<T>();
    public bool TryGetComponent<T>(out T? _component) where T:Component {_component=GetComponent<T>();return _component is not null;}
}
public abstract class Behaviour : Component
{
    internal bool m_enabled=true;
    public bool enabled {get {Validate();return m_enabled;} set {Validate();m_enabled=value;NativeBridge.Call("Managed.Enabled",owner!.handle,attachment,value);} }
    public bool isActiveAndEnabled => isValid && m_enabled && owner!.active;
}
public abstract class ScriptableEntity : Behaviour
{
    public virtual void Awake() { }
    public virtual void OnCreate() { }
    public virtual void OnEnable() { }
    public virtual void Start() { }
    public virtual void Update(float _deltaTime) { }
    public virtual void OnDisable() { }
    public virtual void OnDestroy() { }
}
public static class Time
{
    public static float deltaTime { get; internal set; }
    public static double elapsed { get; internal set; }
    public static float unscaledDeltaTime => NativeBridge.Call<float>("Time.UnscaledDelta");
    public static float timeScale
    {
        get => NativeBridge.Call<float>("Time.GetScale");
        set => NativeBridge.Call("Time.SetScale", value);
    }
}
public static class World
{
    public static IEnumerable<T> Query<T>() where T:Component => ComponentStore.Query<T>();
    public static IEnumerable<(TFirst,TSecond)> Query<TFirst,TSecond>() where TFirst:Component where TSecond:Component
    { foreach(var first in Query<TFirst>())if(first.entity.GetComponent<TSecond>() is {} second)yield return(first,second); }
}
