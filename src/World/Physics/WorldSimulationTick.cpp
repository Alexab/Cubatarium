#include "World/Physics/WorldSimulationTick.h"

#include "Activity/WorldCreatureActivitySink.h"
#include "Audio/AudioApi.h"
#include "Audio/MotionAudio.h"
#include "Creatures/Combat/CreatureCombat.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Diagnostics/CreatureQaWorldMotion.h"
#include "Creatures/Influence/InfluenceApplier.h"
#include "Creatures/Influence/InfluenceResolver.h"
#include "Creatures/Influence/StatusEffectSystem.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Locomotion/RiderCarry.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Player/User.h"
#include "Creatures/Spawning/NaturalSpawnRules.h"
#include "Creatures/Stats/CreatureExposureSystem.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Game/Fishing/FishingService.h"
#include "Game/Survival/SurvivalSystems.h"
#include "Items/ItemDefinitionStorage.h"
#include "Navigation/NavigationPathBudget.h"
#include "Pose/HumanMotionController.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/KnownAirTerrainSlice.h"
#include "World/Core/World.h"
#include "World/Core/WorldViewBinding.h"
#include "World/Diagnostics/CreatureTickTrace.h"
#include "World/Diagnostics/MovementDiagnosticsRecorder.h"
#include "World/Interaction/BlockPlacementService.h"
#include "World/Items/BallisticAim.h"
#include "World/Items/WorldItemActions.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Math/GridMath.h"
#include "World/Poi/EncounterSpawner.h"
#include "World/Streaming/PhysicsStepPolicy.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/View/IUWorldCameraView.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>

namespace cutum
{

namespace
{

// Creature simulation step cap. The raw frame delta is unbounded (a save or
// alt-tab stall reported seconds), and one huge step teleported mobs several
// blocks, saturated gravity and burned wander timers in a single tick.
constexpr float kMaxCreatureStepDt = CreatureBodyStepPolicy::kMaxStepSec;

// One source per creature, independent of render frequency.
void EmitCreatureMotionAudio(UWorld &world, UCreature &creature, float dt)
{
  const auto &facts = creature.GetLocomotionFacts();
  auto &state = creature.GetFootstepAudioState();
  const auto kind = MotionSound(facts, state, dt);
  const auto feet = creature.GetFeetPosition();
  const auto id = static_cast<std::uint32_t>(creature.GetId());
  const auto call = CreatureCall(state, id, creature.GetIntent().hunting,
                                 creature.IsPlayerCharacter(), dt);
  if (!kind && !call)
  {
    return;
  }
  auto camera = world.GetCurrentCameraView();
  if (camera && glm::distance(camera->GetPosition(), feet) > 72.f)
  {
    return;
  }
  UAudioEvent event;
  event.X = feet.x;
  event.Y = feet.y;
  event.Z = feet.z;
  event.EntityId = id;
  event.SetSubject(creature.GetTypeId());
  const auto &size = creature.GetCollisionSize();
  event.Size = std::clamp(std::cbrt(size.x * size.y * size.z), .25f, 2.5f);
  event.Archetype = static_cast<std::uint8_t>(facts.archetype);
  if (call)
  {
    event.Kind = *call;
    UAudioApi::Post(event);
  }
  if (!kind)
  {
    return;
  }
  event.Kind = *kind;
  if (*kind == AudioEventKind::Footstep || *kind == AudioEventKind::Land)
  {
    auto cell = WorldPosToBlock(feet);
    --cell.y;
    event.MaterialId = world.ResolveAudioMaterialAt(cell);
    // Include carried equipment in the same mass model as world interaction.
    const float mass =
        world.GetItemSystem().Profile(world, creature).mass;
    event.Strength = std::clamp(std::pow(mass / 14.f, .08f), .72f, 1.18f);
  }
  switch (facts.state)
  {
  case LocomotionState::Run:
    event.RunState = 1;
    break;
  case LocomotionState::Crouch:
    event.RunState = 2;
    break;
  default:
    event.RunState = 0;
    break;
  }
  // Louder steps when running, softer when sneaking.
  event.Strength *=
      event.RunState == 1 ? 1.2f : event.RunState == 2 ? 0.6f : 1.f;
  if (*kind == AudioEventKind::Surface)
  {
    event.Strength *= .45f;
  }
  UAudioApi::Post(event);
}

struct MountFrameCapture
{
  CreatureId MountId{0};
  glm::vec3 OriginBefore{0.0f};
  float YawBefore{0.0f};
};

MountFrameCapture
ResolveRiderMountForStep(UWorld &world, UWorldCollision &collision,
                         UWorldEnvironment &environment,
                         const std::shared_ptr<IUWorldCameraView> &camera,
                         const UCreature *controlled)
{
  MountFrameCapture capture;
  if (!camera || camera->GetFreeMove() || !controlled ||
      controlled->GetId() == 0)
  {
    if (camera)
    {
      camera->GetLocomotionController().ClearMountSupport();
      collision.SetRiderMountId(0);
    }
    return capture;
  }

  const CollisionVolume riderVol = controlled->GetCollisionVolume();
  const glm::vec3 &feetPos = controlled->GetBodyOrigin();
  const CreatureId previousMountId =
      camera->GetLocomotionController().GetMountSupportId();
  std::optional<std::pair<CreatureId, float>> mount =
      world.FindMountCreatureUnder(feetPos, riderVol.halfExtents,
                                   controlled->GetId());
  if (!mount && previousMountId != 0)
  {
    // Sticky mount: keep rider on a mount stepping down within one block.
    if (const UCreature *prev = environment.GetCreature(previousMountId))
    {
      const CollisionVolume body = prev->GetCollisionVolume();
      const float backY = body.center.y + body.halfExtents.y;
      const float overlapX = riderVol.halfExtents.x + body.halfExtents.x -
                             std::abs(feetPos.x - body.center.x);
      const float overlapZ = riderVol.halfExtents.z + body.halfExtents.z -
                             std::abs(feetPos.z - body.center.z);
      constexpr float kStickyDrop = 1.6f;
      constexpr float kStickyRise = 0.5f;
      if (overlapX > 0.05f && overlapZ > 0.05f &&
          backY >= feetPos.y - kStickyDrop &&
          backY <= feetPos.y + kStickyRise)
      {
        mount = std::make_pair(previousMountId, backY);
      }
    }
  }
  if (mount)
  {
    capture.MountId = mount->first;
    if (const UCreature *mountCreature =
            environment.GetCreature(capture.MountId))
    {
      capture.OriginBefore = mountCreature->GetBodyOrigin();
      capture.YawBefore = mountCreature->GetYaw();
    }
    camera->GetLocomotionController().SetMountSupport(capture.MountId,
                                                      mount->second);
    collision.SetRiderMountId(capture.MountId);
  }
  else
  {
    camera->GetLocomotionController().ClearMountSupport();
    collision.SetRiderMountId(0);
  }
  return capture;
}

} // namespace

void UWorldSimulationTick::RunPhysicsFrame(UWorld &world)
{
  if (!world.BlockWorldReady)
  {
    return;
  }
  if (world.PhysicsSuspendFrames > 0)
  {
    --world.PhysicsSuspendFrames;
    return;
  }

  using clock_t = std::chrono::high_resolution_clock;
  const auto tBegin = clock_t::now();
  world.Streaming->ResetFrameTiming();

  auto camera = world.GetCurrentCameraView();
  UCreature *controlled = world.GetControlledCreature();
  if (camera &&
      camera->GetPosition().y <
          world.BlockWorld.GetVerticalProfile().MinimumEyeY())
  {
    world.EnsurePlayerOnGround();
    camera->ResetVerticalPhysics();
    return;
  }
  const float prevPlayerY = camera ? camera->GetPosition().y : 0.0f;
  const float dt = camera ? camera->GetDeltaTime() : 0.0f;
  const float creatureDt = std::min(dt, kMaxCreatureStepDt);
  glm::ivec3 feetBlockForReadiness(0);
  bool hasFeetBlockForReadiness = false;
  if (camera && world.Streaming->HasStreamer() && world.IsStreamingEnabled())
  {
    const glm::vec3 eyePos = camera->GetPosition();
    float feetY =
        FeetYFromEye(eyePos, controlled ? controlled->GetEyeOffset().y
                                        : PlayerCapsule::Standing().eyeHeight);
    if (controlled)
    {
      feetY = BoundsFeetY(controlled->GetBodyOrigin());
    }
    feetBlockForReadiness =
        WorldPosToBlock(glm::vec3(eyePos.x, feetY + 0.01f, eyePos.z));
    hasFeetBlockForReadiness = true;
    EnsureCollisionRingReadiness(world, camera, feetBlockForReadiness);
  }

  const bool streamingRed = IsStreamingPhysicsRed(
      world.PhysicsTelemetryData.PhaseBudgetOver != 0,
      world.PhysicsTelemetryData.FocusMissingMesh != 0,
      world.GetWallFrameDelta() * 1000.0);
  const CreatureFrameLoad creatureLoad = CreatureThinkPolicy::LoadFor(
      streamingRed, world.GetWallFrameDelta() * 1000.0);
  const auto tPlayer = clock_t::now();

  world.Environment.TickNaturalPopulation(dt);
  MountFrameCapture mount = ResolveRiderMountForStep(
      world, world.Collision, world.Environment, camera, controlled);

  const auto tCam = clock_t::now();
  bool isMoved = camera && camera->DoMovement(&world);
  world.Collision.SetRiderMountId(0);
  // Input can switch modes during the motor step, after support was read.
  if (mount.MountId != 0 && camera && camera->GetFreeMove())
  {
    mount.MountId = 0;
  }
  world.PhysicsTelemetryData.CameraDoMovementMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tCam).count();
  if (camera)
  {
    auto &telem = world.PhysicsTelemetryData;
    telem.CameraGroundSupportMs = camera->GetLastGroundSupportMs();
    telem.CameraLocomotionMs = camera->GetLastLocomotionMs();
    telem.CameraHorizMoveMs = camera->GetLastHorizMoveMs();
    telem.CameraMoveRequestedXz = camera->GetLastMoveRequestedXz();
    telem.CameraMoveAppliedXz = camera->GetLastMoveAppliedXz();
    telem.CameraMoveAttemptSubsteps = camera->GetLastMoveAttemptSubsteps();
    telem.CameraMoveBlockedSubsteps = camera->GetLastMoveBlockedSubsteps();
    telem.CameraMoveBlockedXSubsteps = camera->GetLastMoveBlockedXSubsteps();
    telem.CameraMoveBlockedZSubsteps = camera->GetLastMoveBlockedZSubsteps();
    telem.CameraFlightGroundContacts = camera->GetLastFlightGroundContacts();
    telem.CameraFreeMoveAtStart = camera->GetLastFreeMoveAtStart() ? 1 : 0;
  }
  const auto tSync = clock_t::now();
  UpdateCollisionReadinessGate(world, camera, feetBlockForReadiness,
                               hasFeetBlockForReadiness);

  if (controlled && camera &&
      SyncControlledBodyFromCamera(world, controlled, camera))
  {
    isMoved = true;
    if (controlled->IsPlayerCharacter() && camera->GetLandingDamage() > 0.f &&
        world.GetGameMode() == WorldGameMode::Survival)
    {
      CreatureVitalsSystem::ApplyDamage(world, *controlled,
                                        camera->GetLandingDamage(),
                                        world.GetGameMode(), "fall");
    }
  }

  world.PhysicsTelemetryData.CameraSyncMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tSync).count();
  world.PhysicsTelemetryData.PlayerLocomotionBlockMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tPlayer)
          .count();

  const auto tAi = clock_t::now();
  world.GetCreatureActivityDirector().GetPathBudget().SetExpandsPerTick(
      creatureLoad == CreatureFrameLoad::Hitch
          ? UNavigationPathBudget::kMinSearchExpands
          : (streamingRed ? 100 : 256));

  const auto tEnv = clock_t::now();
  if (world.CreatureSchedulerEnabled ||
      creatureLoad != CreatureFrameLoad::Hitch)
  {
    UWorldCreatureActivitySink activitySink(world);
    world.Environment.TickActivity(world, activitySink, creatureDt,
                                   creatureLoad);
  }
  world.PhysicsTelemetryData.EnvironmentTickMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tEnv).count();

  USurvivalSystems::Instance().Tick(world, creatureDt);
  world.GetItemSystem().Tick(world, creatureDt);

  TickNpcCreatureIntents(world, creatureDt, creatureLoad, mount.MountId,
                         mount.OriginBefore, mount.YawBefore);
  if (mount.MountId != 0 && camera)
  {
    isMoved = true;
  }

  ResolveControlledCreatureInfluence(world, dt);

  world.PhysicsTelemetryData.WorldAiAfterPlayerMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tAi).count();
  world.PhysicsTelemetryData.CreatureTickMs =
      world.PhysicsTelemetryData.WorldAiAfterPlayerMs;

  // After player facts sync so sprint/swim fatigue sees this frame's state.
  TickSurvivalSystems(world, dt);

  const auto tAfterMove = clock_t::now();
  if (isMoved && camera)
  {
    if (auto user = world.GetCurrentUser())
    {
      user->SetPosition(camera->GetPosition());
      user->SetCameraOrientation(camera->GetYaw(), camera->GetPitch());
    }
    if (world.ViewBinding)
    {
      world.ViewBinding->RefreshIntersectionFromCurrentView(world);
    }
  }

  const auto tEnd = clock_t::now();
  world.FrameTimings.DurationDoMovementMks = static_cast<uint64_t>(
      std::chrono::duration<double, std::micro>(tEnd - tBegin).count());
  world.PhysicsTelemetryData.MovementStepMs =
      std::chrono::duration<double, std::milli>(tAfterMove - tBegin).count();
  world.PhysicsTelemetryData.PhysicsStepMs =
      world.PhysicsTelemetryData.MovementStepMs;
  if (camera)
  {
    world.PhysicsTelemetryData.PhysicsSubsteps =
        camera->GetLastPhysicsSubsteps();
    world.PhysicsTelemetryData.PhysicsAccumMs =
        static_cast<double>(camera->GetPhysicsAccumulatorSec()) * 1000.0;
  }
  const double hitchMs = world.GetWallFrameDelta() > 0.0
                             ? world.GetWallFrameDelta() * 1000.0
                             : world.PhysicsTelemetryData.MovementStepMs;
  world.SetLastMovementFrameMs(hitchMs);
  UMovementDiagnosticsRecorder::Update(world, camera, prevPlayerY);
}

void UWorldSimulationTick::EnsureCollisionRingReadiness(
    UWorld &world, const std::shared_ptr<IUWorldCameraView> &camera,
    const glm::ivec3 &feetBlock)
{
  glm::vec3 forward = camera->GetFront();
  forward.y = 0.0f;
  if (PrevCollisionRingReady || (world.PhysicsTickCounter % 2) == 0)
  {
    const auto tEc = std::chrono::high_resolution_clock::now();
    world.Streaming->EnsureCollisionChunks(feetBlock, forward);
    world.PhysicsTelemetryData.EnsureCollisionMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - tEc)
            .count();
  }
}

void UWorldSimulationTick::UpdateCollisionReadinessGate(
    UWorld &world, const std::shared_ptr<IUWorldCameraView> &camera,
    const glm::ivec3 &feetBlock, bool hasFeetBlock)
{
  const bool collisionReady = !hasFeetBlock ||
                              (camera && camera->GetFreeMove()) ||
                              world.IsCollisionReadyAtFeet(feetBlock);
  if (!collisionReady && camera)
  {
    world.PhysicsTelemetryData.CollisionReadyWaitMs +=
        static_cast<double>(camera->GetDeltaTime()) * 1000.0;
  }
  if (collisionReady != WasCollisionReady)
  {
    ++world.PhysicsTelemetryData.CollisionReadyTransitions;
    WasCollisionReady = collisionReady;
  }
  PrevCollisionRingReady = collisionReady;
  if (camera && hasFeetBlock &&
      (!collisionReady || world.PhysicsTelemetryData.UnderfeetHasMesh == 0))
  {
    camera->SuspendFallThroughUnloadedChunks();
  }
  if (world.Streaming && world.Streaming->GetStreamer() && hasFeetBlock)
  {
    const glm::ivec3 feetChunk = UChunkManager::WorldToChunk(feetBlock);
    world.Streaming->GetStreamer()->SetCollisionUrgentRing(
        feetChunk, world.PhysicsBudgetConfig.CollisionSafetyRadiusChunks,
        !collisionReady);
  }
}

bool UWorldSimulationTick::SyncControlledBodyFromCamera(
    UWorld &world, UCreature *controlled,
    const std::shared_ptr<IUWorldCameraView> &camera)
{
  const glm::vec3 eye = camera->GetPosition();
  float feetY = FeetYFromEye(eye, controlled->GetTypeId() == "human"
                                      ? camera->GetPlayerCapsule().eyeHeight
                                      : controlled->GetEyeOffset().y);
  if (!camera->GetFreeMove() && camera->HasAnchoredFeet() &&
      camera->GetLocomotionController().GetMountSupportId() == 0)
  {
    const int gx = WorldCoordToBlockIndex(eye.x);
    const int gz = WorldCoordToBlockIndex(eye.z);
    if (const std::optional<float> gy =
            world.QueryGroundFeetYUnder(gx, gz, feetY))
    {
      feetY = *gy;
    }
  }
  const glm::vec3 previousBody = controlled->GetBodyOrigin();
  const glm::vec3 previousVelocity =
      controlled->GetLocomotionFacts().actualVelocity;
  controlled->SetBodyOrigin(glm::vec3(eye.x, feetY, eye.z));
  controlled->GetLocomotion().SetStanceBlendForView(camera->GetStanceBlend());
  controlled->GetLocomotion().SyncFeetAnchorFromView(feetY,
                                                     camera->HasAnchoredFeet());
  const WorldCameraOrientation viewOrient =
      camera->ResolveWorldViewOrientation();
  controlled->SetOrientation(viewOrient.YawDeg, viewOrient.PitchDeg);
  controlled->SyncBoundsFromStance();
  controlled->GetLocomotion().SetMode(camera->GetFreeMove()
                                          ? CreatureMovementMode::Flying
                                          : CreatureMovementMode::Walking);
  float horizontalSpeed = 0.0f;
  const UCreatureLocomotionController &camLoc =
      camera->GetLocomotionController();
  const LocomotionState camState = camLoc.GetLocomotionState();
  const CreatureInput moveInput = camera->GetMovementInput();
  if (camState == LocomotionState::Walk || camState == LocomotionState::Run ||
      camState == LocomotionState::Crouch ||
      camState == LocomotionState::Fly || camState == LocomotionState::Glide ||
      camState == LocomotionState::Hover)
  {
    horizontalSpeed = camLoc.ResolveHorizontalSpeed(moveInput);
  }
  {
    const float clamp = world.GetPhysicsTelemetry().StreamSpeedClampScale;
    if (clamp > 0.0f && clamp < 1.0f)
    {
      horizontalSpeed *= clamp;
    }
  }
  controlled->RebuildLocomotionFactsFromController(
      camLoc, controlled->GetLocomotion().GetCapabilities(),
      static_cast<float>(camera->GetDeltaTime()), horizontalSpeed, &world);
  if (controlled->GetTypeId() == "human" || controlled->GetTypeId() == "bot")
  {
    const float dt = static_cast<float>(camera->GetDeltaTime());
    const glm::vec3 delta = controlled->GetBodyOrigin() - previousBody;
    const float simulatedDt = camera->GetLastPhysicsSubsteps() / 60.f;
    glm::vec3 velocity = UHumanMotionController::MeasureVelocity(
        delta, simulatedDt, previousVelocity);
    if (!camera->GetFreeMove() && !camLoc.IsSwimming())
    {
      if (camLoc.IsOnGround() ||
          std::abs(velocity.y - camLoc.GetVerticalVelocity()) > 2.f)
      {
        velocity.y = 0.f;
      }
    }
    const auto &facts = controlled->GetLocomotionFacts();
    const bool bottomContact =
        facts.inWater && facts.onFluidBottom && velocity.y <= .16f;
    if (!camera->GetFreeMove() &&
        ((camLoc.IsOnGround() && !camLoc.IsSwimming()) || bottomContact))
    {
      const float stride = (camState == LocomotionState::Run ? 1.35f : 1.15f) *
                           (1.f - .55f * camera->GetStanceBlend());
      controlled->HumanMotion.audioPhase +=
          glm::length(glm::vec2(velocity.x, velocity.z)) * simulatedDt *
          6.2831853f / stride;
    }
    controlled->SetHumanMotionFacts(
        velocity, camLoc.IsSwimming() && !camera->GetFreeMove(), &world, dt);
  }
  world.Environment.UpdateCreatureInSpatialIndex(*controlled);
  if (!camera->GetFreeMove())
  {
    EmitCreatureMotionAudio(world, *controlled,
                            static_cast<float>(camera->GetDeltaTime()));
  }
  return true;
}

namespace
{

/// Unified Multi-Actor influence/action dispatcher shared by both controlled
/// players and autonomous bots/creatures (respecting CreatureCapabilities and
/// gameplay.bot_world_edits for non-player actors).
void ResolveActorInfluence(UWorld &world, UCreature &actor, float dt)
{
  const CreatureIntent &intent = actor.GetIntent();
  const InfluenceChannel channel = intent.Influence.Channel;
  if (channel == InfluenceChannel::None)
  {
    return;
  }
  const bool isPlayer = actor.IsPlayerCharacter();
  const CreatureCapabilities &caps = actor.GetActorCapabilities();

  auto clearInfluence = [&]()
  {
    CreatureIntent cleared = actor.GetIntent();
    cleared.Influence = InfluenceIntent{};
    actor.SetIntent(cleared);
  };

  if (channel == InfluenceChannel::Dig)
  {
    if (!isPlayer &&
        (!caps.canDig ||
         !AllowsBotWorldEdit(world.GetBotWorldEditPolicy(),
                             intent.Influence.AutonomousExpansion) ||
         (world.GetBotWorldEditPolicy() == BotWorldEditPolicy::Role &&
          intent.Influence.HasTargetBlock &&
          world.GetBlockStateStore().IsPlayerPlacedBlock(
              intent.Influence.TargetBlockPos))))
    {
      clearInfluence();
      return;
    }
    InfluencePrediction pred =
        InfluenceResolver::Resolve(world, actor, world.GetGameMode(), nullptr);
    InfluenceApplier::Apply(world, pred, world.GetGameMode(), dt);
    if (!world.HasBreakSessionForCreature(actor.GetId()))
    {
      clearInfluence();
    }
    return;
  }

  if (channel == InfluenceChannel::Place)
  {
    if (intent.Influence.HasTargetBlock)
    {
      UBlockPlacementService::PlaceBlockForCreature(
          world, actor, intent.Influence.TargetBlockPos,
          intent.Influence.BlockId, true,
          intent.Influence.AutonomousExpansion);
    }
    clearInfluence();
    return;
  }

  if (channel == InfluenceChannel::Melee)
  {
    if (intent.Influence.TargetId != 0)
    {
      CreatureCombat::TryMeleeStrike(world, actor, world.GetGameMode());
    }
    clearInfluence();
    return;
  }

  if (channel == InfluenceChannel::Ranged)
  {
    bool firedPhysical = false;
    const bool allowCombat = ModePolicy::AllowsCombatDamage(world.GetGameMode());
    bool targetAllowed = allowCombat;
    if (targetAllowed && intent.Influence.TargetId != 0)
    {
      if (const UCreature *target = world.GetCreature(intent.Influence.TargetId))
      {
        if ((target->IsPlayerCharacter() ||
             target->GetId() == world.GetControlledCreatureId()) &&
            !ModePolicy::AllowsHostileAggro(world.GetGameMode(),
                                            world.GetDifficulty()))
        {
          targetAllowed = false;
        }
      }
    }
    if (targetAllowed && (isPlayer || caps.canShootRanged) &&
        actor.CarryHandCount == 0 &&
        actor.GetTimeSinceLastInfluenceSec() >= 0.45f)
    {
      const auto *active = actor.GetInventory().GetActiveEntryRef();
      const auto *defs = world.GetItemDefinitionStorage();
      const auto *bow = (active && !active->empty && !active->broken && defs)
                            ? defs->Get(active->Id)
                            : nullptr;
      if (bow && bow->Ranged.Enabled)
      {
        glm::vec3 targetPos = intent.Influence.TargetPoint;
        bool hasAim = intent.Influence.HasTargetPoint;
        if (!hasAim && intent.Influence.TargetId != 0)
        {
          if (const UCreature *target =
                  world.GetCreature(intent.Influence.TargetId))
          {
            targetPos = target->GetCollisionVolume().center;
            hasAim = true;
          }
        }
        if (hasAim)
        {
          constexpr float kFullCharge = 1.0f;
          constexpr float kArrowLaunchSpeed = 12.f + kFullCharge * 22.f;
          const glm::vec3 eye = actor.GetEyePosition();
          const glm::vec3 dir = ComputeBallisticLaunchDirection(
              eye, targetPos, kArrowLaunchSpeed, 18.0f);
          actor.BowCharge = kFullCharge;
          firedPhysical = UWorldItemActions::FireArrow(
              world.GetItemSystem(), world, actor, eye, dir, kFullCharge);
          actor.BowCharge = 0.0f;
          if (firedPhysical)
          {
            actor.ResetInfluenceCooldown();
          }
        }
      }
    }
    if (!firedPhysical && targetAllowed && intent.Influence.TargetId != 0)
    {
      CreatureCombat::TryRangedStrike(world, actor, world.GetGameMode());
    }
    clearInfluence();
    return;
  }

  if (channel == InfluenceChannel::Use)
  {
    if (intent.Influence.WorldUse)
    {
      const auto *active = actor.GetInventory().GetActiveEntryRef();
      const auto *defs = world.GetItemDefinitionStorage();
      const auto *def = (active && !active->empty && defs) ? defs->Get(active->Id)
                                                           : nullptr;
      const std::string action = def ? def->Use.Interaction : std::string{};
      const bool isFishing = action == "fish";
      const bool isCreatureShear =
          action == "shear" && intent.Influence.TargetId != 0;
      const bool permitted =
          isPlayer ||
          (isFishing ? caps.canFish
                     : isCreatureShear
                           ? caps.canUseTools
                           : (caps.canUseTools &&
                              AllowsBotWorldEdit(
                                  world.GetBotWorldEditPolicy(),
                                  intent.Influence.AutonomousExpansion)));
      if (permitted)
      {
        std::string reason;
        if (intent.Influence.TargetId != 0)
        {
          USurvivalSystems::Instance().UseOnCreatureForCreature(
              world, actor, intent.Influence.TargetId, reason);
        }
        else if (intent.Influence.HasTargetBlock)
        {
          USurvivalSystems::Instance().UseAtBlockForCreature(
              world, actor, intent.Influence.TargetBlockPos,
              intent.Influence.TargetFaceNormal, reason);
        }
      }
      clearInfluence();
      return;
    }
    InfluencePrediction pred =
        InfluenceResolver::Resolve(world, actor, world.GetGameMode(), nullptr);
    InfluenceApplier::Apply(world, pred, world.GetGameMode(), dt);
    clearInfluence();
    return;
  }

  if (channel == InfluenceChannel::Interact)
  {
    if (intent.Influence.HasTargetBlock)
    {
      const glm::ivec3 pos = intent.Influence.TargetBlockPos;
      const BlockId bid = world.GetBlockWorld().GetBlock(pos);
      const std::string &bname = world.GetBlockRegistry().GetTypeNameById(bid);
      if ((bname == "wooden_door" || bname == "wooden_door_upper" ||
           bname == "wooden_gate" || bname == "trapdoor") &&
          (isPlayer || caps.canOpenDoors))
      {
        const glm::ivec3 basePos = (bname == "wooden_door_upper")
                                       ? (pos - glm::ivec3(0, 1, 0))
                                       : pos;
        const std::string &aboveName = world.GetBlockRegistry().GetTypeNameById(
            world.GetBlockWorld().GetBlock(basePos + glm::ivec3(0, 1, 0)));
        const bool doubleTall = (bname == "wooden_door_upper") ||
                                (aboveName == "wooden_door_upper" ||
                                 aboveName == "wooden_door");
        world.GetBlockStateStore().ToggleDoor(basePos, actor.GetId(),
                                              isPlayer ? 0.f : 2.5f,
                                              doubleTall);
      }
      else if (bname == "fire")
      {
        std::string cooked;
        if (world.GetBlockStateStore().TakeCookedOutput(pos, cooked))
        {
          InventoryEntryRef e;
          e.kind = InventoryEntryKind::Item;
          e.Id = cooked;
          e.count = 1;
          e.empty = false;
          actor.GetInventory().Insert(e);
        }
      }
    }
    clearInfluence();
    return;
  }

  clearInfluence();
}

} // namespace

void UWorldSimulationTick::TickNpcCreatureIntents(
    UWorld &world, float dt, CreatureFrameLoad load, CreatureId mountId,
    const glm::vec3 &mountOriginBefore, float mountYawBefore)
{
  RecordCreatureTickTrace(world, load != CreatureFrameLoad::Hitch);
  using clock_t = std::chrono::high_resolution_clock;
  int creaturesTotal = 0;
  int bodiesMoved = 0;
  int bodiesDeferred = 0;
  const auto viewer = world.GetCurrentCameraView();
  const auto tNpc = clock_t::now();

  const auto carryRider = [&](UCreature &creature)
  {
    if (mountId == 0 || creature.GetId() != mountId)
    {
      return;
    }
    auto riderCamera = world.GetCurrentCameraView();
    UCreature *rider = world.GetControlledCreature();
    if (!riderCamera || !rider)
    {
      return;
    }
    const glm::vec3 carry = creature.GetBodyOrigin() - mountOriginBefore;
    const float yawDelta =
        world.RiderYawCarryEnabled
            ? WrapYawDeltaDeg(creature.GetYaw() - mountYawBefore)
            : 0.0f;
    world.Collision.SetRiderMountId(mountId);
    const PlayerCapsule cap = riderCamera->GetPlayerCapsule();
    const CreatureId skipId = rider->GetId();
    const RiderCarryResult carried = CarryRiderThroughCollision(
        riderCamera->GetPosition(), rider->GetBodyOrigin(), carry,
        creature.GetBodyOrigin(), yawDelta,
        [&](const glm::vec3 &eye, const glm::vec3 &delta)
        { return world.ResolveMovement(eye, delta, cap, skipId); });
    world.Collision.SetRiderMountId(0);
    riderCamera->SetPositionRiderCarry(carried.eye);
    rider->SetBodyOrigin(carried.body);
    if (std::abs(yawDelta) > 1e-3f)
    {
      riderCamera->SetOrientation(riderCamera->GetYaw() +
                                      CameraYawDeltaForMountYaw(yawDelta),
                                  riderCamera->GetPitch());
    }
  };

  std::vector<CreatureId> fallDeaths;
  world.ForEachCreature(
      [&](UCreature &creature)
      {
        ++creaturesTotal;
        if (creature.ExternalMotion)
        {
          creature.ClearIntent();
          return;
        }
        creature.AdvanceInfluenceCooldown(dt);
        creature.TickHitFlash(dt);
        creature.TickHealthBar(dt);
        if (world.Environment.GetControlledCreatureId() != 0 &&
            creature.GetId() == world.Environment.GetControlledCreatureId())
        {
          return;
        }
        if (creature.IsPossessed())
        {
          return;
        }
        CreatureQaWorldMotionTerrain qaTerrain;
        {
          const CollisionVolume vol = creature.GetCollisionVolume();
          const UChunkManager &chunkManager =
              world.GetBlockWorld().GetChunkManager();
          const auto centerChunk =
              UChunkManager::WorldToChunk(WorldPosToBlock(vol.center));
          const auto belowChunk = UChunkManager::WorldToChunk(WorldPosToBlock(
              vol.center - glm::vec3(0.f, vol.halfExtents.y + .5f, 0.f)));
          qaTerrain.centerResident = chunkManager.HasChunk(centerChunk);
          qaTerrain.belowResident = chunkManager.HasChunk(belowChunk);
          const int minCy =
              FloorDiv(world.GetProceduralSettings().MinHeight, CHUNK_SIZE);
          qaTerrain.centerKnownAir = !qaTerrain.centerResident &&
                                     centerChunk.y >= minCy &&
                                     IsKnownAirTerrainSlice(world, centerChunk);
          qaTerrain.belowKnownAir = !qaTerrain.belowResident &&
                                    belowChunk.y >= minCy &&
                                    IsKnownAirTerrainSlice(world, belowChunk);
          if (!(qaTerrain.centerResident || qaTerrain.centerKnownAir) ||
              !(qaTerrain.belowResident || qaTerrain.belowKnownAir))
          {
            creature.SettleFrozenLocomotion();
            if (CreatureQaWorldMotionEnabled())
            {
              RecordCreatureQaWorldMotion(creature, false, qaTerrain, true);
            }
            return;
          }
        }
        const float stepDt =
            std::min(creature.TakeStepTime(dt), kMaxCreatureStepDt);
        if (viewer && world.CreatureSchedulerEnabled &&
            !CreatureQaWorldMotionEnabled())
        {
          const glm::vec3 eye = viewer->GetPosition();
          const glm::vec3 body = creature.GetBodyOrigin();
          if (CreatureBodyStepPolicy::MayDefer(
                  glm::distance(eye, body),
                  NaturalSpawnRules::IsInViewCone(eye, viewer->GetFront(), body),
                  creature.GetId() == mountId) &&
              CreatureBodyStepPolicy::ShouldWait(stepDt, dt))
          {
            creature.DeferStepTime(stepDt);
            ++bodiesDeferred;
            return;
          }
        }
        ++bodiesMoved;
        PrepareCreatureQaWorldMotion(creature, stepDt);
        const glm::vec3 bodyBefore = creature.GetBodyOrigin();
        ResolveActorInfluence(world, creature, stepDt);
        // Auto-open doors/gates ahead for capable actors (bots & NPCs).
        if (creature.GetActorCapabilities().canOpenDoors)
        {
          const glm::vec3 move = creature.GetIntent().moveDirWorld;
          const glm::vec2 moveXz(move.x, move.z);
          const float moveLen = glm::length(moveXz);
          if (moveLen > 0.1f)
          {
            const glm::vec2 dir = moveXz / moveLen;
            auto tryOpenAt = [&](const glm::vec3 &sampleWorld)
            {
              const glm::ivec3 cell = WorldPosToBlock(sampleWorld);
              const BlockId bid = world.GetBlockWorld().GetBlock(cell);
              if (bid == BLOCK_AIR)
                return;
              const std::string &bname =
                  world.GetBlockRegistry().GetTypeNameById(bid);
              if (bname == "wooden_door" || bname == "wooden_door_upper" ||
                  bname == "wooden_gate" || bname == "trapdoor")
              {
                const glm::ivec3 basePos =
                    (bname == "wooden_door_upper")
                        ? (cell - glm::ivec3(0, 1, 0))
                        : cell;
                const std::string &aboveName =
                    world.GetBlockRegistry().GetTypeNameById(
                        world.GetBlockWorld().GetBlock(
                            basePos + glm::ivec3(0, 1, 0)));
                const bool doubleTall =
                    (bname == "wooden_door_upper") ||
                    (aboveName == "wooden_door_upper" ||
                     aboveName == "wooden_door");
                world.GetBlockStateStore().SetDoorOpen(
                    basePos, true, creature.GetId(), 2.5f, doubleTall);
              }
            };
            const glm::vec3 ahead =
                bodyBefore + glm::vec3(dir.x * 0.8f, 0.4f, dir.y * 0.8f);
            tryOpenAt(ahead);
            tryOpenAt(ahead + glm::vec3(0.f, 1.0f, 0.f));
            tryOpenAt(bodyBefore + glm::vec3(0.f, 0.4f, 0.f));
          }
        }
        creature.ExecuteIntent(world, stepDt);
        if (world.GetGameMode() == WorldGameMode::Survival)
        {
          const float fallDmg = creature.ConsumePendingFallDamage();
          if (fallDmg > 0.f)
          {
            if (CreatureVitalsSystem::ApplyDamage(world, creature, fallDmg,
                                                  world.GetGameMode(), "fall"))
            {
              fallDeaths.push_back(creature.GetId());
              return;
            }
          }
        }
        else
        {
          (void)creature.ConsumePendingFallDamage();
        }
        if (creature.GetTypeId() == "human" || creature.GetTypeId() == "bot")
        {
          const glm::vec3 vel =
              stepDt > 1e-4f ? (creature.GetBodyOrigin() - bodyBefore) / stepDt
                             : glm::vec3(0.f);
          const auto &facts = creature.GetLocomotionFacts();
          creature.SetHumanMotionFacts(vel, facts.inWater && !facts.onGround,
                                       &world, stepDt);
        }
        EmitCreatureMotionAudio(world, creature, stepDt);
        if (CreatureQaWorldMotionEnabled())
        {
          RecordCreatureQaWorldMotion(
              creature,
              world.CheckBlockCollisionVolume(creature.GetCollisionVolume()),
              qaTerrain);
        }
        world.Environment.UpdateCreatureInSpatialIndex(creature);
        carryRider(creature);
      });
  for (const CreatureId deadId : fallDeaths)
  {
    if (UCreature *dead = world.GetCreature(deadId))
    {
      world.NoteCreatureKilled(0, *dead);
    }
    world.RemoveCreature(deadId);
  }
  world.PhysicsTelemetryData.NpcIntentExecuteMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tNpc).count();
  world.PhysicsTelemetryData.CreaturesTotal = creaturesTotal;
  world.PhysicsTelemetryData.CreaturesAiTicked = bodiesMoved;
  world.PhysicsTelemetryData.WorldCreaturesSkipped = bodiesDeferred;
  world.PhysicsTelemetryData.CreaturesAiBudget =
      world.Environment.GetLastActivityAgentsTicked();
  world.PhysicsTelemetryData.CreaturesAiDeferred =
      world.Environment.GetLastActivityAgentsDeferred();
}

void UWorldSimulationTick::ResolveControlledCreatureInfluence(UWorld &world,
                                                              float dt)
{
  using clock_t = std::chrono::high_resolution_clock;
  const auto tInfl = clock_t::now();
  if (world.Environment.GetControlledCreatureId() != 0)
  {
    if (UCreature *controlledCreature =
            world.GetCreature(world.Environment.GetControlledCreatureId()))
    {
      ResolveActorInfluence(world, *controlledCreature, dt);
    }
  }
  world.PhysicsTelemetryData.ControlledInfluenceMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tInfl).count();
}

void UWorldSimulationTick::TickSurvivalSystems(UWorld &world, float dt)
{
  using clock_t = std::chrono::high_resolution_clock;
  const auto tVitals = clock_t::now();
  CreatureVitalsSystem::Tick(world, world.GetGameMode(), world.GetDifficulty(),
                             dt);
  world.PhysicsTelemetryData.VitalsTickMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tVitals)
          .count();
  if (world.CreatureHabitatSurvivalEnabled)
  {
    CreatureExposureSystem::Tick(world, dt);
  }
  if (world.CreatureEcologyEnabled)
  {
    world.GetCreatureEcology().Tick(world, dt);
  }
  if (world.IsCreatureBondsEnabled())
  {
    world.GetCreatureBonds().Tick(world, dt);
  }
  world.GetFactionSystem().Tick(dt);
  world.GetBlockStateStore().Tick(dt);
  const CreatureId playerId = world.GetControlledCreatureId();
  const bool wasBiting =
      playerId != 0 && world.GetFishingService().IsBiting(playerId);
  world.GetFishingService().Tick(dt);
  if (playerId != 0 && !wasBiting &&
      world.GetFishingService().IsBiting(playerId))
  {
    world.PushHudMessage("A fish is biting! Right-click to reel in!");
    if (const auto *sess = world.GetFishingService().GetSession(playerId))
    {
      UAudioEvent splash;
      splash.Kind = AudioEventKind::Splash;
      splash.X = sess->BobberPos.x;
      splash.Y = sess->BobberPos.y;
      splash.Z = sess->BobberPos.z;
      splash.EntityId = static_cast<std::uint32_t>(playerId);
      UAudioApi::Post(splash);
    }
  }
  world.GetEncounterSpawner().Tick(world, dt);
  const auto tStatus = clock_t::now();
  StatusEffectSystem::Tick(world, world.GetGameMode(), dt);
  world.PhysicsTelemetryData.StatusEffectsTickMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - tStatus)
          .count();
}

void UWorld::SetGameMode(WorldGameMode mode)
{
  if (mode == GameMode)
  {
    return;
  }
  const bool creative = mode == WorldGameMode::Creative;
  if (auto *actor = GetControlledCreature())
  {
    GetItemSystem().ReleaseCarrier(*this, actor->GetId());
  }
  ForEachCreature([creative](UCreature &creature)
                  { creature.GetInventory().SetCreative(creative); });
  GameMode = mode;
}

void UWorld::RunLegacyPhysicsFrame()
{
  SimulationTick.RunPhysicsFrame(*this);
}

} // namespace cutum
