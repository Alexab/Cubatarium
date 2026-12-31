#ifndef CREATUREDRAWPASS_H
#define CREATUREDRAWPASS_H

#include "Core/Settings/RenderSettings.h"
#include "Gpu/GlHandle.h"
#include "Creatures/Diagnostics/CreaturePassTimingProbe.h"
#include "Creatures/Visual/CreatureDrawContext.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureRenderStats.h"
#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Render/Engine/CaveFog.h"
#include "Render/Engine/CreatureLightCache.h"
#include "Render/Engine/ShaderManager.h"
#include <glm/glm.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

typedef unsigned int GLuint;

namespace cutum
{

class IUWorldRenderReadModel;
class UCreature;
class UCreatureTextureStorage;
struct CreatureDefinition;
class UGeometryEngine;
class UShaderProgram;

class UCreatureDrawPass
{
public:
  bool InitBuffers(UShaderManager &shader_manager);
  void DestroyBuffers();

  void Render(IUWorldRenderReadModel &world, UGeometryEngine &engine,
              const RenderSettings &render);
  /// Warm resident creature visual assets (glTF / bone skeletons / textures)
  /// during world-enter warmup so the first painted frame does not stall on I/O.
  void WarmupResidentCreatures(IUWorldRenderReadModel &world,
                               UGeometryEngine &engine);
  /// Screen-space text stays above the composited water and glass.
  void DrawCreatureLabels(const glm::mat4 &viewProj, UGeometryEngine &engine);

  void DrawTexturedPart(const glm::mat4 &mvp, GLuint texture,
                        CreaturePartMesh mesh = CreaturePartMesh::Box);
  void DrawBoneSkeletonMesh(const glm::mat4 &mvp, GLuint texture,
                            const BoneSkeletonCubeMeshCpu &mesh);
  void DrawSkinnedMesh(
      const glm::mat4 &mvp, GLuint texture, const GltfPrimitiveCpu &mesh,
      const std::shared_ptr<const std::vector<glm::mat4>> &boneMatrices);
  void DrawItemSurface(const ItemDrawRequest &request,
                       IUWorldRenderReadModel &world);
  void DrawBillboard(const glm::mat4 &mvp, GLuint texture,
                     const glm::vec4 &tint);

  /// Local light (x = sky, y = block, both 0..1) for the next draw calls.
  void SetActiveLight(const glm::vec2 &skyBlock) { ActiveLight = skyBlock; }

  /// Precomputed distance-fog factor (0..1) for the next draw calls.
  void SetActiveFog(float fogFactor) { ActiveFog = fogFactor; }

  /// When true, skip TP wield on possessed creatures (FP viewmodel owns it).
  void SetHidePossessedWield(bool hide) { HidePossessedWield = hide; }
  bool GetHidePossessedWield() const { return HidePossessedWield; }

  const CreatureRenderStats &GetStats() const { return Stats; }
  CreatureDrawQueue &GetDrawQueue() { return Queue; }
  void InspectVisualAssets(VisualAssetCensus &census) const;
  void InspectGpuBuffers(TerrainGpuBufferCensus &out) const;

private:
  friend struct ItemFieldConsumerQaProbe;
  void FlushDrawQueue(IUWorldRenderReadModel &world, UGeometryEngine &engine,
                      const glm::mat4 &viewProj);
  void FinishCreatureFrame(IUWorldRenderReadModel &world, bool lightBench,
                           int lightSamples, double lightSampleMs,
                           bool localLight);
  void SubmitCreatureVisual(IUWorldRenderReadModel &world, UCreature &creature,
                            const CreatureDefinition &def, float dt,
                            const CreatureDrawContext &ctx,
                            const glm::mat4 &viewProj);
  void DrawCreatureHealthBar(const UCreature &creature,
                             const glm::mat4 &viewProj,
                             UGeometryEngine &engine);
  void DrawCreatureDebugBounds(const UCreature &creature,
                               const IUWorldRenderReadModel &world,
                               const glm::mat4 &viewProj,
                               UGeometryEngine &engine, bool enabled);

  /// Sky/block light at the creature's body, cached per creature, refreshed
  /// at a low rate and eased so cell borders do not flicker. Returns full sky
  /// light when local lighting is off or the cell is not loaded.
  glm::vec2 SampleCreatureLight(IUWorldRenderReadModel &world,
                                const UCreature &creature, float dt,
                                bool localLight);
  void ApplyCreatureLightUniforms(const IUWorldRenderReadModel &world,
                                  bool enabled);
  void ApplyCreatureFogUniforms(const RenderSettings &render,
                                const glm::vec3 &fogColor,
                                float enclosure);

  struct PendingLabel
  {
    glm::vec3 World;
    std::string Text;
  };

  bool InitPartBuffers();
  bool InitHeadPartBuffers();
  bool InitBodyPartBuffers();
  bool InitRigidHeadPartBuffers();
  bool InitBillboardBuffers();

  UGlVao creaturePartVAO;
  UGlBuffer creaturePartVBO;
  UGlBuffer creaturePartEBO;
  UGlVao creatureHeadPartVAO;
  UGlBuffer creatureHeadPartVBO;
  UGlBuffer creatureHeadPartEBO;
  UGlVao creatureBodyPartVAO;
  UGlBuffer creatureBodyPartVBO;
  UGlBuffer creatureBodyPartEBO;
  UGlVao creatureRigidHeadPartVAO;
  UGlBuffer creatureRigidHeadPartVBO;
  UGlBuffer creatureRigidHeadPartEBO;
  UGlVao creatureBillboardVAO;
  UGlBuffer creatureBillboardVBO;
  UGlBuffer creatureBillboardEBO;
  bool HidePossessedWield{false};
  std::shared_ptr<UShaderProgram> creatureShader;
  std::shared_ptr<UShaderProgram> creatureSkinnedShader;
  CreatureRenderStats Stats;
  UCreaturePassTimingProbe TimingProbe;
  CreatureDrawQueue Queue;
  std::unique_ptr<ItemSurfaceRenderer> ItemRenderer;
  uint64_t ItemRevision{0};
  ItemPresentationProfile ItemFrameProfile;
  float ItemFogStart{0.f}, ItemFogEnd{1.f}, ItemFogDensity{1.f};
  float ItemDrawDistance{0.f};
  float ItemFogEnclosure{0.0f};
  bool ItemFogEnabled{false}, ItemFogHorizontal{false}, ItemLocalLight{true};
  float ActiveHitFlash01{0.f};
  glm::vec2 ActiveLight{1.0f, 0.0f};
  float ActiveFog{0.f};
  bool LightingActive{false};
  uint64_t FrameCounter{0};
  UCreatureLightCache LightStates;
  std::vector<PendingLabel> PendingLabels;
  /// Palette uploaded for the current frame (pointer identity): skips the
  /// 4KB UBO re-upload for every primitive of the same creature.
  std::shared_ptr<const std::vector<glm::mat4>> FrameBonePalette;
};

} // namespace cutum

#endif
