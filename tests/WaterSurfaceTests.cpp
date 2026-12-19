#include <Canis/EnvironmentPreview.hpp>
#include <Canis/WaterSurface.hpp>
#include <stdexcept>

using namespace Canis;

int main() {
    EnvironmentPreview preview;
    preview.Update(true, .5f);
    preview.animate = false;
    preview.Update(true, 1);
    preview.animate = true;
    preview.Update(false, 1);
    if (preview.time != .5 || preview.editing)
        throw std::runtime_error("Preview advanced while paused or playing");
    WaterSurface field;
    for (float t : {0.f, 1.31f, 24.f})
    {
        for (auto point : {Vector3(0), Vector3(21, 4, -31), Vector3(-85, -1, 62)})
        {
            const auto sample = field.Sample(point, 3, t);
            auto derivative = [&](Vector3 axis) {
                return (field.Sample(point + axis, 3, t).w - field.Sample(point - axis, 3, t).w) / .02f;
            };
            const auto gradient = glm::normalize(Vector3(-derivative({.01f, 0, 0}), 1, -derivative({0, 0, .01f})));
            if (glm::length(gradient - Vector3(sample)) > .001f || std::abs(sample.w - 3) > .218f)
                throw std::runtime_error("Wave slope or amplitude mismatch");
        }
    }
    const Vector3 hull = field.SampleHull(Vector3(0), 7, 1, 0, 6, 2);
    const float front = field.Sample(Vector3(0, 0, -3), 7, 1).w;
    const float back = field.Sample(Vector3(0, 0, 3), 7, 1).w;
    const float right = field.Sample(Vector3(1, 0, 0), 7, 1).w;
    const float left = field.Sample(Vector3(-1, 0, 0), 7, 1).w;
    if (std::abs(hull.x - (front + back + right + left) / 4) > .0001f ||
        std::abs(std::tan(hull.y) * 6 - (front - back)) > .0001f ||
        std::abs(std::tan(hull.z) * 2 - (right - left)) > .0001f)
        throw std::runtime_error("Hull pose did not follow the waterline");
    if (field.hasWakeEmitter)
        throw std::runtime_error("New water has no wake emitter");
    for (int i = 0; i < 18; ++i)
        field.SetWake(Vector3(i, 0, 0), Vector3(10, 0, 0), .1f * i);
    field.SetWake(Vector3(17, 0, 2), Vector3(0, 0, 10), 2);
    if (field.trailCount != 10 || field.trail[0].y != 2 || field.trail[1].y != 0)
        throw std::runtime_error("Wake failed to retain a bounded path around a turn");
    for (int i = 0; i < 12; ++i)
        field.AddRipple(Vector3(i, 8, -i), 2, .1f * i);
    field.AddRipple(Vector3(0), 0, 1.2f);
    if (field.ActiveRipples(1.2f) != 8 || field.ripples[0] != Vector4(11, -11, 1.1f, 1) ||
        field.ripples[7].x != 4 || field.trailCount != 10 || field.trail[0].y != 2)
        throw std::runtime_error("Ripple overflow changed the wake or retained the wrong impacts");
    if (field.ActiveRipples(2.25f) != 5 || field.ActiveRipples(3) || field.ActiveRipples(0))
        throw std::runtime_error("Ripple expiration or time rewind failed");
    field.AddRipple(Vector3(1), .4f, 0);
    if (field.rippleCount != 1)
        throw std::runtime_error("New impacts must reset after a time rewind");
    field.SetWake(Vector3(17, 0, 2), Vector3(0), 6);
    if (!field.hasWakeEmitter || field.trailCount)
        throw std::runtime_error("Expired wake remained visible");
    field.amplitude = 0;
    if (field.Sample(Vector3(2), 7, 100) != Vector4(0, 1, 0, 7))
        throw std::runtime_error("Flat water must match the transform level");
}
