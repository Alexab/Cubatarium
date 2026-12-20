#pragma once

#include "Items/ItemSurfaceFieldObservation.h"
#include "Items/LegacyHeldCarrierDrawAudit.h"
#include <array>
#include <filesystem>
#include <string>

namespace cutum
{
struct ItemDrawRequest;

struct NaturalActorTextureAudit
{
  int Width{}, Height{}, InternalFormat{}, RedBits{}, GreenBits{}, BlueBits{}, AlphaBits{}, RedType{};
  int MinFilter{}, MagFilter{}, WrapS{}, WrapT{}, BaseLevel{}, MaxLevel{};
  int SamplerBinding{}, ActiveUnit{-1};
  bool FramebufferSrgb{}, Observed{};
};

struct NaturalWornBodyFieldAudit
{
  uint64_t Actor{}, ArmorInstance{}, CaptureSequence{}, WorldEpoch{}, FrameEpoch{}, CreatureGeneration{};
  size_t ActorRangeFirst{}, ActorRangeEnd{}, WornRangeFirst{}, WornRangeEnd{};
  bool LegacyProfile{};
  LegacyHeldCarrierOcclusionAudit BodyPrefix;

  struct SelectionOutlineWitness
  {
    struct Issue
    {
      size_t Order{}, Issues{}, IndexCount{};
      glm::ivec3 Cell{0};
      glm::vec3 Low{0.f}, High{0.f};
      glm::mat4 SubmittedMvp{0.f}, BoundMvp{0.f};
      glm::vec4 SubmittedColor{0.f}, BoundColor{0.f};
      unsigned Block{}, Program{}, VertexArray{}, ElementBuffer{}, DepthFunc{}, DrawMode{};
      float LineWidth{};
      bool BreakTarget{}, DepthTest{}, DepthWrite{}, UniformsPresent{}, BeforeBody{};
    };

    uint64_t WorldEpoch{}, FrameEpoch{};
    size_t Passes{}, IssueCount{};
    unsigned SourceVertexArray{}, SourceElementBuffer{};
    bool BreakTarget{}, PlaceTarget{};
    bool BreakInReach{}, HasPlaceCell{}, HoldingBlock{};
    size_t HaloDraws{};
    // Fixed copies of the immutable arrays uploaded by InitOutlineBuffers.
    std::array<float, 24> Positions{};
    std::array<unsigned, 24> Indices{};
    std::array<Issue, 2> Issues;
  } Outline;

  struct CarrierWitness
  {
    size_t Requests{};
    glm::vec3 BodyOrigin{0.f}, BodySize{0.f}, BodyCenter{0.f}, FogColor{0.f};
    glm::ivec3 Cell{0};
    SceneLightSample Sample;
    glm::vec2 Before{0.f}, Target{0.f}, Eased{0.f};
    float Dt{}, DayNightFactor{}, MoonNightFactor{}, WeatherSkyAttenuation{}, PrecipitationIntensity{}, MinAmbient{};
    bool Physical{}, RoundedCellSolid{}, SeededBefore{}, DistanceFog{};
  } Carrier;

  struct WornWitness
  {
    // A queued shared_ptr owns this pointee through the actual draw and Paint.
    const ItemDrawRequest *Request{};
    size_t Admissions{}, Flushes{}, DrawCount{};
    std::filesystem::path Path;
    glm::mat4 ViewProjection{1.f}, HatWorld{1.f}, SubmittedMvp{1.f};
    glm::vec3 HatLow{0.f}, HatHigh{0.f};
    glm::vec2 StampedLight{0.f};
    float StampedFog{};
    bool HatPrepared{}, OwnSamplePositionPresent{};
    ItemSurfaceFieldFrame Issues;
    NaturalActorTextureAudit Texture;
  } Worn;

  struct LegacyWornWitness
  {
    static constexpr size_t kAttachmentCount = 2;
    static constexpr size_t kSourcePrimitiveCount = 4;

    struct Attachment
    {
      std::string Bone;
      glm::mat4 World{1.f}, Model{1.f};
    };

    struct Primitive
    {
      // The queued alias retains the mesh and its source texture stem through Paint.
      LegacyLoosePrimitiveDrawAudit Issue;
      NaturalActorTextureAudit Texture;
      const std::string *TextureStem{};
      size_t Attachment{}, SourcePrimitive{}, QueueIndex{};
      glm::vec2 StampedLight{0.f};
      float StampedFog{};
      int DepthFunc{};
      bool FileTexture{}, AliasedOwner{}, DepthTest{}, DepthWrite{}, FaceCull{};
    };

    size_t Admissions{}, AttachmentCount{}, Stamps{}, DrawCount{};
    std::filesystem::path Path;
    glm::mat4 ViewProjection{1.f}, Fit{1.f}, WearLocal{1.f};
    glm::vec3 SourceLow{0.f}, SourceHigh{0.f};
    bool DefaultWear{}, QueueKeysQualified{};
    std::array<Attachment, kAttachmentCount> Attachments;
    std::array<Primitive, kAttachmentCount * kSourcePrimitiveCount> Primitives;
  } LegacyWorn;

  struct TorsoWitness
  {
    // The actual rigid queue retains the mesh, including indexed positions/UVs.
    const BoneSkeletonCubeMeshCpu *Mesh{};
    size_t Admissions{}, QueueIndex{}, CubeIndex{};
    std::string Bone, GeometryFile, GeometryId, AppearanceKey, EffectiveSkin, TextureKey;
    std::filesystem::path TexturePath;
    unsigned ResolvedTextureId{};
    glm::mat4 BodyWorld{1.f};
    LegacyLoosePrimitiveDrawAudit Issue;
    NaturalActorTextureAudit Texture;
  } Torso;
};

class UNaturalWornBodyFieldAuditScope
{
public:
  explicit UNaturalWornBodyFieldAuditScope(NaturalWornBodyFieldAudit *audit) noexcept
      : Previous(Current) { Current = audit; }
  ~UNaturalWornBodyFieldAuditScope() { Current = Previous; }
  UNaturalWornBodyFieldAuditScope(const UNaturalWornBodyFieldAuditScope &) = delete;
  UNaturalWornBodyFieldAuditScope &operator=(const UNaturalWornBodyFieldAuditScope &) = delete;

  static inline thread_local NaturalWornBodyFieldAudit *Current{nullptr};

private:
  NaturalWornBodyFieldAudit *Previous;
};
} // namespace cutum
