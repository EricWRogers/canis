#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>

namespace Canis
{
    // One ordered stream of commands. The sender supplies the transport and
    // the host acknowledges a command after handling it. Identical pending
    // requests share an entry until the host acknowledges them.
    class NetworkCommandQueue
    {
    public:
        struct Command
        {
            std::uint64_t sequence;
            std::string name;
            std::string payload;
        };

        bool Enqueue(const std::string &_name, const std::string &_payload)
        {
            for (const auto &pending : m_pending)
                if (pending.command.name == _name && pending.command.payload == _payload)
                    return true;

            if (m_pending.size() >= maxPending)
                return false;

            m_pending.push_back({{++m_sequence, _name, _payload}});
            return true;
        }

        void Acknowledge(std::uint64_t _sequence)
        {
            while (!m_pending.empty() && m_pending.front().command.sequence <= _sequence)
                m_pending.pop_front();
        }

        // The result remains valid until this command is acknowledged or the queue is reset.
        const Command *Update(float _deltaTime, unsigned &_deliveryFailures)
        {
            if (m_pending.empty())
                return nullptr;

            auto &pending = m_pending.front();
            pending.age += _deltaTime;
            pending.retry -= _deltaTime;
            if (pending.age > timeoutSeconds)
            {
                _deliveryFailures += static_cast<unsigned>(m_pending.size());
                m_pending.clear();
                return nullptr;
            }
            if (pending.retry > 0)
                return nullptr;

            pending.retry = retrySeconds;
            return &pending.command;
        }

    private:
        static constexpr std::size_t maxPending = 32;
        static constexpr float retrySeconds = .1f;
        static constexpr float timeoutSeconds = 8.0f;

        struct Pending
        {
            Command command;
            float age = 0;
            float retry = 0;
        };

        std::deque<Pending> m_pending;
        std::uint64_t m_sequence = 0;
    };
}
