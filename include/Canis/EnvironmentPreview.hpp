#pragma once

#include <Canis/Scene.hpp>
#include <cmath>

namespace Canis
{
    // Transient Scene view state. Neither the play clock nor scene assets change.
    struct EnvironmentPreview
    {
        double time = 0;
        bool animate = true;
        bool editing = false;

        void Update(bool _editing, float _deltaTime) {
            editing = _editing;
            if (editing && animate && _deltaTime > 0 && std::isfinite(_deltaTime))
                time += _deltaTime;
        }

        static double RenderTime(Scene& _scene) {
            auto* preview = _scene.GetRegistry().ctx().find<EnvironmentPreview>();
            if (preview && preview->editing && _scene.HasEditorCamera3DOverride())
                return preview->time;
            return _scene.GetCloudSimulationTime();
        }
    };
}
