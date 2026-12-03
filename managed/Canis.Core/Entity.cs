using System.Numerics;
namespace Canis;

/// <summary>Non-owning scene identity. Cached per generation; destruction uses ordinary null semantics.</summary>
public sealed class Entity : IEquatable<Entity>
{
    private static readonly Dictionary<ulong, WeakReference<Entity>> m_cache = [];
    private readonly Dictionary<Type, NativeComponent> m_components = [];

    public ulong handle { get; }
    public ulong uuid => NativeBridge.Call<ulong>("Scene.UUID", handle);
    public bool isValid => NativeBridge.Call<bool>("Scene.IsValid", handle);

    public string name
    {
        get => NativeBridge.Call<string>("Scene.Name", handle);
        set => NativeBridge.Call("Scene.SetName", handle, value);
    }

    public bool active
    {
        get => NativeBridge.Call<bool>("Scene.Active", handle);
        set => NativeBridge.Call("Scene.SetActive", handle, value);
    }

    public Transform transform => GetComponent<Transform>()
        ?? throw new MissingObjectException("Entity has no Transform.");

    /// <summary>All native component names registered by this engine build.</summary>
    public static string[] nativeComponentTypes => System.Text.Json.JsonSerializer.Deserialize<string[]>(
        NativeBridge.Call<string>("Component.Types"))!;

    private Entity(ulong _handle) => handle = _handle;

    internal static Entity? FromHandle(ulong _handle)
    {
        if (_handle == 0) return null;
        if (m_cache.TryGetValue(_handle, out var reference) && reference.TryGetTarget(out var cached))
            return cached;

        var entity = new Entity(_handle);
        m_cache[_handle] = new(entity);
        return entity;
    }

    internal static void ClearCache() => m_cache.Clear();

    public static IEnumerable<Entity> All()
    {
        var snapshot = System.Text.Json.Nodes.JsonNode.Parse(NativeBridge.Call<string>("Managed.Snapshot"))!.AsArray();
        foreach (var item in snapshot)
            yield return FromHandle(ulong.Parse(item!["handle"]!.GetValue<string>()))!;
    }

    public static Entity? Find(string _name) => FromHandle(NativeBridge.Call<ulong>("Scene.Find", _name));
    public static Entity? FromUuid(ulong _uuid) => FromHandle(NativeBridge.Call<ulong>("Scene.FromUUID", _uuid));
    public static Entity Create(string _name = "Entity") => FromHandle(NativeBridge.Call<ulong>("Scene.Create", _name))!;

    /// <summary>Snapshot of transform/rect-transform descendants, without duplicates.</summary>
    public Entity[] Descendants(bool _includeSelf = false)
    {
        var handles = System.Text.Json.JsonSerializer.Deserialize<ulong[]>(
            NativeBridge.Call<string>("Scene.Descendants", handle, _includeSelf))!;
        return handles.Select(childHandle => FromHandle(childHandle)!).ToArray();
    }

    public void Destroy() => NativeBridge.Call("Scene.Destroy", handle);

    public NativeComponent? GetNativeComponent(string _name)
    {
        ulong token = NativeBridge.Call<ulong>("Component.Token", handle, _name);
        return token == 0 ? null : new RegisteredNativeComponent(_name) { owner = this, attachment = token };
    }

    public NativeComponent AddNativeComponent(string _name)
    {
        NativeBridge.Call<ulong>("Component.Add", handle, _name);
        return GetNativeComponent(_name)!;
    }

    public bool RemoveNativeComponent(string _name)
    {
        if (GetNativeComponent(_name) is null) return false;
        NativeBridge.Call("Component.Remove", handle, _name);
        return true;
    }

    internal Component? GetComponent(Type _type)
    {
        if (!typeof(NativeComponent).IsAssignableFrom(_type)) return ComponentStore.Get(this, _type);
        if (m_components.TryGetValue(_type, out var cached) && cached.isValid) return cached;

        ulong token = NativeBridge.Call<ulong>("Component.Token", handle, _type.Name);
        if (token == 0) return null;

        var component = (NativeComponent)Activator.CreateInstance(_type)!;
        component.owner = this;
        component.attachment = token;
        m_components[_type] = component;
        return component;
    }

    public T? GetComponent<T>() where T : Component
    {
        if (!isValid) throw new MissingObjectException("Entity no longer exists.");
        if (!typeof(NativeComponent).IsAssignableFrom(typeof(T))) return ComponentStore.Get<T>(this);
        if (m_components.TryGetValue(typeof(T), out var component) && component.isValid)
            return (T)(Component)component;

        ulong token = NativeBridge.Call<ulong>("Component.Token", handle, typeof(T).Name);
        if (token == 0) return null;

        component = (NativeComponent)Activator.CreateInstance(typeof(T))!;
        component.owner = this;
        component.attachment = token;
        m_components[typeof(T)] = component;
        return (T)(Component)component;
    }

    public bool TryGetComponent<T>(out T? _component) where T : Component
    {
        _component = GetComponent<T>();
        return _component is not null;
    }

    public T[] GetComponents<T>() where T : Component =>
        typeof(NativeComponent).IsAssignableFrom(typeof(T))
            ? (GetComponent<T>() is { } component ? [component] : [])
            : ComponentStore.GetAll<T>(this);

    public T AddComponent<T>() where T : Component, new()
    {
        if (GetComponent<T>() is not null)
            throw new InvalidOperationException($"{typeof(T).Name} already attached.");

        if (!typeof(NativeComponent).IsAssignableFrom(typeof(T))) return ComponentStore.Add<T>(this);

        NativeBridge.Call<ulong>("Component.Add", handle, typeof(T).Name);
        return GetComponent<T>()!;
    }

    public bool RemoveComponent<T>() where T : Component
    {
        if (!typeof(NativeComponent).IsAssignableFrom(typeof(T))) return ComponentStore.Remove<T>(this);

        var component = GetComponent<T>();
        if (component is null) return false;
        NativeBridge.Call("Component.Remove", handle, typeof(T).Name);
        component.detached = true;
        m_components.Remove(typeof(T));
        return true;
    }

    public void SetColor(Vector4 _color) =>
        (GetComponent<Model>() ?? throw new MissingObjectException("Missing Model")).color = _color;

    public void SetText(string _text) =>
        (GetComponent<Text>() ?? throw new MissingObjectException("Missing Text")).value = _text;

    public bool Equals(Entity? _other) => _other?.handle == handle;
    public override bool Equals(object? _obj) => _obj is Entity other && Equals(other);
    public override int GetHashCode() => handle.GetHashCode();
    public static bool operator ==(Entity? _left, Entity? _right) =>
        ReferenceEquals(_left, _right) || _left is not null && _left.Equals(_right);
    public static bool operator !=(Entity? _left, Entity? _right) => !(_left == _right);
}

public abstract class NativeComponent : Component
{
    internal virtual string nativeName => GetType().Name;
    public override bool isValid => !detached && owner is not null && owner.isValid && NativeBridge.Call<ulong>("Component.Token", owner.handle, nativeName) == attachment;

    /// <summary>Snapshot of all authored fields, using native scene field names and formats.</summary>
    public System.Text.Json.Nodes.JsonObject ReadFields()
    {
        Validate();
        return System.Text.Json.Nodes.JsonNode.Parse(NativeBridge.Call<string>("Component.Read", owner!.handle, nativeName))!.AsObject();
    }

    /// <summary>Apply authored configuration through the native scene codec; unrelated fields are retained.
    /// This is configuration editing, not a physics/animation command API.</summary>
    public void ApplyFields(System.Text.Json.Nodes.JsonObject _fields)
    {
        Validate();
        NativeBridge.Call("Component.Write", owner!.handle, nativeName, _fields.ToJsonString());
    }
    public T GetField<T>(string _name)
    {
        var field = ReadFields()[_name] ?? throw new KeyNotFoundException($"Serialized field '{_name}' is absent on {nativeName}.");
        if (typeof(T) == typeof(string)) return (T)(object)field.ToString();
        string json = field.ToJsonString();
        if (typeof(T) == typeof(Vector2) || typeof(T) == typeof(Vector3) || typeof(T) == typeof(Vector4))
        {
            var v = System.Text.Json.JsonSerializer.Deserialize<float[]>(json)!;
            object value = typeof(T) == typeof(Vector2) ? (object)new Vector2(v[0], v[1]) :
                typeof(T) == typeof(Vector3) ? (object)new Vector3(v[0], v[1], v[2]) : new Vector4(v[0], v[1], v[2], v[3]);
            return (T)value;
        }
        return System.Text.Json.JsonSerializer.Deserialize<T>(json)!;
    }
    public void SetField<T>(string _name, T _value)
    {
        object? serialized = _value switch {
            Vector2 v => new[] { v.X, v.Y },
            Vector3 v => new[] { v.X, v.Y, v.Z },
            Vector4 v => new[] { v.X, v.Y, v.Z, v.W },
            _ => _value
        };
        ApplyFields(new() { [_name] = System.Text.Json.JsonSerializer.SerializeToNode(serialized) });
    }
}
internal sealed class RegisteredNativeComponent(string _name) : NativeComponent
{
    internal override string nativeName => _name;
}
public sealed class Transform : NativeComponent
{
    public override bool isValid => NativeScene.available
        ? !detached && owner is not null && NativeScene.TransformIsValid(owner.handle, attachment)
        : base.isValid;

    public Entity? parent
    {
        get
        {
            Validate();
            return Entity.FromHandle(NativeBridge.Call<ulong>("Transform.Parent", owner!.handle));
        }
    }

    public void SetParent(Entity? _parent, bool _worldPositionStays = true)
    {
        Validate();
        NativeBridge.Call("Transform.SetParent", owner!.handle, _parent?.handle ?? 0, _worldPositionStays);
    }

    public Vector3 position
    {
        get => ReadVector(NativeScene.TransformField.Position, "Transform.Position");
        set => WriteVector(NativeScene.TransformField.Position, "Transform.SetPosition", value);
    }
    public Quaternion rotation
    {
        get => ReadRotation(NativeScene.TransformField.Rotation, "Transform.Rotation");
        set => WriteRotation(NativeScene.TransformField.Rotation, "Transform.SetRotation", value);
    }
    public Vector3 localPosition
    {
        get => ReadVector(NativeScene.TransformField.LocalPosition, "Transform.LocalPosition");
        set => WriteVector(NativeScene.TransformField.LocalPosition, "Transform.SetLocalPosition", value);
    }
    public Quaternion localRotation
    {
        get => ReadRotation(NativeScene.TransformField.LocalRotation, "Transform.LocalRotation");
        set => WriteRotation(NativeScene.TransformField.LocalRotation, "Transform.SetLocalRotation", value);
    }
    public Vector3 localScale
    {
        get => ReadVector(NativeScene.TransformField.LocalScale, "Transform.Scale");
        set => WriteVector(NativeScene.TransformField.LocalScale, "Transform.SetScale", value);
    }
    public void Translate(Vector3 _delta) => position += _delta;

    private ulong m_attachedHandle => !detached && owner is not null ? owner.handle
        : throw new MissingObjectException("Transform is detached or its entity no longer exists.");

    private Vector3 ReadVector(NativeScene.TransformField _field, string _binding)
    {
        if (NativeScene.available)
        {
            var value = NativeScene.ReadTransform(m_attachedHandle, attachment, _field);
            return new(value.x, value.y, value.z);
        }
        Validate();
        return NativeBridge.Call<Vector3>(_binding, owner!.handle);
    }

    private Quaternion ReadRotation(NativeScene.TransformField _field, string _binding)
    {
        if (NativeScene.available)
        {
            var value = NativeScene.ReadTransform(m_attachedHandle, attachment, _field);
            return new(value.x, value.y, value.z, value.w);
        }
        Validate();
        return NativeBridge.Call<Quaternion>(_binding, owner!.handle);
    }

    private void WriteVector(NativeScene.TransformField _field, string _binding, Vector3 _value)
    {
        if (NativeScene.available)
        {
            NativeScene.WriteTransform(m_attachedHandle, attachment, _field, new(_value.X, _value.Y, _value.Z));
            return;
        }
        Validate();
        NativeBridge.Call(_binding, owner!.handle, _value);
    }

    private void WriteRotation(NativeScene.TransformField _field, string _binding, Quaternion _value)
    {
        if (NativeScene.available)
        {
            NativeScene.WriteTransform(m_attachedHandle, attachment, _field, new(_value.X, _value.Y, _value.Z, _value.W));
            return;
        }
        Validate();
        NativeBridge.Call(_binding, owner!.handle, _value);
    }
}
public sealed class Model : NativeComponent
{
    public ModelAsset? asset
    {
        set => ApplyFields(new() { ["ModelAsset"] = new System.Text.Json.Nodes.JsonObject { ["uuid"] = value?.uuid ?? 0 } });
    }

    public Vector4 color
    {
        get
        {
            Validate();
            return NativeBridge.Call<Vector4>("Presentation.Color", owner!.handle);
        }
        set
        {
            Validate();
            NativeBridge.Call("Presentation.SetColor", owner!.handle, value);
        }
    }
}

public sealed class Text : NativeComponent
{
    public Vector4 color
    {
        get => GetField<Vector4>("color");
        set => SetField("color", value);
    }

    public string value
    {
        get
        {
            Validate();
            return NativeBridge.Call<string>("Presentation.Text", owner!.handle);
        }
        set
        {
            Validate();
            NativeBridge.Call("Presentation.SetText", owner!.handle, value);
        }
    }
}
