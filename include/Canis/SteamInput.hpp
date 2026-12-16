#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
namespace Canis {
class InputActionSystem;
namespace SteamInputPlatform {
// Backend-independent activity tracker; unchanged held samples are not new use.
class ControllerActivity {
public:
    void Sample(uint64_t controller, const std::vector<float>& values);
    void MarkUsed(uint64_t controller);
    uint64_t Select(const std::vector<uint64_t>& connected, uint64_t current);
private:
    std::unordered_map<uint64_t, std::vector<float>> samples;
    std::vector<uint64_t> useOrder;
};
// Initialize before SDL so its Steam cooperation can identify emulated devices.
bool Initialize();
void Shutdown();
void Poll(InputActionSystem& actions, const std::vector<uint64_t>& sdlSteamHandles);
// Optional SDL identity for an actual activity event since the previous poll,
// not the last connected or continuously held controller.
void Poll(InputActionSystem& actions, const std::vector<uint64_t>& sdlSteamHandles, uint64_t lastUsedSDLController);
bool OwnsController(uint64_t steamHandle);
bool ShowBindingPanel();
const char* Status();
}
}
