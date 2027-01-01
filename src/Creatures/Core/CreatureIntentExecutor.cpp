#include "Creatures/Core/CreatureIntentExecutor.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Core/CreatureFacing.h"
#include "Creatures/Core/IUCreatureWorldQuery.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Influence/StatusEffectSystem.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "World/Diagnostics/CreatureMovementDiagnostics.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace cutum
{

void UCreatureIntentExecutor::Execute(UCreature &creature,
                                      IUCreatureWorldQuery &world, float dt)
{
  const glm::vec3 bodyOriginBefore = creature.BodyOrigin;
  const glm::vec3 diagIntentDir = creature.Intent.moveDirWorld;
  const float diagIntentSpeed = creature.Intent.moveSpeed;

  if (creature.Possessed)
  {
    if (creature.Intent.clearOnApply)
    {
      creature.ClearIntent();
    }
    return;
  }

  const CreatureDefinition *def = world.GetCreatureDefinition(creature.TypeId);
  const CreatureHabitat habitat =
      def ? def->habitat : CreatureHabitat::Terrestrial;
  const bool perching =
      habitat == CreatureHabitat::Aerial && creature.Intent.land;
  const bool airMobility =
      !perching &&
      (habitat == CreatureHabitat::Aerial ||
       creature.Locomotion.GetMode() == CreatureMovementMode::Flying);

  // Cheap idle path: skip motor/habitat when grounded with zero wish.
  creature.SetBlocking(creature.Intent.wantBlocking &&
                       creature.GetActorCapabilities().canBlockShield);
  creature.SetSitting(creature.Intent.wantSit);
  creature.SetSleeping(creature.Intent.wantSleep);
  if (TryIdleIntentFastPath(creature, world, dt, bodyOriginBefore, habitat,
                            airMobility))
  {
    creature.StepFallDamage(bodyOriginBefore.y, creature.BodyOrigin.y, true,
                            !creature.ExternalMotion &&
                                PlayerMovementSafety::Settings().FallDamage);
    return;
  }

  UpdateMovementModeForHabitat(creature, habitat, airMobility);
  creature.Locomotion.SetHoldFlight(habitat == CreatureHabitat::Aerial &&
                                    !perching &&
                                    world.IsCreatureHabitatSurvivalEnabled());

  glm::vec3 wish = creature.Intent.moveDirWorld;
  float speed = creature.Intent.moveSpeed;
  ShapeMovementWishAndSpeed(creature, world, habitat, airMobility, wish, speed);
  CreatureInput verticalInput;
  // Amphibious creatures (penguin, seal) swim up while their head is under
  // water or while they push into the bank, the way the player holds jump:
  // walking mode only sinks in water, so they used to walk the lake floor
  // and, unable to climb the bank from there, never come back out. The
  // controller jumps (or boosts a swimmer out) only on a press, so on the
  // bottom and at the bank the key is re-pressed every other frame.
  // A land animal in water does the same: it used to walk the bottom.
  bool amphibiousSwimUp = false;
  if (habitat == CreatureHabitat::Amphibious ||
      (habitat == CreatureHabitat::Terrestrial &&
       creature.LocomotionFacts.inFluid &&
       world.IsCreatureHabitatSurvivalEnabled()))
  {
    const bool headUnder =
        world.IsCameraInsideFluid(creature.GetLocomotionEye());
    const bool bankBlocked =
        creature.LocomotionFacts.inFluid && speed > 0.1f &&
        creature.LocomotionFacts.horizontalSpeed < 0.3f * speed;
    if (headUnder || bankBlocked)
    {
      const bool needPress = creature.Locomotion.IsOnGround() || bankBlocked;
      amphibiousSwimUp = needPress ? !creature.SwimUpHeldLastFrame : true;
    }
  }
  creature.SwimUpHeldLastFrame = amphibiousSwimUp;
  verticalInput.jumpHeld = creature.Intent.wantJump || amphibiousSwimUp;
  verticalInput.crouchHeld = creature.Intent.wantCrouch;
  const bool canSprintNow =
      creature.Locomotion.GetCapabilities().canSprint &&
      !verticalInput.crouchHeld &&
      (creature.Vitals.maxFatigue <= 0.f ||
       creature.Vitals.fatigue < creature.Vitals.maxFatigue * 0.9f);
  verticalInput.allowSprint = canSprintNow;
  verticalInput.sprintHeld = creature.Intent.wantSprint && canSprintNow;

  if (creature.Intent.hopHeight > 0.0f && creature.Locomotion.IsOnGround())
  {
    creature.Locomotion.Hop(creature.Intent.hopHeight);
    creature.Intent.hopHeight = 0.0f;
  }

  glm::vec3 eye = creature.GetLocomotionEye();
  const UCreatureLocomotionController locomotionBefore = creature.Locomotion;
  RunMotorStep(creature, world, eye, verticalInput, wish, speed, dt);

  EnforceHabitatAfterMove(creature, world, habitat, bodyOriginBefore,
                          locomotionBefore, diagIntentDir, diagIntentSpeed,
                          wish);

  ApplyIdleFluidSink(creature, world, habitat, wish, dt, verticalInput);

  FaceTravelDirection(creature, bodyOriginBefore, wish);
  UpdateFootprintOrientation(creature, world);

  if (creature.Intent.clearOnApply)
  {
    creature.ClearIntent();
  }

  FinishIntentFrame(creature, world, dt, bodyOriginBefore, diagIntentDir,
                    diagIntentSpeed);
  const bool fallEnabled =
      !airMobility && !creature.LocomotionFacts.inFluid &&
      !creature.ExternalMotion && PlayerMovementSafety::Settings().FallDamage;
  creature.StepFallDamage(bodyOriginBefore.y, creature.BodyOrigin.y,
                          creature.Locomotion.IsOnGround(), fallEnabled);
}

bool UCreatureIntentExecutor::TryIdleIntentFastPath(
    UCreature &creature, const IUCreatureWorldQuery &world, float dt,
    const glm::vec3 &bodyOriginBefore, CreatureHabitat habitat,
    bool airMobility)
{
  const bool crouchMismatch =
      (creature.Intent.wantCrouch &&
       creature.Locomotion.GetStanceBlend() < 0.99f) ||
      (!creature.Intent.wantCrouch &&
       creature.Locomotion.GetStanceBlend() > 0.01f);
  const bool idleIntent = glm::length(creature.Intent.moveDirWorld) < 1e-4f &&
                          creature.Intent.moveSpeed < 1e-4f &&
                          !creature.Intent.wantJump && !crouchMismatch &&
                          creature.Intent.hopHeight <= 0.0f;
  if (!idleIntent || !creature.Locomotion.IsOnGround() || airMobility ||
      habitat == CreatureHabitat::Aquatic || habitat == CreatureHabitat::Lava ||
      creature.LocomotionFacts.inFluid)
  {
    return false;
  }
  // Revalidate the support the controller last saw: blocks under an idle
  // body can be removed by the player, and the fast path skips the motor,
  // so gravity would never re-engage.
  const CollisionVolume supportVol = CollisionVolumeFromBody(
      creature.BodyOrigin, creature.Bounds.profile.restSizeBlocks);
  if (!world.HasBodySupport(supportVol))
  {
    creature.Locomotion.BreakGroundSupport();
    return false;
  }
  if (!creature.Possessed && creature.Intent.lookAtWeight > 0.01f)
  {
    const glm::vec2 toLook(creature.Intent.lookAtWorld.x - creature.BodyOrigin.x,
                           creature.Intent.lookAtWorld.z - creature.BodyOrigin.z);
    if (glm::dot(toLook, toLook) > 1e-6f)
    {
      creature.Yaw = ModelYawFromDirection(toLook.x, toLook.y);
      if (creature.Yaw > 180.0f)
        creature.Yaw -= 360.0f;
      else if (creature.Yaw <= -180.0f)
        creature.Yaw += 360.0f;
    }
  }
  if (creature.Intent.clearOnApply)
  {
    creature.ClearIntent();
  }
  CreatureLocomotionRawInput rawInput;
  rawInput.locomotion = &creature.Locomotion;
  rawInput.bodyOriginBefore = bodyOriginBefore;
  rawInput.bodyOriginAfter = creature.BodyOrigin;
  rawInput.dt = dt;
  world.RebuildLocomotionFacts(creature, rawInput,
                               creature.Locomotion.GetCapabilities());
  creature.LastBodyOrigin = creature.BodyOrigin;
  return true;
}

void UCreatureIntentExecutor::UpdateMovementModeForHabitat(
    UCreature &creature, CreatureHabitat habitat, bool airMobility)
{
  const bool perching =
      habitat == CreatureHabitat::Aerial && creature.Intent.land;
  if ((habitat == CreatureHabitat::Aerial && !perching) ||
      (creature.Locomotion.GetCapabilities().canFly && airMobility))
  {
    creature.Locomotion.SetMode(CreatureMovementMode::Flying);
  }
  else if (creature.Locomotion.GetMode() == CreatureMovementMode::Flying &&
           (habitat != CreatureHabitat::Aerial || perching))
  {
    creature.Locomotion.SetMode(CreatureMovementMode::Walking);
  }
}

void UCreatureIntentExecutor::ShapeMovementWishAndSpeed(
    const UCreature &creature, const IUCreatureWorldQuery &world,
    CreatureHabitat habitat, bool airMobility, glm::vec3 &wish, float &speed)
{
  const float agi =
      0.75f + static_cast<float>(creature.Attributes.agility) / 40.f;
  const float fatiguePenalty =
      creature.Vitals.maxFatigue > 0.f
          ? (1.f - 0.4f * (creature.Vitals.fatigue / creature.Vitals.maxFatigue))
          : 1.f;
  speed *= agi * std::max(0.4f, fatiguePenalty);
  if (creature.Intent.wantSprint && !creature.Intent.wantCrouch &&
      !airMobility && creature.Locomotion.GetCapabilities().canSprint &&
      (creature.Vitals.maxFatigue <= 0.f ||
       creature.Vitals.fatigue < creature.Vitals.maxFatigue * 0.9f))
  {
    const float mult =
        std::max(1.0f, creature.Locomotion.GetCapabilities().sprintSpeedMultiplier);
    speed *= mult;
  }
  speed *= StatusEffectSystem::GetMoveSpeedMultiplier(creature);
  if (habitat == CreatureHabitat::Terrestrial && !airMobility)
  {
    wish.y = 0.0f;
  }
  else if (habitat == CreatureHabitat::Amphibious && !airMobility)
  {
    const EnvironmentSample env = world.ProbeEnvironmentMemoized(
        creature.BodyOrigin, creature.Bounds.profile.restSizeBlocks);
    if (!env.inWater)
    {
      wish.y = 0.0f;
    }
  }

  if (wish.y > 0.0f && creature.Locomotion.GetCapabilities().neutralBuoyancy &&
      !world.IsCameraInsideFluid(creature.GetLocomotionEye()))
  {
    // At the surface: swim along it instead of climbing out.
    wish.y = 0.0f;
  }

  const float wishLen = glm::length(wish);
  if (wishLen > 1e-4f)
  {
    wish /= wishLen;
  }
  else
  {
    wish = glm::vec3(0.0f);
    speed = 0.0f;
  }
}

void UCreatureIntentExecutor::RunMotorStep(
    UCreature &creature, IUCreatureWorldQuery &world, glm::vec3 &eye,
    const CreatureInput &verticalInput, const glm::vec3 &wish, float speed,
    float dt)
{
  world.ApplyMotorStep(eye, creature.Locomotion, verticalInput, wish, speed, dt,
                       creature.Id, world.IsStepUpEnabled());
  world.SyncFeetFromLocomotion(creature, eye);
  creature.SyncBoundsFromStance();
  // Corner / lip traps: motor axis resolve can leave AABB intersecting solids.
  const glm::vec3 size = creature.Bounds.profile.restSizeBlocks;
  if (world.DepenetrateBlockBodyXZ(creature.BodyOrigin, size))
  {
    eye = creature.GetLocomotionEye();
    // Keep feet anchored after XZ nudge so next-frame step-up stays eligible.
    creature.Locomotion.SyncFeetAnchorFromView(creature.BodyOrigin.y, true);
  }
}

void UCreatureIntentExecutor::EnforceHabitatAfterMove(
    UCreature &creature, const IUCreatureWorldQuery &world,
    CreatureHabitat habitat, const glm::vec3 &bodyOriginBefore,
    const UCreatureLocomotionController &locomotionBefore,
    const glm::vec3 &diagIntentDir, float diagIntentSpeed,
    const glm::vec3 &wish)
{
  if (glm::length(wish) <= 1e-4f)
  {
    return;
  }
  const glm::vec3 size = creature.Bounds.profile.restSizeBlocks;
  const float maxClimbDrop =
      creature.Locomotion.GetCapabilities().jumpHeightBlocks;
  if (world.HabitatAllowsMovementAt(habitat, creature.BodyOrigin, size,
                                    maxClimbDrop))
  {
    return;
  }

  if (habitat != CreatureHabitat::Aerial &&
      creature.BodyOrigin.y < bodyOriginBefore.y - 1.0e-4f &&
      !world.HabitatAllowsMovementAt(habitat, bodyOriginBefore, size,
                                     maxClimbDrop))
  {
    creature.Locomotion.SyncFeetAnchorFromView(creature.BodyOrigin.y, true);
    creature.SyncBoundsFromStance();
    return;
  }
  if (habitat == CreatureHabitat::Amphibious &&
      creature.BodyOrigin.y > bodyOriginBefore.y + 1.0e-4f &&
      world.ProbeEnvironmentMemoized(bodyOriginBefore, size).inWater)
  {
    creature.Locomotion.SyncFeetAnchorFromView(creature.BodyOrigin.y, true);
    creature.SyncBoundsFromStance();
    return;
  }
  if (!world.HabitatAllowsMovementAt(habitat, bodyOriginBefore, size,
                                     maxClimbDrop))
  {
    creature.Locomotion.SyncFeetAnchorFromView(creature.BodyOrigin.y, true);
    creature.SyncBoundsFromStance();
    return;
  }

  const glm::vec3 attempted = creature.BodyOrigin;
  const glm::vec2 xzTravel(attempted.x - bodyOriginBefore.x,
                           attempted.z - bodyOriginBefore.z);
  bool accepted = false;
  if (habitat == CreatureHabitat::Terrestrial &&
      glm::dot(xzTravel, xzTravel) > 1e-10f)
  {
    const glm::vec3 recovered = world.ResolveTerrestrialMobMovement(
        bodyOriginBefore, glm::vec3(xzTravel.x, 0.0f, xzTravel.y), size,
        creature.Id, maxClimbDrop, maxClimbDrop);
    if (world.HabitatAllowsMovementAt(habitat, recovered, size, maxClimbDrop) &&
        glm::dot(glm::vec2(recovered.x - bodyOriginBefore.x,
                           recovered.z - bodyOriginBefore.z),
                 glm::vec2(recovered.x - bodyOriginBefore.x,
                           recovered.z - bodyOriginBefore.z)) > 1e-10f)
    {
      creature.BodyOrigin = recovered;
      accepted = true;
    }
    else
    {
      const glm::vec3 kept(attempted.x, bodyOriginBefore.y, attempted.z);
      if (world.HabitatAllowsMovementAt(habitat, kept, size, maxClimbDrop))
      {
        creature.BodyOrigin = kept;
        accepted = true;
      }
    }
  }
  if (!accepted)
  {
    if (UCreatureMovementDiagnostics::IsEnabled())
    {
      CreatureMovementDiagRecord rec;
      rec.event = "habitat_reject";
      rec.creatureId = creature.Id;
      rec.typeId = creature.TypeId;
      rec.habitat = ToString(habitat);
      rec.body = attempted;
      rec.intentDir = diagIntentDir;
      rec.intentSpeed = diagIntentSpeed;
      rec.travel = attempted - bodyOriginBefore;
      rec.reason = "habitat_allows_false";
      UCreatureMovementDiagnostics::Record(rec);
    }
    creature.BodyOrigin = bodyOriginBefore;
    creature.Locomotion = locomotionBefore;
  }
  creature.Locomotion.SyncFeetAnchorFromView(creature.BodyOrigin.y, true);
  creature.SyncBoundsFromStance();
}

void UCreatureIntentExecutor::ApplyIdleFluidSink(
    UCreature &creature, IUCreatureWorldQuery &world, CreatureHabitat habitat,
    const glm::vec3 &wish, float dt, const CreatureInput &verticalInput)
{
  if (creature.Possessed)
  {
    return;
  }
  // Amphibious creatures float (they swim up, see Execute).
  if ((habitat != CreatureHabitat::Aquatic &&
       habitat != CreatureHabitat::Lava) ||
      creature.Locomotion.GetCapabilities().neutralBuoyancy ||
      glm::length(wish) >= 1e-4f || dt <= 1e-6f)
  {
    return;
  }
  const SampledFluidState fluid =
      world.SampleFluidPhysicsVolume(creature.GetCollisionVolume());
  if (fluid.inFluid)
  {
    const float sink = fluid.SinkSpeed * dt * 0.2f;
    glm::vec3 sinkEye = creature.GetLocomotionEye();
    world.ApplyMotorStep(sinkEye, creature.Locomotion, verticalInput,
                         glm::vec3(0.0f, -1.0f, 0.0f), sink / dt, dt,
                         creature.Id, false);
    world.SyncFeetFromLocomotion(creature, sinkEye);
  }
}

void UCreatureIntentExecutor::FaceTravelDirection(
    UCreature &creature, const glm::vec3 &bodyOriginBefore,
    const glm::vec3 &wish)
{
  if (creature.Possessed)
  {
    return;
  }
  const glm::vec3 xzDelta = creature.BodyOrigin - bodyOriginBefore;
  if (const std::optional<glm::vec2> face = FacingDirectionFromMove(
          glm::vec2(xzDelta.x, xzDelta.z), glm::vec2(wish.x, wish.z)))
  {
    const glm::vec2 faceDir = *face;
    creature.Yaw = ModelYawFromDirection(faceDir.x, faceDir.y);
    if (creature.Yaw > 180.0f)
    {
      creature.Yaw -= 360.0f;
    }
    else if (creature.Yaw <= -180.0f)
    {
      creature.Yaw += 360.0f;
    }
    creature.Pitch = 0.0f;
  }
  else if (creature.Intent.lookAtWeight > 0.01f)
  {
    const glm::vec2 toLook(creature.Intent.lookAtWorld.x - creature.BodyOrigin.x,
                           creature.Intent.lookAtWorld.z - creature.BodyOrigin.z);
    if (glm::dot(toLook, toLook) > 1e-6f)
    {
      creature.Yaw = ModelYawFromDirection(toLook.x, toLook.y);
      if (creature.Yaw > 180.0f)
        creature.Yaw -= 360.0f;
      else if (creature.Yaw <= -180.0f)
        creature.Yaw += 360.0f;
      creature.Pitch = 0.0f;
    }
  }
}

void UCreatureIntentExecutor::UpdateFootprintOrientation(
    UCreature &creature, const IUCreatureWorldQuery &world)
{
  if (creature.PlayerCharacter || creature.Possessed)
  {
    return;
  }
  const glm::vec3 rest = creature.Bounds.profile.restSizeBlocks;
  if (std::abs(rest.x - rest.z) < 0.05f ||
      WantsSwappedFootprint(creature.Yaw, creature.FootprintSwapped) ==
          creature.FootprintSwapped)
  {
    return;
  }
  const glm::vec3 turned = SwapFootprintXZ(rest);
  const CollisionVolume vol =
      CollisionVolumeFromBody(creature.BodyOrigin, turned);
  if (world.CheckBlockCollisionVolume(vol) ||
      world.CheckCreatureCollisionVolume(vol, creature.Id))
  {
    return;
  }
  creature.SwapFootprintSizes();
}

void UCreatureIntentExecutor::FinishIntentFrame(
    UCreature &creature, const IUCreatureWorldQuery &world, float dt,
    const glm::vec3 &bodyOriginBefore, const glm::vec3 &diagIntentDir,
    float diagIntentSpeed)
{
  CreatureLocomotionRawInput rawInput;
  rawInput.locomotion = &creature.Locomotion;
  rawInput.bodyOriginBefore = bodyOriginBefore;
  rawInput.bodyOriginAfter = creature.BodyOrigin;
  rawInput.dt = dt;
  world.RebuildLocomotionFacts(creature, rawInput,
                               creature.Locomotion.GetCapabilities());
  if (UCreatureMovementDiagnostics::IsEnabled() &&
      glm::length(diagIntentDir) > 1e-4f)
  {
    CreatureMovementDiagRecord rec;
    rec.event = glm::length(rawInput.bodyOriginAfter -
                            rawInput.bodyOriginBefore) < 1e-5f
                    ? "blocked"
                    : "intent";
    rec.creatureId = creature.Id;
    rec.typeId = creature.TypeId;
    rec.body = creature.BodyOrigin;
    rec.intentDir = diagIntentDir;
    rec.intentSpeed = diagIntentSpeed;
    rec.travel = creature.BodyOrigin - bodyOriginBefore;
    rec.onGround = creature.LocomotionFacts.onGround;
    rec.inFluid = creature.LocomotionFacts.inFluid;
    rec.reason = rec.event == "blocked" ? "zero_travel" : "exec_frame";
    UCreatureMovementDiagnostics::Record(rec);
  }
  creature.LastBodyOrigin = creature.BodyOrigin;
}

} // namespace cutum
