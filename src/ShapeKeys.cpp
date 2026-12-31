// Shape keys (glTF morph targets) of a model. The active keys are added up once on the CPU when a weight changes,
// and both renderers and the CPU fallback read that one sum. A held shape therefore costs nothing per frame, keys at
// zero are never visited, and every pass and every renderer gets exactly the same offsets.
#include <Canis/Asset.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace Canis
{
    // Below this, a key moves nothing one could see: a fifth of a millimetre at two metres reach.
    static constexpr float RestWeight = 1e-4f;

    static bool Active(float weight) { return std::isfinite(weight) && std::abs(weight) > RestWeight; }

    i32 ModelAsset::FindShapeKey(const std::string &_name) const
    {
        for (size_t key = 0; key < m_shapeKeys.size(); ++key)
            if (m_shapeKeys[key].name == _name) return static_cast<i32>(key);
        return -1;
    }

    void ModelAsset::ResetShapeWeights(Pose3D &_pose) const
    {
        _pose.shapeWeights.resize(m_shapeKeys.size());
        for (size_t key = 0; key < m_shapeKeys.size(); ++key) _pose.shapeWeights[key] = m_shapeKeys[key].weight;
    }

    bool ModelAsset::SetShapeKey(Pose3D &_pose, const std::string &_name, float _weight) const
    {
        if (m_shapeKeys.empty() || !std::isfinite(_weight)) return false;
        if (_pose.shapeWeights.size() != m_shapeKeys.size()) ResetShapeWeights(_pose);
        bool found = false, changed = false;
        for (size_t key = 0; key < m_shapeKeys.size(); ++key)
        {
            if (m_shapeKeys[key].name != _name) continue;
            found = true;
            changed |= _pose.shapeWeights[key] != _weight;
            _pose.shapeWeights[key] = _weight;
        }
        // CPU vertices, bounds and copies of this pose go by the revision.
        if (changed && _pose.globalNodeMatrices.size() == m_nodes.size()) UpdateSkinning(_pose);
        return found;
    }

    float ModelAsset::ShapeReach(const Pose3D &_pose, const Primitive3D &_primitive) const
    {
        float reach = 0;
        if (_primitive.shapes && _pose.shapeWeights.size() == m_shapeKeys.size())
            for (size_t key = 0; key < _primitive.shapes->keys.size(); ++key)
                reach += std::abs(_pose.shapeWeights[_primitive.shapes->firstKey + key]) * _primitive.shapes->keys[key].reach;
        return reach;
    }

    const std::shared_ptr<const ModelAsset::ShapeBlock3D> &ModelAsset::PoseShapes(const Pose3D &_pose, size_t _primitive) const
    {
        static const std::shared_ptr<const ShapeBlock3D> rest;
        static std::atomic<u64> nextId{1};
        // A pose may belong to another detail level of the same figure, with other keys or none.
        if (_primitive >= m_primitives.size() || !m_primitives[_primitive].shapes ||
            _pose.shapeWeights.size() != m_shapeKeys.size())
            return rest;
        const auto *old = _pose.shapeCache.get();
        const bool usable = old && old->model == this && old->geometryRevision == m_geometryRevision &&
                            old->blocks.size() == m_primitives.size();
        if (usable && old->weights == _pose.shapeWeights) return old->blocks[_primitive];

        auto cache = std::make_shared<Pose3D::ShapeCache>();
        cache->model = this;
        cache->geometryRevision = m_geometryRevision;
        cache->weights = _pose.shapeWeights;
        cache->blocks.resize(m_primitives.size());
        for (size_t index = 0; index < m_primitives.size(); ++index)
        {
            if (!m_primitives[index].shapes) continue;
            const auto &shapes = *m_primitives[index].shapes;
            bool active = false, same = usable;
            for (size_t k = 0; k < shapes.keys.size(); ++k)
            {
                if (shapes.keys[k].vertices.empty()) continue;
                const float weight = cache->weights[shapes.firstKey + k];
                active |= Active(weight);
                same &= usable && old->weights[shapes.firstKey + k] == weight;
            }
            // A face can talk without the body below it being added up again.
            if (same)
            {
                cache->blocks[index] = old->blocks[index];
                continue;
            }
            if (!active) continue;
            auto block = std::make_shared<ShapeBlock3D>();
            block->id = nextId.fetch_add(1, std::memory_order_relaxed);
            block->first = shapes.first;
            block->offsets.resize(shapes.count);
            for (size_t k = 0; k < shapes.keys.size(); ++k)
            {
                const auto &key = shapes.keys[k];
                const float weight = cache->weights[shapes.firstKey + k];
                if (!Active(weight)) continue;
                block->reach += std::abs(weight) * key.reach;
                const bool moves = !key.positions.empty();
                for (size_t i = 0; i < key.vertices.size(); ++i)
                {
                    auto &out = block->offsets[key.vertices[i] - shapes.first];
                    for (int axis = 0; axis < 3; ++axis)
                    {
                        if (moves) out.position[axis] += weight * key.positions[i][axis];
                        out.normal[axis] += weight * key.normals[i][axis];
                    }
                }
            }
            cache->blocks[index] = std::move(block);
        }
        _pose.shapeCache = std::move(cache);
        return _pose.shapeCache->blocks[_primitive];
    }
}
