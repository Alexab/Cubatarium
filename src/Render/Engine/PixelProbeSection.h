#pragma once
#include <algorithm>
#include <glm/glm.hpp>

namespace cutum
{
// Section origins are integer voxel centers. Include both owners at seams.
inline bool PixelRayIntersectsSection(glm::vec3 eye, glm::vec3 direction,
                                      float farDistance, glm::vec3 origin)
{
  float first = 0, last = farDistance;
  for (int i = 0; i < 3; ++i)
  {
    const float lo = origin[i] - .5f - eye[i];
    const float hi = origin[i] + 15.5f - eye[i];
    if (direction[i] == 0)
    {
      if (lo > 0 || hi < 0) return false;
      continue;
    }
    float a = lo / direction[i], b = hi / direction[i];
    if (a > b) std::swap(a, b);
    first = std::max(first, a);
    last = std::min(last, b);
    if (first > last) return false;
  }
  return true;
}
} // namespace cutum
