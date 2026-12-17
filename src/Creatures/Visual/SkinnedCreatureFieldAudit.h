#pragma once

#include "Items/NaturalWornBodyFieldAudit.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace cutum
{
class UCreatureVisualGltf;
struct GltfPrimitiveCpu;

enum class SkinnedCreatureDrawStage { Before, After };

/// Scope-owned witness for one selected world skinned primitive. The queue
/// retains its mesh and palette through Paint; those pointers are join keys.
struct SkinnedCreatureFieldAudit
{
  static constexpr size_t kVertices = 480, kIndices = 720, kBones = 17;
  static constexpr size_t kReadbackChunkBytes = 4000;
  uint64_t Actor{}, CaptureSequence{}, WorldEpoch{}, FrameEpoch{}, CreatureGeneration{};
  bool LocalLight{}, QueueKeyQualified{};
  size_t PoseUpdates{}, Admissions{}, ActorRangeFirst{}, ActorRangeEnd{}, QueueIndex{};
  size_t QueuedMatches{}, Stamps{}, Issues{};
  void *RecordOwner{};
  void (*RecordStage)(void *, SkinnedCreatureDrawStage){};
  const UCreatureVisualGltf *Visual{};
  const GltfPrimitiveCpu *Primitive{};
  const std::vector<glm::mat4> *Palette{};
  glm::vec2 StampedLight{0.f};
  float StampedFog{}, HitFlash{};

  struct PoseWitness
  {
    std::string Species, ModelDirectory, ModelFile, TextureStem, TextureKey;
    std::string LocomotionState, Clip, FadeClip;
    glm::vec3 FeetPosition{0.f};
    glm::mat4 RootAnim{1.f}, BodyWorld{1.f}, ViewProjection{1.f};
    float ActorYaw{}, DefYawOffset{}, BodyYaw{}, ModelScale{}, DefOffsetY{}, BindMinY{};
    float PreviousTransitionLift{}, TransitionLift{}, EffectiveFeetOffsetY{};
    float HorizontalSpeed{}, Delta{}, ClipTime{}, FadeTime{}, FadeWeight{}, Playback{};
    int MovementMode{};
    bool OnGround{}, InFluid{}, Loop{}, HasSkin{};
  } Pose;

  NaturalWornBodyFieldAudit::CarrierWitness Light;
  LegacyLoosePrimitiveDrawAudit Issue;
  NaturalActorTextureAudit Texture;

  struct VertexAttribute
  {
    unsigned Buffer{};
    int Size{}, Type{}, Stride{};
    uintptr_t Offset{};
    bool Enabled{}, Normalized{}, Integer{};
  };

  struct GlErrors
  {
    std::array<unsigned, 16> Codes{};
    size_t Count{};
    bool Truncated{};
    bool Clear() const noexcept { return !Count && !Truncated; }
  };

  struct GpuWitness
  {
    bool Supported{}, Readback{}, BufferStateRestored{};
    size_t VertexCount{}, IndexCount{};
    unsigned ExpectedProgram{}, VertexArray{}, ElementBuffer{}, Mode{}, IndexType{};
    int SamplerUnit{-1}, DepthFunc{};
    int BlendSrcRgb{}, BlendDstRgb{}, BlendSrcAlpha{}, BlendDstAlpha{};
    int BlendEquationRgb{}, BlendEquationAlpha{};
    bool DepthTest{}, DepthWrite{}, Cull{}, Blend{};
    std::array<bool, 4> ColorWrite{};
    std::array<VertexAttribute, 4> Attributes;
    int64_t VertexBufferBytes{}, IndexBufferBytes{};
    // FNV-1a over posUV float32, joints uint8, weights float32, indices
    // uint32 separately, in source vertex/index order (little-endian target).
    std::array<uint64_t, 4> CpuHashes{}, GpuHashes{};
    // Generic GL_ARRAY_BUFFER and GL_UNIFORM_BUFFER names, in that order.
    std::array<int, 2> BeforeBindings{}, AfterBindings{};
    GlErrors PriorErrors, SnapshotErrors, TransferErrors, RestoreErrors;
  } Gpu;

  struct PaletteWitness
  {
    unsigned BlockIndex{UINT32_MAX}, Buffer{};
    int BindingPoint{-1}, DeclaredBytes{};
    int64_t IndexedStart{}, IndexedBytes{}, BufferBytes{};
    size_t CpuCount{}, ReadCount{};
    std::array<glm::mat4, kBones> Matrices = [] {
      std::array<glm::mat4, kBones> result;
      result.fill(glm::mat4(0.f));
      return result;
    }();
  } PaletteGpu;
};

class USkinnedCreatureFieldAuditScope
{
public:
  explicit USkinnedCreatureFieldAuditScope(SkinnedCreatureFieldAudit *audit) noexcept
      : Previous(Current) { Current = audit; }
  ~USkinnedCreatureFieldAuditScope() { Current = Previous; }
  USkinnedCreatureFieldAuditScope(const USkinnedCreatureFieldAuditScope &) = delete;
  USkinnedCreatureFieldAuditScope &operator=(const USkinnedCreatureFieldAuditScope &) = delete;

  static inline thread_local SkinnedCreatureFieldAudit *Current{nullptr};

private:
  SkinnedCreatureFieldAudit *Previous;
};
} // namespace cutum
