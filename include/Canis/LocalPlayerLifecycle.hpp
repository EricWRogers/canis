#pragma once

#include <Canis/Network.hpp>
#include <Canis/Signal.hpp>

namespace Canis
{
    struct LocalPlayer
    {
        NetworkClientId id = 0;
        Entity rig = nullptr;
    };

    // Emits when a player takes control of a rig, loses it, or changes scenes.
    // Offline games can bind their own local player ID through the same API.
    class LocalPlayerLifecycle
    {
    public:
        void Bind(NetworkClientId _id, Entity _rig)
        {
            if (!_id || !_rig)
            {
                Clear();
                return;
            }

            if (m_player.id == _id && m_player.rig == _rig)
                return;

            Clear();
            m_player = {_id, _rig};
            ready.Emit(m_player);
        }

        void Clear()
        {
            if (!m_player.id)
                return;

            const auto previous = m_player;
            m_player = {};
            lost.Emit(previous);
        }

        Signal<LocalPlayer> ready;
        Signal<LocalPlayer> lost;

    private:
        LocalPlayer m_player;
    };
}
