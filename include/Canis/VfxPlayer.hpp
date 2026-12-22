#pragma once
#include <Canis/VfxGraph.hpp>
namespace Canis {
class Entity;
struct VfxPlayer {
    static constexpr const char *ScriptName = "Canis::VfxPlayer";
    Entity *entity = nullptr;
    std::string graphPath;
    float simulationSpeed = 1;
    bool playing = true;
    std::shared_ptr<VfxSystem> simulation;
    std::string loadedPath;
    VfxPlayer() = default;
    explicit VfxPlayer(Entity &owner) : entity(&owner) {}
    void Create() {}
    void Destroy() { simulation.reset(); }
    void Play() {
        playing = true;
        if (simulation)
            simulation->Restart();
    }
    void Stop() {
        playing = false;
        simulation.reset();
        loadedPath.clear();
    }
};
} // namespace Canis
