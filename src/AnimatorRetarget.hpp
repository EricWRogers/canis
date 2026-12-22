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
};

RigMatch Match(const ModelAsset &target, const ModelAsset &source);
bool Transfer(const ModelAsset &target, ModelAsset::Pose3D &output, const ModelAsset &source,
              const ModelAsset::Pose3D &input);
bool SampleOnRig(const ModelAsset &target, ModelAsset::Pose3D &output, const ModelAsset &source, int index, float time,
                 Vector3 mask);
}
