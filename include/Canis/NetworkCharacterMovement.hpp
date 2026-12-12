#pragma once

#include <Canis/Math.hpp>

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <utility>
#include <deque>
#include <optional>

namespace Canis
{
    template<class Input>
    class NetworkInputBuffer
    {
    public:
        template<class Merge>
        void Stage(const Input &_input, Merge _merge)
        {
            m_latest = _input;
            m_pending = m_pending ? _merge(_input, *m_pending) : _input;
        }

        bool HasInput() const { return m_latest.has_value(); }
        const Input &Latest() const { return *m_latest; }
        const Input &Peek() const { return m_pending ? *m_pending : *m_latest; }

        Input Take()
        {
            const Input result = Peek();
            DiscardPending();
            return result;
        }

        void DiscardPending() { m_pending.reset(); }

    private:
        std::optional<Input> m_latest;
        std::optional<Input> m_pending;
    };

    // Advances a stable render clock between snapshots received at variable intervals.
    template<class Frame, int TickRate, int DelayTicks>
    class NetworkMovementHistory
    {
    public:
        void Clear() { m_frames.clear(); }
        const Frame *Latest() const { return m_frames.empty() ? nullptr : &m_frames.back(); }

        void Append(Frame _frame)
        {
            if (m_frames.empty())
                m_renderTick = _frame.tick - DelayTicks;
            else if (_frame.tick < m_frames.back().tick)
                return;
            else if (_frame.tick == m_frames.back().tick)
                m_frames.pop_back();

            m_frames.push_back(std::move(_frame));
            if (m_frames.size() > TickRate / 5)
                m_frames.pop_front();
        }

        void Advance(float _deltaTime)
        {
            if (m_frames.empty())
                return;
            const double latest = m_frames.back().tick;
            const float drift = static_cast<float>(latest - DelayTicks - m_renderTick);
            const float speed = Clamp(1.f + drift * .075f, .75f, 1.25f);
            m_renderTick = std::clamp(m_renderTick + _deltaTime * TickRate * speed, latest - 3 * DelayTicks, latest);
        }

        struct Sample
        {
            const Frame *from = nullptr;
            const Frame *to = nullptr;
            float weight = 0;
        };

        Sample AroundRenderTick() const
        {
            if (m_frames.empty())
                return {};
            auto right = std::ranges::upper_bound(m_frames, m_renderTick, {}, &Frame::tick);
            if (right == m_frames.end())
                --right;
            const auto left = right == m_frames.begin() || m_renderTick >= right->tick ? right : std::prev(right);
            const float weight = left == right ? 0.f :
                static_cast<float>((m_renderTick - left->tick) / (right->tick - left->tick));
            return {&*left, &*right, weight};
        }

    private:
        std::deque<Frame> m_frames;
        double m_renderTick = 0;
    };

    // The game supplies a movement step for its own character state and input.
    // The owner predicts locally, then replays outstanding input after a correction.
    template<class State, class Input>
    class NetworkCharacterMovement
    {
    public:
        template<class Simulate>
        void Confirm(const State &_state, std::uint64_t _acknowledged, bool _continuous, Simulate _simulate)
        {
            const Vector3 previous = m_predicted ? m_predicted->position + m_correction : _state.position;
            m_predicted = _state;

            if (!_continuous)
            {
                m_inputs.clear();
                m_correction = {};
                m_renderRemainder = 0;
                return;
            }

            while (!m_inputs.empty() && m_inputs.front().sequence <= _acknowledged)
                m_inputs.pop_front();
            for (const auto &move : m_inputs)
                _simulate(*m_predicted, move.input, move.deltaTime);

            const auto error = previous - m_predicted->position;
            m_correction = Length(error) < correctionLimit ? error : Vector3{0};
        }

        template<class Simulate>
        void Step(std::uint64_t _sequence, const Input &_input, float _deltaTime, Simulate _simulate)
        {
            if (!m_predicted)
                return;

            m_step = _deltaTime;
            m_renderRemainder -= _deltaTime;
            m_inputs.push_back({_sequence, _input, _deltaTime});
            if (m_inputs.size() > historyLimit)
                m_inputs.pop_front();
            _simulate(*m_predicted, _input, _deltaTime);
        }

        template<class Simulate>
        std::optional<Vector3> View(const Input &_input, float _deltaTime, Simulate _simulate)
        {
            if (!m_predicted)
                return std::nullopt;

            const float deltaTime = Clamp(_deltaTime, 0.f, .1f);
            m_renderRemainder = Clamp(m_renderRemainder + deltaTime, 0.f, m_step);
            m_correction *= Exp(-correctionSpeed * deltaTime);

            // Render a fractional step without changing the input history.
            auto next = *m_predicted;
            _simulate(next, _input, m_step);
            Vector3 position;
            Lerp(position, m_predicted->position, next.position, m_renderRemainder / m_step);
            return position + m_correction;
        }

        static constexpr std::size_t historyLimit = 64;
        static constexpr float correctionLimit = .65f;
        static constexpr float correctionSpeed = 18.f;

    private:
        struct Move
        {
            std::uint64_t sequence;
            Input input;
            float deltaTime;
        };

        std::deque<Move> m_inputs;
        std::optional<State> m_predicted;
        Vector3 m_correction{0};
        float m_renderRemainder = 0;
        float m_step = 1.f / 120.f;
    };
}
