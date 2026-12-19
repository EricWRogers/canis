using System.Numerics;
using System.Text.Json;
namespace Canis;

public static class Prefabs
{
    /// <summary>Apply a world pose to each root, preserving authored offsets and child transforms.</summary>
    public static Entity[] Instantiate(PrefabAsset _prefab, Vector3 _position, Quaternion _rotation, Vector3? _scale = null)
    {
        var entities = Instantiate(_prefab);
        foreach (var entity in entities)
        {
            if (entity.GetComponent<Transform>() is not { parent: null } root) continue;
            root.position = _position + Vector3.Transform(root.localPosition, _rotation);
            root.rotation = _rotation * root.localRotation;
            if (_scale is { } scale) root.localScale *= scale;
        }
        return entities;
    }

    public static Entity[] Instantiate(PrefabAsset _prefab, Entity? _parent=null) {
        ArgumentNullException.ThrowIfNull(_prefab);
        var handles=JsonSerializer.Deserialize<ulong[]>(NativeBridge.Call<string>("Scene.Instantiate",_prefab.uuid))!;
        var entities=handles.Select(h=>Entity.FromHandle(h)!).ToArray();
        ComponentStore.SynchronizeSpawned();
        foreach(var entity in entities)if(entity.GetComponent<Transform>() is {} t && t.parent is null && _parent is not null)t.SetParent(_parent,false);
        return entities;
    }
}

/// <summary>Owns its entities. Call Release once per rental and Dispose at owner teardown.</summary>
public sealed class EntityPool(Func<Entity> _create, int _capacity=16, Action<Entity>? _onRent=null, Action<Entity>? _onRelease=null) : IDisposable
{
    private readonly HashSet<Entity> m_owned=[];
    private readonly HashSet<Entity> m_rented=[];
    private readonly Stack<Entity> m_available=[];
    private bool m_disposed;
    public Entity Rent() {
        ObjectDisposedException.ThrowIf(m_disposed,this);
        Entity? entity=null;
        while(m_available.Count>0 && entity is null){var next=m_available.Pop();if(next.isValid)entity=next;else m_owned.Remove(next);}
        if(entity is null){entity=_create();if(entity is null || !entity.isValid)throw new InvalidOperationException("Pool factory returned an invalid entity");if(!m_owned.Add(entity))throw new InvalidOperationException("Pool factory returned an entity already owned by this pool");}
        m_rented.Add(entity);entity.active=true;
        try {_onRent?.Invoke(entity);return entity;}catch{Release(entity);throw;}
    }
    public void Release(Entity _entity) {
        ObjectDisposedException.ThrowIf(m_disposed,this);
        if(!m_rented.Remove(_entity))throw new InvalidOperationException("Entity is not rented from this pool");
        if(!_entity.isValid){m_owned.Remove(_entity);return;}
        try {_onRelease?.Invoke(_entity);}finally {
            if(_entity.isValid)_entity.active=false;
            if(_entity.isValid && m_available.Count<Math.Max(0,_capacity))m_available.Push(_entity);
            else {if(_entity.isValid)_entity.Destroy();m_owned.Remove(_entity);}
        }
    }
    public void Dispose(){if(m_disposed)return;m_disposed=true;foreach(var e in m_owned)if(e.isValid)e.Destroy();m_owned.Clear();m_rented.Clear();m_available.Clear();}
}
