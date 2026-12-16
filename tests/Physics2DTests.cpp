#include <Canis/App.hpp>
#include <Canis/Editor.hpp>
#include <Canis/Components.hpp>
#include <Canis/System.hpp>
#include <Canis/TileMap2D.hpp>

#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace Canis;
namespace
{
    constexpr float tick = 1.0f / 60.0f;

    void Check(bool value, const char* message)
    {
        if (!value)
            throw std::runtime_error(message);
    }

    void Movement()
    {
        Scene scene;
        auto terrain = scene.CreateEntity("Terrain");
        terrain.AddComponent<Transform>()->position = {10, -4, 0};
        auto& map = *terrain.AddComponent<TileMap2D>();
        map.Resize(5, 3);
        for (int x = 0; x < 5; ++x) map.SetCell(x, 2, 1);
        map.SetCell(3, 1, 1);

        auto player = scene.CreateEntity("Character");
        auto& body = *player.AddComponent<CharacterBody2D>();
        auto& box = player.GetComponent<BoxCollider2D>();
        box.size = {4, 12};
        box.offset = {0, 6};
        auto& transform = player.GetComponent<Transform>();
        transform.position = {16, 40, 3};
        body.velocity = {0, -1000};
        body.MoveAndSlide(1);
        Check(body.onFloor && body.velocity.y == 0 && transform.position == Vector3(16, -20, 3),
              "Swept movement tunneled through an offset tile map");
        Check(body.TestMove({0,-1}) && !body.TestMove({-3,0}), "Queries lost floor or falsely hit a tile seam");
        body.velocity = {1000, -5};
        body.MoveAndSlide(1);
        Check(body.onFloor && body.onWall && transform.position == Vector3(32,-20,3),
              "Floor sliding did not stop at a wall");
        box.mask = 2;
        Check(!body.TestMove({4,0}), "Tile collision ignored the character mask");

        auto block = scene.CreateEntity("Rotated box");
        auto& solid = *block.AddComponent<BoxCollider2D>();
        solid.layer = 2;
        solid.size = {2, 10};
        auto& blockPose = block.GetComponent<Transform>();
        blockPose.position = {45, -14, 0};
        SetTransformRotation(blockPose, Vector3(0, 0, PI * 0.5f));
        body.velocity = {100, 0};
        body.MoveAndSlide(0.5f);
        Check(body.onWall && std::abs(transform.position.x - 38) < 0.001f, "Rotated box extent was incorrect");
        solid.isTrigger = true;
        Check(!body.TestMove({10,0}), "A trigger blocked character movement");
        solid.isTrigger = false;
        solid.mask = 0;
        Check(!body.TestMove({10,0}), "Solid collision did not respect both masks");
    }

    void LeavingALedge()
    {
        Scene scene;
        auto ledge = scene.CreateEntity("Ledge");
        ledge.AddComponent<BoxCollider2D>()->size = {8, 8};
        ledge.GetComponent<Transform>().position = {4, -4, 0};
        auto player = scene.CreateEntity("Player");
        auto& body = *player.AddComponent<CharacterBody2D>();
        auto& box = player.GetComponent<BoxCollider2D>();
        box.offset = {0, 6};
        box.size = {4, 12};
        auto& pose = player.GetComponent<Transform>();
        pose.position = {9.6f, 0, 0};
        body.velocity.y = -3;
        body.MoveAndSlide(tick);
        Check(body.onFloor, "Starting feet did not touch the ledge");
        body.velocity = {64, -3};
        body.MoveAndSlide(tick);
        Check(pose.position.x > 10 && pose.position.y == 0 && !body.TestMove({-1, 0}),
              "Sliding off the ledge produced a false wall-jump surface");
        body.velocity.y = -3;
        body.MoveAndSlide(tick);
        Check(!body.onFloor && pose.position.y < 0, "Character kept standing beyond the ledge");
    }

    struct FixedMover : ScriptableEntity
    {
        using ScriptableEntity::ScriptableEntity;
        int ticks = 0;
        bool UsesFixedUpdate() const override { return true; }
        void FixedUpdate(float dt) override
        {
            ++ticks;
            entity.GetComponent<CharacterBody2D>().MoveAndSlide(dt);
        }
    };

    struct FixedClock : System
    {
        int ticks = 0;
        int postTicks = 0;
        const FixedMover* mover = nullptr;
        bool UsesFixedUpdate() const override { return true; }
        void FixedUpdate(entt::registry&, float) override { ++ticks; }
        void PostFixedUpdate(entt::registry&, float) override
        {
            ++postTicks;
            Check(ticks == postTicks && (!mover || mover->ticks == ticks - 1),
                  "PostFixedUpdate ran before the systems or scripts finished the tick");
        }
    };

    void TriggerLifecycle()
    {
        Scene scene;
        auto* clock = static_cast<FixedClock*>(scene.CreateSystem(new FixedClock));
        scene.Update(tick);
        Check(clock->ticks == 1 && clock->postTicks == 1, "A fixed system requires an unrelated script to tick");

        auto player = scene.CreateEntity("Actor");
        auto& character = *player.AddComponent<CharacterBody2D>();
        character.velocity = {60, 0};
        auto* mover = player.AddScript<FixedMover>();
        clock->mover = mover;
        auto sensor = scene.CreateEntity("Area");
        auto& box = *sensor.AddComponent<BoxCollider2D>();
        box.isTrigger = true;
        sensor.GetComponent<Transform>().position.x = 1.25f;
        int entries = 0, exits = 0;
        box.bodyEntered.Connect([&](const Entity& other) {
            Check(other == player && mover->ticks == 2, "Enter was sent before the expected fixed tick");
            ++entries;
        });
        box.bodyExited.Connect([&](const Entity& other) {
            Check(other == player, "Exit signaled the wrong body");
            ++exits;
            sensor.Destroy(); // Safe removal from inside a signal.
        });

        scene.Update(tick / 2);
        Check(mover->ticks == 0, "A fixed tick ran early");
        scene.Update(tick / 2);
        Check(entries == 0 && mover->ticks == 1, "Area entry was not delayed until the next tick");
        scene.SetPaused(true);
        scene.Update(1);
        scene.SetPaused(false);
        scene.Update(tick * 4);
        Check(entries == 1 && exits == 1 && !sensor && mover->ticks == 5 && clock->ticks == 6,
              "Pause, accumulated ticks, or single-enter/exit trigger lifecycle failed");
    }

    void Serialization()
    {
        App app;
        Editor editor;
        app.scene.app = &app;
        app.RegisterDefaults(editor);
        auto actor = app.scene.CreateEntity("Actor");
        auto& body = *actor.AddComponent<CharacterBody2D>();
        body.velocity = {7,2};
        auto& collider = actor.GetComponent<BoxCollider2D>();
        collider.size = {4,12};
        collider.offset = {0,6};
        collider.mask = 3;
        auto encoded = app.scene.EncodeEntity(actor);
        const auto box = encoded[BoxCollider2D::ScriptName];
        Check(box && box["size"][1].as<float>() == 12 && box["offset"][1].as<float>() == 6 &&
              box["mask"].as<unsigned>() == 3 && box["bodyEntered"].IsSequence(),
              "Collider properties or signal bindings did not serialize");
        Check(encoded[CharacterBody2D::ScriptName]["active"].as<bool>() &&
              !encoded[CharacterBody2D::ScriptName]["velocity"], "Transient movement was saved in the scene");
        encoded["Entity"] = 1234567;
        Entity& clone = app.scene.DecodeEntity(encoded, true);
        Check(clone.GetComponent<BoxCollider2D>().offset == Vector2(0,6) &&
              clone.GetComponent<CharacterBody2D>().velocity == Vector2(0),
              "Authoring data did not round-trip independently of transient movement");
    }
}

int main()
{
    try {
        Movement();
        LeavingALedge();
        TriggerLifecycle();
        Serialization();
        std::cout << "PHYSICS2D_PASS\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
