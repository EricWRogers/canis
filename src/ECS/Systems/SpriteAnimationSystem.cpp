#include <Canis/ECS/Systems/SpriteAnimationSystem.hpp>
#include <Canis/Components.hpp>
#include <Canis/AssetManager.hpp>
#include <cmath>

namespace Canis
{
    void SpriteAnimationSystem::Ready() {}

    void SpriteAnimationSystem::Update(entt::registry &registry, float deltaTime)
    {
        auto view = registry.view<SpriteAnimation, Sprite2D>();
        for (const auto entity : view)
        {
            auto &animation = view.get<SpriteAnimation>(entity);
            const auto *clip = AssetManager::GetSpriteAnimation(animation.id);
            if (!clip || clip->frames.empty())
            {
                animation.hasPivot = false;
                animation.activeId = -1;
                continue;
            }

            const auto &frames = clip->frames;
            if (animation.activeId != animation.id || animation.index >= frames.size())
            {
                animation.activeId = animation.id;
                animation.finished = false;
                animation.index = 0;
                animation.countDown = frames.front().timeOnFrame;
                animation.redraw = true;
            }

            double elapsed = double(deltaTime) * animation.speed;
            if (!animation.finished && elapsed > 0 && std::isfinite(elapsed))
            {
                // Removing whole cycles preserves the remaining time even mid-frame.
                if (clip->loop && clip->duration > 0 && elapsed >= clip->duration)
                    elapsed = std::fmod(elapsed, clip->duration);
                animation.countDown -= elapsed;
                while (animation.countDown <= 0)
                {
                    if (animation.index + 1u == frames.size())
                    {
                        if (!clip->loop)
                        {
                            animation.finished = true;
                            animation.countDown = 0;
                            break;
                        }
                        animation.index = 0;
                    }
                    else
                        ++animation.index;
                    animation.countDown += frames[animation.index].timeOnFrame;
                    animation.redraw = true;
                }
            }

            auto &sprite = view.get<Sprite2D>(entity);
            // Flipping a paused or completed sprite must also mirror the displayed UVs.
            if (!animation.redraw && (sprite.uv.z < 0) == sprite.flipX && (sprite.uv.w < 0) == sprite.flipY)
                continue;
            const auto &frame = frames[animation.index];
            animation.hasPivot = clip->hasPivot;
            if (clip->hasPivot)
                animation.framePivot = Vector2(clip->pivotPixels.x / frame.width,
                                               1.0f - clip->pivotPixels.y / frame.height);
            sprite.textureHandle.id = frame.textureId;
            sprite.textureHandle.texture = AssetManager::GetTexture(frame.textureId)->GetGLTexture();
            sprite.GetSpriteFromTextureAtlas(frame.offsetX, frame.offsetY, frame.row, frame.col,
                                             frame.width, frame.height);
            animation.redraw = false;
        }
    }
}
