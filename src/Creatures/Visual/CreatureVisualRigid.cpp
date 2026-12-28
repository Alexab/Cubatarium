#include "Creatures/Visual/CreatureVisualRigid.h"
#include "Core/Settings/RenderSettings.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Visual/CreatureDrawQueue.h"
#include "Creatures/Visual/CreatureDrawRequest.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Creatures/Visual/CreatureTextureResolver.h"
#include "Creatures/Visual/CreatureTextureStorage.h"
#include "Creatures/Visual/RigidCreatureFieldAudit.h"
#include <glm/gtc/matrix_transform.hpp>
#include <optional>
#include <unordered_map>

namespace cutum
{

namespace
{

bool IsLegLimb(const ResolvedCreaturePart &part)
{
  if (part.LimbKind == "leg")
  {
    return true;
  }
  const std::string &id = part.partId;
  return id == "leg_l" || id == "leg_r" || id == "leg_fl" || id == "leg_fr" ||
         id == "leg_bl" || id == "leg_br";
}

bool IsArmLimb(const ResolvedCreaturePart &part)
{
  if (part.LimbKind == "arm")
  {
    return true;
  }
  const std::string &id = part.partId;
  return id == "arm_l" || id == "arm_r";
}

float CrouchUpperBodyDrop(const UCreature &creature, float stanceBlend01)
{
  if (stanceBlend01 <= 0.0f)
  {
    return 0.0f;
  }
  return stanceBlend01 * (creature.GetEyeOffset().y -
                          creature.GetLocomotion().GetViewEyeHeight());
}

CreaturePartMesh MeshForPart(const ResolvedCreaturePart &part,
                             CreatureTextureLayout layout)
{
  if (layout == CreatureTextureLayout::PlayerSkinAtlas)
  {
    if (part.partId == "head")
    {
      return CreaturePartMesh::Head;
    }
    if (part.partId == "torso")
    {
      return CreaturePartMesh::Body;
    }
  }
  else if (layout == CreatureTextureLayout::RigidCrop &&
           UsesRigidFaceTexture(part.baseTextureAssetKey.empty()
                                    ? part.textureAssetKey
                                    : part.baseTextureAssetKey))
  {
    return CreaturePartMesh::RigidHead;
  }
  return CreaturePartMesh::Box;
}

std::optional<float>
TorsoBottomY(const std::vector<ResolvedCreaturePart> &Parts)
{
  for (const ResolvedCreaturePart &part : Parts)
  {
    if (part.partId == "torso")
    {
      return part.offsetBlocks.y - part.sizeBlocks.y * 0.5f;
    }
  }
  return std::nullopt;
}

glm::mat4 BuildRigidPartModel(const glm::vec3 &bodyOrigin, float bodyYaw,
                              const glm::vec3 &localOffset,
                              const glm::vec3 &sizeBlocks,
                              const CreaturePartPose *partPose)
{
  glm::mat4 model = glm::translate(glm::mat4(1.0f), bodyOrigin);
  model =
      glm::rotate(model, glm::radians(bodyYaw), glm::vec3(0.0f, 1.0f, 0.0f));
  glm::vec3 offset = localOffset;
  if (partPose)
  {
    offset += partPose->offsetDelta;
  }
  model = glm::translate(model, offset);
  if (partPose)
  {
    model = glm::rotate(model, glm::radians(partPose->eulerDeg.x),
                        glm::vec3(1.0f, 0.0f, 0.0f));
    model = glm::rotate(model, glm::radians(partPose->eulerDeg.y),
                        glm::vec3(0.0f, 1.0f, 0.0f));
    model = glm::rotate(model, glm::radians(partPose->eulerDeg.z),
                        glm::vec3(0.0f, 0.0f, 1.0f));
  }
  model = glm::scale(model, sizeBlocks);
  return model;
}

glm::mat4 BuildLimbPartModel(const glm::vec3 &bodyOrigin, float bodyYaw,
                             const glm::vec3 &pivot,
                             const glm::vec3 &meshCenter,
                             const glm::vec3 &sizeBlocks,
                             const CreaturePartPose *partPose)
{
  glm::mat4 model = glm::translate(glm::mat4(1.0f), bodyOrigin);
  model =
      glm::rotate(model, glm::radians(bodyYaw), glm::vec3(0.0f, 1.0f, 0.0f));
  glm::vec3 pivotPos = pivot;
  if (partPose)
  {
    pivotPos += partPose->offsetDelta;
  }
  model = glm::translate(model, pivotPos);
  if (partPose)
  {
    model = glm::rotate(model, glm::radians(partPose->eulerDeg.x),
                        glm::vec3(1.0f, 0.0f, 0.0f));
    model = glm::rotate(model, glm::radians(partPose->eulerDeg.y),
                        glm::vec3(0.0f, 1.0f, 0.0f));
    model = glm::rotate(model, glm::radians(partPose->eulerDeg.z),
                        glm::vec3(0.0f, 0.0f, 1.0f));
  }
  model = glm::translate(model, meshCenter - pivot);
  model = glm::scale(model, sizeBlocks);
  return model;
}

glm::vec3 DefaultLegPivot(const ResolvedCreaturePart &part, float torsoBottomY)
{
  return glm::vec3(part.offsetBlocks.x, torsoBottomY, part.offsetBlocks.z);
}

glm::vec3 DefaultArmPivot(const ResolvedCreaturePart &part)
{
  return glm::vec3(part.offsetBlocks.x,
                   part.offsetBlocks.y + part.sizeBlocks.y * 0.5f,
                   part.offsetBlocks.z);
}

const CreaturePartPose *
FindPartPose(const std::unordered_map<std::string, CreaturePartPose> &poses,
             const ResolvedCreaturePart &part)
{
  if (const auto it = poses.find(part.partId); it != poses.end())
  {
    return &it->second;
  }
  if (!part.LimbKind.empty())
  {
    if (const auto it = poses.find(part.LimbKind); it != poses.end())
    {
      return &it->second;
    }
  }
  return nullptr;
}

} // namespace

void UCreatureVisualRigid::UpdatePose(const UCreature &creature,
                                      const CreatureLocomotionFacts &facts,
                                      const CreaturePoseParams &pose,
                                      const CreatureDefinition &animDef,
                                      float dt)
{
  BodyOrigin = creature.GetFeetPosition();
  BodyYawDeg = ComputeBodyYawDeg(creature, animDef);
  const float blend = pose.crouchUpperDrop > 0.0f
                          ? pose.crouchUpperDrop
                          : creature.GetLocomotion().GetStanceBlend();
  CrouchUpperDrop = CrouchUpperBodyDrop(creature, blend);
  SizeBlocks = creature.GetBounds().currentSizeBlocks;
  PartPoses = pose.Parts;
  if (creature.ExternalMotion)
    PartPoses.clear();
  if (auto *audit = URigidCreatureFieldAuditScope::Current;
      audit && audit->Actor == creature.GetId())
  {
    ++audit->PoseUpdates;
    audit->Visual = this;
    auto &source = audit->Pose;
    source.Facts = facts;
    source.CreatureId = creature.GetTypeId();
    source.DefinitionId = animDef.Id;
    source.Backend = Appearance.visualBackend;
    source.TextureLayout = Appearance.textureLayout;
    source.FeetPosition = BodyOrigin;
    source.BoundsSize = SizeBlocks;
    source.ActorYaw = creature.GetYaw();
    source.DefYawOffset = animDef.visual.modelYawOffsetDeg;
    source.BodyYaw = BodyYawDeg;
    source.EyeHeight = creature.GetEyeOffset().y;
    source.ViewEyeHeight = creature.GetLocomotion().GetViewEyeHeight();
    source.StanceBlend = creature.GetLocomotion().GetStanceBlend();
    source.PresenterCrouch = pose.crouchUpperDrop;
    source.CrouchDrop = CrouchUpperDrop;
    source.ExternalMotion = static_cast<bool>(creature.ExternalMotion);
    source.Delta = dt;
    source.WalkSpeed = animDef.locomotion.walkSpeed;
    const auto &anim = animDef.visual.Animation;
    source.LegSwing = anim.legSwingDeg;
    source.TailSwing = anim.tailSwingDeg;
    source.BodyBob = anim.bodyBobBlocks;
    source.RunSpeedMultiplier = anim.runSpeedMultiplier;
    source.FlyBodyPitch = anim.flyBodyPitchDeg;
  }
}

void UCreatureVisualRigid::SubmitDraw(const CreatureDrawContext &ctx,
                                      const glm::mat4 &viewProj)
{
  if (!ctx.Settings)
  {
    return;
  }
  const RenderSettings &settings = *ctx.Settings;
  const bool drawTextured =
      settings.CreatureTexturedParts && !Appearance.Parts.empty();
  const UCreatureTextureStorage *creatureTextures =
      DrawEnabled(ctx) ? ctx.Textures : nullptr;
  const std::optional<float> torsoBottomY = TorsoBottomY(Appearance.Parts);
  CreatureDrawQueue &queue = *ctx.Queue;

  auto drawPart = [&](const ResolvedCreaturePart &part)
  {
    glm::vec3 offset = part.offsetBlocks;
    if (!IsLegLimb(part))
    {
      offset.y -= CrouchUpperDrop;
    }
    const CreaturePartPose *partPose = FindPartPose(PartPoses, part);
    if (part.HasPivot)
    {
      return BuildLimbPartModel(BodyOrigin, BodyYawDeg, part.PivotBlocks,
                                part.offsetBlocks, part.sizeBlocks, partPose);
    }
    if (IsLegLimb(part) && torsoBottomY)
    {
      const glm::vec3 pivot = DefaultLegPivot(part, *torsoBottomY);
      return BuildLimbPartModel(BodyOrigin, BodyYawDeg, pivot,
                                part.offsetBlocks, part.sizeBlocks, partPose);
    }
    if (IsArmLimb(part))
    {
      const glm::vec3 pivot = DefaultArmPivot(part);
      return BuildLimbPartModel(BodyOrigin, BodyYawDeg, pivot,
                                part.offsetBlocks, part.sizeBlocks, partPose);
    }
    return BuildRigidPartModel(BodyOrigin, BodyYawDeg, offset, part.sizeBlocks,
                               partPose);
  };

  const CreatureTextureLayout textureLayout =
      ParseCreatureTextureLayout(Appearance.textureLayout);

  auto *audit = URigidCreatureFieldAuditScope::Current;
  if (audit && audit->Visual != this)
    audit = nullptr;
  if (audit)
    audit->Pose.ViewProjection = viewProj;
  if (drawTextured && creatureTextures)
  {
    CreatureDrawQueue::SourceRange parts(&queue, DrawSource::Rigid, Appearance.Parts.size());
    for (const ResolvedCreaturePart &part : Appearance.Parts)
    {
      const glm::mat4 model = drawPart(part);
      const GLuint tex = ResolveCreaturePartTexture(*creatureTextures, part);
      if (tex != 0)
      {
        CreatureDrawRequest req;
        req.Kind = CreatureDrawKind::TexturedPart;
        req.Mvp = viewProj * model;
        req.Texture = tex;
        req.PartMesh = MeshForPart(part, textureLayout);
        if (audit)
        {
          const size_t index = audit->Admissions++;
          if (index < audit->Parts.size())
          {
            auto &row = audit->Parts[index];
            row.Id = part.partId;
            row.PrimaryTextureKey = part.textureAssetKey;
            row.BaseTextureKey = part.baseTextureAssetKey;
            row.TextureKey = creatureTextures->GetTexture(part.textureAssetKey)
                                 ? part.textureAssetKey : part.baseTextureAssetKey;
            row.SourceIndex = static_cast<size_t>(&part - Appearance.Parts.data());
            row.QueueIndex = queue.Size();
            row.MeshKind = req.PartMesh;
            row.Model = model;
            row.Issue.SubmittedMvp = req.Mvp;
            row.Issue.SubmittedTexture = tex;
            if (const auto *partPose = FindPartPose(PartPoses, part))
            {
              row.HasPartPose = true;
              row.PoseOffset = partPose->offsetDelta;
              row.PoseEuler = partPose->eulerDeg;
            }
          }
          else if (!audit->Refusal)
            audit->Refusal = "selected rigid visual exceeds its ten-part QA witness";
        }
        queue.Push(std::move(req));
      }
      else if (settings.CreatureWireframeOverlay)
      {
        CreatureDrawRequest req;
        req.Kind = CreatureDrawKind::WireframeBox;
        req.Mvp = viewProj * model;
        req.WireColor = Appearance.wireframeColor;
        queue.Push(std::move(req));
      }
    }
  }
  else if (Appearance.useWireframeFallback || !drawTextured)
  {
    CreatureDrawQueue::SourceRange fallback(&queue, DrawSource::Rigid, 1);
    const glm::vec3 localCenter(0.0f, SizeBlocks.y * 0.5f, 0.0f);
    const glm::mat4 model = BuildRigidPartModel(
        BodyOrigin, BodyYawDeg, localCenter, SizeBlocks, nullptr);
    CreatureDrawRequest req;
    req.Kind = CreatureDrawKind::WireframeBox;
    req.Mvp = viewProj * model;
    req.WireColor = Appearance.wireframeColor;
    queue.Push(std::move(req));
  }

  if (settings.CreatureWireframeOverlay && drawTextured)
  {
    CreatureDrawQueue::SourceRange overlay(&queue, DrawSource::Rigid, Appearance.Parts.size());
    for (const ResolvedCreaturePart &part : Appearance.Parts)
    {
      CreatureDrawRequest req;
      req.Kind = CreatureDrawKind::WireframeBox;
      req.Mvp = viewProj * drawPart(part);
      req.WireColor = Appearance.wireframeColor;
      queue.Push(std::move(req));
    }
  }
}

} // namespace cutum
