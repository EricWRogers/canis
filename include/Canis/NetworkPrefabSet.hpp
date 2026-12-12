#pragma once

#include <Canis/Network.hpp>

#include <unordered_map>

namespace Canis
{
    enum class NetworkReplicaRole
    {
        Authority,
        Guest
    };

    struct NetworkPrefabSpawn
    {
        NetworkObjectId id = 0;
        NetworkClientId owner = 0;
        SceneAssetHandle prefab;
        Vector3 position{0};
        Quaternion rotation{1, 0, 0, 0};
    };

    // Materializes a stream of confirmed prefab spawns in a scene. IDs are scoped
    // to this set and its generation. Transport adapters supply confirmed records.
    class NetworkPrefabSet
    {
    public:
        NetworkPrefabSet() = default;
        NetworkPrefabSet(const NetworkPrefabSet &) = delete;
        NetworkPrefabSet &operator=(const NetworkPrefabSet &) = delete;
        ~NetworkPrefabSet();

        void Begin(std::uint64_t _generation);
        Entity Spawn(Scene &_scene, const NetworkPrefabSpawn &_spawn, NetworkReplicaRole _role,
                     NetworkClientId _localClient);
        bool Despawn(NetworkObjectId _id);
        Entity Find(NetworkObjectId _id) const;

    private:
        std::unordered_map<NetworkObjectId, Entity> m_entities;
        std::uint64_t m_generation = 0;
    };
}
