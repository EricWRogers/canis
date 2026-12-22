#pragma once
#include <Canis/Asset.hpp>
#include <algorithm>
#include <cmath>

namespace Canis::AnimatorMotion
{
inline const AnimatorState *Find(const AnimatorControllerAsset &controller, const std::string &name)
{
    if (!name.empty())
        for (const auto &state : controller.states)
            if (state.name == name)
                return &state;
    return nullptr;
}

// Resolve only direct children. Reject empty machines and cyclic imported data.
inline const AnimatorState *Enter(const AnimatorControllerAsset &controller, const AnimatorState *state)
{
    for (size_t depth = 0; state && state->isMachine; ++depth)
    {
        if (depth >= controller.states.size())
            return nullptr;
        auto child = Find(controller, state->childEntry);
        if (!child || child->parentMachine != state->name)
        {
            child = nullptr;
            for (const auto &candidate : controller.states)
                if (candidate.parentMachine == state->name)
                {
                    child = &candidate;
                    break;
                }
        }
        state = child;
    }
    return state;
}

inline bool Inside(const AnimatorControllerAsset &controller, const AnimatorState &state, const std::string &machine)
{
    auto current = &state;
    for (size_t depth = 0; current && depth < controller.states.size(); ++depth)
    {
        if (current->name == machine)
            return true;
        current = Find(controller, current->parentMachine);
    }
    return false;
}

struct Blend
{
    int low = -1, high = -1;
    float weight = 0;
};

// Thresholds may be edited in any order. Equal thresholds use the first authored motion.
inline Blend Evaluate(const AnimatorState &state, float value, int count)
{
    if (!std::isfinite(value))
        value = 0;
    Blend result;
    for (int i = 0; i < int(state.motions.size()); ++i)
    {
        const auto &motion = state.motions[i];
        if (!std::isfinite(motion.threshold) || motion.animationIndex < 0 || motion.animationIndex >= count)
            continue;
        if (motion.threshold <= value && (result.low < 0 || motion.threshold > state.motions[result.low].threshold))
            result.low = i;
        if (motion.threshold >= value && (result.high < 0 || motion.threshold < state.motions[result.high].threshold))
            result.high = i;
    }
    if (result.low < 0)
        result.low = result.high;
    if (result.high < 0)
        result.high = result.low;
    if (result.low != result.high)
    {
        const float start = state.motions[result.low].threshold;
        result.weight = (value - start) / (state.motions[result.high].threshold - start);
    }
    return result;
}

inline bool Sample(const ModelAsset &model, ModelAsset::Pose3D &pose, int index, float time, Vector3 mask, int other,
                   float otherTime, float weight)
{
    if (!model.UpdateAnimation(pose, index, time, mask))
        return false;
    if (other >= 0 && weight > 0)
    {
        ModelAsset::Pose3D second;
        if (model.UpdateAnimation(second, other, otherTime, mask))
            model.BlendPoseFromLocalMatrices(pose, second.localNodeMatrices, 1.f - weight);
    }
    return true;
}
}
