#pragma once

#include "World/Lighting/SceneLightSample.h"
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace cutum
{
struct BoneSkeletonCubeMeshCpu;

struct LegacyLoosePrimitiveDrawAudit
{
  // The queue owns this mesh throughout Paint. The pointer is a join key
  // within that call only, and is never serialized.
  const BoneSkeletonCubeMeshCpu *Mesh{nullptr};
  glm::mat4 SubmittedMvp{1.f}, Mvp{1.f};
  unsigned SubmittedTexture{0}, Program{0}, Texture{0};
  size_t MeshHash{0}, IndexCount{0}, Issues{0};
  glm::vec2 Light{0.f};
  glm::vec4 Tint{0.f};
  glm::vec3 FogColor{0.f};
  float LitEnabled{0.f}, FogFactor{0.f}, FogEnabled{0.f};
  float EnvMinAmbient{0.f}, EnvDayFactor{0.f}, EnvNightFactor{0.f};
  float EnvSkyLightScale{0.f};
  bool UniformsPresent{false};
};

/// Per-Paint observer for one explicitly selected loose body.
struct LegacyLooseItemDrawAudit
{
  int BodyId{0};
  uint64_t ItemInstance{0}, WorldEpoch{0}, FrameEpoch{0};
  std::string ItemId;
  glm::vec3 Position{0.f}, FogColor{0.f};
  glm::ivec3 Cell{0};
  SceneLightSample Sample;
  size_t Admissions{0}, SampleRequests{0};
  float DayNightFactor{0.f}, MoonNightFactor{0.f}, WeatherSkyAttenuation{0.f};
  float PrecipitationIntensity{0.f}, MinAmbient{0.f};
  bool OnSupport{false}, RoundedCellSolid{false}, Physical{false};
  bool DistanceFog{false}, FramebufferSrgb{false};
  std::vector<LegacyLoosePrimitiveDrawAudit> Primitives;
};
} // namespace cutum
