#pragma once

#include <cstdint>
#include <glm/vec3.hpp>

namespace cutum
{

// Packed geometry can be the sole representation in any visible column.
// The mesh prefetch rim (RD+1) is intentionally outside this draw domain.
inline bool InPackedDrawRange(glm::ivec3 section, glm::ivec3 camera, int effective_rd)
{
  const int64_t radius = effective_rd;
  const int64_t dx = int64_t(section.x) - camera.x;
  const int64_t dz = int64_t(section.z) - camera.z;
  return dx >= -radius && dx <= radius && dz >= -radius && dz <= radius;
}

} // namespace cutum
