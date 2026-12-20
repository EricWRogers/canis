#include <Canis/FootPlacement.hpp>
#include <Canis/TerrainStream.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace Canis
{
    namespace
    {
        const Vector3 up(0, 1, 0);

        struct Step
        {
            Vector3 hip, knee, ankle, target, normal;
            float upper, lower;
        };

        // Rotate about the joint in world space without changing bone length.
        Matrix4 Aim(Matrix4 _bone, Vector3 _from, Vector3 _to)
        {
            const auto position = _bone[3];
            _bone = glm::mat4_cast(Quaternion(glm::normalize(_from), glm::normalize(_to))) * _bone;
            _bone[3] = position;
            return _bone;
        }
    }

    bool FootPlacement::Apply(const ModelAsset& _model, int _id, ModelAsset::Pose3D& _pose,
        const Matrix4& _world, const TerrainAsset& _ground, const Matrix4& _terrainWorld)
    {
        if (weight <= 0 || std::abs(glm::determinant(_world)) < 1e-9f)
            return false;

        auto parent = [&](int node) {
            const auto* bone = _model.GetNode(node);
            return bone ? bone->parent : -1;
        };
        if (model != _id || revision != _model.GetGeometryRevision())
        {
            model = _id;
            revision = _model.GetGeometryRevision();
            auto find = [&](const std::string& name) {
                for (int i = 0; i < _model.GetNodeCount(); ++i)
                    if (_model.GetNodeName(i) == name)
                        return i;
                return -1;
            };
            body = find(pelvis);
            for (auto& leg : legs)
            {
                leg.control = find(leg.foot);
                leg.end = find(leg.ankle);
                leg.shin = parent(leg.end);
                leg.thigh = parent(leg.shin);
                if (leg.control < 0 || leg.thigh < 0 || parent(leg.thigh) != body)
                    body = -1;
                int node = leg.control;
                for (int depth = 0; node >= 0 && depth < _model.GetNodeCount(); ++depth)
                {
                    if (node == body)
                        body = -1;
                    node = parent(node);
                }
                if (node >= 0)
                    body = -1;
            }
        }
        if (body < 0 || legs[0].control == legs[1].control || legs[0].thigh == legs[1].thigh ||
            _pose.globalNodeMatrices.size() != size_t(_model.GetNodeCount()) ||
            _pose.localNodeMatrices.size() != _pose.globalNodeMatrices.size())
            return false;

        const Vector3 origin(_world[3]);
        float floor;
        Vector3 normal;
        if (!SampleTerrainSurface(_ground, _terrainWorld, origin, floor, normal) || std::abs(floor-origin.y) > .08f)
            return false;

        auto world = [&](int i) {
            return i < 0 ? _world : _world * _pose.globalNodeMatrices[i];
        };
        std::array<Step, 2> steps;
        float drop = 0;
        for (size_t i = 0; i < legs.size(); ++i)
        {
            const auto& leg = legs[i];
            auto& step = steps[i];
            step.hip = Vector3(world(leg.thigh)[3]);
            step.knee = Vector3(world(leg.shin)[3]);
            step.ankle = Vector3(world(leg.end)[3]);
            step.upper = glm::distance(step.hip, step.knee);
            step.lower = glm::distance(step.knee, step.ankle);
            if (!(step.upper > .001f && step.lower > .001f && glm::distance(step.hip, step.ankle) > .001f))
                return false;

            float ground;
            if (!SampleTerrainSurface(_ground, _terrainWorld, step.ankle, ground, normal) || normal.y < .65f)
                return false;

            // Preserve authored lift through the swing. Uphill toes must still
            // clear the ground as they approach the next contact.
            const float lift = step.ankle.y - origin.y - soleHeight;
            const float contact = 1.f - glm::smoothstep(.025f, .18f, lift);
            const float slope = ground - origin.y;
            const float correction = std::max(slope * contact, slope - lift);
            step.target = step.ankle + up * (weight * std::clamp(correction, -.25f, .25f));
            step.normal = glm::normalize(glm::mix(up, normal, weight * contact));

            // Lower both hips just enough for the downhill leg to reach.
            const auto delta = step.hip - step.target;
            const float reach = step.upper + step.lower - .0002f;
            const float vertical = std::sqrt(std::max(0.f, reach*reach-delta.x*delta.x-delta.z*delta.z));
            drop = std::max(drop, delta.y - vertical);
        }

        drop = std::min(drop, .19f * weight);
        local = _pose.localNodeMatrices;
        auto pelvisWorld = world(body);
        pelvisWorld[3].y -= drop;
        local[body] = glm::inverse(world(parent(body))) * pelvisWorld;
        for (size_t i = 0; i < legs.size(); ++i)
        {
            const auto& leg = legs[i];
            const auto& s = steps[i];
            const Vector3 hip = s.hip - drop*up;
            const float distance = glm::distance(s.target, hip);
            if (!(distance > .001f))
                return false;
            const auto axis = (s.target-hip)/distance;
            const float length = std::clamp(distance, std::abs(s.upper-s.lower)+.0001f, s.upper+s.lower-.0001f);
            const auto ankle = hip + axis*length;
            const float along = (s.upper*s.upper - s.lower*s.lower + length*length)/(2*length);
            const float bend = std::sqrt(std::max(0.f, s.upper*s.upper - along*along));
            // Keep the knee in its animated bend plane, even at full extension.
            const auto original = glm::normalize(s.ankle - s.hip);
            auto pole = s.knee - s.hip;
            pole -= original*glm::dot(original, pole);
            if (glm::length(pole) < .002f)
                pole = Vector3(_world[2]);
            pole -= axis*glm::dot(axis, pole);
            if (!(glm::length(pole) > .00001f))
                return false;
            const auto knee = hip + axis*along + glm::normalize(pole)*bend;

            auto thigh = Aim(world(leg.thigh), s.knee-s.hip, knee-hip);
            thigh[3] = Vector4(hip,1);
            auto shin = Aim(world(leg.shin), s.ankle-s.knee, ankle-knee);
            shin[3] = Vector4(knee,1);
            auto control = Aim(world(leg.control), up, s.normal);
            control[3] = Vector4(ankle,1);
            local[leg.thigh] = glm::inverse(pelvisWorld)*thigh;
            local[leg.shin] = glm::inverse(thigh)*shin;
            local[leg.control] = glm::inverse(world(parent(leg.control)))*control;
        }
        // Reject singular imported bone transforms before publishing the pose.
        for (const auto& leg : legs)
            for (int node : {body, leg.thigh, leg.shin, leg.control})
                for (int column = 0; column < 4; ++column)
                    for (int row = 0; row < 4; ++row)
                        if (!std::isfinite(local[node][column][row]))
                            return false;
        if (!_model.BlendPoseFromLocalMatrices(_pose, local, 0))
            return false;

        static const bool trace = std::getenv("CANIS_TRACE_FEET") != nullptr;
        if (trace)
        {
            for (const auto& leg : legs)
            {
                const Vector3 foot(world(leg.control)[3]);
                float height;
                if (SampleTerrainSurface(_ground, _terrainWorld, foot, height, normal))
                    std::fprintf(stdout, "Foot %s offset %.5f gap %.5f slope %.5f drop %.5f\n",
                        leg.foot.c_str(), foot.y-height-soleHeight,
                        glm::distance(foot, Vector3(world(leg.end)[3])), normal.y, drop);
            }
            std::fflush(stdout);
        }
        return true;
    }
}
