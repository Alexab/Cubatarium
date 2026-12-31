#pragma once

#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"

namespace cutum
{
/// One selected physical cargo body after ordinary world item admission.
/// Mesh keys borrow from the queue until the end of Paint.
struct LegacyPhysicalCargoDrawAudit
{
  int BodyId{0};
  uint64_t Actor{0}, ItemInstance{0}, AuditSequence{0}, WorldEpoch{0}, FrameEpoch{0};
  uint64_t CreatureGeneration{0};
  size_t Admissions{0}, SampleRequests{0};
  size_t ActorRangeFirst{0}, ActorRangeEnd{0}, CargoRangeFirst{0}, CargoRangeEnd{0};
  glm::vec3 BodyPosition{0.f};
  glm::ivec3 Cell{0};
  SceneLightSample Sample;
  float DayNightFactor{0.f}, MoonNightFactor{0.f}, WeatherSkyAttenuation{0.f};
  float PrecipitationIntensity{0.f}, MinAmbient{0.f};
  bool RoundedCellSolid{false}, Physical{false}, DistanceFog{false}, FramebufferSrgb{false};
  std::array<LegacyLoosePrimitiveDrawAudit, 3> Primitives;
  std::array<glm::vec2, 3> StampedLights{};
  std::array<float, 3> StampedFog{};
  LegacyHeldCarrierOcclusionAudit Occlusion;

  bool Matches(int body, uint64_t carrier, uint64_t instance) const noexcept
  {
    return body == BodyId && carrier == Actor && instance == ItemInstance;
  }

  void RecordAdmission(const CreatureDrawQueue &queue, size_t first,
                       glm::vec3 position, const SceneLightSample *sample,
                       glm::ivec3 cell, bool roundedCellSolid, bool physical)
  {
    ++Admissions;
    CargoRangeFirst = first;
    CargoRangeEnd = queue.Size();
    BodyPosition = position;
    if (sample)
    {
      ++SampleRequests;
      Cell = cell;
      Sample = *sample;
      RoundedCellSolid = roundedCellSolid;
      Physical = physical;
    }
    if (CargoRangeEnd - first != Primitives.size())
      return;
    for (size_t i = 0; i < Primitives.size(); ++i)
    {
      const auto &request = queue.InspectRequests()[first + i];
      if (request.Kind != CreatureDrawKind::SkeletalMesh)
        continue;
      auto &draw = Primitives[i];
      draw.Mesh = request.SkeletalMesh.get();
      draw.SubmittedMvp = request.Mvp;
      draw.SubmittedTexture = request.Texture;
      StampedLights[i] = request.Light;
      StampedFog[i] = request.Fog;
    }
  }
};

class ULegacyPhysicalCargoDrawAuditScope
{
public:
  explicit ULegacyPhysicalCargoDrawAuditScope(LegacyPhysicalCargoDrawAudit *audit) noexcept
      : Previous(Current)
  {
    Current = audit;
  }
  ~ULegacyPhysicalCargoDrawAuditScope() { Current = Previous; }
  ULegacyPhysicalCargoDrawAuditScope(const ULegacyPhysicalCargoDrawAuditScope &) = delete;
  ULegacyPhysicalCargoDrawAuditScope &operator=(const ULegacyPhysicalCargoDrawAuditScope &) = delete;

  static inline thread_local LegacyPhysicalCargoDrawAudit *Current{nullptr};

private:
  LegacyPhysicalCargoDrawAudit *Previous;
};
} // namespace cutum
