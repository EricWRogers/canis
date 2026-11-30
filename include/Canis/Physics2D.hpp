#pragma once

#include <Canis/Components.hpp>
#include <Canis/Signal.hpp>

namespace Canis
{
    class App;

    // Shape dimensions and center offset are local to the owner's Transform.
    // Contacts use world XY bounds. Quarter-turns preserve exact box geometry.
    struct BoxCollider2D
    {
        static constexpr const char* ScriptName = "Canis::BoxCollider2D";
        Entity* entity = nullptr;
        bool active = true;
        bool isTrigger = false;
        Vector2 offset{0};
        Vector2 size{1};
        Mask layer{1u};
        Mask mask{u32_max};
        Signal<Entity> bodyEntered;
        Signal<Entity> bodyExited;

        void EnsureDependencies();
    };

    struct BoxBounds2D
    {
        Vector2 min, max;
    };

    BoxBounds2D GetWorldBounds(const Transform& transform, const BoxCollider2D& box);

    struct CharacterBody2D
    {
        static constexpr const char* ScriptName = "Canis::CharacterBody2D";
        Entity* entity = nullptr;
        bool active = true;
        Vector2 velocity{0};
        bool onFloor = false;
        bool onWall = false;
        bool onCeiling = false;

        void EnsureDependencies();
        // Motion and velocity use world-space units, with +Y up.
        bool TestMove(Vector2 motion) const;
        void MoveAndSlide(float dt);
    };

    void RegisterPhysics2DComponents(App& app);
}
