#pragma once

#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/SkinnedCreatureFieldAudit.h"
#include <array>
#include <cstdint>
#include <string>

namespace cutum
{
class CreatureDrawQueue;
class UCreatureVisualRigid;

enum class RigidCreatureDrawStage { Before, After };

/// One temporary world-paint observation of the authored ten-part walker.
struct RigidCreatureFieldAudit
{
  static constexpr size_t kPartCount = 10;
  static constexpr size_t kVertices = 24, kIndices = 36;
  uint64_t Actor{}, CaptureSequence{}, WorldEpoch{}, FrameEpoch{}, CreatureGeneration{}, CacheFrame{};
  size_t PoseUpdates{}, Admissions{}, ActorRangeFirst{}, ActorRangeEnd{}, FlushFirst{}, Stamps{}, Issues{};
  bool LocalLight{}, QueueKeysQualified{};
  const char *Refusal{};
  void *RecordOwner{};
  void (*RecordStage)(void *, RigidCreatureDrawStage){};
  const UCreatureVisualRigid *Visual{};
  float HitFlash{};

  struct PoseWitness
  {
    CreatureLocomotionFacts Facts;
    LocomotionArchetype PoseArchetype{};
    bool PresenterRan{}, ExternalMotion{};
    std::string CreatureId, DefinitionId, Backend, TextureLayout;
    glm::vec3 FeetPosition{0.f}, BoundsSize{0.f};
    glm::mat4 ViewProjection{1.f};
    float ActorYaw{}, DefYawOffset{}, BodyYaw{}, EyeHeight{}, ViewEyeHeight{};
    float StanceBlend{}, PresenterCrouch{}, CrouchDrop{}, Delta{};
    float WalkSpeed{}, LegSwing{}, TailSwing{}, BodyBob{}, RunSpeedMultiplier{}, FlyBodyPitch{};
  } Pose;

  NaturalWornBodyFieldAudit::CarrierWitness Light;

  struct GpuWitness
  {
    bool Supported{}, Readback{}, BufferStateRestored{};
    unsigned ExpectedProgram{}, VertexArray{}, ElementBuffer{}, Mode{}, IndexType{};
    int DrawFramebuffer{};
    std::array<int, 4> Viewport{};
    int SamplerUnit{-1}, DepthFunc{}, CullFaceMode{}, FrontFace{};
    int BlendSrcRgb{}, BlendDstRgb{}, BlendSrcAlpha{}, BlendDstAlpha{};
    int BlendEquationRgb{}, BlendEquationAlpha{};
    bool DepthTest{}, DepthWrite{}, Cull{}, Blend{};
    std::array<bool, 4> ColorWrite{};
    std::array<SkinnedCreatureFieldAudit::VertexAttribute, 2> Attributes{};
    int64_t VertexBufferBytes{}, IndexBufferBytes{};
    // FNV-1a over interleaved float32 position/UV and uint32 indices, separately.
    std::array<uint64_t, 2> CpuHashes{}, GpuHashes{};
    int BeforeArrayBuffer{}, AfterArrayBuffer{};
    SkinnedCreatureFieldAudit::GlErrors PriorErrors, SnapshotErrors, TransferErrors, RestoreErrors;
  };

  struct PartWitness
  {
    std::string Id, PrimaryTextureKey, BaseTextureKey, TextureKey;
    CreaturePartMesh MeshKind{CreaturePartMesh::Box};
    size_t SourceIndex{}, QueueIndex{}, FlushIndex{}, IssueOrder{};
    glm::vec3 PoseOffset{0.f}, PoseEuler{0.f};
    glm::mat4 Model{1.f};
    glm::vec2 StampedLight{0.f};
    float StampedFog{}, AppliedHitFlash{};
    bool HasPartPose{};
    LegacyLoosePrimitiveDrawAudit Issue;
    NaturalActorTextureAudit Texture;
    GpuWitness Gpu;
  };
  std::array<PartWitness, kPartCount> Parts;
};

class URigidCreatureFieldAuditScope
{
public:
  explicit URigidCreatureFieldAuditScope(RigidCreatureFieldAudit *audit) noexcept
      : Previous(Current) { Current = audit; }
  ~URigidCreatureFieldAuditScope() { Current = Previous; }
  URigidCreatureFieldAuditScope(const URigidCreatureFieldAuditScope &) = delete;
  URigidCreatureFieldAuditScope &operator=(const URigidCreatureFieldAuditScope &) = delete;

  static inline thread_local RigidCreatureFieldAudit *Current{};

private:
  RigidCreatureFieldAudit *Previous;
};

/// Qualify the admitted source range against the whole queue before stable sort.
/// Used only within an active observation or the isolated GL fixture.
void VerifyRigidCreatureQueue(RigidCreatureFieldAudit &audit, const CreatureDrawQueue &queue);
} // namespace cutum
