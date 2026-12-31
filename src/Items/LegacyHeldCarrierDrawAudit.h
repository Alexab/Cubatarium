#pragma once

#include "Items/LegacyLooseItemDrawAudit.h"
#include <array>
#include <filesystem>
#include <memory>
#include <vector>

namespace cutum
{
enum class CreaturePartMesh;

struct LegacyHeldCarrierBodyIssue
{
  // These source arrays and mesh keys are owned by the queued draw or the
  // built-in cube data. RecordLegacyHeldCarrierAudit consumes them after Paint.
  const BoneSkeletonCubeMeshCpu *Mesh{};
  const float *Positions{};
  const unsigned int *Indices{};
  size_t VertexCount{}, PositionStride{}, IndexCount{}, QueueIndex{}, MeshHash{}, Issues{};
  CreaturePartMesh Part{};
  glm::mat4 SubmittedMvp{1.f}, BoundMvp{1.f};
  unsigned SubmittedTexture{}, Program{}, Texture{};
  int DepthFunc{}, CullFaceMode{}, FrontFace{};
  bool UniformsPresent{}, DepthTest{}, DepthWrite{}, FaceCull{};
};

struct LegacyHeldCarrierOcclusionAudit
{
  std::vector<LegacyHeldCarrierBodyIssue> Body;
  const char *Refusal{};
};

/// One admitted inventory-held legacy item in a selected Paint call.
/// The queue owns the primitive meshes. The witness only borrows their keys.
struct LegacyHeldCarrierDrawAudit
{
  static constexpr size_t kPrimitiveCount = 3;

  uint64_t Actor{0}, ExpectedInstance{0}, ItemInstance{0};
  uint64_t AuditSequence{0}, WorldEpoch{0}, FrameEpoch{0}, CreatureGeneration{0};
  uint64_t CacheFrame{0};
  std::filesystem::path ModelPath;
  size_t SampleRequests{0}, Submissions{0}, Stamps{0};
  size_t ActorRangeFirst{0}, ActorRangeEnd{0}, HeldRangeFirst{0}, HeldRangeEnd{0};
  glm::vec3 BodyOrigin{0.f}, BodySize{0.f}, BodyCenter{0.f}, FogColor{0.f};
  glm::ivec3 Cell{0};
  SceneLightSample Sample;
  glm::vec2 Before{0.f}, Target{0.f}, Eased{0.f};
  float Dt{0.f};
  float DayNightFactor{0.f}, MoonNightFactor{0.f}, WeatherSkyAttenuation{0.f};
  float PrecipitationIntensity{0.f}, MinAmbient{0.f};
  bool RoundedCellSolid{false}, Physical{false}, SeededBefore{false};
  bool DistanceFog{false}, FramebufferSrgb{false};
  std::array<LegacyLoosePrimitiveDrawAudit, kPrimitiveCount> Primitives;
  std::array<glm::vec2, kPrimitiveCount> StampedLights{};
  std::array<float, kPrimitiveCount> StampedFog{};
  std::unique_ptr<LegacyHeldCarrierOcclusionAudit> Occlusion;
};

class UHeldLegacyCarrierDrawAuditScope
{
public:
  explicit UHeldLegacyCarrierDrawAuditScope(LegacyHeldCarrierDrawAudit *audit) noexcept
      : Previous(Current)
  {
    Current = audit;
  }
  ~UHeldLegacyCarrierDrawAuditScope() { Current = Previous; }
  UHeldLegacyCarrierDrawAuditScope(const UHeldLegacyCarrierDrawAuditScope &) = delete;
  UHeldLegacyCarrierDrawAuditScope &operator=(const UHeldLegacyCarrierDrawAuditScope &) = delete;

  static inline thread_local LegacyHeldCarrierDrawAudit *Current{nullptr};

private:
  LegacyHeldCarrierDrawAudit *Previous;
};
} // namespace cutum
