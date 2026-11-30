#include <Canis/EditorNavigation.hpp>
#include <iostream>
#include <limits>

int main()
{
    using namespace Canis;
    // A large, offset building must slow flight near its facade, even though
    // its pivot is distant. Moving away should regain full speed.
    const Vector3 minimum(20, -5, -50), maximum(120, 50, 50);
    const auto speed = [&](float x) {
        return 8.0f * EditorCameraSelectionSpeedScale(
            EditorCameraBoundsDistance(Vector3(x, 2, 0), minimum, maximum));
    };
    if (!(speed(19.9f) < speed(19) && speed(19) < speed(16) && speed(16) < speed(10)))
        return 1;
    if (speed(10) != 8.0f || speed(150) != 8.0f || speed(30) <= 0.0f)
        return 1;

    // Near the surface and inside the selection, input must still let us leave.
    for (const float initial : {19.99f, 21.0f})
    {
        float x = initial;
        for (int frame = 0; frame < 120; ++frame)
            x -= speed(x) / 60.0f;
        if (!(x < initial - 0.35f))
            return 1;
    }

    if (EditorCameraBoundsDistance(Vector3(123, 54, 50), minimum, maximum) != 5.0f ||
        EditorCameraSelectionSpeedScale(std::numeric_limits<float>::infinity()) != 1.0f ||
        EditorCameraSelectionSpeedScale(std::numeric_limits<float>::quiet_NaN()) != 1.0f)
        return 1;

    // The same world point stays under an off-center cursor after fractional
    // wheel steps and at the limits. Toolbar buttons use a zero (center) anchor.
    Vector2 pan(72, -36);
    float scale = 2.0f;
    const Vector2 cursor(-82, 64);
    const Vector2 underCursor = (pan + cursor) / scale;
    const auto stillAnchored = [&] { return glm::distance((pan + cursor) / scale, underCursor) < .001f; };
    if (!ZoomEditorCamera2D(pan, scale, .5f, cursor) || scale <= 2 || !stillAnchored() ||
        !ZoomEditorCamera2D(pan, scale, -.5f, cursor) || std::abs(scale - 2) > .0001f || !stillAnchored())
        return 1;
    const Vector2 center = pan / scale;
    if (!ZoomEditorCamera2D(pan, scale, 1, Vector2(0)) || glm::distance(pan / scale, center) > .001f)
        return 1;
    const Vector2 beforeLimits = (pan + cursor) / scale;
    if (!ZoomEditorCamera2D(pan, scale, 1000, cursor) || scale != EditorCamera2DMaxScale ||
        glm::distance((pan + cursor) / scale, beforeLimits) > .001f || ZoomEditorCamera2D(pan, scale, 1, cursor) ||
        !ZoomEditorCamera2D(pan, scale, -1000, cursor) || scale != EditorCamera2DMinScale ||
        glm::distance((pan + cursor) / scale, beforeLimits) > .001f ||
        ZoomEditorCamera2D(pan, scale, -1, cursor) || ZoomEditorCamera2D(pan, scale, 0, cursor))
        return 1;

    std::cout << "3D navigation and cursor-anchored 2D zoom passed.\n";
}
