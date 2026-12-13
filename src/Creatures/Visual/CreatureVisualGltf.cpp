#include "Creatures/Visual/CreatureVisualGltf.h"
#include "Core/Memory/VisualAssetCensus.h"

#include "App/Settings/RenderSettings.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Visual/CreatureDrawRequest.h"
#include "Creatures/Visual/CreatureRootTransform.h"
#include "Creatures/Visual/CreatureTextureResolver.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/SkinnedCreatureFieldAudit.h"
#include "Creatures/Visual/Gltf/CreatureAnimationClipMap.h"
#include "Creatures/Visual/Gltf/CreatureGltfAnimPlayer.h"
#include "Creatures/Visual/Gltf/CreatureGltfBonePalette.h"
#include "Creatures/Visual/Gltf/CreatureGltfCache.h"
#include "Creatures/Visual/Gltf/CreatureGltfModelSpace.h"
#include "Creatures/Visual/Gltf/GltfTransitionGroundClearance.h"
#include "Creatures/Visual/Gltf/GltfDistancePlayback.h"
#include "Creatures/Diagnostics/CreatureQaFootProbe.h"
#include "Render/Engine/GeometryEngine.h"
#include <algorithm>
#include <glm/gtc/matrix_transform.hpp>
#include <iostream>
#include <memory>

namespace cutum
{

void UCreatureVisualGltf::InspectVisualAssets(VisualAssetCensus &census) const
{
  census.Add(MeshAsset, VisualAssetOwner::World);
  census.Add(BoneMatrices, VisualAssetOwner::World);
}


std::unique_ptr<IUCreatureVisual> CreateCreatureVisualGltf()
{
  return std::make_unique<UCreatureVisualGltf>();
}

void UCreatureVisualGltf::EnsureMesh(const CreatureDefinition &animDef)
{
  SpeciesId = animDef.Id;
  ModelFile = animDef.visual.gltf.modelPath.empty()
                  ? "model.gltf"
                  : animDef.visual.gltf.modelPath;
  auto &meshCache=CreatureGltfCache::Instance();
  const uint64_t revision=meshCache.GetRevision();
  if (!MeshRequestSeen || LoadedRevision!=revision || LoadedSpecies!=SpeciesId ||
      LoadedFile!=ModelFile || LoadedDirectory!=animDef.visual.sourceDirectory)
  {
    MeshRequestSeen=true;LoadedRevision=revision;LoadedSpecies=SpeciesId;
    LoadedFile=ModelFile;LoadedDirectory=animDef.visual.sourceDirectory;
    ActiveAnimation=nullptr;HasBonePalette=false;BoneMatrices.reset();SkinScratch={};
    // Keep the clip clock: a content refresh must not restart a live walk.
    MeshAsset = meshCache.Load(SpeciesId, ModelFile,LoadedDirectory);
    if (!MeshAsset)
    {
      const std::string key = SpeciesId + "|" + ModelFile;
      LogCreatureMissingTextureOnce(
          key, "UCreatureVisualGltf: missing mesh for species=" + SpeciesId +
                   " model=" + ModelFile);
    }
  }
}

bool UCreatureVisualGltf::GetConservativeWorldBounds(const UCreature &creature,
    const CreatureDefinition &def,glm::vec3 &low,glm::vec3 &high)
{
  EnsureMesh(def);
  const float radius=MeshAsset?MeshAsset->conservativeRenderRadius*std::abs(def.visual.gltf.modelScale):
      std::numeric_limits<float>::infinity();
  const float offset=def.visual.gltf.modelOffsetY-(MeshAsset?MeshAsset->bindMinY*def.visual.gltf.modelScale:0.f);
  const glm::vec3 origin=creature.GetFeetPosition();
  low=origin+glm::vec3(-radius,offset-radius,-radius);
  // Fade clearance can only lift the surface. Also cover retained takeoff
  // decay after a larger previous mesh/scale was replaced while airborne.
  const float lift=std::max(TransitionLift,std::max(0.f,radius-offset+.00001f));
  high=origin+glm::vec3(radius,offset+radius+lift,radius);
  return true;
}

void UCreatureVisualGltf::UpdatePose(const UCreature &creature,
                                     const CreatureLocomotionFacts &facts,
                                     const CreaturePoseParams & /*pose*/,
                                     const CreatureDefinition &animDef,
                                     float dt)
{
  auto *audit = USkinnedCreatureFieldAuditScope::Current;
  if (audit && audit->Actor != creature.GetId())
    audit = nullptr;
  if (audit)
  {
    ++audit->PoseUpdates;
    audit->Visual = this;
    auto &witness = audit->Pose;
    witness.PreviousTransitionLift = TransitionLift;
    witness.ActorYaw = creature.GetYaw();
    witness.DefYawOffset = animDef.visual.modelYawOffsetDeg;
    witness.DefOffsetY = animDef.visual.gltf.modelOffsetY;
    witness.LocomotionState = ToString(facts.state);
    witness.MovementMode = static_cast<int>(facts.mode);
    witness.HorizontalSpeed = facts.horizontalSpeed;
    witness.OnGround = facts.onGround;
    witness.InFluid = facts.inFluid;
    witness.Delta = dt;
  }
  BodyOrigin = creature.GetFeetPosition();
  BodyYawDeg = ComputeBodyYawDeg(creature, animDef);
  RefreshDefaultTextureKey(animDef);
  EnsureMesh(animDef);
  ModelScale = animDef.visual.gltf.modelScale;
  ModelFeetOffsetY = animDef.visual.gltf.modelOffsetY;
  if (MeshAsset)
  {
    // bindMinY is in unscaled model units; the offset is applied in world
    // blocks, so scale it (kitten model_scale 0.35 used to sink/float).
    ModelFeetOffsetY -= MeshAsset->bindMinY * ModelScale;
  }

  RootAnimMatrix = glm::mat4(1.f);
  ActiveAnimation = nullptr;
  HasBonePalette = false;
  if (MeshAsset)
  {
    const auto clipId =
        ResolveAnimationClipId(facts.state, animDef.visual.Animation.stateMap);
    std::string animName = clipId.value_or("idle");
    const auto clipDefIt = animDef.visual.Animation.clips.find(animName);
    float speed = 1.f;
    float groundDistancePerCycle=0.f;
    bool loop = true;
    if (clipDefIt != animDef.visual.Animation.clips.end())
    {
      speed = clipDefIt->second.speed;
      loop = clipDefIt->second.loop;
      groundDistancePerCycle=clipDefIt->second.groundDistancePerCycle;
    }
    float playback = speed;
    if (facts.state == LocomotionState::Walk ||
        facts.state == LocomotionState::Run ||
        facts.state == LocomotionState::Slither ||
        facts.state == LocomotionState::Swim)
    {
      // Full-rate walk while scraping looks like L/R rocking around the body
      // (treeman/dmobs). Gate clip speed by actual travel vs walk_speed.
      const float walkRef = std::max(animDef.locomotion.walkSpeed, 0.05f);
      float travelScale =
          std::clamp(facts.horizontalSpeed / walkRef, 0.0f, 1.5f);
      if (travelScale < 0.04f)
      {
        travelScale = 0.0f;
      }
      else
      {
        travelScale = std::max(0.22f, travelScale);
      }
      playback *= travelScale;
    }
    const auto findAnimation =
        [&](const std::string &name) -> const GltfAnimationCpu *
    {
      const auto it = MeshAsset->animationIndexByName.find(name);
      return it != MeshAsset->animationIndexByName.end()
                 ? &MeshAsset->animations[it->second]
                 : nullptr;
    };
    ActiveAnimation = findAnimation(animName);
    if(groundDistancePerCycle>0.f && facts.onGround && !facts.inFluid &&
       (facts.state==LocomotionState::Walk || facts.state==LocomotionState::Run ||
        facts.state==LocomotionState::Slither))
      playback=GltfDistancePlayback(facts.horizontalSpeed,
          ActiveAnimation?GltfAnimationDuration(*ActiveAnimation):0.f,groundDistancePerCycle);
    ClipClock.Update(animName, dt, playback,
                     ActiveAnimation ? GltfAnimationDuration(*ActiveAnimation)
                                     : 0.f,
                     loop);
    if (audit)
    {
      audit->Pose.Playback = playback;
      audit->Pose.Loop = loop;
    }
    if (MeshAsset->hasSkin)
    {
      const GltfAnimationCpu *fadeAnimation =
          ClipClock.GetFadeClip().empty()
              ? nullptr
              : findAnimation(ClipClock.GetFadeClip());
      if (!BoneMatrices || BoneMatrices.use_count() > 1)
      {
        BoneMatrices = std::make_shared<std::vector<glm::mat4>>();
      }
      ComputeGltfSkinMatricesInto(
          *MeshAsset, ActiveAnimation, ClipClock.GetTime(), fadeAnimation,
          ClipClock.GetFadeTime(),
          fadeAnimation ? ClipClock.GetFadeWeight() : 0.f, SkinScratch,
          *BoneMatrices);
      HasBonePalette = true;
    }
    else if (ActiveAnimation)
    {
      RootAnimMatrix =
          SampleGltfRootTransform(*ActiveAnimation, ClipClock.GetTime(), loop);
      // Root-only models switch clips with a hard transform snap (the fade
      // below only covered skinned rigs). Blend the leaving clip's root the
      // same 0.15 s the bone palette gets.
      if (!ClipClock.GetFadeClip().empty())
      {
        const GltfAnimationCpu *fadeAnimation =
            findAnimation(ClipClock.GetFadeClip());
        if (fadeAnimation)
        {
          const glm::mat4 leaving = SampleGltfRootTransform(
              *fadeAnimation, ClipClock.GetFadeTime(), loop);
          const float w = ClipClock.GetFadeWeight();
          RootAnimMatrix = leaving * (1.f - w) + RootAnimMatrix * w;
        }
      }
    }
  }
  const bool supported=UsesGltfTransitionGroundClearance(facts,animDef);
  static const std::vector<glm::mat4> emptyPalette;
  const float required=supported && MeshAsset && !ClipClock.GetFadeClip().empty()
      ? ComputeGltfTransitionGroundClearance(*MeshAsset,
          BoneMatrices ? *BoneMatrices : emptyPalette,
          RootAnimMatrix,ModelScale,ModelFeetOffsetY) : 0.f;
  TransitionLift=TransitionGroundClearance.Update(required,supported,dt);
  ModelFeetOffsetY+=TransitionLift;
  if (audit)
  {
    auto &witness = audit->Pose;
    witness.FeetPosition = BodyOrigin;
    witness.BodyYaw = BodyYawDeg;
    witness.ModelScale = ModelScale;
    witness.BindMinY = MeshAsset ? MeshAsset->bindMinY : 0.f;
    witness.TransitionLift = TransitionLift;
    witness.EffectiveFeetOffsetY = ModelFeetOffsetY;
    witness.HasSkin = MeshAsset && MeshAsset->hasSkin;
    witness.RootAnim = RootAnimMatrix;
    witness.Clip = ClipClock.GetClip();
    witness.ClipTime = ClipClock.GetTime();
    witness.FadeClip = ClipClock.GetFadeClip();
    witness.FadeTime = ClipClock.GetFadeTime();
    witness.FadeWeight = ClipClock.GetFadeWeight();
    witness.Species = SpeciesId;
    witness.ModelDirectory = LoadedDirectory;
    witness.ModelFile = LoadedFile;
  }
  RememberCreatureQaFootPose(this,creature,facts,dt,BodyYawDeg,ClipClock);
}

void UCreatureVisualGltf::SubmitDraw(const CreatureDrawContext &ctx,
                                     const glm::mat4 &viewProj)
{
  if (!MeshAsset || !DrawEnabled(ctx))
  {
    return;
  }
  const UCreatureTextureStorage &creatureTextures = *ctx.Textures;

  const glm::mat4 bodyMat = BuildCreatureRootMatrix(
      BodyOrigin, BodyYawDeg, ModelFeetOffsetY, []()
      { return GltfEntityConventionMatrix(); }, ModelScale, RootAnimMatrix);

  CreatureDrawQueue &queue = *ctx.Queue;
  const size_t firstRequest = queue.Size();
  auto *audit = USkinnedCreatureFieldAuditScope::Current;
  if (audit && audit->Visual != this)
    audit = nullptr;
  CreatureDrawQueue::SourceRange primitives(&queue, DrawSource::Gltf, MeshAsset->primitives.size());
  for (const GltfPrimitiveCpu &prim : MeshAsset->primitives)
  {
    const GLuint tex = ResolveCreatureSpeciesTexture(
        creatureTextures, SpeciesId, prim.textureStem, DefaultTextureKey,
        &Appearance);
    if (tex == 0)
    {
      const std::string key = SpeciesId + "|" + prim.textureStem;
      LogCreatureMissingTextureOnce(
          key, "UCreatureVisualGltf: missing texture species=" + SpeciesId +
                   " stem=" + prim.textureStem);
      continue;
    }
    const glm::mat4 mvp = viewProj * bodyMat;
    CreatureDrawRequest req;
    req.Mvp = mvp;
    req.Texture = tex;
    if (prim.skinned && HasBonePalette && BoneMatrices &&
        !BoneMatrices->empty())
    {
      req.Kind = CreatureDrawKind::SkinnedMesh;
      req.SkinnedPrimitive = {MeshAsset, &prim};
      req.BoneMatrices = BoneMatrices;
    }
    else
    {
      req.Kind = CreatureDrawKind::SkeletalMesh;
      req.SkeletalMesh = {MeshAsset, &prim.mesh};
    }
    queue.Push(std::move(req));
    if (audit && queue.InspectRequests().back().Kind == CreatureDrawKind::SkinnedMesh &&
        ++audit->Admissions == 1)
    {
      audit->QueueIndex = queue.Size() - 1;
      audit->Primitive = &prim;
      audit->Palette = BoneMatrices.get();
      audit->Issue.Mesh = &prim.mesh;
      audit->Issue.SubmittedMvp = mvp;
      audit->Issue.SubmittedTexture = tex;
      auto &witness = audit->Pose;
      witness.BodyWorld = bodyMat;
      witness.ViewProjection = viewProj;
      witness.TextureStem = prim.textureStem;
      const auto override = Appearance.skinTextureOverrides.find(prim.textureStem);
      if (override != Appearance.skinTextureOverrides.end() &&
          creatureTextures.GetTexture(override->second) == tex)
      {
        witness.TextureKey = override->second;
      }
      else
      {
        for (const auto &key : {SpeciesId + "/" + prim.textureStem, SpeciesId + "/diffuse",
                               SpeciesId + "/" + DefaultTextureKey, SpeciesId + "/body"})
        {
          if (creatureTextures.GetTexture(key) == tex)
          {
            witness.TextureKey = key;
            break;
          }
        }
      }
    }
  }
  if(!CreatureQaFootProbePath().empty() && queue.Size()>firstRequest && HasBonePalette && BoneMatrices)
    RecordCreatureQaFootDraw(this,MeshAsset,*BoneMatrices,bodyMat);
}

} // namespace cutum
