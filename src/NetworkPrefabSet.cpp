#include <Canis/NetworkPrefabSet.hpp>
#include <Canis/NetworkBehaviour.hpp>
#include <Canis/Components.hpp>
#include <Canis/Scene.hpp>

namespace Canis
{
    namespace
    {
        void NotifyNetworkLifecycle(Entity _entity, void (NetworkBehaviour::*_callback)())
        {
            if (!_entity)
                return;
            for (const auto &handle : _entity.GetScripts())
                if (auto *script = dynamic_cast<NetworkBehaviour *>(handle.TryGet()))
                    InvokeSignalAction(*script, [&] { (script->*_callback)(); });
        }
    }

    NetworkPrefabSet::~NetworkPrefabSet()
    {
        while (!m_entities.empty())
            Despawn(m_entities.begin()->first);
    }

    void NetworkPrefabSet::Begin(std::uint64_t _generation)
    {
        if (m_generation == _generation)
            return;
        while (!m_entities.empty())
            Despawn(m_entities.begin()->first);
        m_generation = _generation;
    }

    Entity NetworkPrefabSet::Find(NetworkObjectId _id) const
    {
        const auto found = m_entities.find(_id);
        return found == m_entities.end() ? Entity(nullptr) : found->second;
    }

    Entity NetworkPrefabSet::Spawn(Scene &_scene, const NetworkPrefabSpawn &_spawn, NetworkReplicaRole _role,
                                   NetworkClientId _localClient)
    {
        if (!_spawn.id || _spawn.prefab.Empty())
            return nullptr;
        if (auto existing = Find(_spawn.id))
            return existing;

        const auto roots = _scene.Instantiate(_spawn.prefab);
        if (roots.size() != 1)
        {
            for (auto *root : roots)
                root->Destroy();
            return nullptr;
        }

        auto &root = *roots.front();
        auto *transform = root.TryGetComponent<Transform>();
        if (!transform)
            transform = root.AddComponent<Transform>();
        transform->position = _spawn.position;
        transform->rotation = _spawn.rotation;
        auto *identity = root.TryGetComponent<NetworkIdentity>();
        if (!identity)
            identity = root.AddComponent<NetworkIdentity>();
        identity->netId = _spawn.id;
        identity->ownerClientId = _spawn.owner;
        identity->serverOwned = !_spawn.owner;
        identity->localOwned = _spawn.owner ? _spawn.owner == _localClient : _role == NetworkReplicaRole::Authority;
        identity->replicateTransform = false;
        identity->prefab = _spawn.prefab;

        const Entity replica = root;
        m_entities.insert_or_assign(_spawn.id, replica);
        _scene.ForceReady(root);
        NotifyNetworkLifecycle(replica, &NetworkBehaviour::OnNetworkSpawn);
        return replica;
    }

    bool NetworkPrefabSet::Despawn(NetworkObjectId _id)
    {
        const auto found = m_entities.find(_id);
        if (found == m_entities.end())
            return false;
        auto entity = found->second;
        m_entities.erase(found);
        NotifyNetworkLifecycle(entity, &NetworkBehaviour::OnNetworkDespawn);
        if (entity)
        {
            entity.SetActive(false);
            entity.Destroy();
        }
        return true;
    }
}
