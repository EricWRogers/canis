#pragma once
#include <string>

namespace Canis::Steam
{
    // Owns the shared Steamworks lifecycle for input and achievements.
    bool Initialize();
    void Poll();
    void Shutdown();
    // Queued until stats are available; ignored in editor sessions.
    void UnlockAchievement(const std::string& apiName);
}
