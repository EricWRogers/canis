#pragma once

#include <Canis/Network.hpp>
#include <Canis/Signal.hpp>

namespace Canis
{
    class NetworkBehaviour : public ScriptableEntity
    {
    public:
        using ScriptableEntity::ScriptableEntity;

        // The network identity and initial transform are available in both callbacks.
        virtual void OnNetworkSpawn() {}
        virtual void OnNetworkDespawn() {}
    };

    // Holds a decoded field value and emits once for each observed change.
    // The receiving stream adapter supplies values in authoritative order.
    template<class T>
    class NetworkField
    {
    public:
        explicit NetworkField(T _initial = {}) : m_value(_initial) {}

        const T &Value() const { return m_value; }

        void Apply(const T &_value)
        {
            if (m_value == _value)
                return;
            m_value = _value;
            changed.Emit(m_value);
        }

        Signal<T> changed;

    private:
        T m_value;
    };
}
