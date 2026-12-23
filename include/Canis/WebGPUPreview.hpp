#pragma once
#include <Canis/Data/SpriteVertex.hpp>
#include <memory>
#include <string>
#include <vector>

namespace Canis
{
class PostProcessAsset;
}

namespace Canis::WebGPU
{
// Optional live benchmark window. Keep SDL creation, presentation and teardown
// in the engine DLL that initialized the video driver, even with static SDL.
class Preview
{
  public:
    explicit Preview(const std::string &directory);
    ~Preview();
    size_t paletteSize() const;
    void begin(const std::vector<float> &matrices);
    unsigned presented() const;
    static void sprites(const SpriteVertex *, unsigned count, const Matrix4 &, unsigned texture, bool sdf);
    static void beginLights(bool shadows);
    static void addLight(const Vector3 &position, float range, const Vector3 &color, float intensity,
                         const Vector3 &direction, const Vector2 &cone);
    static void postProcess(const PostProcessAsset *asset);
    static void finish();

  private:
    struct State;
    static thread_local State *active;
    std::unique_ptr<State> state;
};
} // namespace Canis::WebGPU
