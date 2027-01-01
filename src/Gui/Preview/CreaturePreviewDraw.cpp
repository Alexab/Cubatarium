#include "Gui/Preview/CreaturePreviewRenderer.h"

#include "Core/Settings/RenderSettings.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Locomotion/CreatureLocomotionFacts.h"
#include "Creatures/Visual/BoneSkeleton/CreatureBoneSkeletonCache.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureBonePaletteGpu.h"
#include "Creatures/Visual/CreatureDrawContext.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Creatures/Visual/CreatureDrawSink.h"
#include "Creatures/Visual/CreatureMeshGpuCache.h"
#include "Creatures/Visual/CreatureRootTransform.h"
#include "Creatures/Visual/CreatureTextureResolver.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/CreatureVisual.h"
#include "Creatures/Visual/CreatureVisualFactory.h"
#include "Creatures/Visual/Gltf/CreatureAnimationClipMap.h"
#include "Creatures/Visual/Gltf/CreatureGltfCache.h"
#include "Creatures/Visual/Gltf/CreatureGltfModelSpace.h"
#include "Creatures/Visual/Gltf/CreatureGltfTypes.h"
#include "Creatures/Visual/WornEquipmentDrawer.h"
#include "Gpu/GlIncludes.h"
#include "Gui/Preview/CreatureGltfPreviewBounds.h"
#include "Gui/Preview/CreaturePreviewBoundsSink.h"
#include "Gui/Preview/CreaturePreviewLayout.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ItemDrawRequest.h"
#include "Render/Items/ItemSurfaceRenderer.h"
#include "Pose/CreaturePosePresenterRegistry.h"
#include "Render/Engine/ShaderManager.h"

#include <algorithm>
#include <cmath>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <limits>
#include <unordered_set>

namespace cutum
{

namespace
{

constexpr float kOrbitDistance = 3.8f;
constexpr float kFovDeg = 35.0f;
std::unordered_set<std::string> gPreviewGltfMissingLogged;

void UploadPreviewSkinnedBones(UShaderProgram &shader,
                               const std::vector<glm::mat4> &bones)
{
  if (bones.empty())
  {
    return;
  }
  BindCreatureBonePaletteBlock(shader.GetProgramID(),
                               kCreatureBonePaletteBindingPoint);
  UploadCreatureBonePaletteGpu(bones);
}

void ObservePreviewSkinnedDraw(CreaturePreviewSkinnedAudit &audit,
                               GLuint expectedProgram, GLuint submittedTexture,
                               const GltfPrimitiveCpu &mesh, size_t indexCount,
                               size_t boneCount)
{
  if (++audit.Issues != 1)
  {
    audit.Overflow = true;
    return;
  }
  audit.ExpectedProgram = expectedProgram;
  audit.SubmittedTexture = submittedTexture;
  audit.VertexCount = mesh.mesh.interleavedPosUv.size() / 5;
  audit.MeshHash = mesh.GpuHash;
  audit.IndexCount = indexCount;
  audit.BoneCount = boneCount;
#if !defined(__ANDROID__) && !defined(CUBATARIUM_GLES)
  GLint program = 0, texture = 0, unit = 0, vao = 0, framebuffer = 0,
        attachment = 0;
  glGetIntegerv(GL_CURRENT_PROGRAM, &program);
  glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
  glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
  glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
  glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
  glGetIntegerv(GL_VIEWPORT, audit.Viewport.data());
  if (framebuffer)
    glGetFramebufferAttachmentParameteriv(
        GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &attachment);
  audit.Program = static_cast<GLuint>(program);
  audit.Texture = static_cast<GLuint>(texture);
  audit.ActiveUnit = unit - GL_TEXTURE0;
  audit.VertexArray = static_cast<GLuint>(vao);
  audit.Framebuffer = static_cast<GLuint>(framebuffer);
  audit.ColorAttachment = static_cast<GLuint>(attachment);
  if (!audit.Program)
    return;
  const GLint sampler = glGetUniformLocation(audit.Program, "texture0");
  if (sampler >= 0)
    glGetUniformiv(audit.Program, sampler, &audit.SamplerUnit);
  bool uniforms = sampler >= 0;
  const auto read = [&](const char *name, float *out)
  {
    const GLint location = glGetUniformLocation(audit.Program, name);
    if (location < 0)
      uniforms = false;
    else
      glGetUniformfv(audit.Program, location, out);
  };
  read("uCreatureLight", &audit.Light[0]);
  read("uTint", &audit.Tint[0]);
  read("mvp_matrix", &audit.BoundMvp[0][0]);
  read("uCreatureLitEnabled", &audit.LitEnabled);
  read("uFogEnabled", &audit.FogEnabled);
  audit.UniformsPresent = uniforms;
  const auto palette = glGetUniformBlockIndex(audit.Program, "BonePalette");
  if (palette != GL_INVALID_INDEX)
  {
    glGetActiveUniformBlockiv(audit.Program, palette, GL_UNIFORM_BLOCK_BINDING,
                              &audit.PaletteBinding);
    glGetActiveUniformBlockiv(audit.Program, palette,
                              GL_UNIFORM_BLOCK_DATA_SIZE,
                              &audit.PaletteDeclaredBytes);
    if (audit.PaletteBinding ==
        static_cast<int>(kCreatureBonePaletteBindingPoint))
    {
      GLint buffer = 0;
      glGetIntegeri_v(GL_UNIFORM_BUFFER_BINDING,
                      kCreatureBonePaletteBindingPoint, &buffer);
      audit.PaletteBuffer = static_cast<GLuint>(buffer);
    }
  }
#endif
}

void SeedHumanPreviewMotion(UCreature &creature,
                            const CreatureLocomotionFacts &f,
                            float animTimeSec, bool sampling = false)
{
  creature.HumanMotion = {};
  creature.HumanMotion.distancePhase = f.animPhase;
  creature.HumanMotion.idlePhase = sampling ? f.animPhase : animTimeSec * 2.5f;
  if (f.state == LocomotionState::Action)
    creature.HumanMotion.actionRemaining = .14f;
}

// Queue sink for the preview FBO: draws creature requests with the preview
// shaders and the shared GPU mesh cache (audit 2.5). Wireframes are not
// shown in icon previews.
class UPreviewCreatureDrawSink final : public ICreatureDrawSink
{
public:
  UPreviewCreatureDrawSink(
      UShaderProgram *shader, UShaderProgram *skinnedShader, GLuint cubeVao,
      GLuint headVao, GLuint bodyVao, GLuint rigidHeadVao,
      ItemSurfaceRenderer &items, const glm::vec3 &camera,
      const std::function<void(const ItemDrawRequest &)> &observer, int mode,
      float ambient)
      : Shader(shader), SkinnedShader(skinnedShader), CubeVao(cubeVao),
        HeadVao(headVao), BodyVao(bodyVao), RigidHeadVao(rigidHeadVao),
        ItemRenderer(items), ItemObserver(observer)
  {
    ItemProfile.CameraPosition = camera;
    ItemProfile.InspectionMode = mode;
    ItemProfile.Ambient = ambient;
  }

  void DrawItemSurface(const ItemDrawRequest &request) override
  {
    if (ItemObserver)
      ItemObserver(request);
    ItemRenderer.Draw(request.Asset, request.Path, request.ViewProjection,
                      request.Model, request.State, ItemProfile);
  }

  void DrawTexturedPart(const glm::mat4 &mvp, GLuint texture,
                        CreaturePartMesh mesh) override
  {
    if (!Shader || !Shader->IsValid() || texture == 0)
    {
      return;
    }
    GLuint vao = CubeVao;
    if (mesh == CreaturePartMesh::Head)
    {
      vao = HeadVao;
    }
    else if (mesh == CreaturePartMesh::Body)
    {
      vao = BodyVao;
    }
    else if (mesh == CreaturePartMesh::RigidHead)
    {
      vao = RigidHeadVao;
    }
    DrawWithShader(*Shader, vao, mvp, texture, 36, glm::vec4(1.f));
  }

  void DrawBoneSkeletonMesh(const glm::mat4 &mvp, GLuint texture,
                            const BoneSkeletonCubeMeshCpu &mesh) override
  {
    if (!Shader || !Shader->IsValid() || texture == 0 ||
        mesh.interleavedPosUv.empty() || mesh.indices.empty())
    {
      return;
    }
    const GLuint vao =
        CreatureMeshGpuCache::Instance().GetOrCreateSkeletalMeshVao(mesh);
    DrawWithShader(*Shader, vao, mvp, texture,
                   static_cast<GLsizei>(mesh.indices.size()), glm::vec4(1.f));
  }

  void DrawSkinnedMesh(const glm::mat4 &mvp, GLuint texture,
                       const GltfPrimitiveCpu &mesh,
                       const std::shared_ptr<const std::vector<glm::mat4>>
                           &boneMatrices) override
  {
    if (!SkinnedShader || !SkinnedShader->IsValid() || texture == 0 ||
        mesh.mesh.interleavedPosUv.empty() || mesh.mesh.indices.empty() ||
        !boneMatrices || boneMatrices->empty())
    {
      return;
    }
    size_t indexCount = 0;
    const GLuint vao =
        CreatureMeshGpuCache::Instance().GetOrCreateGltfSkinnedMeshVao(
            mesh, indexCount);
    if (vao == 0)
    {
      return;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    SkinnedShader->Use();
    SkinnedShader->SetInt("texture0", 0);
    SkinnedShader->SetMat4("mvp_matrix", mvp);
    UploadPreviewSkinnedBones(*SkinnedShader, *boneMatrices);
    glBindVertexArray(vao);
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(indexCount),
                   GL_UNSIGNED_INT, nullptr);
    if (auto *audit = UCreaturePreviewSkinnedAuditScope::Current)
      ObservePreviewSkinnedDraw(*audit, SkinnedShader->GetProgramID(), texture,
                                mesh, indexCount, boneMatrices->size());
    glBindVertexArray(0);
    SkinnedShader->Unuse();
    glBindTexture(GL_TEXTURE_2D, 0);
  }

  void DrawBoxWireframe(const glm::mat4 &mvp, const glm::vec4 &color) override
  {
    (void)mvp;
    (void)color;
  }

  void DrawBillboard(const glm::mat4 &mvp, GLuint texture,
                     const glm::vec4 &tint) override
  {
    if (!Shader || !Shader->IsValid() || texture == 0)
    {
      return;
    }
    // First cube face has full-tile UVs. Collapse its depth to the same
    // camera-facing plane used by the world billboard pass.
    DrawWithShader(*Shader, CubeVao,
                   mvp * glm::scale(glm::mat4(1.f), glm::vec3(1.f, 1.f, 0.f)),
                   texture, 6, tint);
  }

private:
  void DrawWithShader(UShaderProgram &shader, GLuint vao, const glm::mat4 &mvp,
                      GLuint texture, GLsizei count, const glm::vec4 &tint)
  {
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    shader.Use();
    shader.SetInt("texture0", 0);
    shader.SetVec4("uTint", tint);
    shader.SetMat4("mvp_matrix", mvp);
    glBindVertexArray(vao);
    glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
    shader.Unuse();
    glBindTexture(GL_TEXTURE_2D, 0);
  }

  UShaderProgram *Shader;
  UShaderProgram *SkinnedShader;
  GLuint CubeVao;
  GLuint HeadVao;
  GLuint BodyVao;
  GLuint RigidHeadVao;
  ItemSurfaceRenderer &ItemRenderer;
  ItemPresentationProfile ItemProfile;
  const std::function<void(const ItemDrawRequest &)> &ItemObserver;
};

} // namespace

void UCreaturePreviewRenderer::ComputeBackendPreviewBounds(
    bool isGltfBackend, const std::string &speciesId, const std::string &skinId,
    const CreatureDefinition &def, UCreature &previewCreature,
    const CreatureLocomotionFacts &facts,
    const ResolvedCreatureAppearance &appearance, bool animateWalk,
    IUCreatureVisual &visual, UCreaturePosePresenterRegistry &presenters,
    const CreaturePoseParams &presented, const CreatureDrawContext &baseCtx,
    float animTimeSec, glm::vec3 &previewSize, glm::vec3 &previewCenter,
    bool &geometryFit)
{
  if (!isGltfBackend)
  {
    const std::string key = speciesId + "|" + skinId + "|" +
                            previewCreature.GetHumanAppearance().Key() +
                            (appearance.hideHair ? "|helmet|" : "|") +
                            ToString(facts.state) +
                            (animateWalk ? "|cycle|" : "|rest|") +
                            std::to_string(AnimationPreviewSpeedRatio) + "|" +
                            std::to_string(Species->Revision.load()) + "|" +
                            std::to_string(Skins->Revision.load());
    auto cached = ProceduralBoundsCache.find(key);
    if (cached == ProceduralBoundsCache.end())
    {
      UCreaturePreviewBoundsSink bounds;
      CreatureDrawQueue boundsQueue;
      CreatureDrawContext boundsContext = baseCtx;
      boundsContext.Queue = &boundsQueue;
      boundsContext.CameraPosition = glm::vec3(0.f, 0.f, kOrbitDistance);
      const int samples = animateWalk ? 64 : 0;
      for (int sample = 0; sample <= samples; ++sample)
      {
        auto sampledFacts = facts;
        sampledFacts.animPhase =
            samples ? sample * 6.283185307179586f / samples : 0.f;
        CreaturePoseParams sampledPose;
        if (auto *presenter = presenters.Get(def.locomotionArchetype))
          sampledPose = presenter->Compute(sampledFacts, def, 0.f);
        SeedHumanPreviewMotion(previewCreature, sampledFacts, animTimeSec,
                               true);
        visual.UpdatePose(previewCreature, sampledFacts, sampledPose, def, 0.f);
        visual.SubmitDraw(boundsContext, glm::mat4(1.f));
        boundsQueue.Flush(bounds);
        boundsQueue.Clear();
      }
      if (bounds.any)
        cached = ProceduralBoundsCache
                     .emplace(key, std::make_pair(bounds.low, bounds.high))
                     .first;
      SeedHumanPreviewMotion(previewCreature, facts, animTimeSec);
      visual.UpdatePose(previewCreature, facts, presented, def, 0.f);
    }
    if (cached != ProceduralBoundsCache.end())
    {
      previewSize = cached->second.second - cached->second.first;
      previewCenter = (cached->second.second + cached->second.first) * .5f;
      geometryFit = true;
    }
    return;
  }

  const auto asset = CreatureGltfCache::Instance().Load(
      speciesId,
      def.visual.gltf.modelPath.empty() ? "model.gltf"
                                        : def.visual.gltf.modelPath,
      def.visual.sourceDirectory);
  if (!asset)
  {
    return;
  }
  const std::string clipName =
      ResolveAnimationClipId(facts.state, def.visual.Animation.stateMap)
          .value_or("idle");
  const auto clip = asset->animationIndexByName.find(clipName);
  const auto *animation = clip == asset->animationIndexByName.end()
                              ? nullptr
                              : &asset->animations[clip->second];
  const std::string key =
      speciesId + "|" + clipName + (animateWalk ? "|cycle" : "|pose0");
  auto cached = GltfBoundsCache.find(key);
  if (cached == GltfBoundsCache.end() ||
      cached->second.asset.get() != asset.get())
  {
    if (const auto bounds =
            ComputeGltfPreviewBounds(*asset, animation, animateWalk))
      cached = GltfBoundsCache
                   .insert_or_assign(
                       key, GltfBoundsEntry{asset, bounds->first,
                                            bounds->second})
                   .first;
  }
  if (cached != GltfBoundsCache.end() &&
      cached->second.asset.get() == asset.get())
  {
    const auto &bounds = cached->second;
    const glm::mat4 root = BuildCreatureRootMatrix(
        glm::vec3(0.f), def.visual.modelYawOffsetDeg,
        def.visual.gltf.modelOffsetY -
            asset->bindMinY * def.visual.gltf.modelScale,
        []() { return GltfEntityConventionMatrix(); },
        def.visual.gltf.modelScale);
    glm::vec3 low(std::numeric_limits<float>::max()),
        high(-std::numeric_limits<float>::max());
    for (int x : {0, 1})
      for (int y : {0, 1})
        for (int z : {0, 1})
        {
          const glm::vec3 point(
              root * glm::vec4(x ? bounds.high.x : bounds.low.x,
                               y ? bounds.high.y : bounds.low.y,
                               z ? bounds.high.z : bounds.low.z, 1.f));
          low = glm::min(low, point);
          high = glm::max(high, point);
        }
    previewSize = high - low;
    previewCenter = (high + low) * .5f;
    geometryFit = true;
  }
}

void UCreaturePreviewRenderer::SubmitBackendEquipment(
    CreatureDrawQueue &queue, const glm::mat4 &viewProj,
    IUCreatureVisual &visual, UCreature &previewCreature,
    const std::array<WornArmorPreviewSlot, kWornArmorSlotCount> *armor,
    const std::string *mainItemId, const std::string *offhandItemId,
    const ItemVisualInputs *mainInputs, const ItemVisualInputs *offInputs) const
{
  // Reuse the body's actual cached pose and common root (including ground
  // clearance). Re-evaluating the skeleton here used to leave overlays
  // below the body in phases where its feet needed a small lift.
  const glm::mat4 bodyMat(1.f);
  const auto boneLookup = [&](const std::string &boneName,
                              glm::mat4 &out) -> bool
  {
    if (!visual.GetWorldBoneTransform(boneName, out))
      return false;
    if (AttachmentObserver)
      AttachmentObserver(boneName, out);
    return true;
  };
  const auto bounds =
      [&](const std::string &name, glm::vec3 &low, glm::vec3 &high)
  {
    if (!visual.GetBoneLocalBounds(name, low, high))
      return false;
    if (AttachmentBoundsObserver)
      AttachmentBoundsObserver(name, low, high);
    return true;
  };
  if (armor)
    WornEquipmentDrawer::SubmitPreview(queue, *armor, viewProj, bodyMat,
                                       boneLookup, bounds, ItemDefinitions);
  if ((mainItemId && !mainItemId->empty()) ||
      (offhandItemId && !offhandItemId->empty()))
    WornEquipmentDrawer::SubmitWieldedPreview(
        &queue, nullptr, mainItemId ? *mainItemId : std::string(),
        offhandItemId ? *offhandItemId : std::string(),
        ItemDefinitions, viewProj, bodyMat, boneLookup,
        false, bounds,
        mainInputs ? *mainInputs
                   : MakeItemVisualInputs(
                         previewCreature.GetInventory().GetActiveEntryRef()),
        offInputs
            ? *offInputs
            : MakeItemVisualInputs(
                  &previewCreature.GetInventory().GetEquippedOffhand()));
}

bool UCreaturePreviewRenderer::DrawLegacySpeciesParts(
    const std::string &speciesId, const std::string &skinId,
    const CreatureDefinition &def, float yawDeg, float pitchDeg)
{
  const ResolvedCreatureAppearance appearance =
      ResolveCreatureAppearance(*Species, *Skins, speciesId, skinId);

  const glm::vec4 bg = ItemInspectionMode == 1
                           ? glm::vec4(.95f)
                           : def.visual.wireframeColor * 0.25f;
  glClearColor(bg.r, bg.g, bg.b, TransparentBackground ? 0.f : 1.f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  const CreaturePreviewFit fit = FitCreaturePreview(appearance.Parts);
  const glm::mat4 projection =
      glm::perspective(glm::radians(kFovDeg), 1.0f, 0.1f, 30.0f);
  const glm::mat4 view = OrbitView(yawDeg, pitchDeg, kOrbitDistance);

  Shader->Use();
  Shader->SetInt("texture0", 0);
  for (const ResolvedCreaturePart &part : appearance.Parts)
  {
    const GLuint tex = ResolveCreaturePartTexture(*Textures, part);
    if (tex == 0)
    {
      continue;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    GLuint partVao = Cube.Vao;
    if (ParseCreatureTextureLayout(appearance.textureLayout) ==
        CreatureTextureLayout::PlayerSkinAtlas)
    {
      if (part.partId == "head")
      {
        partVao = HeadCube.Vao;
      }
      else if (part.partId == "torso")
      {
        partVao = BodyCube.Vao;
      }
    }
    else if (UsesRigidFaceTexture(part.baseTextureAssetKey.empty()
                                      ? part.textureAssetKey
                                      : part.baseTextureAssetKey))
    {
      partVao = RigidHeadCube.Vao;
    }
    glBindVertexArray(partVao);
    const glm::mat4 model = CreaturePreviewPartModel(fit, part);
    Shader->SetMat4("mvp_matrix", projection * view * model);
    glDrawElements(GL_TRIANGLES, 36, GL_UNSIGNED_INT, nullptr);
  }

  glBindVertexArray(0);
  Shader->Unuse();
  return true;
}

bool UCreaturePreviewRenderer::DrawSpeciesParts(
    const std::string &speciesId, const std::string &skinId, int viewportSize,
    float yawDeg, float pitchDeg, float animTimeSec, bool animateWalk,
    const std::array<WornArmorPreviewSlot, kWornArmorSlotCount> *armor,
    const std::string *mainItemId, const std::string *offhandItemId,
    const HumanAppearance *human, const ItemVisualInputs *mainInputs,
    const ItemVisualInputs *offInputs)
{
  if (!Species || !Skins || !Textures || !Shader || viewportSize <= 0)
  {
    return false;
  }
  if (ItemRenderer && ItemRevision != UItemDefinitionStorage::ContentRevision())
  {
    ItemRenderer->Clear();
    ItemRevision = UItemDefinitionStorage::ContentRevision();
  }
  const CreatureDefinition *def = Species->Get(speciesId);
  if (!def)
  {
    return false;
  }

  const uint64_t definitionsRevision =
      Species->Revision.load(std::memory_order_relaxed);
  const uint64_t boneRevision =
      CreatureBoneSkeletonCache::Instance().GetRevision();
  const uint64_t gltfRevision = CreatureGltfCache::Instance().GetRevision();
  if (BoundsDefinitionsRevision != definitionsRevision ||
      BoundsBoneRevision != boneRevision || BoundsGltfRevision != gltfRevision)
  {
    ProceduralBoundsCache.clear();
    if (ItemRenderer)
      ItemRenderer->Clear();
    GltfBoundsCache.clear();
    BoundsDefinitionsRevision = definitionsRevision;
    BoundsBoneRevision = boneRevision;
    BoundsGltfRevision = gltfRevision;
  }

  const CreatureVisualBackend backend =
      ParseCreatureVisualBackend(def->visual.backend);
  if (backend != CreatureVisualBackend::GltfSkeleton &&
      backend != CreatureVisualBackend::BoneSkeleton &&
      backend != CreatureVisualBackend::RigidVoxels)
  {
    return DrawLegacySpeciesParts(speciesId, skinId, *def, yawDeg, pitchDeg);
  }

  const glm::vec3 eyeOffset(0.0f, def->eyeHeight, 0.0f);
  UCreature previewCreature(1, speciesId, glm::vec3(0.0f), eyeOffset);
  previewCreature.GetBoundsMutable().profile = def->bounds;
  previewCreature.GetBoundsMutable().currentSizeBlocks =
      def->bounds.restSizeBlocks;
  if (!skinId.empty())
  {
    previewCreature.SetSkinId(skinId);
  }

  if (human)
    previewCreature.SetHumanAppearance(*human);
  if (speciesId == "human" || speciesId == "bot")
  {
    previewCreature.GetInventory().SetItemDefinitions(ItemDefinitions);
    if (mainItemId && !mainItemId->empty())
      previewCreature.GetInventory().AssignToHotbar(
          0, 0, {InventoryEntryKind::Item, *mainItemId, 1, false});
    if (offhandItemId && !offhandItemId->empty())
      previewCreature.GetInventory().EquipOffhand(
          {InventoryEntryKind::Item, *offhandItemId, 1, false});
    const auto *items = ItemDefinitions;
    const auto *item =
        items && mainItemId ? items->Get(*mainItemId) : nullptr;
    if (item && mainInputs)
    {
      if (item->Ranged.Enabled)
        previewCreature.BowCharge = mainInputs->BowCharge;
      if (item->Use.Action == ItemUseActionKind::Eat ||
          item->Use.Action == ItemUseActionKind::Drink)
        if (const auto *entry =
                previewCreature.GetInventory().GetActiveEntryRef();
            entry && mainInputs->UsePhase > 0)
          previewCreature.ItemUse.Update(
              entry->Id, entry->instanceId,
              previewCreature.ItemVisualSelection(), mainInputs->UsePhase, 1.f);
    }
  }

  CreatureLocomotionFacts facts;
  facts.supportValid[0] = facts.supportValid[1] = true;
  facts.animPhase =
      animTimeSec * def->visual.Animation.walkCycleHz * 6.283185307179586f;
  if (animateWalk)
  {
    facts.state = AnimationPreviewState.value_or(LocomotionState::Walk);
    facts.horizontalSpeed =
        def->locomotion.walkSpeed * AnimationPreviewSpeedRatio;
    if (facts.state == LocomotionState::Crouch)
      facts.stanceBlend = 1.f;
    if (facts.state == LocomotionState::Jump)
    {
      facts.onGround = false;
      facts.verticalSpeed = 2.f;
    }
    if (facts.state == LocomotionState::Swim)
    {
      facts.onGround = false;
      facts.inFluid = true;
      facts.swimming = true;
    }
  }
  else
  {
    facts.state = LocomotionState::Idle;
  }

  if (facts.state == LocomotionState::Fly ||
      facts.state == LocomotionState::Hover)
  {
    facts.mode = CreatureMovementMode::Flying;
    facts.onGround = false;
  }
  if (speciesId == "human" && facts.state == LocomotionState::Hover)
    facts.horizontalSpeed = 0.f;
  if (speciesId == "human" && facts.state == LocomotionState::Tread)
  {
    facts.onGround = false;
    facts.inFluid = true;
    facts.swimming = true;
    facts.horizontalSpeed = 0.f;
  }
  if (facts.state == LocomotionState::Fall)
  {
    facts.onGround = false;
    facts.verticalSpeed = -6.f;
  }
  facts.actualVelocity = {0.f, facts.verticalSpeed, facts.horizontalSpeed};
  SeedHumanPreviewMotion(previewCreature, facts, animTimeSec);

  std::unique_ptr<IUCreatureVisual> visual = CreateCreatureVisual(*def);
  auto appearance = ResolveCreatureAppearance(
      *Species, *Skins, speciesId, skinId, previewCreature.GetHumanAppearance());
  appearance.hideHair = armor && !(*armor)[0].ItemId.empty();
  appearance.hideHeadAccessory = armor && !(*armor)[0].ItemId.empty();
  appearance.hideBackAccessory = armor && !(*armor)[1].ItemId.empty();
  visual->SetAppearance(appearance);

  UCreaturePosePresenterRegistry presenters;
  RegisterDefaultCreaturePosePresenters(presenters);
  CreaturePoseParams presented;
  if (auto *presenter = presenters.Get(def->locomotionArchetype))
  {
    presented = presenter->Compute(facts, *def, 0.f);
  }
  visual->UpdatePose(previewCreature, facts, presented, *def, 0.f);

  RenderSettings previewSettings;
  CreatureDrawQueue queue;
  CreatureDrawContext ctx;
  ctx.Queue = &queue;
  ctx.Textures = Textures.get();
  ctx.Settings = &previewSettings;
  ctx.SkipWieldedItems = true;

  glm::vec3 previewSize = def->bounds.restSizeBlocks;
  glm::vec3 previewCenter(0.f, previewSize.y * .5f, 0.f);
  bool geometryFit = false;
  ComputeBackendPreviewBounds(backend == CreatureVisualBackend::GltfSkeleton,
                              speciesId, skinId, *def, previewCreature, facts,
                              appearance, animateWalk, *visual, presenters,
                              presented, ctx, animTimeSec, previewSize,
                              previewCenter, geometryFit);
  if (QaFramingBounds)
  {
    previewSize = QaFramingBounds->second - QaFramingBounds->first;
    previewCenter = (QaFramingBounds->second + QaFramingBounds->first) * .5f;
    geometryFit = true;
  }
  float fitScale = std::max(
      0.1f, std::max({previewSize.x, previewSize.y, previewSize.z}) / 1.8f);
  if (geometryFit)
    fitScale = std::max(fitScale, glm::length(previewSize) * .55f /
                                      (std::sin(glm::radians(kFovDeg * .5f)) *
                                       kOrbitDistance));
  const glm::mat4 projection =
      glm::perspective(glm::radians(kFovDeg), 1.0f, 0.1f,
                       std::max(30.f, kOrbitDistance * fitScale * 3.f));
  const glm::mat4 view =
      OrbitView(yawDeg, pitchDeg, kOrbitDistance * fitScale) *
      glm::translate(glm::mat4(1.0f), -previewCenter);
  const glm::mat4 viewProj = QaViewProjection.value_or(projection * view);
  ctx.CameraPosition =
      QaCameraPosition.value_or(glm::vec3(glm::inverse(view)[3]));

  visual->SubmitDraw(ctx, viewProj);
  if (SkeletonPoseObserver)
    SkeletonPoseObserver(*visual);
  if (queue.Size() == 0)
  {
    const std::string key = speciesId + "|preview";
    if (gPreviewGltfMissingLogged.insert(key).second)
    {
      std::cerr << "CreaturePreviewRenderer: no drawable parts for species="
                << speciesId << std::endl;
    }
    return false;
  }

  const glm::vec4 bg = ItemInspectionMode == 1
                           ? glm::vec4(.95f)
                           : def->visual.wireframeColor * 0.25f;
  glClearColor(bg.r, bg.g, bg.b, TransparentBackground ? 0.f : 1.f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  UPreviewCreatureDrawSink drawSink(
      Shader.get(), SkinnedShader.get(), Cube.Vao, HeadCube.Vao, BodyCube.Vao,
      RigidHeadCube.Vao, *ItemRenderer, ctx.CameraPosition, ItemSurfaceObserver,
      ItemInspectionMode, ItemInspectionAmbient);

  const bool wantsEquipment = (armor != nullptr) ||
                              (mainItemId && !mainItemId->empty()) ||
                              (offhandItemId && !offhandItemId->empty());
  if (backend == CreatureVisualBackend::BoneSkeleton && wantsEquipment)
  {
    SubmitBackendEquipment(queue, viewProj, *visual, previewCreature, armor,
                           mainItemId, offhandItemId, mainInputs, offInputs);
  }
  if (QaSubmissionObserver)
    QaSubmissionObserver(queue, viewProj);
  queue.Flush(drawSink);
  return true;
}

} // namespace cutum
