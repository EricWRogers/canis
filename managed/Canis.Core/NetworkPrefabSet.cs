using System.Numerics;

namespace Canis;

/// <summary>Scene-local native replicas. Create in Start and dispose on destruction.
/// The host decides which IDs exist. Call Spawn on each peer after accepting the state.</summary>
public sealed class NetworkPrefabSet : IDisposable
{
    private ulong m_handle = NativeBridge.Call<ulong>("NetworkPrefabs.Create");

    private ulong handle => m_handle != 0 ? m_handle : throw new ObjectDisposedException(nameof(NetworkPrefabSet));

    public Entity Spawn(uint _id, PrefabAsset _prefab, Vector3 _position, uint _owner = 0, Quaternion? _rotation = null) {
        ulong id = NativeBridge.Call<ulong>("NetworkPrefabs.Spawn", handle, (ulong)_id, (ulong)_owner,
            _prefab.uuid, _position, _rotation ?? Quaternion.Identity);
        var root = Entity.FromHandle(id) ?? throw new InvalidOperationException("Network prefabs require a single root.");
        ComponentStore.SynchronizeSpawned();
        return root;
    }

    public Entity? Find(uint _id) =>
        Entity.FromHandle(NativeBridge.Call<ulong>("NetworkPrefabs.Find", handle, (ulong)_id));

    public bool Despawn(uint _id) => NativeBridge.Call<bool>("NetworkPrefabs.Despawn", handle, (ulong)_id);

    public void Dispose() {
        if (m_handle == 0)
            return;

        NativeBridge.Call("NetworkPrefabs.Release", m_handle);
        m_handle = 0;
    }
}
