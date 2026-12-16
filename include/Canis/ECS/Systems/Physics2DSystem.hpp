#pragma once

#include <Canis/Components.hpp>
#include <Canis/System.hpp>

#include <set>
#include <utility>
#include <vector>

namespace Canis
{
    class App;

    struct BoxBounds2D
    {
        Vector2 min, max;
    };

    BoxBounds2D GetWorldBounds(const Transform& transform, const BoxCollider2D& box);

    class Physics2DSystem final : public System
    {
    public:
        explicit Physics2DSystem(Scene& owner);
        bool UsesFixedUpdate() const override;
        void FixedUpdate(entt::registry& registry, float dt) override;
        void PostFixedUpdate(entt::registry& registry, float dt) override;
        void Reset();

    private:
        using Pair = std::pair<entt::entity, entt::entity>;
        std::set<Pair> m_overlaps;
        std::vector<std::pair<Pair, bool>> m_events;
    };

    void RegisterPhysics2DComponents(App& app);
}
