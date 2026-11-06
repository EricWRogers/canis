#include <Canis/Steam.hpp>
#include <Canis/Canis.hpp>
#include <Canis/Debug.hpp>
#include <chrono>
#include <memory>
#include <set>
#if CANIS_ENABLE_STEAMWORKS
#include <steam/steam_api.h>
#endif

namespace Canis::Steam
{
namespace
{
bool initialized = false;
#if CANIS_ENABLE_STEAM_ACHIEVEMENTS
class Achievements
{
public:
    Achievements() : received(this, &Achievements::Received), stored(this, &Achievements::Stored) {}
    std::set<std::string> pending, submitted, confirmed;
    bool ready = false, storing = false;
    std::chrono::steady_clock::time_point retry{};
    CCallback<Achievements, UserStatsReceived_t> received;
    CCallback<Achievements, UserStatsStored_t> stored;
    void Received(UserStatsReceived_t* event)
    {
        if (event->m_nGameID != SteamUtils()->GetAppID()) return;
        ready = event->m_eResult == k_EResultOK;
        if (ready) retry = {};
    }
    void Stored(UserStatsStored_t* event)
    {
        if (event->m_nGameID != SteamUtils()->GetAppID()) return;
        storing = false;
        if (event->m_eResult == k_EResultOK)
        {
            confirmed.insert(submitted.begin(), submitted.end());
            for (const auto& name : submitted) pending.erase(name);
        }
        else
        {
            Debug::Warning("Steam achievement upload failed (%d); will retry", int(event->m_eResult));
            ready = false;
        }
        submitted.clear();
    }
    void Poll()
    {
        const auto now = std::chrono::steady_clock::now();
        if (storing || now < retry) return;
        retry = now + std::chrono::seconds(60);
        if (!ready)
        {
            SteamUserStats()->RequestCurrentStats();
            return;
        }
        for (const auto& name : pending)
        {
            bool unlocked = false;
            if (!SteamUserStats()->GetAchievement(name.c_str(), &unlocked))
            {
                Debug::Warning("Steam achievement is unavailable: %s", name.c_str());
                continue;
            }
            if (unlocked || SteamUserStats()->SetAchievement(name.c_str())) submitted.insert(name);
        }
        if (!submitted.empty()) storing = SteamUserStats()->StoreStats();
    }
};
std::unique_ptr<Achievements> achievements;
#endif
}
bool Initialize()
{
#if CANIS_ENABLE_STEAMWORKS
    if (initialized) return true;
    if (!SteamAPI_Init())
    {
        Debug::Log("Steam unavailable; continuing with local progress.");
        return false;
    }
    initialized = true;
#if CANIS_ENABLE_STEAM_ACHIEVEMENTS
    if (!IsEditorRuntimeEnabled() && SteamUserStats())
    {
        achievements = std::make_unique<Achievements>();
        SteamUserStats()->RequestCurrentStats();
    }
#endif
#endif
    return initialized;
}
void UnlockAchievement(const std::string& apiName)
{
#if CANIS_ENABLE_STEAM_ACHIEVEMENTS
    if (achievements && !IsEditorRuntimeEnabled() && !apiName.empty() &&
        !achievements->confirmed.contains(apiName))
    {
        if (achievements->pending.insert(apiName).second)
            achievements->retry = {};
    }
#else
    (void)apiName;
#endif
}
void Poll()
{
#if CANIS_ENABLE_STEAMWORKS
    if (!initialized) return;
    SteamAPI_RunCallbacks();
#if CANIS_ENABLE_STEAM_ACHIEVEMENTS
    if (achievements) achievements->Poll();
#endif
#endif
}
void Shutdown()
{
#if CANIS_ENABLE_STEAMWORKS
#if CANIS_ENABLE_STEAM_ACHIEVEMENTS
    achievements.reset();
#endif
    if (initialized) SteamAPI_Shutdown();
#endif
    initialized = false;
}
}
