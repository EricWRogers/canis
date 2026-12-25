#include <Canis/AssetManager.hpp>
#include <Canis/Components.hpp>
#include <Canis/ECS/Systems/SpriteAnimationSystem.hpp>
#include <Canis/Window.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Canis;
namespace fs = std::filesystem;

static void check(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

int main(int argc, char **argv)
{
    // With two arguments the caller supplies a real exported clip and its project root.
    Window window("Sprite playback tests", 64, 64, true);
    entt::registry registry;
    auto entity = registry.create();
    auto &player = registry.emplace<SpriteAnimation>(entity);
    auto &sprite = registry.emplace<Sprite2D>(entity);
    SpriteAnimationSystem system;
    auto tick = [&](float dt) { system.Update(registry, dt); };
    if (argc == 3)
    {
        fs::current_path(argv[1]);
        player.Play(argv[2]);
        const auto *clip = AssetManager::GetSpriteAnimation(player.id);
        check(clip && clip->hasPivot, "Exported clip did not load");
        tick(0);
        for (size_t i = 0; i < clip->frames.size(); ++i)
        {
            const auto &f = clip->frames[i];
            check(player.index == i && sprite.textureHandle.id == f.textureId, "Wrong frame");
            check(sprite.textureHandle.texture.width == f.width && sprite.textureHandle.texture.height == f.height,
                  "Missing or incorrectly sized export texture");
            check(player.framePivot == Vector2(clip->pivotPixels.x/f.width, 1.f-clip->pivotPixels.y/f.height),
                  "Wrong exported pivot");
            tick(f.timeOnFrame);
        }
        check(player.finished == !clip->loop && player.index == (clip->loop ? 0 : clip->frames.size()-1),
              "Wrong playback mode");
        std::cout << "Loaded " << clip->frames.size() << " frames, loop=" << clip->loop << '\n';
        return 0;
    }

    const auto dir = fs::temp_directory_path() /
        ("canis-sprites-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    check(fs::create_directory(dir), "Test folder already exists");
    fs::copy_file(argv[1], dir/"sprite.png");
    const auto previous = fs::current_path();
    fs::current_path(dir);
    auto write = [](const char *name, const char *settings) {
        std::ofstream out(name);
        out << settings << "Animation:\n";
        for (auto seconds : {0.125, 0.25, 0.125})
            out << "  - timeOnFrame: " << seconds << "\n    textureAssetId: sprite.png\n"
                << "    offset: [0, 0]\n    index: [0, 0]\n    size: [16, 32]\n";
    };
    write("once.anim", "Loop: false\nPivot: [4, 28]\n");
    write("old.ac2d", "");
    player.Play("once.anim");
    tick(.0625f);
    check(player.index == 0 && !player.finished, "Skipped first frame");
    check(player.EffectivePivot({}, false, false) == Vector2(.25f, .125f), "Top-left conversion");
    check(player.EffectivePivot({}, true, true) == Vector2(.75f, .875f), "Flipped pivot");
    player.Pause();
    sprite.flipX = true;
    tick(3.f);
    check(sprite.uv.z < 0 && sprite.uv.w > 0, "Paused sprite did not mirror");
    check(player.countDown == .0625, "Pause changed time");
    player.speed = 2.f;
    tick(.1875f);
    check(player.index == 2 && !player.finished && player.countDown == .0625, "Lost fractional time");
    tick(1.f);
    tick(10.f);
    check(player.finished && player.index == 2, "One-shot restarted");
    player.Play("once.anim");
    tick(0);
    check(!player.finished && player.index == 0 && player.countDown == .125, "Replay failed");
    player.Play("old.ac2d");
    tick(100.125f);
    check(player.index == 1 && !player.finished, "Legacy clip did not loop");
    check(player.EffectivePivot({.1f,.2f}, true, true) == Vector2(.1f,.2f), "Layout pivot changed");
    tick(.375f);
    check(player.index == 0, "Loop boundary");
    auto oldId = player.id;
    AssetManager::Free<SpriteAnimationAsset>("old.ac2d");
    check(!AssetManager::GetSpriteAnimation(oldId), "Freed clip still cached");
    tick(.1f);
    std::ofstream("empty.anim") << "Animation: []\n";
    check(!AssetManager::GetSpriteAnimation("empty.anim"), "Empty clip accepted");
    fs::current_path(previous);
    fs::remove_all(dir);
}
