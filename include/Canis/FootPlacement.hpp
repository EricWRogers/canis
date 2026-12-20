#pragma once
#include <Canis/Entity.hpp>
#include <array>

namespace Canis
{
    // Runtime rig for a biped with independent foot controls. The ankle
    // marker's parent and grandparent are the shin and thigh respectively.
    struct FootPlacement
    {
        struct Leg
        {
            std::string ankle, foot;
            int end = -1, control = -1, shin = -1, thigh = -1;
        };

        entt::entity terrain = entt::null;
        std::string pelvis;
        std::array<Leg, 2> legs;
        float soleHeight = 0.f;
        float weight = 1.f;
        int body = -1;
        int model = -1;
        u64 revision = 0;
        std::vector<Matrix4> local;
        bool Apply(const ModelAsset& _model, int _id, ModelAsset::Pose3D& _pose,
            const Matrix4& _world, const TerrainAsset& _ground, const Matrix4& _terrainWorld);
    };
}
