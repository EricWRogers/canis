#pragma once
#include <Canis/Asset.hpp>
#include <Canis/AssetManager.hpp>
#include "AnimatorRetarget.hpp"
#include <algorithm>
#include <cmath>
#include <cfloat>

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

struct Row
{
    ModelAsset *source = nullptr;
    AnimatorMotionSample sample;
    Vector2 point{};
    bool valid = false;
    RigMatch rig;
    bool compatible = false;
    bool duplicate = false;
};

inline std::vector<Row> Evaluate(const AnimatorState &state, ModelAsset &target, Vector2 value,
                                 const AnimatorControllerAsset *controller = nullptr)
{
    const bool planar = !state.blendParameterY.empty();
    if (!std::isfinite(value.x))
        value.x = 0;
    if (!std::isfinite(value.y) || !planar)
        value.y = 0;
    std::vector<Row> rows(state.motions.size());
    for (size_t i = 0; i < rows.size(); ++i)
    {
        const auto &motion = state.motions[i];
        auto &r = rows[i];
        r.sample.index = motion.animationIndex;
        r.source = &target;
        if (!motion.modelPath.empty())
        {
            if (auto *meta = AssetManager::GetMetaFile(motion.modelPath);
                meta && meta->type != MetaFileAsset::FileType::MODEL)
            {
                r.source = nullptr;
                continue;
            }
            r.sample.modelId = AssetManager::LoadModel(motion.modelPath);
            r.source = r.sample.modelId < 0 ? nullptr : AssetManager::GetModel(r.sample.modelId);
        }
        r.point = {motion.threshold, planar ? motion.thresholdY : 0.f};
        if (!r.source || !std::isfinite(r.point.x) || !std::isfinite(r.point.y))
            continue;
        r.rig = Match(target, *r.source, controller);
        r.compatible = r.rig.compatible;
        if (!r.compatible || r.sample.index < 0 || r.sample.index >= r.source->GetAnimationCount())
            continue;
        for (size_t k = 0; k < i; ++k)
            if (rows[k].valid && rows[k].point == r.point)
            {
                r.duplicate = true;
                break;
            }
        r.valid = !r.duplicate;
    }
    // Cartesian gradient bands, reducing to piecewise linear interpolation on one axis.
    float sum = 0;
    Row *nearest = nullptr;
    float best = FLT_MAX;
    for (auto &r : rows)
    {
        if (!r.valid)
            continue;
        auto delta = value - r.point;
        float distance = glm::dot(delta, delta);
        if (distance < best)
        {
            best = distance;
            nearest = &r;
        }
        float weight = 1;
        for (auto &other : rows)
        {
            if (&r == &other || !other.valid)
                continue;
            auto axis = other.point - r.point;
            float length = glm::dot(axis, axis);
            if (length > 0)
                weight = std::min(weight, 1 - glm::dot(delta, axis) / length);
            if (weight <= 0)
                break;
        }
        r.sample.weight = std::max(0.f, weight);
        sum += r.sample.weight;
    }
    if (sum > 0)
    {
        for (auto &row : rows)
            row.sample.weight /= sum;
    }
    else if (nearest)
        nearest->sample.weight = 1;
    return rows;
}

inline void Samples(const std::vector<Row> &rows, float phase, std::vector<AnimatorMotionSample> &samples)
{
    samples.clear();
    for (const auto &r : rows)
        if (r.sample.weight > 0)
        {
            samples.push_back(r.sample);
            samples.back().time = phase * r.source->GetAnimationDuration(r.sample.index);
        }
}

inline bool Sample(const ModelAsset &target, ModelAsset::Pose3D &pose, int index, float time, Vector3 mask,
                   const std::vector<AnimatorMotionSample> &samples,
                   const AnimatorControllerAsset *controller = nullptr)
{
    float total = 0;
    ModelAsset::Pose3D scratch;
    for (const auto &sample : samples)
    {
        const auto *source = sample.modelId < 0 ? &target : AssetManager::GetModel(sample.modelId);
        if (!source || sample.weight <= 0)
            continue;
        if (!total && source == &target)
        {
            if (target.UpdateAnimation(pose, sample.index, sample.time, mask))
                total = sample.weight;
            continue;
        }
        if (!SampleOnRig(target, scratch, *source, sample.index, sample.time, mask, controller))
            continue;
        if (!total)
            target.ResetPose(pose);
        if (target.BlendPoseFromLocalMatrices(pose, scratch.localNodeMatrices, total / (total + sample.weight),
                                              &scratch.shapeWeights))
            total += sample.weight;
    }
    return total > 0 || target.UpdateAnimation(pose, index, time, mask);
}
}
