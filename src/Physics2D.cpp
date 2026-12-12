#include <Canis/Physics2D.hpp>
#include <Canis/TileMap2D.hpp>
#include <Canis/App.hpp>
#include <Canis/ConfigHelper.hpp>
#include <Canis/Math.hpp>
#include <Canis/System.hpp>

#include <algorithm>
#include <cmath>

namespace Canis
{
    namespace
    {
        using Bounds = BoxBounds2D;

        glm::mat3 PlaneTransform(const Transform& transform)
        {
            const auto m = transform.GetModelMatrix();
            return glm::mat3(Vector3(m[0].x, m[0].y, 0), Vector3(m[1].x, m[1].y, 0),
                             Vector3(m[3].x, m[3].y, 1));
        }

        Bounds TransformedBox(const glm::mat3& matrix, Vector2 offset, Vector2 halfSize)
        {
            const Vector2 center(matrix * Vector3(offset, 1));
            const Vector2 extent = glm::abs(Vector2(matrix[0])) * halfSize.x +
                                   glm::abs(Vector2(matrix[1])) * halfSize.y;
            return {center - extent, center + extent};
        }

        bool Overlaps(const Bounds& a, const Bounds& b)
        {
            return a.min.x < b.max.x && a.max.x > b.min.x && a.min.y < b.max.y && a.max.y > b.min.y;
        }

        bool CanCollide(const BoxCollider2D& a, const BoxCollider2D& b)
        {
            return (a.mask & b.layer) && (b.mask & a.layer);
        }

        bool Enabled(const BoxCollider2D& box, const Transform& transform)
        {
            return box.active && box.entity && box.entity->IsValid() && transform.IsActiveInHierarchy() &&
                   box.size.x != 0 && box.size.y != 0;
        }

        struct Sweep
        {
            float travel;
            bool hit = false;
        };

        void Clip(Sweep& result, const Bounds& body, const Bounds& obstacle, int axis, float direction)
        {
            const int across = 1 - axis;
            // Exclude grazing the top of an adjacent floor tile while traveling
            // sideways. The tolerance absorbs quarter-turn transform roundoff.
            constexpr float epsilon = 0.00003f;
            if (body.min[across] >= obstacle.max[across] - epsilon ||
                body.max[across] <= obstacle.min[across] + epsilon)
                return;
            const float gap = direction > 0 ? obstacle.min[axis] - body.max[axis]
                                            : body.min[axis] - obstacle.max[axis];
            if (gap >= -epsilon && gap <= std::abs(result.travel))
            {
                result.travel = direction * Max(0.0f, gap);
                result.hit = true;
            }
        }

        void ClipTileMap(Sweep& result, const Bounds& body, const Bounds& swept, int axis, float direction,
                         const TileMap2D& map, const Transform& transform)
        {
            if (map.columns <= 0 || map.rows <= 0 || map.tileSize <= 0)
                return;
            const auto world = PlaneTransform(transform);
            if (std::abs(glm::determinant(world)) < 1e-8f)
                return;
            const auto local = TransformedBox(glm::inverse(world), (swept.min + swept.max) * 0.5f,
                                              (swept.max - swept.min) * 0.5f);
            const float size = static_cast<float>(map.tileSize);
            // Include both cells on an exact grid line for endpoint contacts.
            const int firstX = Max(0, static_cast<int>(std::ceil(local.min.x / size)) - 1);
            const int lastX = Min(map.columns - 1, static_cast<int>(std::floor(local.max.x / size)));
            const int firstY = Max(0, static_cast<int>(std::ceil(-local.max.y / size)) - 1);
            const int lastY = Min(map.rows - 1, static_cast<int>(std::floor(-local.min.y / size)));
            for (int row = firstY; row <= lastY; ++row)
                for (int column = firstX; column <= lastX; ++column)
                    if (map.IsSolid(column, row))
                    {
                        const Vector2 center((column + 0.5f) * size, -(row + 0.5f) * size);
                        Clip(result, body, TransformedBox(world, center, Vector2(size * 0.5f)), axis, direction);
                    }
        }

        Sweep SweepAxis(Entity& owner, const BoxCollider2D& collider, const Bounds& body, int axis, float distance)
        {
            Sweep result{distance};
            if (distance == 0)
                return result;
            const float direction = distance > 0 ? 1.0f : -1.0f;
            auto& registry = owner.scene.GetRegistry();
            const auto boxes = registry.view<const BoxCollider2D, const Transform>();
            for (const auto [handle, other, transform] : boxes.each())
            {
                if (handle != owner.GetHandle() && !other.isTrigger && CanCollide(collider, other) &&
                    Enabled(other, transform))
                    Clip(result, body, GetWorldBounds(transform, other), axis, direction);
            }
            Bounds swept = body;
            swept.min[axis] += Min(0.0f, distance);
            swept.max[axis] += Max(0.0f, distance);
            const auto maps = registry.view<const TileMap2D, const Transform>();
            for (const auto [handle, map, transform] : maps.each())
                if (handle != owner.GetHandle() && map.active && (collider.mask & map.collisionLayer) &&
                    transform.IsActiveInHierarchy())
                    ClipTileMap(result, body, swept, axis, direction, map, transform);
            return result;
        }

        struct Motion
        {
            Vector2 travel{0};
            bool hitX = false;
            bool hitY = false;
        };

        Motion SweepCharacter(const CharacterBody2D& character, Vector2 motion)
        {
            if (!character.active || !character.entity)
                return {};
            auto& owner = *character.entity;
            const auto* collider = owner.TryGetComponent<BoxCollider2D>();
            const auto* transform = owner.TryGetComponent<Transform>();
            if (!collider || !transform || !Enabled(*collider, *transform) || collider->isTrigger)
                return {};
            Bounds bounds = GetWorldBounds(*transform, *collider);
            // Gravity meets a resting floor at the start of the step. Resolve
            // that contact before sliding horizontally off the end of a ledge.
            const int firstAxis = character.onFloor && motion.y < 0 ? 1 : 0;
            Sweep axes[2]{};
            for (int axis : {firstAxis, 1 - firstAxis})
            {
                axes[axis] = SweepAxis(owner, *collider, bounds, axis, motion[axis]);
                bounds.min[axis] += axes[axis].travel;
                bounds.max[axis] += axes[axis].travel;
            }
            return {{axes[0].travel, axes[1].travel}, axes[0].hit, axes[1].hit};
        }

        using Pair = std::pair<entt::entity, entt::entity>;

        std::set<Pair> DetectOverlaps(entt::registry& registry)
        {
            std::set<Pair> overlaps;
            auto boxes = registry.view<const BoxCollider2D, const Transform>();
            for (const auto [sensorId, sensor, transform] : boxes.each())
            {
                if (!sensor.isTrigger || !Enabled(sensor, transform))
                    continue;
                const Bounds area = GetWorldBounds(transform, sensor);
                for (const auto [bodyId, body, bodyTransform] : boxes.each())
                    if (!body.isTrigger && CanCollide(sensor, body) && Enabled(body, bodyTransform) &&
                        Overlaps(area, GetWorldBounds(bodyTransform, body)))
                        overlaps.emplace(sensorId, bodyId);
            }
            return overlaps;
        }

        void NotifyTrigger(Scene& scene, const Pair& pair, bool entered)
        {
            Entity sensor{scene, pair.first}, body{scene, pair.second};
            auto* collider = sensor.TryGetComponent<BoxCollider2D>();
            if (!collider || !body)
                return;
            // An earlier listener may have removed either participant.
            if (entered)
            {
                const auto* other = body.TryGetComponent<BoxCollider2D>();
                const auto* sensorTransform = sensor.TryGetComponent<Transform>();
                const auto* bodyTransform = body.TryGetComponent<Transform>();
                if (!other || !sensorTransform || !bodyTransform || !collider->isTrigger || other->isTrigger ||
                    !CanCollide(*collider, *other) || !Enabled(*collider, *sensorTransform) || !Enabled(*other, *bodyTransform))
                    return;
            }
            (entered ? collider->bodyEntered : collider->bodyExited).Emit(body);
        }
    }

    BoxBounds2D GetWorldBounds(const Transform& transform, const BoxCollider2D& box)
    {
        return TransformedBox(PlaneTransform(transform), box.offset, glm::abs(box.size) * 0.5f);
    }

    void BoxCollider2D::EnsureDependencies()
    {
        if (entity)
            entity->GetOrAddComponent<Transform>();
    }

    void CharacterBody2D::EnsureDependencies()
    {
        if (entity)
            entity->GetOrAddComponent<BoxCollider2D>();
    }

    bool CharacterBody2D::TestMove(Vector2 motion) const
    {
        const auto result = SweepCharacter(*this, motion);
        return result.hitX || result.hitY;
    }

    void CharacterBody2D::MoveAndSlide(float dt)
    {
        Validate(dt);
        if (!entity || dt <= 0)
            return;
        const Motion result = SweepCharacter(*this, velocity * dt);
        onWall = result.hitX;
        onFloor = result.hitY && velocity.y < 0;
        onCeiling = result.hitY && velocity.y > 0;
        if (result.hitX) velocity.x = 0;
        if (result.hitY) velocity.y = 0;
        if (result.travel != Vector2(0))
        {
            auto& transform = entity->GetComponent<Transform>();
            transform.SetGlobalPosition(transform.GetGlobalPosition() + Vector3(result.travel, 0));
        }
    }

    void Scene::RunFixedUpdates(float deltaTime, const std::vector<ScriptHandle<ScriptableEntity>>& frameScripts)
    {
        Validate(deltaTime);
        if (deltaTime <= 0)
            return;
        std::vector<System*> systems;
        for (auto* system : m_updateSystems)
            if (system->UsesFixedUpdate())
                systems.push_back(system);
        std::vector<ScriptHandle<ScriptableEntity>> scripts;
        for (const auto& handle : frameScripts)
            if (auto* script = handle.TryGet(); script && script->UsesFixedUpdate())
                scripts.push_back(handle);
        if (scripts.empty() && systems.empty() && m_registry.view<BoxCollider2D>().empty() && m_triggerOverlaps.empty())
        {
            m_fixedAccumulator = 0;
            return;
        }

        constexpr double step = 1.0 / 60.0;
        // Bound catch-up after a suspended window or a debugger stop.
        m_fixedAccumulator += Min(static_cast<double>(deltaTime), 1.0);
        while (m_fixedAccumulator + 1e-9 >= step && !m_paused)
        {
            m_fixedAccumulator = Max(0.0, m_fixedAccumulator - step);
            // Detect at the start of the tick, deliver after all movement. A
            // teleport in a listener becomes visible to the next fixed tick.
            auto contacts = DetectOverlaps(m_registry);
            std::vector<std::pair<Pair, bool>> events;
            for (const auto& pair : m_triggerOverlaps)
                if (!contacts.contains(pair)) events.emplace_back(pair, false);
            for (const auto& pair : contacts)
                if (!m_triggerOverlaps.contains(pair)) events.emplace_back(pair, true);
            m_triggerOverlaps = std::move(contacts);
            for (auto* system : systems)
                system->FixedUpdate(m_registry, static_cast<float>(step));
            for (const auto& handle : scripts)
            {
                auto* script = handle.TryGet();
                if (script && script->m_onReadyCalled && script->entity.IsActive())
                    script->FixedUpdate(static_cast<float>(step));
            }
            for (const auto& [pair, entered] : events)
                NotifyTrigger(*this, pair, entered);
            if (app && !app->GetPendingScenePath().empty())
                break;
        }
    }

    void RegisterPhysics2DComponents(App& app)
    {
        static ComponentConf box, character;
        box = {};
        REGISTER_PROPERTY(box, BoxCollider2D, active);
        REGISTER_PROPERTY(box, BoxCollider2D, isTrigger);
        REGISTER_PROPERTY(box, BoxCollider2D, size);
        REGISTER_PROPERTY(box, BoxCollider2D, offset);
        REGISTER_PROPERTY(box, BoxCollider2D, layer);
        REGISTER_PROPERTY(box, BoxCollider2D, mask);
        REGISTER_PROPERTY(box, BoxCollider2D, bodyEntered);
        REGISTER_PROPERTY(box, BoxCollider2D, bodyExited);
        DEFAULT_COMPONENT_CONFIG_AND_REQUIRED(box, BoxCollider2D, Transform);
        box.DEFAULT_DRAW_COMPONENT_INSPECTOR(BoxCollider2D);
        app.RegisterComponent(box);

        character = {};
        REGISTER_PROPERTY(character, CharacterBody2D, active);
        DEFAULT_COMPONENT_CONFIG_AND_REQUIRED(character, CharacterBody2D, Transform, BoxCollider2D);
        character.DEFAULT_DRAW_COMPONENT_INSPECTOR(CharacterBody2D);
        app.RegisterComponent(character);
    }
}
