#pragma once
#include <Canis/Asset.hpp>

namespace Canis::AnimatorMotion
{
struct RigMatch
{
    bool compatible = false;
    bool retarget = false;
    int mapped = 0;
    int joints = 0;
    float motionScale = 1;
    int structural = 0;
    bool conflict = false;
};

RigMatch Match(const ModelAsset &target, const ModelAsset &source, const AnimatorControllerAsset *controller = nullptr);
bool Transfer(const ModelAsset &target, ModelAsset::Pose3D &output, const ModelAsset &source,
              const ModelAsset::Pose3D &input, const AnimatorControllerAsset *controller = nullptr);
bool SampleOnRig(const ModelAsset &target, ModelAsset::Pose3D &output, const ModelAsset &source, int index, float time,
                 Vector3 mask, const AnimatorControllerAsset *controller = nullptr);
std::string JointKey(const ModelAsset &model, int index);
std::vector<int> Mapping(const ModelAsset &target, const ModelAsset &source, const AnimatorControllerAsset *controller);
bool AutomaticFoot(const ModelAsset &model, int index);
bool CorrectContacts(const ModelAsset &model, ModelAsset::Pose3D &pose, const Matrix4 &world,
                     const AnimatorContactSettings &settings, AnimatorContacts &history,
                     std::vector<Matrix4> *cleanBase = nullptr);
}
