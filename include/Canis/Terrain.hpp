#pragma once

#include <Canis/Components.hpp>

namespace Canis
{
    // Sample the rendered triangles of an upright terrain in world coordinates.
    bool SampleTerrainSurface(Entity& _entity, const Vector3& _point, float& _height, Vector3& _normal);
    bool RebuildTerrainEntity(Entity &_entity);
}
