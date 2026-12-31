#pragma once

#include <glm/glm.hpp>

namespace cutum
{

struct CameraLensSnapshot
{
  float VerticalFovDegrees;
  float AspectRatio;
  float NearPlane;
  float FarPlane;
};

/// Callback supplied by World/Creatures during presentation to sweep a
/// third-person camera boom against terrain voxels without Render/Camera
/// including World.h.
using CameraBoomSweepFn = float (*)(const void *context, glm::vec3 start,
                                    glm::vec3 end, float radius);

} // namespace cutum
