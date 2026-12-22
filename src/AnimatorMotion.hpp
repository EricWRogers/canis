#pragma once
#include <Canis/Asset.hpp>
#include <Canis/AssetManager.hpp>
#include <unordered_map>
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

// An animation-only file can omit mesh nodes. Never apply matrices by file order
// unless the name and parent agree. Missing joints and changed parents are incompatible.
inline bool MapRig(const ModelAsset &target, const ModelAsset &source, std::vector<int> &mapping)
{
    mapping.clear();
    if (&target == &source)
        return true;
    bool identical = target.GetNodeCount() == source.GetNodeCount();
    for (int i = 0; identical && i < target.GetNodeCount(); ++i)
        identical = target.GetNode(i)->name == source.GetNode(i)->name &&
                    target.GetNode(i)->parent == source.GetNode(i)->parent;
    if (identical)
        return true;
    std::unordered_map<std::string, int> names;
    for (int i = 0; i < source.GetNodeCount(); ++i)
    {
        const auto &name = source.GetNode(i)->name;
        if (!name.empty() && !names.emplace(name, i).second)
            names[name] = -1;
    }
    mapping.resize(target.GetNodeCount(), -1);
    int matched = 0;
    for (int i = 0; i < target.GetNodeCount(); ++i)
    {
        auto node = target.GetNode(i);
        auto it = names.find(node->name);
        if (it == names.end() || it->second < 0)
        {
            if (node->mesh >= 0 && node->children.empty())
                continue;
            return false;
        }
        mapping[i] = it->second;
        ++matched;
    }
    for (int i = 0; i < target.GetNodeCount(); ++i)
    {
        if (mapping[i] < 0)
            continue;
        int parent = target.GetNode(i)->parent;
        if ((parent < 0 ? -1 : mapping[parent]) != source.GetNode(mapping[i])->parent)
            return false;
    }
    return matched > 0;
}

struct Row
{
    ModelAsset *source = nullptr;
    AnimatorMotionSample sample;
    Vector2 point{};
    bool valid = false;
    bool compatible = false;
    bool duplicate = false;
};

inline std::vector<Row> Evaluate(const AnimatorState &state, ModelAsset &target, Vector2 value)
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
        r.compatible = MapRig(target, *r.source, r.sample.sourceNodes);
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
                   const std::vector<AnimatorMotionSample> &samples)
{
    float total = 0;
    ModelAsset::Pose3D scratch, rest;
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
        if (!source->UpdateAnimation(scratch, sample.index, sample.time, mask))
            continue;
        auto *matrices = &scratch.localNodeMatrices;
        if (!sample.sourceNodes.empty())
        {
            if (int(sample.sourceNodes.size()) != target.GetNodeCount())
                continue;
            target.ResetPose(rest);
            bool valid = true;
            for (size_t i = 0; i < sample.sourceNodes.size(); ++i)
            {
                int j = sample.sourceNodes[i];
                if (j < 0)
                    continue;
                if (j >= int(matrices->size()))
                {
                    valid = false;
                    break;
                }
                rest.localNodeMatrices[i] = (*matrices)[j];
            }
            if (!valid)
                continue;
            matrices = &rest.localNodeMatrices;
        }
        if (!total)
            target.ResetPose(pose);
        if (target.BlendPoseFromLocalMatrices(pose, *matrices, total / (total + sample.weight)))
            total += sample.weight;
    }
    return total > 0 || target.UpdateAnimation(pose, index, time, mask);
}
}
