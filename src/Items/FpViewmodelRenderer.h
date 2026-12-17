#ifndef FP_VIEWMODEL_RENDERER_H
#define FP_VIEWMODEL_RENDERER_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "Items/ItemVisualInputs.h"
#include "Creatures/Visual/LegacyItemGpuScratch.h"
#include "Items/ItemVisualPresetLibrary.h"

typedef unsigned int GLuint;

namespace cutum
{
class VisualAssetCensus;

class UItemDefinitionStorage;
class UBlockDefinitionStorage;
class UTextureCubeStorage;
class UTextureCube;
class UCreatureTextureStorage;
class UShaderManager;
class UShaderProgram;
struct ResolvedCreatureAppearance;
struct CreatureDefinition;
struct CreatureBoneSkeletonMeshAsset;
struct InventoryEntryRef;
struct ItemRenderAsset;
struct ItemSurfaceFieldFrame;
struct ItemVisualState;

struct FpArmDrawAudit
{
  bool Left{false};
  std::string Source;
  GLuint Texture{0};
  glm::mat4 Mvp{1.f};
  uint64_t MeshHash{0};
  GLuint VertexBuffer{0};
  size_t VertexFloatCount{0};
  float SourceScale{1.f};
  glm::mat4 RootMvp{1.f};
  bool ProgramActive{false};
  glm::vec3 PalmLocal{0.f};
};

struct FpItemDrawAudit
{
  std::string Id;
  ItemVisualInputs Inputs;
  size_t VisiblePrimitives{0};
  glm::vec2 NdcLow{1e9f}, NdcHigh{-1e9f};
  bool AllInFront{true};
  glm::vec4 GripClip{0.f};
  glm::mat4 ModelWorld{1.f};
  bool Left{false};
};
struct FpLegacyItemDrawAudit
{
  std::string Id;
  glm::mat4 Mvp{1.f};
  uint64_t MeshHash{0};
  size_t IndexCount{0};
  GLuint Program{0}, Texture{0};
  bool Left{false}, WorldLighting{false};
};

enum class FpToolDepthStage { RightArm, FullViewmodel };

struct FpToolArmIssue
{
  std::string Bone;
  size_t Cube{0}, Indices{0};
  uint64_t MeshHash{0};
  GLuint Program{0}, Texture{0};
  int MvpLocation{-1};
  glm::mat4 BoundMvp{0.f};
  bool Left{false};
};

struct FpArmMaterialIssue
{
  size_t ArmIssueIndex{0};
  std::array<float, 48> SourceUv{};
  std::array<uint32_t, 36> SourceIndices{};
  int PrimitiveMode{0}, IndexType{0};
  GLuint Vao{0}, PositionBuffer{0}, UvBuffer{0}, ElementBuffer{0};
  int PositionType{0}, PositionSize{0}, PositionStride{0};
  int UvType{0}, UvSize{0}, UvStride{0};
  uintptr_t PositionOffset{0}, UvOffset{0};
  bool PositionEnabled{false}, PositionNormalized{false}, PositionInteger{false};
  bool UvEnabled{false}, UvNormalized{false}, UvInteger{false};
  GLuint Program{0}, Texture{0};
  int ActiveTexture{0}, SamplerBinding{0};
  int SamplerLocation{-1}, SamplerValue{-1}, LightLocation{-1};
  int AnimFrameLocation{-1}, AnimFrameCountLocation{-1};
  int AnimFrameValue{-1}, AnimFrameCountValue{-1};
  float LightIntensity{0.f};
  bool Linked{false};
  int TextureWidth{0}, TextureHeight{0}, InternalFormat{0}, RedType{0};
  std::array<int, 4> ColorBits{};
  int MinFilter{0}, MagFilter{0}, WrapS{0}, WrapT{0}, BaseLevel{0}, MaxLevel{0};
  bool DepthTest{false}, DepthWrite{false}, Cull{false}, Blend{false};
  int DepthFunc{0}, BlendSrcRgb{0}, BlendDstRgb{0}, BlendSrcAlpha{0}, BlendDstAlpha{0};
  int BlendEquationRgb{0}, BlendEquationAlpha{0};
  std::array<bool, 4> ColorWrite{};
  bool FramebufferSrgb{false};
};

struct FpArmMaterialAudit
{
  std::array<FpArmMaterialIssue, 3> Issues{};
  size_t IssueCount{0};
  bool Overflow{false}, Unsupported{false};
  bool WorldRequested{false}, WorldProgramReady{false};
  GLuint ExpectedProgram{0}, UnlitProgram{0}, SkinTexture{0};
  float RequestedIntensity{0.f};
  std::string SkinKey, SkinSourceCandidatePath;
};

/// Fixed same-draw evidence for an opt-in right-hand block preview.
struct FpHeldBlockAudit
{
  std::string Id, AtlasName;
  bool Requested{false}, Issued{false}, Overflow{false}, Unsupported{false};
  bool Left{false}, WorldRequested{false}, WorldProgramReady{false};
  GLuint ExpectedProgram{0}, UnlitProgram{0}, CatalogAtlas{0};
  float RequestedIntensity{0.f};
  glm::mat4 RootMvp{0.f}, BoundMvp{0.f};
  int MvpLocation{-1};
  glm::vec3 Socket{0.f};
  std::array<float, 72> SourcePositions{};
  uint64_t SourceMeshHash{0};
  FpArmMaterialIssue Binder;
};

/// Fixed observation of the selected procedural held-part draw.
struct FpProceduralHeldAudit
{
  FpHeldBlockAudit Draw;
  std::string ModelPath, TextureRole;
  bool SourceRead{false}, FallbackRod{false};
  size_t ParsedPartCount{0}, PartCount{0}, IssuedParts{0};
  glm::vec3 PartOffset{0.f}, PartSize{0.f};
  std::array<int, 3> SelectorRgb{};
};

/// Borrowed by a single opt-in native QA frame.
struct FpToolOcclusionAudit
{
  void *DepthOwner{nullptr};
  void (*RecordDepth)(void *, FpToolDepthStage){nullptr};
  FpArmMaterialAudit *ArmMaterial{nullptr};
  std::string Species, ArmDirectory, ArmFile, Geometry, Appearance, Backend;
  glm::vec2 WieldOffset{0.f}, Bob{0.f};
  float BobPhase{0.f}, Animation{-1.f}, Dig{-1.f}, UsePhase{0.f};
  float BowCharge{0.f}, BowWeight{0.f}, ThrowCharge{0.f};
  int CarryHands{0};
  bool HasAnimation{false}, UseHeld{false}, OffhandActive{false};
  bool AuthoredBow{false}, HasArmSource{false};
  std::vector<FpToolArmIssue> Arms;
};

/// Read-only observation of one renderer's motion owner. The caller copies
/// the borrowed preset and strings before advancing or destroying it.
struct FpToolMotionAudit
{
  std::string_view ActiveItem, PresetId;
  const ItemVisualPreset *Snapshot{nullptr};
  glm::vec2 WieldOffset{0.f}, Bob{0.f}, LastAngles{0.f};
  float BobPhase{0.f}, Animation{-1.f}, Duration{0.f}, Dig{-1.f}, FrameDt{0.f};
  int DigButton{-1};
  bool HaveLastAngles{false}, HoldAtEnd{false}, Holding{false};
};

struct FpViewmodelDrawAudit
{
  GLuint SkinTexture{0};
  glm::vec3 ViewForward{0, 0, -1};
  std::vector<FpArmDrawAudit> Arms;
  std::vector<FpItemDrawAudit> Items;
  std::vector<FpLegacyItemDrawAudit> LegacyItems;
  ItemSurfaceFieldFrame *MainHandField{nullptr};
  FpToolOcclusionAudit *ToolOcclusion{nullptr};
  FpHeldBlockAudit *HeldBlock{nullptr};
  FpProceduralHeldAudit *Procedural{nullptr};
  uint64_t MainHandInstance{0};
  bool BowSupport{false};
  float BowPoseWeight{0};
  glm::vec3 BowSupportTarget{0.f}, BowSupportPalm{0.f};
};

struct FpViewmodelDrawParams
{
  uint64_t ActorId{0}, WorldGeneration{0};
  int CarryHands{0};
  bool HasCarryContacts{false};
  glm::vec2 CarryRightNdc{0.f}, CarryLeftNdc{0.f};
  float ThrowCharge{0}, BowCharge{0};
  float ItemUsePhase{0.f}, ItemLightIntensity{1.f};
  bool LightLegacyWorldItem{false};
  bool LightWorldArms{false};
  bool ItemUseHeld{false};
  int ItemInspectionMode{0};
  float ItemAmbient{.65f};
  bool HasAmmo{false};
  glm::vec3 ItemLightDirection{-.4f, .8f, .6f};
  int FramebufferW{0};
  int FramebufferH{0};
  const InventoryEntryRef *Active{nullptr};
  const InventoryEntryRef *Offhand{nullptr};
  std::string SpeciesId;
  std::shared_ptr<const ResolvedCreatureAppearance> Appearance;
  const CreatureDefinition *Definition{nullptr};
  GLuint TargetFramebuffer{0};
  FpViewmodelDrawAudit *Audit{nullptr};
};

/// Clear-Z FP presentation with authored B arm meshes/UV when available.
/// Independent FP transforms/presets keep the world rig unchanged. The legacy
/// atlas boxes remain a fallback for definitions without usable arm geometry.
class UFpViewmodelRenderer
{
public:
  template<class Inspector> void InspectCatalogDomain(Inspector &out) const
  {out.BlockStorage(Blocks,"viewmodel");out.TextureCubes(Textures);}
  UFpViewmodelRenderer(
      std::shared_ptr<UItemDefinitionStorage> items,
      std::shared_ptr<UBlockDefinitionStorage> blocks,
      std::shared_ptr<UTextureCubeStorage> textures,
      std::shared_ptr<UCreatureTextureStorage> creatureTextures,
      std::shared_ptr<UShaderManager> shaderManager);
  ~UFpViewmodelRenderer();

  bool Initialize();
  void InspectVisualAssets(VisualAssetCensus &census) const;
  void InspectPreviewGpuBuffers(class TerrainGpuBufferCensus &out) const;
  void InspectActorGpuBuffers(class TerrainGpuBufferCensus &out) const;
  static void InspectLegacyVisualAssets(VisualAssetCensus &census);
  void Shutdown();

  void Update(float dt, float cameraYawDeg, float cameraPitchDeg,
              float moveSpeedHint);
  void NotifySwing(FpSwingKind kind);
  void NotifyUseVisual(const std::string &presetId, bool holdAtEnd);
  void ClearHeldVisual();
  void EndUseVisual();
  void SetActiveItemHint(const std::string &itemId);
  FpToolMotionAudit InspectToolMotionForQa() const noexcept;

  /// AFTER Geometry::Paint, BEFORE HUD. Default framebuffer.
  void DrawWorldOverlay(const FpViewmodelDrawParams &params);

private:
  FpViewmodelDrawAudit *ActiveAudit{nullptr};
  bool DrawingLeftArm{false};
  struct Part
  {
    float ox{0.f};
    float oy{0.f};
    float oz{0.f};
    float sx{1.f};
    float sy{1.f};
    float sz{1.f};
    unsigned char r{180};
    unsigned char g{140};
    unsigned char b{110};
    bool useSkinAtlas{false};
  };

  struct FpAnimPlayback
  {
    std::string PresetId;
    float T{-1.f};
    float Duration{0.28f};
    bool HoldAtEnd{false};
    bool Holding{false};
    ItemVisualPreset Snapshot{};
    bool HaveSnapshot{false};
  };

  struct FpMotion
  {
    float BobPhase{0.f};
    float DigAnim{-1.f};
    int DigButton{-1};
    float WieldOffsetX{0.f};
    float WieldOffsetY{0.f};
    float LastYaw{0.f};
    float LastPitch{0.f};
    bool HaveLastAngles{false};
    FpAnimPlayback Anim;
    std::string ActiveItemHint;
  };

  void BeginPresetAnim(const std::string &presetId, bool holdAtEnd);
  float SampleEasing(float t, ItemVisualEasing easing) const;
  void ApplyPresetToOffsets(const ItemVisualArmKeys &arm, float eased,
                            float &ox, float &oy, float &oz,
                            glm::mat4 &swing) const;

  bool InitCubeMesh();
  bool EnsureArmSkinMesh(int texW, int texH);
  GLuint SolidTex(unsigned char r, unsigned char g, unsigned char b);
  void DrawParts(UShaderProgram &program, const std::vector<Part> &parts,
                 const glm::mat4 &mvpBase, GLuint skinAtlas,
                 FpProceduralHeldAudit *audit = nullptr);
  std::vector<Part> ArmPartsRight() const;
  std::vector<Part> ArmPartsLeft() const;
  std::vector<Part> ToolParts(const std::string &itemId,
                              const glm::vec3 &socket,
                              FpProceduralHeldAudit *audit) const;
  void DrawHeld(const InventoryEntryRef *entry, const glm::vec3 &socket,
                const glm::mat4 &mvpBase, bool light_world_item);
  bool TryDrawGltfHeld(const InventoryEntryRef &entry, const glm::vec3 &socket,
                       const glm::mat4 &mvpBase, bool light_world_item);
  glm::mat4 PoseBowModel(const ItemRenderAsset &asset,
                         const ItemVisualState &state,
                         const glm::mat4 &modelWorld, const glm::mat4 &armWorld,
                         const glm::vec3 &socket, const glm::vec3 &grip,
                         float scale);
  void DrawBlockCube(const std::string &typeName, const glm::vec3 &socket,
                     const glm::mat4 &mvpBase, bool light_world_item);
  const UTextureCube *ResolveBlockAtlas(const std::string &typeName) const;
  GLuint ResolvePlayerSkin(const std::string &speciesId,
                           const ResolvedCreatureAppearance *appearance) const;
  glm::mat4 BuildRootMatrix(bool mirrorX) const;
  std::shared_ptr<UShaderProgram> GetWorldItemProgram() const;
  void PrepareArmSource(const CreatureDefinition *definition,
                        const ResolvedCreatureAppearance *appearance);
  bool TryDrawAuthoredArm(UShaderProgram &program, const glm::mat4 &mvpBase,
                          bool leftHand, GLuint skinAtlas);
  glm::vec3 HandSocket(bool left) const;

  std::shared_ptr<const CreatureBoneSkeletonMeshAsset> ArmSource;
  std::string ArmSpecies, ArmFile, ArmGeometry, ArmDirectory;
  uint64_t ArmRevision{0};
  bool ArmRequestSeen{false};
  std::vector<std::pair<size_t, glm::mat4>> ArmSegments[2];
  size_t ArmIndices[2]{static_cast<size_t>(-1), static_cast<size_t>(-1)};
  glm::mat4 ArmFits[2]{glm::mat4(1.f), glm::mat4(1.f)};
  float ArmScales[2]{1.f, 1.f};
  glm::vec3 ArmPalms[2]{};
  bool HasArmPalm[2]{false, false};

  std::shared_ptr<UItemDefinitionStorage> Items;
  std::shared_ptr<UBlockDefinitionStorage> Blocks;
  std::shared_ptr<UTextureCubeStorage> Textures;
  std::shared_ptr<UCreatureTextureStorage> CreatureTextures;
  std::shared_ptr<UShaderManager> ShaderManager;
  std::shared_ptr<class UShaderProgram> Shader;
  std::unique_ptr<class ItemSurfaceRenderer> SurfaceRenderer;
  uint64_t SurfaceRevision{0};

  GLuint CubeVao{0};
  GLuint CubeVbo{0};
  GLuint CubeEbo{0};
  GLuint ArmSkinVao{0};
  GLuint ArmSkinVbo{0};
  GLuint ArmSkinEbo{0};
  LegacyItemGpuScratch HeldScratch;
  int ArmSkinTexW{0};
  int ArmSkinTexH{0};
  GLuint SkinTex{0};
  GLuint SleeveTex{0};
  GLuint MetalTex{0};
  GLuint WoodTex{0};

  FpMotion Motion;
  float DrawingBowCharge{0.f}, DrawingUsePhase{0.f}, DrawingItemLight{1.f};
  float FrameDt{0.f}, BowPoseWeight{0.f};
  bool BowPoseInitialized{false}, BowPoseAdvanced{false}, HasBowSupport{false};
  bool DrawingBowSupport{false};
  bool DrawingAuthoredBow{false};
  std::string BowPoseKey;
  glm::vec3 BowSupportPoint{0.f}, DrawingBowSupportPoint{0.f};
  glm::mat4 DrawingCameraFrame{1.f};
  bool DrawingUseHeld{false};
  bool DrawingHasAmmo{false};
  int DrawingInspectionMode{0};
  float DrawingItemAmbient{.65f};
  glm::mat4 DrawingViewProjection{1.f};
  glm::vec3 DrawingCameraPosition{0.f},
      DrawingItemLightDirection{-.4f, .8f, .6f};
  float BobX{0.f};
  float BobY{0.f};
};

} // namespace cutum

#endif
