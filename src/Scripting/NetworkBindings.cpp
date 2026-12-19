#include <Canis/Scripting/NetworkBindings.hpp>
#include <Canis/Scripting/ManagedComponents.hpp>
#include <Canis/Scripting/NativeBindings.hpp>
#include <Canis/App.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/NetworkPrefabSet.hpp>
#include <Canis/NetworkRequest.hpp>
#include <Canis/NetworkStateStream.hpp>

#include <cmath>
#include <filesystem>
#include <stdexcept>

namespace Canis::Scripting
{
    namespace
    {
        std::string ScenePath(uint64_t _id) {
            auto path = AssetManager::GetPath(UUID(_id));
            if (std::filesystem::path(path).extension() != ".scene" || !std::filesystem::is_regular_file(path))
                throw std::invalid_argument("Expected a scene asset");
            return path;
        }

        void CheckKey(const std::string& _key) {
            if (_key.empty() || _key.size() > 48 ||
                _key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") != std::string::npos)
                throw std::invalid_argument("Expected a network key of 1-48 letters, digits, underscores or hyphens");
        }

        struct ReplicaSets
        {
            uint64_t epoch = 0;
            uint64_t next = 1;
            std::map<uint64_t, NetworkPrefabSet> sets;

            void Refresh(Scene& _scene) {
                if (epoch == _scene.ScriptingEpoch())
                    return;
                sets.clear();
                epoch = _scene.ScriptingEpoch();
            }

            NetworkPrefabSet& Get(Scene& _scene, uint64_t _id) {
                Refresh(_scene);
                return sets.at(_id);
            }
        };

        // Each chunk needs its own key because NetworkSession retains the latest value per key.
        std::string ChunkKey(const std::string& _key, size_t _index) {
            return _index == 0 ? _key : _key + "." + std::to_string(_index);
        }
    }

    void RegisterNetworkBindings(App& _app, std::function<uint64_t(Entity*)> _handle) {
        auto& bindings = NativeBindingRegistry::Get();
        constexpr auto owner = "Canis.Scene";
        auto session = [&_app]() -> NetworkSession& { return _app.GetNetwork(); };

        bindings.Method(owner, "Network", "HostRelay", [session](std::string address, int port, std::string name,
            uint64_t lobby, int capacity) {
            if (port < 1 || port > 65535 || capacity < 2 || capacity > 64)
                throw std::invalid_argument("Invalid relay port or lobby capacity");
            return session().HostRelay(address, uint16_t(port), name, ScenePath(lobby), uint8_t(capacity));
        });
        bindings.Method(owner, "Network", "JoinRelay", [session](std::string address, int code, int port,
            std::string name, uint64_t lobby) {
            if (port < 1 || port > 65535 || code < 1 || code > 999999)
                throw std::invalid_argument("Invalid relay port or lobby code");
            return session().JoinRelay(address, uint32_t(code), uint16_t(port), name, ScenePath(lobby));
        });
        bindings.Method(owner, "Network", "Disconnect", [session]() { session().Disconnect(); });
        bindings.Method(owner, "Network", "Mode", [session]() { return int(session().GetMode()); });
        bindings.Method(owner, "Network", "Phase", [session]() { return int(session().GetPhase()); });
        bindings.Method(owner, "Network", "LocalClientId", [session]() { return uint64_t(session().GetLocalClientId()); });
        bindings.Method(owner, "Network", "LobbyCode", [session]() { return int(session().GetLobbyCode()); });
        bindings.Method(owner, "Network", "LastError", [session]() { return session().GetLastNetworkError(); });
        bindings.Method(owner, "Network", "Players", [session]() {
            auto players = ManagedJson::array();
            for (const auto& player : session().GetPlayers())
                players.push_back({{"id", player.id}, {"name", player.name}, {"host", player.host},
                                   {"ready", player.ready}, {"connected", player.connected}});
            return players.dump();
        });
        bindings.Method(owner, "Network", "StartMatch", [session](uint64_t scene, float duration) {
            if (!std::isfinite(duration) || duration <= 0)
                throw std::invalid_argument("Expected a positive match duration");
            return session().IsHost() && session().GetPhase() == NetworkPhase::Lobby &&
                   session().StartMatch(ScenePath(scene), duration);
        });
        bindings.Method(owner, "Network", "ReturnToLobby", [session]() {
            if (session().IsHost() && session().GetPhase() == NetworkPhase::Match)
                session().ReturnToLobby();
        });

        bindings.Method(owner, "Network", "SendRequest", [session](std::string key, int value) {
            CheckKey(key);
            if (session().GetPhase() == NetworkPhase::Match)
                session().SendGameAction(key, NetworkRequest<int>{key}.Encode(value));
        });
        bindings.Method(owner, "Network", "ConsumeRequests", [session]() {
            auto requests = ManagedJson::array();
            if (session().IsHost())
            {
                for (auto& action : session().ConsumeGameActions())
                {
                    int value;
                    if (NetworkRequest<int>::Decode(action.payload, value))
                        requests.push_back({{"sender", action.senderClientId}, {"key", action.action}, {"value", value}});
                }
            }
            return requests.dump();
        });

        bindings.Method(owner, "Network", "Publish", [session](std::string key, uint64_t revision, std::string data) {
            CheckKey(key);
            if (!session().IsHost() || session().GetPhase() != NetworkPhase::Match)
                throw std::logic_error("Only the host can publish match state");
            auto packets = NetworkStateStream::Pack(revision, data);
            if (packets.empty())
                throw std::invalid_argument("Invalid network state size or revision");
            for (size_t i = 0; i < packets.size(); ++i)
                session().PublishGameState(ChunkKey(key, i), packets[i]);
        });
        bindings.Method(owner, "Network", "Read", [session](std::string key, uint64_t revision) -> std::string {
            CheckKey(key);
            std::string packet, data;
            if (!session().TryGetGameState(key, packet))
                return {};

            const auto count = NetworkStateStream::PacketCount(packet, revision);
            NetworkStateStream::Assembly assembly;
            for (size_t i = 0; i < count; ++i)
            {
                if (i && !session().TryGetGameState(ChunkKey(key, i), packet))
                    break;
                if (assembly.Accept(packet, revision, data))
                    return std::to_string(revision) + "\n" + data;
            }
            return {};
        });

        auto replicas = std::make_shared<ReplicaSets>();
        bindings.Method(owner, "NetworkPrefabs", "Create", [replicas, &_app]() {
            replicas->Refresh(_app.scene);
            const auto id = replicas->next++;
            replicas->sets.try_emplace(id);
            return id;
        });
        bindings.Method(owner, "NetworkPrefabs", "Release", [replicas](uint64_t set) {
            replicas->sets.erase(set);
        });
        bindings.Method(owner, "NetworkPrefabs", "Spawn", [replicas, &_app, _handle, session](uint64_t set,
            uint64_t id, uint64_t client, uint64_t prefab, Vector3 position, Quaternion rotation) {
            if (!id || id > UINT32_MAX || client > UINT32_MAX || !std::isfinite(glm::length(position)) ||
                !std::isfinite(glm::length(rotation)) || glm::length(rotation) < 1e-6f)
                throw std::invalid_argument("Invalid network spawn");
            ScenePath(prefab);
            auto& group = replicas->Get(_app.scene, set);
            auto role = session().IsHost() ? NetworkReplicaRole::Authority : NetworkReplicaRole::Guest;
            auto entity = group.Spawn(_app.scene, {uint32_t(id), uint32_t(client), SceneAssetHandle{UUID(prefab), ""},
                                      position, glm::normalize(rotation)}, role, session().GetLocalClientId());
            return _handle(entity.TryGet());
        });
        bindings.Method(owner, "NetworkPrefabs", "Find", [replicas, &_app, _handle](uint64_t set, uint64_t id) {
            if (id > UINT32_MAX)
                throw std::invalid_argument("Invalid network object ID");
            return _handle(replicas->Get(_app.scene, set).Find(uint32_t(id)).TryGet());
        });
        bindings.Method(owner, "NetworkPrefabs", "Despawn", [replicas, &_app](uint64_t set, uint64_t id) {
            return id <= UINT32_MAX && replicas->Get(_app.scene, set).Despawn(uint32_t(id));
        });
    }
}
