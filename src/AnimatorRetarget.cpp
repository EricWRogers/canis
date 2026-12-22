#include "AnimatorRetarget.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <unordered_map>
#include <string_view>

namespace Canis::AnimatorMotion
{
namespace
{
using Rotation = glm::quat;
const Rotation identity(1, 0, 0, 0);

// Normalize exporter namespaces and common humanoid conventions. Do not infer
// left/right from array order or guess at an ambiguous joint.
std::string Role(std::string name)
{
    auto sep = name.find_last_of(":|/");
    if (sep != std::string::npos)
        name.erase(0, sep + 1);
    std::string key;
    for (unsigned char c : name)
        if (std::isalnum(c))
            key += char(std::tolower(c));
    for (auto prefix : {"mixamorig", "armature", "bip001", "bip01", "bip", "def"})
        if (key.starts_with(prefix) && key.size() > std::string_view(prefix).size())
            key.erase(0, std::string_view(prefix).size());

    static const std::unordered_map<std::string, std::string> aliases = {{"pelvis", "hips"},
                                                                         {"hip", "hips"},
                                                                         {"hips", "hips"},
                                                                         {"root", "root"},
                                                                         {"spine", "spine"},
                                                                         {"spine01", "spine"},
                                                                         {"spine001", "spine"},
                                                                         {"spine1", "chest"},
                                                                         {"spine02", "chest"},
                                                                         {"spine002", "chest"},
                                                                         {"chest", "chest"},
                                                                         {"spine2", "upperchest"},
                                                                         {"spine03", "upperchest"},
                                                                         {"spine003", "upperchest"},
                                                                         {"upperchest", "upperchest"},
                                                                         {"neck01", "neck"},
                                                                         {"neck", "neck"},
                                                                         {"head", "head"},
                                                                         {"collar", "shoulder"},
                                                                         {"clavicle", "shoulder"},
                                                                         {"shoulder", "shoulder"},
                                                                         {"arm", "arm"},
                                                                         {"upperarm", "arm"},
                                                                         {"uparm", "arm"},
                                                                         {"lowerarm", "forearm"},
                                                                         {"forearm", "forearm"},
                                                                         {"elbow", "forearm"},
                                                                         {"hand", "hand"},
                                                                         {"wrist", "hand"},
                                                                         {"upleg", "thigh"},
                                                                         {"upperleg", "thigh"},
                                                                         {"thigh", "thigh"},
                                                                         {"lowerleg", "shin"},
                                                                         {"calf", "shin"},
                                                                         {"knee", "shin"},
                                                                         {"leg", "shin"},
                                                                         {"shin", "shin"},
                                                                         {"ankle", "foot"},
                                                                         {"foot", "foot"},
                                                                         {"ball", "toe"},
                                                                         {"toebase", "toe"},
                                                                         {"toe", "toe"},
                                                                         {"toes", "toe"}};
    if (auto it = aliases.find(key); it != aliases.end())
        return it->second;
    for (std::string_view side : {"left", "right", "l", "r"})
    {
        if (key.size() <= side.size())
            continue;
        for (bool prefix : {true, false})
        {
            if (prefix ? !key.starts_with(side) : !key.ends_with(side))
                continue;
            auto stem = prefix ? key.substr(side.size()) : key.substr(0, key.size() - side.size());
            if (auto it = aliases.find(stem); it != aliases.end())
                return std::string(1, side.front()) + ":" + it->second;
        }
    }
    return key;
}

bool Orientation(const Matrix4 &m, Rotation &out)
{
    Vector3 x(m[0]), y(m[1]);
    if (!(glm::length(x) > 1e-7f))
        return false;
    x = glm::normalize(x);
    y -= x * glm::dot(x, y);
    if (!(glm::length(y) > 1e-7f))
        return false;
    y = glm::normalize(y);
    auto z = glm::cross(x, y);
    if (glm::dot(z, Vector3(m[2])) < 0)
        x = -x;
    out = glm::normalize(glm::quat_cast(glm::mat3(x, y, glm::cross(x, y))));
    return std::isfinite(glm::dot(out, out));
}

bool Same(const Matrix4 &a, const Matrix4 &b)
{
    for (int i = 0; i < 4; ++i)
        if (glm::length(a[i] - b[i]) > 1e-5f)
            return false;
    return true;
}

struct Plan
{
    RigMatch match;
    std::vector<int> source;
    Rotation alignment = identity;
};

struct Joint
{
    std::string name, role;
    int parent = -1;
    Matrix4 local{1}, global{1};
    Rotation localRotation = identity, globalRotation = identity;
    bool meshOnly = false;
};

using Names = std::unordered_map<std::string, int>;
int Lookup(const Names &names, const std::string &key)
{
    auto it = names.find(key);
    return it == names.end() ? -1 : it->second;
}
void Register(Names &names, const std::string &key, int index)
{
    if (!key.empty() && !names.emplace(key, index).second)
        names[key] = -1;
}
}

struct RigCache
{
    u64 revision = 0;
    bool valid = true;
    std::vector<Joint> joints;
    std::vector<int> order;
    Names exact, roles;
    std::map<std::weak_ptr<RigCache>, Plan, std::owner_less<>> plans;

    static const std::shared_ptr<RigCache> &Get(const ModelAsset &model)
    {
        auto &cache = model.m_retargetRig;
        if (cache && cache->revision == model.GetGeometryRevision())
            return cache;
        cache = std::make_shared<RigCache>();
        auto &rig = *cache;
        rig.revision = model.GetGeometryRevision();
        ModelAsset::Pose3D pose;
        model.ResetPose(pose);
        rig.joints.resize(model.GetNodeCount());
        for (int i = 0; i < model.GetNodeCount(); ++i)
        {
            const auto &node = *model.GetNode(i);
            auto &joint = rig.joints[i];
            joint.name = node.name;
            joint.role = Role(node.name);
            joint.parent = node.parent;
            joint.local = pose.localNodeMatrices[i];
            joint.global = pose.globalNodeMatrices[i];
            joint.meshOnly = node.mesh >= 0 && node.children.empty();
            Register(rig.exact, node.name, i);
            Register(rig.roles, joint.role, i);
            if (!Orientation(joint.local, joint.localRotation) || !Orientation(joint.global, joint.globalRotation))
                rig.valid = false;
        }
        // Imported node indices need not be topologically sorted.
        std::vector<int> visited(rig.joints.size());
        std::function<void(int)> visit = [&](int i) {
            if (i < 0)
                return;
            if (i >= int(visited.size()) || visited[i] == 1)
            {
                rig.valid = false;
                return;
            }
            if (visited[i] == 2)
                return;
            visited[i] = 1;
            visit(rig.joints[i].parent);
            visited[i] = 2;
            rig.order.push_back(i);
        };
        for (int i = 0; i < model.GetNodeCount(); ++i)
            visit(i);
        return cache;
    }

    bool Basis(Rotation &basis) const
    {
        int hips = Lookup(roles, "hips");
        if (hips < 0)
            return false;
        auto pos = [&](int i) { return Vector3(joints[i].global[3]); };
        for (auto pair : {"thigh", "arm", "shoulder"})
        {
            int l = Lookup(roles, std::string("l:") + pair), r = Lookup(roles, std::string("r:") + pair);
            if (l < 0 || r < 0)
                continue;
            for (auto name : {"head", "neck", "chest", "spine"})
            {
                int top = Lookup(roles, name);
                if (top < 0)
                    continue;
                Matrix4 frame(1);
                frame[0] = Vector4(pos(r) - pos(l), 0);
                frame[1] = Vector4(pos(top) - pos(hips), 0);
                frame[2] = Vector4(glm::cross(Vector3(frame[0]), Vector3(frame[1])), 0);
                if (Orientation(frame, basis))
                    return true;
            }
        }
        return false;
    }
};

namespace
{
Plan Build(const ModelAsset &model, const RigCache &target, const RigCache &source)
{
    Plan plan;
    if (!target.valid || !source.valid || target.joints.empty())
        return plan;
    auto &match = plan.match;
    plan.source.resize(target.joints.size(), -1);
    // Identical exports can contain unnamed or duplicate helper nodes.
    bool identical = target.joints.size() == source.joints.size();
    for (int i : target.order)
    {
        if (!identical)
            break;
        auto &a = target.joints[i], &b = source.joints[i];
        identical = a.name == b.name && a.parent == b.parent && Same(a.local, b.local);
        plan.source[i] = i;
    }
    if (identical)
    {
        match = {true, false, int(target.joints.size()), int(target.joints.size()), 1.f};
        return plan;
    }
    std::fill(plan.source.begin(), plan.source.end(), -1);
    std::vector<int> reverse(source.joints.size(), -1);
    for (int i : target.order)
    {
        const auto &joint = target.joints[i];
        auto &name = model.GetNode(i)->name;
        int j = Lookup(target.exact, name) == i ? Lookup(source.exact, name) : -1;
        if (j < 0 && Lookup(target.roles, joint.role) == i)
            j = Lookup(source.roles, joint.role);
        if (j < 0 && joint.meshOnly)
            continue;
        ++match.joints;
        if (j < 0 || reverse[j] >= 0)
        {
            match.retarget = true;
            continue;
        }
        plan.source[i] = j;
        reverse[j] = i;
        ++match.mapped;
        const auto &s = source.joints[j];
        if (joint.name != s.name || !Same(joint.local, s.local) ||
            (joint.parent < 0 ? -1 : plan.source[joint.parent]) != s.parent)
            match.retarget = true;
    }
    // A shared scene root alone is not a skeleton match.
    if (!match.mapped || (match.mapped == 1 && match.joints > 1))
        return plan;
    std::vector<float> ratios;
    int linked = 0;
    for (int i : target.order)
    {
        int j = plan.source[i];
        if (j < 0)
            continue;
        int p = target.joints[i].parent, q = source.joints[j].parent;
        while (p >= 0 && plan.source[p] < 0)
            p = target.joints[p].parent;
        while (q >= 0 && reverse[q] < 0)
            q = source.joints[q].parent;
        if ((p < 0 ? -1 : plan.source[p]) != q)
            return plan;
        if (p < 0)
            continue;
        ++linked;
        auto length = [](const RigCache &rig, int a, int b) {
            return glm::length(Vector3(rig.joints[a].global[3] - rig.joints[b].global[3]));
        };
        float a = length(target, i, p), b = length(source, j, q);
        if (a > 1e-5f && b > 1e-5f && std::isfinite(a / b))
            ratios.push_back(a / b);
    }
    if (match.retarget && match.joints > 1 && (!linked || (match.mapped < 3 && match.joints > 3)))
        return plan;
    if (!ratios.empty())
    {
        std::sort(ratios.begin(), ratios.end());
        match.motionScale = ratios[ratios.size() / 2];
    }
    Rotation a, b;
    if (target.Basis(a) && source.Basis(b))
        plan.alignment = a * glm::inverse(b);
    match.compatible = true;
    return plan;
}

const Plan &PlanFor(const ModelAsset &target, const ModelAsset &source)
{
    const auto &a = RigCache::Get(target);
    const auto &b = RigCache::Get(source);
    auto &plans = a->plans;
    if (auto it = plans.find(b); it != plans.end())
        return it->second;
    std::erase_if(plans, [](const auto &item) { return item.first.expired(); });
    return plans.emplace(b, Build(target, *a, *b)).first->second;
}
}

RigMatch Match(const ModelAsset &target, const ModelAsset &source)
{
    if (&target == &source)
        return {true, false, target.GetNodeCount(), target.GetNodeCount(), 1};
    return PlanFor(target, source).match;
}

bool Transfer(const ModelAsset &target, ModelAsset::Pose3D &output, const ModelAsset &source,
              const ModelAsset::Pose3D &input)
{
    if (int(input.localNodeMatrices.size()) != source.GetNodeCount() ||
        int(input.globalNodeMatrices.size()) != source.GetNodeCount())
        return false;
    const auto &plan = PlanFor(target, source);
    if (!plan.match.compatible)
        return false;
    const auto &dst = *RigCache::Get(target), &src = *RigCache::Get(source);
    std::vector<Matrix4> local(dst.joints.size()), global(dst.joints.size());
    for (int i : dst.order)
    {
        const auto &bone = dst.joints[i];
        int j = plan.source[i];
        local[i] = bone.local;
        if (j >= 0 && !plan.match.retarget)
            local[i] = input.localNodeMatrices[j];
        else if (j >= 0)
        {
            const auto &from = src.joints[j];
            Rotation animated, parent = identity;
            if (!Orientation(input.globalNodeMatrices[j], animated))
                return false;
            if (bone.parent >= 0 && !Orientation(global[bone.parent], parent))
                return false;
            // Apply change from the source rest orientation in character space,
            // then undo the animated target parent. Keep target lengths and scale.
            Rotation delta =
                plan.alignment * animated * glm::inverse(from.globalRotation) * glm::inverse(plan.alignment);
            Rotation rotation = glm::inverse(parent) * delta * bone.globalRotation;
            local[i] = glm::mat4_cast(glm::normalize(rotation * glm::inverse(bone.localRotation))) * bone.local;
            local[i][3] = bone.local[3];
            if (bone.parent < 0 || bone.role == "hips" || bone.role == "root")
            {
                Vector3 movement = Vector3(input.localNodeMatrices[j][3] - from.local[3]);
                if (from.parent >= 0)
                    movement = glm::mat3(src.joints[from.parent].global) * movement;
                movement = plan.alignment * movement * plan.match.motionScale;
                if (bone.parent >= 0)
                    movement = glm::inverse(glm::mat3(dst.joints[bone.parent].global)) * movement;
                local[i][3] += Vector4(movement, 0);
            }
        }
        global[i] = bone.parent < 0 ? local[i] : global[bone.parent] * local[i];
    }
    if (output.localNodeMatrices.size() != local.size() || output.globalNodeMatrices.size() != local.size())
        target.ResetPose(output);
    return target.BlendPoseFromLocalMatrices(output, local, 0.f);
}

bool SampleOnRig(const ModelAsset &target, ModelAsset::Pose3D &output, const ModelAsset &source, int index, float time,
                 Vector3 mask)
{
    if (&target == &source)
        return target.UpdateAnimation(output, index, time, mask);
    ModelAsset::Pose3D input;
    return source.UpdateAnimation(input, index, time, mask) && Transfer(target, output, source, input);
}
}
