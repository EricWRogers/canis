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
        // A pose may belong to another detail level of the same figure, with other keys or none.
        if (_primitive >= m_primitives.size() || !m_primitives[_primitive].shapes ||
            _pose.shapeWeights.size() != m_shapeKeys.size())
            return rest;
        const auto *old = _pose.shapeCache.get();
        const bool usable = old && old->model == this && old->geometryRevision == m_geometryRevision &&
                            old->blocks.size() == m_primitives.size();
        if (usable && old->weights == _pose.shapeWeights && old->detailError == _pose.detailError) return old->blocks[_primitive];

        auto cache = std::make_shared<Pose3D::ShapeCache>();
        cache->model = this;
        cache->geometryRevision = m_geometryRevision;
        cache->weights = _pose.shapeWeights;
        cache->detailError = _pose.detailError;
        cache->blocks.resize(m_primitives.size());
        for (size_t index = 0; index < m_primitives.size(); ++index)
        {
            const auto &primitive = m_primitives[index];
            if (!primitive.shapes) continue;
            const auto &shapes = *primitive.shapes;
            const auto *detail = PoseDetail(&_pose, primitive);
            const u32 vertices = detail ? detail->vertices : ~u32(0);
            bool active = false;
            float drift = 0; // since the block we hold was made
            const auto *held = usable ? old->blocks[index].get() : nullptr;
            for (size_t k = 0; k < shapes.keys.size(); ++k)
            {
                if (shapes.keys[k].vertices.empty()) continue;
                const float weight = cache->weights[shapes.firstKey + k], was = held ? held->weights[k] : 0.0f;
                active |= Active(weight);
                // A key that only turns normals still counts, as if it moved its points by a centimetre.
                if (weight != was) drift += std::abs(weight - was) * std::max(shapes.keys[k].reach, .01f);
            }
            // A face can talk without the body below it being added up again. From further away, neither is a change
            // that stays well below a pixel. It is always measured from what is on screen, so nothing adds up.
            const u32 needed = std::min(vertices, shapes.first + shapes.count);
            const bool enough = !held || shapes.first + held->offsets.size() >= needed;
            if (usable && enough && drift <= _pose.detailError * .25f)
                cache->blocks[index] = old->blocks[index];
            else if (active)
                cache->blocks[index] = SumShapes(primitive, cache->weights, vertices);
        }
        _pose.shapeCache = std::move(cache);
        return _pose.shapeCache->blocks[_primitive];
    }

    std::shared_ptr<const ModelAsset::ShapeBlock3D> ModelAsset::SumShapes(const Primitive3D &_primitive,
                                                                           const std::vector<float> &_weights, u32 _vertices) const
    {
        static std::atomic<u64> nextId{1};
        const auto &shapes = *_primitive.shapes;
        auto block = std::make_shared<ShapeBlock3D>();
        block->first = shapes.first;
        const u32 end = std::min(_vertices, shapes.first + shapes.count);
        if (end > shapes.first) block->offsets.resize(end - shapes.first);
        block->weights.resize(shapes.keys.size());
        for (size_t k = 0; k < shapes.keys.size(); ++k)
        {
            const auto &key = shapes.keys[k];
            const float weight = block->weights[k] = _weights[shapes.firstKey + k];
            if (!Active(weight)) continue;
            block->reach += std::abs(weight) * key.reach;
            const bool moves = !key.positions.empty();
            for (size_t i = 0; i < key.vertices.size() && key.vertices[i] < end; ++i)
            {
                auto &out = block->offsets[key.vertices[i] - shapes.first];
                for (int axis = 0; axis < 3; ++axis)
                {
                    if (moves) out.position[axis] += weight * key.positions[i][axis];
                    out.normal[axis] += weight * key.normals[i][axis];
                }
            }
        }
        if (block->offsets.empty()) return {};
        block->id = nextId.fetch_add(1, std::memory_order_relaxed);
        return block;
    }

    void ModelAsset::UseDetail(const Pose3D &_pose, float _error) const
    {
        // Held until the distance has changed by a tenth, so a figure at one place does not switch back and forth.
        if (!m_hasDetails || !std::isfinite(_error) || _error <= 0) _pose.detailError = 0;
        else if (_error < _pose.detailError || _error > _pose.detailError * 1.1f) _pose.detailError = _error;
    }

    const ModelAsset::Primitive3D::Detail3D *ModelAsset::PoseDetail(const Pose3D *_pose, const Primitive3D &_primitive, float _scale)
    {
        const Primitive3D::Detail3D *best = nullptr;
        if (_pose)
            for (const auto &detail : _primitive.details)
                if (detail.error <= _pose->detailError * _scale) best = &detail;
        return best;
    }
}
