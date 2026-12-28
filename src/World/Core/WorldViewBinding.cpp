#include "World/Core/WorldViewBinding.h"
#include "Creatures/Locomotion/RiderCarry.h"
#include "Game/Survival/SurvivalSystems.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>

#include "Activity/CreatureThinkPolicy.h"
#include "Activity/WorldCreatureActivitySink.h"
#include "Audio/AudioApi.h"
#include "Audio/MotionAudio.h"
#include "Audio/MaterialSoundMap.h"
#include "Core/FrameDeadline.h"
#include "Core/FrameStageWatchdog.h"
#include "Creatures/Combat/CreatureCombat.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureBounds.h"
#include "Creatures/Diagnostics/CreatureQaWorldMotion.h"
#include "Creatures/Influence/InfluenceApplier.h"
#include "Creatures/Influence/InfluenceResolver.h"
#include "Creatures/Influence/StatusEffectSystem.h"
#include "Creatures/Locomotion/CreatureLocomotionController.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Player/User.h"
#include "Creatures/Spawning/NaturalSpawnRules.h"
#include "Creatures/Stats/CreatureExposureSystem.h"
#include "Creatures/Stats/CreatureVitalsSystem.h"
#include "Creatures/Visual/CreaturePartMeshData.h"
#include "Navigation/NavigationPathBudget.h"
#include "Pose/HumanMotionController.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Chunks/KnownAirTerrainSlice.h"
#include "World/Chunks/TerrainColumnUtil.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Core/World.h"
#include "World/Diagnostics/CreatureTickTrace.h"
#include "World/Diagnostics/JobStageTrace.h"
#include "World/Diagnostics/MovementDiagnosticsRecorder.h"
#include "World/Items/WorldItemSystem.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Math/GridMath.h"
#include "World/Mesh/WorldMeshService.h"
#include "World/Streaming/EmptyBacklogPolicy.h"
#include "World/Streaming/InputFirstPolicy.h"
#include "World/Streaming/PhysicsStepPolicy.h"
#include "World/Streaming/SoftDeferEmptyPolicy.h"
#include "World/Streaming/StreamIngressPolicy.h"
#include "World/Streaming/WorldStreaming.h"
#include "World/View/IUWorldCameraView.h"

#include <chrono>
#include <optional>

namespace
{
// Mount yaw at the start of the frame (set while resolving the rider mount,
// read when the mount has moved) - carries the rider's turn.
float gMountYawBefore = 0.0f;
} // namespace

namespace cutum
{
void UWorld::SetGameMode(WorldGameMode mode)
{
  if (mode == GameMode)
    return;
  if (auto *actor = GetControlledCreature())
  {
    UWorldItemSystem::Instance().ReleaseCarrier(*this, actor->GetId());
    actor->GetInventory().SetCreative(mode == WorldGameMode::Creative);
  }
  GameMode = mode;
}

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
    return;
  auto camera = world.GetCurrentCameraView();
  if (camera && glm::distance(camera->GetPosition(), feet) > 72.f)
    return;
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
    return;
  event.Kind = *kind;
  if (*kind == AudioEventKind::Footstep || *kind == AudioEventKind::Land)
  {
    auto cell = WorldPosToBlock(feet);
    --cell.y;
    event.MaterialId = world.ResolveAudioMaterialAt(cell);
    // Include carried equipment in the same mass model as world interaction.
    const float mass = UWorldItemSystem::Instance().Profile(world, creature).mass;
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
  event.Strength *= event.RunState == 1   ? 1.2f
                   : event.RunState == 2 ? 0.6f
                                         : 1.f;
  if (*kind == AudioEventKind::Surface)
    event.Strength *= .45f;
  UAudioApi::Post(event);
}

} // namespace

std::string
UWorldViewBinding::ResolveUserName(const UWorld &world,
                                   const std::shared_ptr<UUser> &user)
{
  for (const auto &entry : world.Users)
  {
    if (entry.second == user)
    {
      return entry.first;
    }
  }
  return world.CurrentUserName;
}

UWorldViewBinding::UWorldViewBinding(std::shared_ptr<UViewEngine> engine)
    : Engine_(std::move(engine)), Provider_(AsViewCameraProvider(Engine_))
{
}

std::shared_ptr<IUWorldCameraView>
UWorldViewBinding::GetUserCameraView(const UWorld &world,
                                     const std::string &userName) const
{
  if (!Provider_)
  {
    return nullptr;
  }
  const auto user = const_cast<UWorld &>(world).GetUser(userName);
  if (!user)
  {
    return nullptr;
  }
  return Provider_->GetCameraView(user->GetViewId());
}

std::shared_ptr<IUWorldCameraView>
UWorldViewBinding::GetCurrentCameraView(UWorld &world) const
{
  return GetUserCameraView(world, world.CurrentUserName);
}

std::shared_ptr<IUWorldCameraView>
UWorldViewBinding::GetCurrentCameraView(const UWorld &world) const
{
  return GetUserCameraView(world, world.CurrentUserName);
}

std::shared_ptr<UCamera>
UWorldViewBinding::GetUserCamera(const UWorld &world,
                                 const std::string &userName) const
{
  if (!Provider_)
  {
    return nullptr;
  }
  const auto user = const_cast<UWorld &>(world).GetUser(userName);
  if (!user)
  {
    return nullptr;
  }
  return Provider_->GetConcreteCamera(user->GetViewId());
}

std::shared_ptr<UCamera>
UWorldViewBinding::GetCurrentUserCamera(UWorld &world) const
{
  return GetUserCamera(world, world.CurrentUserName);
}

std::shared_ptr<UCamera>
UWorldViewBinding::GetCurrentUserCamera(const UWorld &world) const
{
  return GetUserCamera(world, world.CurrentUserName);
}

void UWorldViewBinding::ApplySpawnToCamera(UWorld &world)
{
  glm::vec3 spawn = world.SpawnPoint;
  const auto camera = GetCurrentCameraView(world);
  const PlayerCapsule cap =
      camera ? camera->GetPlayerCapsule() : PlayerCapsule::Standing();
  world.DepenetrateEye(spawn, cap, world.GetMovementCollisionSkipId());
  world.SpawnPoint = spawn;

  if (auto user = world.GetCurrentUser())
  {
    user->SetPosition(world.SpawnPoint);
    user->SetCameraOrientation(-90.0f, 0.0f);
  }
  if (camera)
  {
    camera->SetPositionFromWorld(world.SpawnPoint);
    camera->SetOrientation(-90.0f, 0.0f);
    camera->ApplyWorldViewSettings(world.GetViewSettings());
    if (const UCreature *controlled = world.GetControlledCreature())
    {
      if (const CreatureDefinition *def =
              world.GetCreatureDefinition(controlled->GetTypeId()))
      {
        world.ApplyLocomotionDefinitionToCamera(*camera, *def);
      }
    }
    return;
  }
  if (Provider_)
  {
    if (auto active = Provider_->GetActiveCameraView())
    {
      active->SetPositionFromWorld(world.SpawnPoint);
      active->SetOrientation(-90.0f, 0.0f);
      active->ApplyWorldViewSettings(world.GetViewSettings());
    }
  }
}

void UWorldViewBinding::ApplyUserToCamera(UWorld &world,
                                          const std::shared_ptr<UUser> &user)
{
  if (!user)
  {
    return;
  }
  world.SanitizeUserPosition(user);
  const std::string userName = ResolveUserName(world, user);
  if (auto camera = GetUserCameraView(world, userName))
  {
    camera->SetPositionFromWorld(user->GetPosition());
    camera->SetOrientation(user->GetCameraYaw(), user->GetCameraPitch());
    camera->ApplyWorldViewSettings(world.GetViewSettings());
    if (const UCreature *controlled = world.GetControlledCreature())
    {
      if (const CreatureDefinition *def =
              world.GetCreatureDefinition(controlled->GetTypeId()))
      {
        world.ApplyLocomotionDefinitionToCamera(*camera, *def);
      }
    }
  }
}

void UWorldViewBinding::WarmupVisibleListAtCamera(UWorld &world)
{
  const auto camera = GetCurrentCameraView(world);
  if (!camera)
  {
    return;
  }
  const glm::mat4 view = camera->GetViewMatrix();
  const glm::mat4 proj = camera->GetProjection();
  const glm::mat4 vp = proj * view;
  world.MeshService->WarmupVisibleListFromViewProj(vp,
                                                   camera->GetRenderPosition());
}

void UWorldViewBinding::EnsurePlayerOnGround(UWorld &world)
{
  auto user = world.GetCurrentUser();
  if (!user || !world.BlockRegistry)
  {
    return;
  }

  const std::string userName = ResolveUserName(world, user);
  auto camera = GetUserCameraView(world, userName);
  if (!camera)
  {
    return;
  }

  const PlayerCapsule cap =
      camera ? camera->GetPlayerCapsule() : PlayerCapsule::Standing();
  glm::vec3 pos = user->GetPosition();
  // Preserve a clear saved position even without immediate ground support:
  // a removed floor or a save during a jump must settle through normal physics,
  // rather than moving the player onto the highest cave roof or ocean.
  if (world.IsReasonablePlayerPosition(pos))
  {
    const auto collision = world.Collision.QueryKnownBlockCollisionVolume(
        CollisionVolumeFromEye(pos, cap));
    if (!collision.has_value())
    {
      // Streaming has not established clearance yet. Missing data must not
      // authorize either restoration as AIR or a highest-solid relocation.
      return;
    }
    if (!*collision)
    {
      camera->SetPositionFromWorld(pos);
      camera->ResetVerticalPhysics();
      return;
    }
  }
  const glm::ivec3 column = WorldPosToBlock(pos);
  int x = column.x;
  int z = column.z;

  std::optional<int> topY = world.FindHighestSolidY(x, z);
  if (!topY)
  {
    const glm::ivec3 user_ground(FloorDiv(column.x, CHUNK_SIZE), 0,
                                 FloorDiv(column.z, CHUNK_SIZE));
    // A saved player can be restored into a column that is not resident yet
    // (for example, a fresh world whose terrain around the saved position must
    // be generated on demand). Treating that temporary absence as an empty
    // column teleports the player to SpawnPoint before streaming can satisfy
    // the request. Only use the spawn fallback after the user's terrain column
    // is complete and demonstrably has no solid ground.
    if (!world.IsTerrainColumnCompleteFast(user_ground))
    {
      return;
    }

    const glm::ivec3 spawnColumn = WorldPosToBlock(world.SpawnPoint);
    x = spawnColumn.x;
    z = spawnColumn.z;
    topY = world.FindHighestSolidY(x, z);
  }
  if (!topY)
  {
    ApplySpawnToCamera(world);
    if (auto cam = GetUserCameraView(world, userName))
    {
      cam->ResetVerticalPhysics();
    }
    return;
  }

  pos = BlockCenter(glm::ivec3(x, *topY, z));
  pos.y = BlockTopY(*topY) + cap.eyeHeight;
  world.DepenetrateEye(pos, cap, world.GetMovementCollisionSkipId());

  user->SetPosition(pos);
  camera->SetPositionFromWorld(pos);
  camera->ResetVerticalPhysics();
}

void UWorldViewBinding::ResetCurrentCameraVerticalPhysics(UWorld &world)
{
  if (auto camera = GetCurrentCameraView(world))
  {
    camera->ResetVerticalPhysics();
  }
}

size_t UWorldViewBinding::CreateUserCamera(const glm::vec3 &spawnEye)
{
  if (!Provider_)
  {
    return 0;
  }
  return Provider_->CreateUserCameraAt(spawnEye);
}

void UWorldViewBinding::SetActiveCamera(size_t viewId)
{
  if (Provider_)
  {
    Provider_->SetActiveCamera(viewId);
  }
}

PlayerCapsule
UWorldViewBinding::ResolvePlacementCapsule(const UWorld &world) const
{
  if (const auto camera = GetCurrentCameraView(world))
  {
    return camera->GetPlayerCapsule();
  }
  return PlayerCapsule::Standing();
}

bool UWorldViewBinding::TryGetCurrentCameraPose(const UWorld &world,
                                                glm::vec3 &position,
                                                glm::vec3 &front)
{
  const auto camera = world.GetCurrentCameraView();
  if (!camera)
    return false;
  position = camera->GetPosition();
  front = camera->GetFront();
  return true;
}

bool UWorldViewBinding::TryGetCurrentViewRay(const UWorld &world,
                                             glm::vec3 &position,
                                             glm::vec3 &front) const
{
  const auto camera = GetCurrentCameraView(world);
  if (!camera)
  {
    return false;
  }
  return camera->TryGetCenterViewRay(position, front);
}

void UWorldViewBinding::RefreshIntersectionFromCurrentView(UWorld &world)
{
  glm::vec3 position;
  glm::vec3 front;
  if (TryGetCurrentViewRay(world, position, front))
  {
    world.UpdateIntersection(position, front);
  }
}

std::shared_ptr<IUViewCameraProvider> UWorld::GetViewCameraProvider() const
{
  return ViewBinding ? ViewBinding->GetProvider() : nullptr;
}

std::shared_ptr<IUWorldCameraView>
UWorld::GetUserCameraView(const std::string &Name)
{
  return ViewBinding ? ViewBinding->GetUserCameraView(*this, Name) : nullptr;
}

std::shared_ptr<IUWorldCameraView> UWorld::GetCurrentCameraView()
{
  return ViewBinding ? ViewBinding->GetCurrentCameraView(*this) : nullptr;
}

std::shared_ptr<IUWorldCameraView> UWorld::GetCurrentCameraView() const
{
  return ViewBinding ? ViewBinding->GetCurrentCameraView(*this) : nullptr;
}

std::shared_ptr<UViewEngine> UWorld::GetViewEngine() const
{
  return ViewBinding ? ViewBinding->GetEngine() : nullptr;
}

std::shared_ptr<UCamera> UWorld::GetUserCamera(const std::string &Name)
{
  return ViewBinding ? ViewBinding->GetUserCamera(*this, Name) : nullptr;
}

std::shared_ptr<UCamera> UWorld::GetCurrentUserCamera()
{
  return ViewBinding ? ViewBinding->GetCurrentUserCamera(*this) : nullptr;
}

std::shared_ptr<UCamera> UWorld::GetCurrentUserCamera() const
{
  return ViewBinding ? ViewBinding->GetCurrentUserCamera(*this) : nullptr;
}

void UWorld::ApplySpawnToCamera()
{
  if (ViewBinding)
  {
    ViewBinding->ApplySpawnToCamera(*this);
  }
}

void UWorld::ApplyUserToCamera(const std::shared_ptr<UUser> &user)
{
  if (ViewBinding)
  {
    ViewBinding->ApplyUserToCamera(*this, user);
  }
}

void UWorld::WarmupVisibleListAtCamera()
{
  if (ViewBinding)
  {
    ViewBinding->WarmupVisibleListAtCamera(*this);
  }
}

void UWorld::EnsurePlayerOnGround()
{
  if (ViewBinding)
  {
    ViewBinding->EnsurePlayerOnGround(*this);
  }
}

bool UWorld::AddObjectByView()
{
  PlayerAimRay ray;
  if (!GetPlayerAimRay(ray))
  {
    return false;
  }
  return AddObjectByView(ray.Origin, ray.Dir);
}

bool UWorld::DelObjectByView()
{
  PlayerAimRay ray;
  if (!GetPlayerAimRay(ray))
  {
    return false;
  }
  return DelObjectByView(ray.Origin, ray.Dir);
}

bool UWorld::PlaceActiveObjectByView()
{
  PlayerAimRay ray;
  if (!GetPlayerAimRay(ray))
  {
    return false;
  }
  return PlaceActiveObjectByView(ray.Origin, ray.Dir);
}

void UWorld::UpdateIntersection(const glm::vec3 &position,
                                const glm::vec3 &front)
{
  const PlayerCapsule cap = ViewBinding
                                ? ViewBinding->ResolvePlacementCapsule(*this)
                                : PlayerCapsule::Standing();
  PlayerAimRay ray;
  ray.Origin = position;
  ray.Dir = front;
  ray.Eye = position;
  bool isometric = false;
  auto camera = GetCurrentCameraView();
  if (camera)
  {
    ray.Eye = camera->GetPosition();
    isometric = camera->IsIsometricProjection();
    const float len = glm::length(front);
    if (!isometric && len > 1.0e-6f && camera->IsThirdPersonPerspective())
    {
      // F5: skip the stretch of the camera ray behind the player's back. A
      // ray that already starts at the eye (flight-sim bot) is unchanged.
      ray.Dir = front / len;
      ray = InteractionReach::TrimBehindEye(ray);
    }
  }
  const float reach = InteractionReach::BlockReach(GetGameMode(), isometric);
  // One resolve feeds the raw break target (bot, inspector), its in-reach
  // flag (player input, outline) and the placement cell. The old separate
  // 128-block CheckRayIntersection pass is gone: nothing read its result.
  const BlockPlacementResolve resolved = Collision.ResolveBlockPlacement(
      ray.Origin, ray.Dir, cap, reach, ray.Eye);

  HasIntersectionBlock = resolved.break_hit.has_value();
  BreakTargetInReach = resolved.break_in_reach;
  PlaceTargetActive = resolved.place_block_pos.has_value();
  if (resolved.break_hit)
  {
    IntersectionBlockPos = resolved.break_hit->blockPos;
  }
  else
  {
    IntersectionBlockPos = glm::ivec3(0);
  }
  PlaceBlockPos = resolved.place_block_pos.value_or(glm::ivec3(0));

  if (auto user = GetCurrentUser())
  {
    if (camera)
    {
      user->SetPosition(camera->GetPosition());
      user->SetCameraOrientation(camera->GetYaw(), camera->GetPitch());
    }
  }
}

bool UWorld::GetPlayerAimRay(PlayerAimRay &out) const
{
  const auto camera = GetCurrentCameraView();
  if (!camera)
  {
    return false;
  }
  glm::vec3 origin(0.0f);
  glm::vec3 dir(0.0f);
  if (!camera->TryGetCenterViewRay(origin, dir))
  {
    return false;
  }
  const float len = glm::length(dir);
  if (!(len > 1.0e-6f) || !std::isfinite(len))
  {
    return false;
  }
  out.Origin = origin;
  out.Dir = dir / len;
  out.Eye = camera->GetPosition();
  if (!camera->IsIsometricProjection() && camera->IsThirdPersonPerspective())
  {
    out = InteractionReach::TrimBehindEye(out);
  }
  return true;
}

float UWorld::GetPlayerBlockReach() const
{
  const auto camera = GetCurrentCameraView();
  return InteractionReach::BlockReach(
      GetGameMode(), camera && camera->IsIsometricProjection());
}

float UWorld::GetPlayerToolReach() const
{
  const auto camera = GetCurrentCameraView();
  return InteractionReach::ToolReach(GetGameMode(),
                                     camera && camera->IsIsometricProjection());
}

std::optional<BlockRayHit>
UWorld::RaycastAimBlock(const PlayerAimRay &ray, float reach,
                        BlockRaycastTargetMode mode) const
{
  if (!BlockRegistry)
  {
    return std::nullopt;
  }
  const float cast = InteractionReach::AimRayCastDistance(ray, reach);
  if (!(cast > 0.0f))
  {
    return std::nullopt;
  }
  auto hit = RaycastSolidBlocks(BlockWorld, *BlockRegistry, ray.Origin,
                                ray.Dir, cast, mode);
  if (!hit || !InteractionReach::IsAimHitInReach(ray, hit->distance, reach))
  {
    return std::nullopt;
  }
  return hit;
}

bool UWorld::IsHoldingPlaceableBlock() const
{
  const UCreature *controlled = GetControlledCreature();
  if (!controlled)
  {
    return false;
  }
  const InventoryEntryRef *active =
      controlled->GetInventory().GetActiveEntryRef();
  if (!active || active->empty || active->Id.empty() ||
      controlled->CarryHandCount > 0)
  {
    return false;
  }
  if (active->kind == InventoryEntryKind::Block)
  {
    return true;
  }
  if (active->kind != InventoryEntryKind::Item)
  {
    return false;
  }
  const UItemDefinitionStorage *items = GetItemDefinitionStorage();
  const ItemDefinition *def = items ? items->Get(active->Id) : nullptr;
  return def && (def->Use.Action == ItemUseActionKind::PlaceBlock ||
                 !def->Use.PlaceBlockId.empty());
}

glm::vec3 UWorld::GetPlayerAimDirectionFromEye(const PlayerAimRay &ray,
                                               float maxDistance) const
{
  float t = maxDistance;
  if (BlockRegistry)
  {
    if (const auto hit =
            RaycastSolidBlocks(BlockWorld, *BlockRegistry, ray.Origin, ray.Dir,
                               maxDistance, BlockRaycastTargetMode::Pointable))
    {
      t = hit->distance;
    }
  }
  const glm::vec3 toTarget = InteractionReach::PointAlong(ray, t) - ray.Eye;
  const float len = glm::length(toTarget);
  // Target right at the eye: keep the view direction.
  if (!(len > 0.5f))
  {
    return ray.Dir;
  }
  return toTarget / len;
}

std::optional<CreatureId> UWorld::PickAimCreature(const PlayerAimRay &ray,
                                                  float reach) const
{
  const float cast = InteractionReach::AimRayCastDistance(ray, reach);
  if (!(cast > 0.0f))
  {
    return std::nullopt;
  }
  const auto id = PickCreatureByView(ray.Origin, ray.Dir, cast);
  if (!id)
  {
    return std::nullopt;
  }
  const UCreature *creature = GetCreature(*id);
  if (!creature)
  {
    return std::nullopt;
  }
  // Reach is eye -> nearest point of the body, so a large creature can be hit
  // at its near side.
  const CollisionVolume body = creature->GetCollisionVolume();
  const glm::vec3 nearest =
      glm::clamp(ray.Eye, body.center - body.halfExtents,
                 body.center + body.halfExtents);
  if (!InteractionReach::IsPointInReach(ray.Eye, nearest, reach))
  {
    return std::nullopt;
  }
  return id;
}

void UWorld::RunLegacyPhysicsFrame()
{
  if (!BlockWorldReady)
  {
    return;
  }
  if (PhysicsSuspendFrames > 0)
  {
    --PhysicsSuspendFrames;
    return;
  }

  using clock_t = std::chrono::high_resolution_clock;
  auto t_begin = clock_t::now();
  Streaming->ResetFrameTiming();

  auto camera = GetCurrentCameraView();
  UCreature *controlled = GetControlledCreature();
  if (camera &&
      camera->GetPosition().y < BlockWorld.GetVerticalProfile().MinimumEyeY())
  {
    EnsurePlayerOnGround();
    camera->ResetVerticalPhysics();
    return;
  }
  const float prevPlayerY = camera ? camera->GetPosition().y : 0.0f;
  const float dt = camera ? camera->GetDeltaTime() : 0.0f;
  const float creatureDt = std::min(dt, kMaxCreatureStepDt);
  glm::ivec3 feetBlockForReadiness(0);
  bool hasFeetBlockForReadiness = false;
  if (camera && Streaming->HasStreamer() && IsStreamingEnabled())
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
    EnsureCollisionRingReadiness(camera, feetBlockForReadiness);
  }

  const bool streaming_red = IsStreamingPhysicsRed(
      PhysicsTelemetryData.PhaseBudgetOver != 0,
      PhysicsTelemetryData.FocusMissingMesh != 0, GetWallFrameDelta() * 1000.0);
  const CreatureFrameLoad creature_load = CreatureThinkPolicy::LoadFor(
      streaming_red, GetWallFrameDelta() * 1000.0);
  const auto t_player = clock_t::now();

  // Population maintenance runs on the world step even when most NPC brains
  // are deferred for a streaming hitch. The manager is low frequency
  // and independently checks mode, loaded terrain, habitat, and population
  // limits before it can add anything.
  Environment.TickNaturalPopulation(dt);

  // Rider mount (runtime issue 5): resolve what the player stands on
  // before the movement step; the mount is excluded from the rider's
  // collisions for the step and its back acts as the ground plane.
  CreatureId mountId = 0;
  glm::vec3 mountOriginBefore(0.0f);
  if (camera && !camera->GetFreeMove() && controlled && controlled->GetId() != 0)
  {
    const CollisionVolume riderVol = controlled->GetCollisionVolume();
    const glm::vec3 &feetPos = controlled->GetBodyOrigin();
    const CreatureId previousMountId =
        camera->GetLocomotionController().GetMountSupportId();
    std::optional<std::pair<CreatureId, float>> mount = FindMountCreatureUnder(
        feetPos, riderVol.halfExtents, controlled->GetId());
    if (!mount && previousMountId != 0)
    {
      // Sticky mount: a mount that steps down a block (or dips while its
      // feet snap to the ground) leaves the back beyond the normal search
      // band for a frame; keep the rider on it while it still overlaps the
      // rider's footprint and its back is within one block + margin below.
      if (const UCreature *prev = Environment.GetCreature(previousMountId))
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
      mountId = mount->first;
      if (const UCreature *mountCreature = Environment.GetCreature(mountId))
      {
        mountOriginBefore = mountCreature->GetBodyOrigin();
        gMountYawBefore = mountCreature->GetYaw();
      }
      camera->GetLocomotionController().SetMountSupport(mountId, mount->second);
      Collision.SetRiderMountId(mountId);
    }
    else
    {
      camera->GetLocomotionController().ClearMountSupport();
      Collision.SetRiderMountId(0);
    }
  }
  else if (camera)
  {
    camera->GetLocomotionController().ClearMountSupport();
    Collision.SetRiderMountId(0);
  }

  const auto t_cam = clock_t::now();
  bool is_moved = camera && camera->DoMovement(this);
  Collision.SetRiderMountId(0);
  // Input can switch modes during the motor step, after support was read.
  if (mountId != 0 && camera->GetFreeMove())
    mountId = 0;
  PhysicsTelemetryData.CameraDoMovementMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_cam).count();
  if (camera)
  {
    PhysicsTelemetryData.CameraGroundSupportMs =
        camera->GetLastGroundSupportMs();
    PhysicsTelemetryData.CameraLocomotionMs = camera->GetLastLocomotionMs();
    PhysicsTelemetryData.CameraHorizMoveMs = camera->GetLastHorizMoveMs();
    PhysicsTelemetryData.CameraMoveRequestedXz =
        camera->GetLastMoveRequestedXz();
    PhysicsTelemetryData.CameraMoveAppliedXz = camera->GetLastMoveAppliedXz();
    PhysicsTelemetryData.CameraMoveAttemptSubsteps =
        camera->GetLastMoveAttemptSubsteps();
    PhysicsTelemetryData.CameraMoveBlockedSubsteps =
        camera->GetLastMoveBlockedSubsteps();
    PhysicsTelemetryData.CameraMoveBlockedXSubsteps =
        camera->GetLastMoveBlockedXSubsteps();
    PhysicsTelemetryData.CameraMoveBlockedZSubsteps =
        camera->GetLastMoveBlockedZSubsteps();
    PhysicsTelemetryData.CameraFlightGroundContacts =
        camera->GetLastFlightGroundContacts();
    PhysicsTelemetryData.CameraFreeMoveAtStart =
        camera->GetLastFreeMoveAtStart() ? 1 : 0;
  }
  const auto t_sync = clock_t::now();
  UpdateCollisionReadinessGate(camera, feetBlockForReadiness,
                               hasFeetBlockForReadiness);

  if (controlled && camera && SyncControlledBodyFromCamera(controlled, camera))
  {
    is_moved = true;
    if (controlled->IsPlayerCharacter() && camera->GetLandingDamage() > 0.f &&
        GetGameMode() == WorldGameMode::Survival)
    {
      CreatureVitalsSystem::ApplyDamage(*this, *controlled,
                                        camera->GetLandingDamage(),
                                        GetGameMode(), "fall");
    }
  }

  PhysicsTelemetryData.CameraSyncMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_sync)
          .count();
  PhysicsTelemetryData.PlayerLocomotionBlockMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_player)
          .count();

  const auto t_ai = clock_t::now();
  UNavigationPathBudget::SetExpandsPerTick(
      creature_load == CreatureFrameLoad::Hitch
          ? UNavigationPathBudget::kMinSearchExpands
          : (streaming_red ? 100 : 256));

  const auto t_env = clock_t::now();
  // Input-first A1: world AI runs after player locomotion. On a red hitch only
  // a few brains run, under a time limit, so fixed-step input does not wait on
  // environment work and creatures still get decisions (never none).
  if (CreatureSchedulerEnabled || creature_load != CreatureFrameLoad::Hitch)
  {
    UWorldCreatureActivitySink activitySink(*this);
    Environment.TickActivity(*this, activitySink, creatureDt, creature_load);
  }
  PhysicsTelemetryData.EnvironmentTickMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_env).count();

  USurvivalSystems::Instance().Tick(*this, creatureDt);
  UWorldItemSystem::Instance().Tick(*this, creatureDt);

  TickNpcCreatureIntents(creatureDt, creature_load, mountId, mountOriginBefore);
  if (mountId != 0 && camera)
  {
    // Riding counts as movement: user position/intersection follow the
    // camera even when the rider itself is idle.
    is_moved = true;
  }

  // Controlled / possessed player: resolve Influence after agents (input may
  // have set Melee / Dig via PlayerInteractionRouter). Dig Intent is not
  // player-gated in Resolver; session tick uses the world DigSession.
  ResolveControlledCreatureInfluence(dt);

  PhysicsTelemetryData.WorldAiAfterPlayerMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_ai).count();
  PhysicsTelemetryData.CreatureTickMs =
      PhysicsTelemetryData.WorldAiAfterPlayerMs;

  // After player facts sync so sprint/swim fatigue sees this frame's state.
  TickSurvivalSystems(dt);

  const auto t_after_move = std::chrono::high_resolution_clock::now();
  // Era14 TD-ARCH-040: UpdateStreaming / TickMeshEmerge run in
  // TickWorldStreamingPhase (WindowManager, after DoMovement) so phys_ms /
  // MovementStepMs stay locomotion-only.

  if (is_moved && camera)
  {
    if (auto user = GetCurrentUser())
    {
      user->SetPosition(camera->GetPosition());
      user->SetCameraOrientation(camera->GetYaw(), camera->GetPitch());
    }
    if (ViewBinding)
    {
      ViewBinding->RefreshIntersectionFromCurrentView(*this);
    }
  }

  auto t_end = clock_t::now();
  DurationDoMovementMks = static_cast<uint64_t>(
      std::chrono::duration<double, std::micro>(t_end - t_begin).count());
  PhysicsTelemetryData.MovementStepMs =
      std::chrono::duration<double, std::milli>(t_after_move - t_begin).count();
  PhysicsTelemetryData.PhysicsStepMs = PhysicsTelemetryData.MovementStepMs;
  if (camera)
  {
    PhysicsTelemetryData.PhysicsSubsteps = camera->GetLastPhysicsSubsteps();
    PhysicsTelemetryData.PhysicsAccumMs =
        static_cast<double>(camera->GetPhysicsAccumulatorSec()) * 1000.0;
  }
  const double hitch_ms = GetWallFrameDelta() > 0.0
                              ? GetWallFrameDelta() * 1000.0
                              : PhysicsTelemetryData.MovementStepMs;
  SetLastMovementFrameMs(hitch_ms);
  UMovementDiagnosticsRecorder::Update(*this, camera, prevPlayerY);
}

namespace
{
// Frame-local persistence for the streaming collision readiness gate (was
// function-local statics inside RunLegacyPhysicsFrame).
bool gPrevCollisionRingReady = true;
bool gWasCollisionReady = true;
} // namespace

void UWorld::EnsureCollisionRingReadiness(
    const std::shared_ptr<IUWorldCameraView> &camera,
    const glm::ivec3 &feetBlock)
{
  glm::vec3 forward = camera->GetFront();
  forward.y = 0.0f;
  if (gPrevCollisionRingReady || (PhysicsTickCounter % 2) == 0)
  {
    const auto t_ec = std::chrono::high_resolution_clock::now();
    Streaming->EnsureCollisionChunks(feetBlock, forward);
    PhysicsTelemetryData.EnsureCollisionMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - t_ec)
            .count();
  }
}

void UWorld::UpdateCollisionReadinessGate(
    const std::shared_ptr<IUWorldCameraView> &camera,
    const glm::ivec3 &feetBlock, bool hasFeetBlock)
{
  const bool collision_ready = !hasFeetBlock ||
                               (camera && camera->GetFreeMove()) ||
                               IsCollisionReadyAtFeet(feetBlock);
  if (!collision_ready && camera)
  {
    PhysicsTelemetryData.CollisionReadyWaitMs +=
        static_cast<double>(camera->GetDeltaTime()) * 1000.0;
  }
  if (collision_ready != gWasCollisionReady)
  {
    ++PhysicsTelemetryData.CollisionReadyTransitions;
    gWasCollisionReady = collision_ready;
  }
  gPrevCollisionRingReady = collision_ready;
  if (camera && hasFeetBlock &&
      (!collision_ready || PhysicsTelemetryData.UnderfeetHasMesh == 0))
  {
    camera->SuspendFallThroughUnloadedChunks();
  }
  if (Streaming && Streaming->GetStreamer() && hasFeetBlock)
  {
    const glm::ivec3 feet_chunk = UChunkManager::WorldToChunk(feetBlock);
    Streaming->GetStreamer()->SetCollisionUrgentRing(
        feet_chunk, PhysicsBudgetConfig.CollisionSafetyRadiusChunks,
        !collision_ready);
  }
}

bool UWorld::SyncControlledBodyFromCamera(
    UCreature *controlled, const std::shared_ptr<IUWorldCameraView> &camera)
{
  // Camera locomotion is the source of truth for the controlled player;
  // sync body origin / facts from the camera controller (not UpdateControlled).
  const glm::vec3 eye = camera->GetPosition();
  float feetY = FeetYFromEye(eye, controlled->GetTypeId() == "human"
                                      ? camera->GetPlayerCapsule().eyeHeight
                                      : controlled->GetEyeOffset().y);
  // Standing on a creature: the feet are anchored to its back, not to the
  // block column below - snapping to terrain here pulled the body (and the
  // mount detection that reads it) down into the mount every other frame.
  if (!camera->GetFreeMove() && camera->HasAnchoredFeet() &&
      camera->GetLocomotionController().GetMountSupportId() == 0)
  {
    const int gx = WorldCoordToBlockIndex(eye.x);
    const int gz = WorldCoordToBlockIndex(eye.z);
    if (const std::optional<float> gy = QueryGroundFeetYUnder(gx, gz, feetY))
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
  const WorldCameraOrientation view_orient =
      camera->ResolveWorldViewOrientation();
  controlled->SetOrientation(view_orient.YawDeg, view_orient.PitchDeg);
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
      camState == LocomotionState::Crouch)
  {
    horizontalSpeed = camLoc.ResolveHorizontalSpeed(moveInput);
  }
  else if (camState == LocomotionState::Fly ||
           camState == LocomotionState::Glide ||
           camState == LocomotionState::Hover)
  {
    horizontalSpeed = camLoc.ResolveHorizontalSpeed(moveInput);
  }
  // P3: soft streaming integrity clamp (same scale as Camera::ProcessKeyboard).
  {
    const float clamp = GetPhysicsTelemetry().StreamSpeedClampScale;
    if (clamp > 0.0f && clamp < 1.0f)
    {
      horizontalSpeed *= clamp;
    }
  }
  controlled->RebuildLocomotionFactsFromController(
      camLoc, controlled->GetLocomotion().GetCapabilities(),
      static_cast<float>(camera->GetDeltaTime()), horizontalSpeed, this);
  if (controlled->GetTypeId() == "human")
  {
    const float dt = static_cast<float>(camera->GetDeltaTime());
    const glm::vec3 delta = controlled->GetBodyOrigin() - previousBody;
    // Movement is fixed-step. Dividing by render time made 144 FPS alternate
    // zero and oversized speeds, flickering Run/Idle on frames without a step.
    const float simulatedDt = camera->GetLastPhysicsSubsteps() / 60.f;
    glm::vec3 velocity = UHumanMotionController::MeasureVelocity(
        delta, simulatedDt, previousVelocity);
    if (!camera->GetFreeMove() && !camLoc.IsSwimming())
    {
      if (camLoc.IsOnGround() ||
          std::abs(velocity.y - camLoc.GetVerticalVelocity()) > 2.f)
        velocity.y = 0.f;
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
        velocity, camLoc.IsSwimming() && !camera->GetFreeMove(), this, dt);
  }
  if (!camera->GetFreeMove())
    EmitCreatureMotionAudio(*this, *controlled,
                            static_cast<float>(camera->GetDeltaTime()));
  return true;
}

void UWorld::TickNpcCreatureIntents(float dt, CreatureFrameLoad load,
                                    CreatureId mountId,
                                    const glm::vec3 &mountOriginBefore)
{
  RecordCreatureTickTrace(*this, load != CreatureFrameLoad::Hitch);
  using clock_t = std::chrono::high_resolution_clock;
  int creatures_total = 0;
  int bodies_moved = 0;
  int bodies_deferred = 0;
  const auto viewer = GetCurrentCameraView();
  const auto t_npc = clock_t::now();
  // Riding carry (runtime issue 5): the player standing on the mount moves
  // with it this frame - on every tick path (hitch frames included).
  const auto carryRider = [&](UCreature &creature)
  {
    if (mountId == 0 || creature.GetId() != mountId)
    {
      return;
    }
    if (auto riderCamera = GetCurrentCameraView())
    {
      if (UCreature *rider = GetControlledCreature())
      {
        const glm::vec3 carry = creature.GetBodyOrigin() - mountOriginBefore;
        // Turn with the mount (optional): orbit the rider around the mount
        // and rotate the view by the same angle.
        const float yawDelta =
            RiderYawCarryEnabled
                ? WrapYawDeltaDeg(creature.GetYaw() - gMountYawBefore)
                : 0.0f;
        // Swept like the player's own move, the mount excluded: under an
        // overhang the rider is scraped off rather than carried into blocks.
        Collision.SetRiderMountId(mountId);
        const PlayerCapsule cap = riderCamera->GetPlayerCapsule();
        const CreatureId skipId = rider->GetId();
        const RiderCarryResult carried = CarryRiderThroughCollision(
            riderCamera->GetPosition(), rider->GetBodyOrigin(), carry,
            creature.GetBodyOrigin(), yawDelta,
            [&](const glm::vec3 &eye, const glm::vec3 &delta)
            { return ResolveMovement(eye, delta, cap, skipId); });
        Collision.SetRiderMountId(0);
        riderCamera->SetPositionRiderCarry(carried.eye);
        rider->SetBodyOrigin(carried.body);
        if (std::abs(yawDelta) > 1e-3f)
        {
          riderCamera->SetOrientation(riderCamera->GetYaw() +
                                          CameraYawDeltaForMountYaw(yawDelta),
                                      riderCamera->GetPitch());
        }
      }
    }
  };
  ForEachCreature(
      [&](UCreature &creature)
      {
        ++creatures_total;
        if (creature.ExternalMotion)
        {
          creature.ClearIntent();
          return;
        }
        creature.AdvanceInfluenceCooldown(dt);
        creature.TickHitFlash(dt);
        creature.TickHealthBar(dt);
        if (Environment.GetControlledCreatureId() != 0 &&
            creature.GetId() == Environment.GetControlledCreatureId())
        {
          return;
        }
        if (creature.IsPossessed())
        {
          return;
        }
        // A creature whose terrain chunk is not loaded (streaming moved on,
        // chunk not ready yet) has no ground: simulating it makes it fall
        // through the void forever. Freeze it until the chunk returns, and
        // present it standing (it kept its last walk/fly facts and walked in
        // place). A completed column's omitted sky slices are known air,
        // using the same resident/disk/pending-save policy as opaque raycasts;
        // do not freeze a swimmer whose body centre just crosses the surface.
        CreatureQaWorldMotionTerrain qaTerrain;
        {
          const CollisionVolume vol = creature.GetCollisionVolume();
          const UChunkManager &chunkManager = GetBlockWorld().GetChunkManager();
          const auto centerChunk =
              UChunkManager::WorldToChunk(WorldPosToBlock(vol.center));
          const auto belowChunk = UChunkManager::WorldToChunk(WorldPosToBlock(
              vol.center - glm::vec3(0.f, vol.halfExtents.y + .5f, 0.f)));
          qaTerrain.centerResident = chunkManager.HasChunk(centerChunk);
          qaTerrain.belowResident = chunkManager.HasChunk(belowChunk);
          const int minCy =
              FloorDiv(GetProceduralSettings().MinHeight, CHUNK_SIZE);
          qaTerrain.centerKnownAir = !qaTerrain.centerResident &&
                                     centerChunk.y >= minCy &&
                                     IsKnownAirTerrainSlice(*this, centerChunk);
          qaTerrain.belowKnownAir = !qaTerrain.belowResident &&
                                    belowChunk.y >= minCy &&
                                    IsKnownAirTerrainSlice(*this, belowChunk);
          if (!(qaTerrain.centerResident || qaTerrain.centerKnownAir) ||
              !(qaTerrain.belowResident || qaTerrain.belowKnownAir))
          {
            creature.SettleFrozenLocomotion();
            if (CreatureQaWorldMotionEnabled())
              RecordCreatureQaWorldMotion(creature, false, qaTerrain, true);
            return;
          }
        }
        // Bodies are never frozen by a slow frame (Minecraft parity - entity
        // simulation is not gated on frame time), but one the player cannot
        // see may take the same time in fewer, longer steps.
        const float stepDt =
            std::min(creature.TakeStepTime(dt), kMaxCreatureStepDt);
        if (viewer && CreatureSchedulerEnabled && !CreatureQaWorldMotionEnabled())
        {
          const glm::vec3 eye = viewer->GetPosition();
          const glm::vec3 body = creature.GetBodyOrigin();
          if (CreatureBodyStepPolicy::MayDefer(
                  glm::distance(eye, body),
                  NaturalSpawnRules::IsInViewCone(eye, viewer->GetFront(),
                                                  body),
                  creature.GetId() == mountId) &&
              CreatureBodyStepPolicy::ShouldWait(stepDt, dt))
          {
            creature.DeferStepTime(stepDt);
            ++bodies_deferred;
            return;
          }
        }
        ++bodies_moved;
        PrepareCreatureQaWorldMotion(creature, stepDt);
        const CreatureIntent &intent = creature.GetIntent();
        if (intent.Influence.Channel == InfluenceChannel::Melee &&
            intent.Influence.TargetId != 0)
        {
          CreatureCombat::TryMeleeStrike(*this, creature, GetGameMode());
          // One order, one strike: the order used to be replaced by the next
          // brain tick a frame or two later, but a brain that waits its turn
          // would repeat it at the bare-hand rate instead of the species'.
          CreatureIntent struck = creature.GetIntent();
          struck.Influence = InfluenceIntent{};
          creature.SetIntent(struck);
        }
        creature.ExecuteIntent(*this, stepDt);
        EmitCreatureMotionAudio(*this, creature, stepDt);
        if (CreatureQaWorldMotionEnabled())
          RecordCreatureQaWorldMotion(
              creature,
              CheckBlockCollisionVolume(creature.GetCollisionVolume()),
              qaTerrain);
        // Keep the spatial index live as bodies move (audit S7): per-move
        // upserts replace the full per-activity-tick rebuild; Upsert no-ops
        // when position and extents are unchanged.
        Environment.UpdateCreatureInSpatialIndex(creature);
        carryRider(creature);
      });
  PhysicsTelemetryData.NpcIntentExecuteMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_npc).count();
  PhysicsTelemetryData.CreaturesTotal = creatures_total;
  PhysicsTelemetryData.CreaturesAiTicked = bodies_moved;
  PhysicsTelemetryData.WorldCreaturesSkipped = bodies_deferred;
  PhysicsTelemetryData.CreaturesAiBudget =
      Environment.GetLastActivityAgentsTicked();
  PhysicsTelemetryData.CreaturesAiDeferred =
      Environment.GetLastActivityAgentsDeferred();
}

void UWorld::ResolveControlledCreatureInfluence(float dt)
{
  using clock_t = std::chrono::high_resolution_clock;
  const auto t_infl = clock_t::now();
  if (Environment.GetControlledCreatureId() != 0)
  {
    if (UCreature *controlled_creature =
            GetCreature(Environment.GetControlledCreatureId()))
    {
      const CreatureIntent &intent = controlled_creature->GetIntent();
      if (intent.Influence.Channel == InfluenceChannel::Dig)
      {
        InfluencePrediction pred = InfluenceResolver::Resolve(
            *this, *controlled_creature, GetGameMode(), nullptr);
        InfluenceApplier::Apply(*this, pred, GetGameMode(), dt);
        if (!HasBreakSession())
        {
          CreatureIntent cleared = controlled_creature->GetIntent();
          cleared.Influence = InfluenceIntent{};
          controlled_creature->SetIntent(cleared);
        }
      }
      else if (intent.Influence.Channel == InfluenceChannel::Melee &&
               intent.Influence.TargetId != 0)
      {
        CreatureCombat::TryMeleeStrike(*this, *controlled_creature,
                                       GetGameMode());
        // One-shot: clear Melee Intent after resolve attempt so hold-LMB dig
        // does not spam; cooldown still gates actual hits.
        CreatureIntent cleared = intent;
        cleared.Influence = InfluenceIntent{};
        controlled_creature->SetIntent(cleared);
      }
      else if (intent.Influence.Channel == InfluenceChannel::Ranged &&
               intent.Influence.TargetId != 0)
      {
        CreatureCombat::TryRangedStrike(*this, *controlled_creature,
                                        GetGameMode());
        CreatureIntent cleared = intent;
        cleared.Influence = InfluenceIntent{};
        controlled_creature->SetIntent(cleared);
      }
      else if (intent.Influence.Channel == InfluenceChannel::Use)
      {
        InfluencePrediction pred = InfluenceResolver::Resolve(
            *this, *controlled_creature, GetGameMode(), nullptr);
        InfluenceApplier::Apply(*this, pred, GetGameMode(), dt);
        CreatureIntent cleared = intent;
        cleared.Influence = InfluenceIntent{};
        controlled_creature->SetIntent(cleared);
      }
    }
  }
  PhysicsTelemetryData.ControlledInfluenceMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_infl)
          .count();
}

void UWorld::TickSurvivalSystems(float dt)
{
  using clock_t = std::chrono::high_resolution_clock;
  const auto t_vitals = clock_t::now();
  CreatureVitalsSystem::Tick(*this, GetGameMode(), GetDifficulty(), dt);
  PhysicsTelemetryData.VitalsTickMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_vitals)
          .count();
  if (CreatureHabitatSurvivalEnabled)
  {
    CreatureExposureSystem::Tick(*this, dt);
  }
  if (CreatureEcologyEnabled)
  {
    GetCreatureEcology().Tick(*this, dt);
  }
  if (IsCreatureBondsEnabled())
  {
    GetCreatureBonds().Tick(*this, dt);
  }
  const auto t_status = clock_t::now();
  StatusEffectSystem::Tick(*this, GetGameMode(), dt);
  PhysicsTelemetryData.StatusEffectsTickMs =
      std::chrono::duration<double, std::milli>(clock_t::now() - t_status)
          .count();
}

void UWorld::TickWorldStreamingPhase(WorldEarlyFluidMedium fluidMedium)
{
  if (!BlockWorldReady)
  {
    return;
  }
  if (!GetCurrentCameraView())
  {
    return;
  }

  AdvanceStreamingFrameEpoch();
  UJobStageTrace::SetStreamingFrameEpoch(StreamingFrameEpoch);
  Streaming->ResetFrameTiming();

  PhysicsTelemetryData.StreamMs = 0.0;
  PhysicsTelemetryData.StreamerUpdateMs = 0.0;
  PhysicsTelemetryData.StreamerUnloadMs = 0.0;
  PhysicsTelemetryData.StreamerKeepShellMs = 0.0;
  PhysicsTelemetryData.StreamerPrefetchAheadMs = 0.0;
  PhysicsTelemetryData.UpdateStreamingMs = 0.0;
  PhysicsTelemetryData.AsyncChunkSystemsMs = 0.0;
  PhysicsTelemetryData.AsyncChunkPreSchedulerMs = 0.0;
  PhysicsTelemetryData.AsyncChunkSchedulerTickMs = 0.0;
  PhysicsTelemetryData.AsyncChunkPostSchedulerMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoDrainMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoTickWallMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoUnattributedMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLightFlagsResultDrainMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoQueueSnapshotMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoDiscardCancelledMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoResultSelectionMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoResultSelectionMutexWaitMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoResultSelectionMutexHeldMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoResultProcessingMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoWorldApplyMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoColumnFinalizeMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoResultRequeueMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoResultRequeueMutexWaitMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoResultRequeueMutexHeldMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLoadResultPushMutexWaitMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLoadResultPushMutexHeldMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLoadResultPushMutexWaitMaxMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLoadResultPushMutexHeldMaxMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoSaveDrainMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLightFlagsSaveMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLightFlagsSnapshotMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLightFlagsEnqueueMs = 0.0;
  PhysicsTelemetryData.AsyncChunkIoLoadResultPushN = 0;
  PhysicsTelemetryData.AsyncChunkIoCancelledDiscardN = 0;
  PhysicsTelemetryData.AsyncChunkIoReadyLoadsBeforeN = 0;
  PhysicsTelemetryData.AsyncChunkIoSelectedLoadsN = 0;
  PhysicsTelemetryData.AsyncChunkIoProcessedLoadsN = 0;
  PhysicsTelemetryData.AsyncChunkIoRequeuedLoadsN = 0;
  PhysicsTelemetryData.AsyncChunkIoAppliedSlicesN = 0;
  PhysicsTelemetryData.AsyncChunkIoSavesProcessedN = 0;
  PhysicsTelemetryData.AsyncChunkIoLoadPendingJobsN = 0;
  PhysicsTelemetryData.AsyncChunkIoLoadActiveJobsN = 0;
  PhysicsTelemetryData.AsyncChunkIoLoadWorkersN = 0;
  PhysicsTelemetryData.AsyncChunkIoBackgroundPendingJobsN = 0;
  PhysicsTelemetryData.AsyncChunkIoBackgroundActiveJobsN = 0;
  PhysicsTelemetryData.AsyncChunkIoBackgroundWorkersN = 0;
  PhysicsTelemetryData.AsyncChunkIoLoadResultQueueDepthN = 0;
  PhysicsTelemetryData.AsyncChunkIoSaveResultQueueDepthN = 0;
  PhysicsTelemetryData.AsyncChunkIoApplyTimeBudgetHit = 0;
  PhysicsTelemetryData.AsyncIoMs = 0.0;
  PhysicsTelemetryData.RelightDrainMsPrev = PhysicsTelemetryData.RelightDrainMs;
  PhysicsTelemetryData.RelightApplyMsPrev = PhysicsTelemetryData.RelightApplyMs;
  PhysicsTelemetryData.RelightApplyLightMsPrev =
      PhysicsTelemetryData.RelightApplyLightMs;
  PhysicsTelemetryData.RelightApplyInstallMsPrev =
      PhysicsTelemetryData.RelightApplyInstallMs;
  PhysicsTelemetryData.RelightApplyNPrev = PhysicsTelemetryData.RelightApplyN;
  PhysicsTelemetryData.ApplyBindingPrev = PhysicsTelemetryData.ApplyBinding;
  PhysicsTelemetryData.RelightFifoDropNPrev =
      PhysicsTelemetryData.RelightFifoDropN;
  PhysicsTelemetryData.RelightFifoPinDropNPrev =
      PhysicsTelemetryData.RelightFifoPinDropN;
  PhysicsTelemetryData.RelightDrainMs = 0.0;
  PhysicsTelemetryData.RelightCaptureMs = 0.0;
  PhysicsTelemetryData.RelightCaptureLockWaitMs = 0.0;
  PhysicsTelemetryData.RelightSnapshotCopyMs = 0.0;
  PhysicsTelemetryData.RelightDependencyStampMs = 0.0;
  PhysicsTelemetryData.RelightSubmitSetupMs = 0.0;
  PhysicsTelemetryData.RelightQueueSubmitMs = 0.0;
  PhysicsTelemetryData.RelightApplyMs = 0.0;
  PhysicsTelemetryData.RelightApplyPolicyMs = 0.0;
  PhysicsTelemetryData.RelightApplyValidationMs = 0.0;
  PhysicsTelemetryData.RelightApplyLightMs = 0.0;
  PhysicsTelemetryData.RelightApplyInstallMs = 0.0;
  PhysicsTelemetryData.RelightDrainCompletedMs = 0.0;
  PhysicsTelemetryData.RelightMergeLightMs = 0.0;
  PhysicsTelemetryData.RelightLightChunksN = 0;
  PhysicsTelemetryData.RelightLightSkipN = 0;
  PhysicsTelemetryData.RepairReticketDeferredN = 0;
  PhysicsTelemetryData.ApplyBinding = 0;
  PhysicsTelemetryData.RelightCaptureColHoriz = -1;
  PhysicsTelemetryData.RelightCaptureFinalize = 0;
  PhysicsTelemetryData.RelightCaptureBandCySpan = 0;
  PhysicsTelemetryData.RelightCaptureFullN = 0;
  PhysicsTelemetryData.RelightCaptureNeighborLightN = 0;
  PhysicsTelemetryData.RelightApplyN = 0;
  PhysicsTelemetryData.RelightApplyPartialN = 0;
  PhysicsTelemetryData.RelightApplyFinalN = 0;
  PhysicsTelemetryData.MarkRelitSkipAlreadyDirtyN = 0;
  PhysicsTelemetryData.MarkRelitSkipAlreadyRaaN = 0;
  PhysicsTelemetryData.MarkRelitPreferKickN = 0;
  PhysicsTelemetryData.MarkRelitSkipInflightN = 0;
  PhysicsTelemetryData.MarkRelitSkipEnterLitQuiesceN = 0;
  PhysicsTelemetryData.MarkRelitScheduleN = 0;
  PhysicsTelemetryData.MarkRelitH2AttemptN = 0;
  PhysicsTelemetryData.MarkRelitH2FireN = 0;
  PhysicsTelemetryData.MarkRelitH2FailNoTicketN = 0;
  PhysicsTelemetryData.MarkRelitH2FailProgressN = 0;
  PhysicsTelemetryData.MarkRelitHitStalledN = 0;
  PhysicsTelemetryData.MarkRelitForceStaleN = 0;
  PhysicsTelemetryData.StalledSampleN = 0;
  PhysicsTelemetryData.StalledSampleHasTicketN = 0;
  PhysicsTelemetryData.StalledSamplePendingLightN = 0;
  PhysicsTelemetryData.MarkRelitEnqueueFirstMeshN = 0;
  PhysicsTelemetryData.FmDirtyEnqueueN = 0;
  PhysicsTelemetryData.FmDirtyEnqueueFromMarkRelitN = 0;
  PhysicsTelemetryData.FmDirtyEnqueueFromColumnFlowN = 0;
  PhysicsTelemetryData.AdmitCandidatesN = 0;
  PhysicsTelemetryData.AdmitMarkedN = 0;
  PhysicsTelemetryData.MeshPendingCaptureN = 0;
  PhysicsTelemetryData.MeshScheduleRetryAfterCaptureN = 0;
  PhysicsTelemetryData.MeshWorkerInflightN = 0;
  PhysicsTelemetryData.MeshPendingCaptureReadyN = 0;
  PhysicsTelemetryData.MeshPendingCaptureStaleN = 0;
  PhysicsTelemetryData.MeshPendingCaptureMaxAge = 0;
  PhysicsTelemetryData.MeshDegradedCaptureN = 0;
  PhysicsTelemetryData.FmDirtyDrainN = 0;
  PhysicsTelemetryData.AdmissionCarveOut = 0;
  PhysicsTelemetryData.SoftDeferCaptureRetargetBlockedN = 0;
  PhysicsTelemetryData.TicketedVbConsumeN = 0;
  PhysicsTelemetryData.SeedAtCommitN = 0;
  PhysicsTelemetryData.MarkRelitInvokedN = 0;
  PhysicsTelemetryData.MarkMissingPrimaryN = 0;
  PhysicsTelemetryData.MarkRelitPathPrimaryConsumeN = 0;
  PhysicsTelemetryData.StaleProbeCallsN = 0;
  PhysicsTelemetryData.MarkRelitTotalMs = 0.0;
  PhysicsTelemetryData.MarkRelitSetupMs = 0.0;
  PhysicsTelemetryData.MarkRelitPrimaryColumnMs = 0.0;
  PhysicsTelemetryData.MarkRelitSnapshotMs = 0.0;
  PhysicsTelemetryData.MarkRelitPlanMs = 0.0;
  PhysicsTelemetryData.MarkRelitExecMs = 0.0;
  PhysicsTelemetryData.MarkRelitMarkDirtyMs = 0.0;
  PhysicsTelemetryData.MarkRelitBandMs = 0.0;
  PhysicsTelemetryData.MarkRelitFlowQueryMs = 0.0;
  PhysicsTelemetryData.MarkRelitNeighborSeamMs = 0.0;
  PhysicsTelemetryData.MarkRelitPrefetchMs = 0.0;
  PhysicsTelemetryData.MarkRelitOrphanGroundMs = 0.0;
  PhysicsTelemetryData.MarkRelitEmptyRelitMs = 0.0;
  PhysicsTelemetryData.MarkRelitBandsN = 0;
  PhysicsTelemetryData.MarkRelitSuppressEnterSettledN = 0;
  PhysicsTelemetryData.StickyInsertStaleAfterApplyN = 0;
  PhysicsTelemetryData.StickyInsertSeamN = 0;
  PhysicsTelemetryData.StickyInsertOtherN = 0;
  PhysicsTelemetryData.StickyEraseDrawableN = 0;
  PhysicsTelemetryData.StickyErasePendingClearN = 0;
  PhysicsTelemetryData.StickyErasePrunedFarN = 0;
  PhysicsTelemetryData.StickyEraseRemeshCommitN = 0;
  PhysicsTelemetryData.StickyEraseOtherN = 0;
  PhysicsTelemetryData.SoftDeferHeldAgeMax = 0;
  PhysicsTelemetryData.MeshEmergeMs = 0.0;
  PhysicsTelemetryData.MeshEmergeCoordinatorMs = 0.0;
  PhysicsTelemetryData.MeshEmergePostTelemetryMs = 0.0;
  PhysicsTelemetryData.MeshEmergePostStageSampleMs = 0.0;
  PhysicsTelemetryData.MeshEmergePostGpuCountsMs = 0.0;
  PhysicsTelemetryData.MeshEmergePostMeshSnapshotMs = 0.0;
  PhysicsTelemetryData.MeshEmergePostCaptureStoreMs = 0.0;
  PhysicsTelemetryData.MeshEmergePostTailSnapshotMs = 0.0;
  PhysicsTelemetryData.MeshEmergePostUnattributedMs = 0.0;
  PhysicsTelemetryData.MeshEmergePlayerRelightBurstMs = 0.0;
  PhysicsTelemetryData.ColumnEmergeStageSampleMs = 0.0;
  PhysicsTelemetryData.ColumnEmergeFocusJobsMs = 0.0;
  PhysicsTelemetryData.ColumnEmergeShadowCensusMs = 0.0;
  PhysicsTelemetryData.ColumnEmergeDemandBreakdownMs = 0.0;
  PhysicsTelemetryData.ColumnEmergeDemandStopMs = 0.0;
  PhysicsTelemetryData.ChunkDemandMaintenanceMs = 0.0;
  PhysicsTelemetryData.ColumnEmergeStageSampleCount = 0;
  PhysicsTelemetryData.MeshEmergePrepMs = 0.0;
  PhysicsTelemetryData.MeshEmergePrepMissingMs = 0.0;
  PhysicsTelemetryData.MeshEmergePrepUnfinishedMs = 0.0;
  PhysicsTelemetryData.MeshEmergePrepStickyMs = 0.0;
  PhysicsTelemetryData.MeshEmergePrepDropDirtyMs = 0.0;
  PhysicsTelemetryData.MeshEmergePrepOtherMs = 0.0;
  PhysicsTelemetryData.PrepSyncFocusRingMs = 0.0;
  PhysicsTelemetryData.PrepRecoverMs = 0.0;
  PhysicsTelemetryData.PrepAdmissionMs = 0.0;
  PhysicsTelemetryData.PrepScheduleClampMs = 0.0;
  PhysicsTelemetryData.PrepSoftdeferPolicyMs = 0.0;
  PhysicsTelemetryData.PrepIsolatedMissMs = 0.0;
  PhysicsTelemetryData.PrepColumnFlowDrainMs = 0.0;
  PhysicsTelemetryData.PrepRefreshPressureMs = 0.0;
  PhysicsTelemetryData.PrepRefreshMissMs = 0.0;
  PhysicsTelemetryData.PrepRefreshPendingMs = 0.0;
  PhysicsTelemetryData.PrepRefreshStickyMs = 0.0;
  PhysicsTelemetryData.PrepRefreshUnfinishedMs = 0.0;
  PhysicsTelemetryData.PrepRefreshVbMs = 0.0;
  PhysicsTelemetryData.PrepRefreshDarkfaceMs = 0.0;
  PhysicsTelemetryData.PrepRefreshFacingMs = 0.0;
  PhysicsTelemetryData.PrepRefreshUnderfeetMs = 0.0;
  PhysicsTelemetryData.PrepRefreshDirtyMs = 0.0;
  PhysicsTelemetryData.PrepRefreshPressureEvalMs = 0.0;
  PhysicsTelemetryData.PrepRefreshUnderfeetProbeMs = 0.0;
  PhysicsTelemetryData.PrepRefreshRingResyncMs = 0.0;
  PhysicsTelemetryData.PrepRefreshVbRawMs = 0.0;
  PhysicsTelemetryData.PrepRefreshGapMs = 0.0;
  PhysicsTelemetryData.PrepRefreshSelfMs = 0.0;
  PhysicsTelemetryData.MeshEmergePrepSelfMs = 0.0;
  PhysicsTelemetryData.SceneFilterReadyMs = 0.0;
  PhysicsTelemetryData.SceneOpaqueDrawMs = 0.0;
  PhysicsTelemetryData.SceneOpaqueRefreshMs = 0.0;
  PhysicsTelemetryData.SceneOpaqueCullMs = 0.0;
  PhysicsTelemetryData.OpaqueCullSkippedN = 0;
  PhysicsTelemetryData.GpuCompactFailOpenN = 0;
  PhysicsTelemetryData.SceneOpaqueGpuDrawMs = 0.0;
  PhysicsTelemetryData.SceneOpaquePackedMs = 0.0;
  PhysicsTelemetryData.SceneOpaqueCrossMs = 0.0;
  PhysicsTelemetryData.SceneDepthCaptureMs = 0.0;
  PhysicsTelemetryData.SceneTransparentMs = 0.0;
  PhysicsTelemetryData.TransparentSortRevChanged = 0;
  PhysicsTelemetryData.PassPackedWithoutMdiResidentN = 0;
  PhysicsTelemetryData.PassDualBackendSameCoordN = 0;
  PhysicsTelemetryData.TransparentUploadFullN = 0;
  PhysicsTelemetryData.TransparentCmdReorderN = 0;
  PhysicsTelemetryData.TransparentOrderOnlyFailReason = 0;
  PhysicsTelemetryData.TransparentBatchN = 0;
  PhysicsTelemetryData.SceneOverlaysMs = 0.0;
  PhysicsTelemetryData.SceneSelfMs = 0.0;
  PhysicsTelemetryData.PrepRefreshHasMissingMs = 0.0;
  PhysicsTelemetryData.PrepRefreshCameraCompleteMs = 0.0;
  PhysicsTelemetryData.PrepRefreshBodyMs = 0.0;
  PhysicsTelemetryData.PrepRefreshSetupMs = 0.0;
  PhysicsTelemetryData.PrepRefreshSetupFocusMs = 0.0;
  PhysicsTelemetryData.PrepRefreshSetupRingMs = 0.0;
  PhysicsTelemetryData.PrepRefreshSetupCaptureMs = 0.0;
  PhysicsTelemetryData.PrepRefreshSetupProbeMs = 0.0;
  PhysicsTelemetryData.PrepRefreshInputFillMs = 0.0;
  PhysicsTelemetryData.PrepRefreshDietFlagsMs = 0.0;
  PhysicsTelemetryData.PrepWarmupMs = 0.0;
  PhysicsTelemetryData.PrepSoftdeferPreMs = 0.0;
  PhysicsTelemetryData.PrepDirtyThrashMs = 0.0;
  PhysicsTelemetryData.PrepSchedulePolicyMs = 0.0;
  PhysicsTelemetryData.PrepSpawnRingQueryMs = 0.0;
  PhysicsTelemetryData.PrepDropRemeshMs = 0.0;
  PhysicsTelemetryData.PrepCancelAsyncMs = 0.0;
  PhysicsTelemetryData.PrepPostAdmitDrainMs = 0.0;
  PhysicsTelemetryData.PrepHoleForceMs = 0.0;
  PhysicsTelemetryData.PrepSchedOtherMs = 0.0;
  PhysicsTelemetryData.PrepRefreshDeadlineHit = 0;
  PhysicsTelemetryData.PrepDeadlineHit = 0;
  PhysicsTelemetryData.PrepFindNearestN = 0;
  PhysicsTelemetryData.PrepDrainIdleN = 0;
  PhysicsTelemetryData.PrepDropRemeshN = 0;
  PhysicsTelemetryData.PrepCancelAsyncN = 0;
  PhysicsTelemetryData.PrepHeavyWalkN = 0;
  PhysicsTelemetryData.FocusDirtyReconcileDelta = 0;
  PhysicsTelemetryData.RimWitnessLatched = 0;
  PhysicsTelemetryData.RimHolePressure = 0;
  PhysicsTelemetryData.RimPerfDiet = 0;
  PhysicsTelemetryData.MissWitnessRetargetN = 0;
  PhysicsTelemetryData.StopVbDrainFrames = 0;
  PhysicsTelemetryData.StopVbBudgetActive = 0;
  PhysicsTelemetryData.StopVbStuckFrames = 0;
  PhysicsTelemetryData.MissWitnessAgeFramesReport = 0;
  PhysicsTelemetryData.MissStuckRunFrames = 0;
  PhysicsTelemetryData.MissWitnessRemeshN = 0;
  PhysicsTelemetryData.MissCompletionStuckFrames = 0;
  PhysicsTelemetryData.MissSlaKickN = 0;
  PhysicsTelemetryData.RelightApplyToMarkRelitN = 0;
  PhysicsTelemetryData.MarkRelitToFmDirtyN = 0;
  PhysicsTelemetryData.FmDirtyToGpuFinishN = 0;
  PhysicsTelemetryData.FmDirtyGpuWatchN = 0;
  PhysicsTelemetryData.FmDirtyGpuWatchMaxAge = 0;
  PhysicsTelemetryData.FmDirtyGpuWatchTimeoutDelta = 0;
  PhysicsTelemetryData.GpuFinishWatchRimN = 0;
  // I18 hotfix.2: IngressDebt* latched by ChunkEmergeCoordinator — do not zero
  // here.
  PhysicsTelemetryData.PostRelightApplyMeshDrainFloor = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipOutsideFocusFmN = 0;
  PhysicsTelemetryData.FmConsumerStarvedActive = 0;
  PhysicsTelemetryData.PrepPendingLightMs = 0.0;
  PhysicsTelemetryData.PrepBlackStickyMs = 0.0;
  PhysicsTelemetryData.PrepDirtyCountMs = 0.0;
  PhysicsTelemetryData.PrepSoftdeferSetupMs = 0.0;
  PhysicsTelemetryData.SoftdeferEmptyScanMs = 0.0;
  PhysicsTelemetryData.SoftdeferEmptyOwnMs = 0.0;
  PhysicsTelemetryData.MeshDirtyPrePruneMs = 0.0;
  PhysicsTelemetryData.MeshDirtyPruneMs = 0.0;
  PhysicsTelemetryData.MeshDirtyPruneN = 0;
  PhysicsTelemetryData.MeshDirtySortMs = 0.0;
  PhysicsTelemetryData.MeshDirtyDrainMs = 0.0;
  PhysicsTelemetryData.MeshDirtyDrainN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleMs = 0.0;
  PhysicsTelemetryData.MeshDirtyScheduleOkN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleOkFmN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleOkRemeshN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipPipelineN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipSnapshotN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipSoftDeferN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipLockedN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipOrphanN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipRemeshStarveN = 0;
  PhysicsTelemetryData.MeshDirtyScheduleSkipOtherN = 0;
  PhysicsTelemetryData.KeepRingShrinkN = 0;
  PhysicsTelemetryData.FreeChunkLiveN = 0;
  PhysicsTelemetryData.MeshDirtyGpuMs = 0.0;
  PhysicsTelemetryData.MeshDirtyGpuN = 0;
  PhysicsTelemetryData.MeshDirtySyncMs = 0.0;
  PhysicsTelemetryData.MeshDirtySyncN = 0;
  PhysicsTelemetryData.DirtyTouchN = 0;
  PhysicsTelemetryData.DirtyRevisitSameN = 0;
  PhysicsTelemetryData.PrepUnfinishedCallsN = 0;
  PhysicsTelemetryData.PrepUnfinishedFullN = 0;
  PhysicsTelemetryData.PrepUnfinishedIncrementalN = 0;
  PhysicsTelemetryData.UnfinishedCacheHitN = 0;
  PhysicsTelemetryData.UnfinishedCacheOverflowN = 0;
  PhysicsTelemetryData.DirtyAdmitBudgetEnd = 0;
  PhysicsTelemetryData.FirstMeshScheduleCap = 0;
  PhysicsTelemetryData.FirstMeshScheduleEffectiveCap = 0;
  PhysicsTelemetryData.FmDirtyEnqueueReserveN = 0;
  PhysicsTelemetryData.RemeshScheduleCap = 0;
  PhysicsTelemetryData.ScheduleLaneStarveReason = 0;
  PhysicsTelemetryData.RemeshProtectLitSettleN = 0;
  PhysicsTelemetryData.RelightTrimFarN = 0;
  PhysicsTelemetryData.RelightFifoDropN = 0;
  PhysicsTelemetryData.RelightFifoOverflowDropN = 0;
  PhysicsTelemetryData.RelightFifoProtectBlockN = 0;
  PhysicsTelemetryData.RelightFifoPinSavedN = 0;
  PhysicsTelemetryData.RelightFifoPinDropN = 0;
  PhysicsTelemetryData.PendingLightTrimEmergeN = 0;
  PhysicsTelemetryData.PendingLightTrimMemoryN = 0;
  PhysicsTelemetryData.PhaseBudgetOver = 0;
  PhysicsTelemetryData.PhaseMissCarveOut = 0;
  PhysicsTelemetryData.MissReservedMs = 0.0;
  PhysicsTelemetryData.EmergeBudgetCapMs = 0.0;
  PhysicsTelemetryData.DirtyFmN = 0;
  PhysicsTelemetryData.DirtyRemeshN = 0;

  const auto t_before_stream = std::chrono::high_resolution_clock::now();
  // R3.8: previous-frame wall SLA → ShedFar before stream (far rim only).
  {
    const double prev_wall_ms = GetLastMovementFrameMs();
    if (IsInputFirstSlaBroken(prev_wall_ms, 0.0) &&
        PhysicsTelemetryData.MissHoriz >= 3 &&
        PhysicsTelemetryData.NearMeshRepairPressure == 0 &&
        PhysicsTelemetryData.UnderfeetHasMesh != 0)
    {
      const bool protect = IsProtectRingFocusMiss(
          PhysicsTelemetryData.FocusMissingMesh, PhysicsTelemetryData.MissHoriz,
          /*underfeet_need=*/false);
      const int latch = static_cast<int>(protect ? IngressDebtLevel::ShedRim
                                                 : IngressDebtLevel::ShedFar);
      PhysicsTelemetryData.IngressDebtLevel =
          std::max(PhysicsTelemetryData.IngressDebtLevel, latch);
    }
  }
  const auto &tune = URuntimeTuning::Get();
  // Cruise SoT: StreamingPhaseBudgetMs (default 5). Enter/lit gate keeps a
  // higher effective phase so FirstMesh/visibility can settle (kill-switch
  // quality — raise still via JSON; auto floor during enter only).
  float phase_budget = tune.StreamingPhaseBudgetMs;
  if (IsEnterLitGateActive() || IsEnterSessionActive())
  {
    phase_budget = std::max(phase_budget, 24.0f);
  }
  // N03: BeginFrame before streaming so stream/async share the same deadline.
  cutum::UFrameDeadline::Get().BeginFrame(static_cast<double>(phase_budget));
  auto &meshCache = GetMeshService().GetCache();
  if (BlockRegistry && (fluidMedium.Owner || meshCache.PendingCpuFluidSurfaceGround()))
  {
    if (const auto camera = GetCurrentCameraView())
    {
      const auto eye = camera->GetRenderPosition();
      meshCache.ResumePendingCpuFluidSurfaceScan(
          BlockWorld, *BlockRegistry, eye, StreamingFrameEpoch);
      if (fluidMedium.Owner && fluidMedium.Advance)
        fluidMedium.Advance(fluidMedium.Owner, *this, BlockWorld, *BlockRegistry,
                            meshCache, WorldPosToBlock(eye), StreamingFrameEpoch);
    }
  }
  const glm::ivec3 hole_focus =
      UChunkManager::WorldToChunk(GetPreferredLoadFocusBlock());
  GetMeshService().BeginHoleQueryFrame(hole_focus);
  const auto t_stream0 = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("streaming.update_streaming");
    UpdateStreaming();
  }
  const auto t_stream1 = std::chrono::high_resolution_clock::now();
  {
    UFrameStageWatchdog::Scope stage("streaming.async_chunk_systems");
    TickAsyncChunkSystems();
  }
  const auto t_after_stream = std::chrono::high_resolution_clock::now();
  // T0 SoT 210431: do NOT overwrite StreamerUpdateMs (core load) with full
  // UpdateStreaming — that hid unload/keep costs. Phase wall is separate.
  PhysicsTelemetryData.UpdateStreamingMs =
      std::chrono::duration<double, std::milli>(t_stream1 - t_stream0).count();
  PhysicsTelemetryData.AsyncChunkSystemsMs =
      std::chrono::duration<double, std::milli>(t_after_stream - t_stream1)
          .count();
  // Keep the historical field as an alias: prior logs report the entire
  // TickAsyncChunkSystems wall time under async_io_ms, not disk-worker latency.
  PhysicsTelemetryData.AsyncIoMs = PhysicsTelemetryData.AsyncChunkSystemsMs;
  // Cruise wall P2: real phase time-slice with miss reserved ms.
  // Stream spends general_budget; emerge gets reserved + remain(general).
  const double stream_elapsed_ms = std::chrono::duration<double, std::milli>(
                                       t_after_stream - t_before_stream)
                                       .count();
  const bool miss_carve_out = (PhysicsTelemetryData.FocusMissingMesh != 0 &&
                               PhysicsTelemetryData.MissHoriz <= 2) ||
                              PhysicsTelemetryData.FocusStickyRemesh > 0 ||
                              PhysicsTelemetryData.UnderfeetHasMesh == 0;
  float reserved = miss_carve_out ? std::max(0.0f, tune.MissReservedMs) : 0.0f;
  // Reserved cannot exceed phase wall (MissReserved default 8 vs phase 5).
  if (phase_budget > 0.0f && reserved > phase_budget)
  {
    reserved = phase_budget;
  }
  const float general_budget =
      phase_budget > 0.0f ? std::max(0.0f, phase_budget - reserved) : 0.0f;
  const double remain_general =
      general_budget > 0.0f
          ? std::max(0.0,
                     static_cast<double>(general_budget) - stream_elapsed_ms)
          : 0.0;
  double emerge_cap = static_cast<double>(reserved) + remain_general;
  if (miss_carve_out)
  {
    // Stream overrun must not collapse heal to MissReservedMs alone (manual
    // 222059: emerge_budget med=8, void p90~1k, remesh starved).
    const float miss_floor =
        std::max(reserved, std::max(0.0f, tune.MissEmergeFloorMs));
    emerge_cap = std::max(emerge_cap, static_cast<double>(miss_floor));
  }
  PhysicsTelemetryData.PhaseBudgetOver =
      (phase_budget > 0.0f &&
       stream_elapsed_ms >= static_cast<double>(general_budget))
          ? 1
          : 0;
  // R3.6: far-rim phase shed — keep a small emerge floor when stream overran
  // without near holes/underfeet (avoid emerge_cap=0 starve).
  if (PhysicsTelemetryData.PhaseBudgetOver != 0 &&
      PhysicsTelemetryData.MissHoriz >= 3 &&
      PhysicsTelemetryData.NearMeshRepairPressure == 0 &&
      PhysicsTelemetryData.UnderfeetHasMesh != 0)
  {
    const float far_floor = std::max(0.0f, tune.MissEmergeFloorMs);
    emerge_cap = std::max(emerge_cap, static_cast<double>(far_floor));
    // R3.8: input-first hard shed — do not grow emerge beyond floor after
    // overrun.
    if (IsInputFirstSlaBroken(GetLastMovementFrameMs(), 0.0))
    {
      emerge_cap =
          std::min(emerge_cap, static_cast<double>(std::max(far_floor, 8.0f)));
    }
  }
  PhysicsTelemetryData.PhaseMissCarveOut = miss_carve_out ? 1 : 0;
  PhysicsTelemetryData.MissReservedMs = static_cast<double>(reserved);
  PhysicsTelemetryData.EmergeBudgetCapMs = emerge_cap;
  if (emerge_cap > 0.0)
  {
    GetMeshService().SetMeshEmergeTotalBudgetMs(static_cast<float>(emerge_cap));
  }
  // Phase 5.1 T3: latch StreamMs before TickMeshEmerge so emerge phase-abort
  // sees stream spend (was written only after emerge → StreamMs==0 inside).
  PhysicsTelemetryData.StreamMs = stream_elapsed_ms;
  // Burst when general remain > 0 or miss (reserved still feeds emerge), and
  // when the ring is complete.
  const EnterMeshBurstDebt burst_debt{
      PhysicsTelemetryData.PostLoadRingNotReady,
      static_cast<int>(PhysicsTelemetryData.UnfinishedVisual),
      static_cast<int>(PhysicsTelemetryData.VisibilityDebt),
      static_cast<int64_t>(PhysicsTelemetryData.PendingLightFocus),
      PhysicsTelemetryData.FocusMissingMesh != 0};
  if (ShouldTickEnterMeshBurst(remain_general, miss_carve_out, burst_debt))
  {
    UFrameStageWatchdog::Scope stage("streaming.enter_game_mesh_burst");
    TickEnterGameMeshBurst();
  }
  // Phase 5.2.2 / 5.3.2: skip empty emerge only when no hole/backlog pressure.
  const bool skip_empty_emerge =
      emerge_cap <= 0.0 && !miss_carve_out &&
      PhysicsTelemetryData.UnderfeetHasMesh != 0 &&
      PhysicsTelemetryData.MissHoriz > 2 && !IsEnterLitGateActive() &&
      !IsEnterSessionActive() &&
      !HasVisualHolePressure(PhysicsTelemetryData,
                             PhysicsTelemetryData.NearMeshRepairPressure != 0,
                             PhysicsTelemetryData.FocusMissingMesh);
  PhysicsTelemetryData.SkipEmptyEmerge = skip_empty_emerge ? 1 : 0;
  PhysicsTelemetryData.EmptyBacklogN = EmptyBacklogN(PhysicsTelemetryData);
  if (!skip_empty_emerge)
  {
    UFrameStageWatchdog::Scope stage("streaming.mesh_emerge");
    TickMeshEmerge();
  }
  const auto t_after_mesh = std::chrono::high_resolution_clock::now();
  BlockWorldReady = true;

  PhysicsTelemetryData.StreamMs = stream_elapsed_ms;
  PhysicsTelemetryData.MeshEmergeMs =
      std::chrono::duration<double, std::milli>(t_after_mesh - t_after_stream)
          .count();
  PhysicsTelemetryData.MeshSyncMs = GetMeshService().GetLastMeshSyncMs();
  PhysicsTelemetryData.MeshSnapshotMs =
      GetMeshService().GetLastMeshSnapshotMs();
  PhysicsTelemetryData.MeshImmediateMs =
      GetMeshService().GetLastMeshImmediateMs();
  PhysicsTelemetryData.MeshImmediateCount =
      GetMeshService().GetLastMeshImmediateCount();
  PhysicsTelemetryData.MeshDirtyTickMs =
      GetMeshService().GetLastMeshDirtyTickMs();
  PhysicsTelemetryData.MeshDirtyPrePruneMs =
      GetMeshService().GetLastMeshDirtyPrePruneMs();
  PhysicsTelemetryData.MeshDirtyPruneMs =
      GetMeshService().GetLastMeshDirtyPruneMs();
  PhysicsTelemetryData.MeshDirtyPruneN =
      GetMeshService().GetLastMeshDirtyPruneN();
  PhysicsTelemetryData.MeshDirtySortMs =
      GetMeshService().GetLastMeshDirtySortMs();
  PhysicsTelemetryData.MeshDirtyDrainMs =
      GetMeshService().GetLastMeshDirtyDrainMs();
  PhysicsTelemetryData.MeshDirtyDrainN =
      GetMeshService().GetLastMeshDirtyDrainN();
  PhysicsTelemetryData.MeshDirtyScheduleMs =
      GetMeshService().GetLastMeshDirtyScheduleMs();
  PhysicsTelemetryData.MeshDependencyQueuedN =
      GetMeshService().GetLastMeshDependencyQueuedN();
  PhysicsTelemetryData.MeshDependencyAppliedN =
      GetMeshService().GetLastMeshDependencyAppliedN();
  PhysicsTelemetryData.MeshDependencyBacklogN =
      GetMeshService().GetMeshDependencyInvalidationBacklogN();
  PhysicsTelemetryData.MeshDirtyScheduleOkN =
      GetMeshService().GetLastMeshDirtyScheduleOkN();
  PhysicsTelemetryData.MeshDirtyScheduleOkFmN =
      GetMeshService().GetLastMeshDirtyScheduleOkFmN();
  PhysicsTelemetryData.MeshDirtyScheduleOkRemeshN =
      GetMeshService().GetLastMeshDirtyScheduleOkRemeshN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipN =
      GetMeshService().GetLastMeshDirtyScheduleSkipN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipPipelineN =
      GetMeshService().GetLastMeshDirtyScheduleSkipPipelineN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipSnapshotN =
      GetMeshService().GetLastMeshDirtyScheduleSkipSnapshotN();
  const MeshSnapshotDeferStats &snapshot_defer =
      GetMeshService().GetLastMeshSnapshotDeferStats();
  PhysicsTelemetryData.MeshSnapshotDeferTimeBudgetN =
      snapshot_defer.ScheduleTimeBudget;
  PhysicsTelemetryData.MeshSnapshotDeferRefreshBudgetN =
      snapshot_defer.RefreshCountBudget;
  const UChunkMeshCache &mesh_cache = GetMeshService().GetCache();
  PhysicsTelemetryData.MeshSnapshotBudgetMs =
      mesh_cache.GetMeshSnapshotBudgetMs();
  PhysicsTelemetryData.CaptureSnapshotCostEmaMs =
      mesh_cache.GetCaptureSnapshotCostEmaMs();
  PhysicsTelemetryData.MeshSnapshotRefreshCreditsInitialN =
      mesh_cache.GetLastMeshSnapshotRefreshCreditsInitialN();
  PhysicsTelemetryData.MeshSnapshotRefreshCreditsRemainingN =
      mesh_cache.GetCaptureRefreshBudgetLeft();
  PhysicsTelemetryData.FirstMeshCaptureReserveRemainingN =
      mesh_cache.GetFirstMeshCaptureReserveLeft();
  PhysicsTelemetryData.LightRepairCaptureReserveRemainingN =
      mesh_cache.GetLightRepairCaptureReserveLeft();
  PhysicsTelemetryData.MeshSnapshotFirstMeshRefreshDefersN =
      mesh_cache.GetLastMeshSnapshotFirstMeshRefreshDefersN();
  PhysicsTelemetryData.MeshSnapshotRemeshRefreshDefersN =
      mesh_cache.GetLastMeshSnapshotRemeshRefreshDefersN();
  PhysicsTelemetryData.MeshSnapshotDeferPipelineBytesN =
      snapshot_defer.PipelineBytes;
  PhysicsTelemetryData.MeshSnapshotDeferMissingBandN =
      snapshot_defer.MissingCaptureBand;
  PhysicsTelemetryData.MeshSnapshotDeferDependencyN =
      snapshot_defer.DependencyChanged;
  PhysicsTelemetryData.MeshSnapshotDeferPublicationN =
      snapshot_defer.PublicationRejected;
  PhysicsTelemetryData.MeshSnapshotDeferStoreCommitN =
      snapshot_defer.StoreCommitRejected;
  PhysicsTelemetryData.MeshDirtyScheduleSkipSoftDeferN =
      GetMeshService().GetLastMeshDirtyScheduleSkipSoftDeferN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipLockedN =
      GetMeshService().GetLastMeshDirtyScheduleSkipLockedN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipOrphanN =
      GetMeshService().GetLastMeshDirtyScheduleSkipOrphanN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipRemeshStarveN =
      GetMeshService().GetLastMeshDirtyScheduleSkipRemeshStarveN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipOtherN =
      GetMeshService().GetLastMeshDirtyScheduleSkipOtherN();
  PhysicsTelemetryData.MeshDirtyScheduleSkipOutsideFocusFmN =
      GetMeshService().GetLastMeshDirtyScheduleSkipOutsideFocusFmN();
  PhysicsTelemetryData.FmConsumerStarvedActive =
      GetMeshService().GetLastFmConsumerStarvedActive();
  PhysicsTelemetryData.FreeChunkLiveN = GetMeshService().GetFreeChunkLiveN();
  PhysicsTelemetryData.MeshDirtyGpuMs =
      GetMeshService().GetLastMeshDirtyGpuMs();
  PhysicsTelemetryData.MeshDirtyGpuN = GetMeshService().GetLastMeshDirtyGpuN();
  PhysicsTelemetryData.MeshDirtySyncMs =
      GetMeshService().GetLastMeshDirtySyncMs();
  PhysicsTelemetryData.MeshDirtySyncN =
      GetMeshService().GetLastMeshDirtySyncN();
  PhysicsTelemetryData.DirtyTouchN = GetMeshService().GetLastDirtyTouchN();
  PhysicsTelemetryData.DirtyRevisitSameN =
      GetMeshService().GetLastDirtyRevisitSameN();
  PhysicsTelemetryData.DirtyFmN =
      std::max(GetMeshService().GetLastDirtyFmN(),
               GetMeshService().GetLiveDirtyFirstMeshCount());
  PhysicsTelemetryData.MeshPendingCaptureN =
      GetMeshService().GetLastMeshPendingCaptureN();
  PhysicsTelemetryData.MeshScheduleRetryAfterCaptureN =
      GetMeshService().GetLastMeshScheduleRetryAfterCaptureN();
  PhysicsTelemetryData.MeshWorkerInflightN =
      GetMeshService().GetLastMeshWorkerInflightN();
  PhysicsTelemetryData.MeshPendingCaptureReadyN =
      GetMeshService().GetLastMeshPendingCaptureReadyN();
  PhysicsTelemetryData.MeshPendingCaptureStaleN =
      GetMeshService().GetLastMeshPendingCaptureStaleN();
  PhysicsTelemetryData.MeshPendingCaptureMaxAge =
      GetMeshService().GetLastMeshPendingCaptureMaxAge();
  PhysicsTelemetryData.MeshDegradedCaptureN =
      GetMeshService().GetLastMeshDegradedCaptureN();
  if (PhysicsTelemetryData.FmDirtyEnqueueN > 0)
  {
    PhysicsTelemetryData.DirtyFmN = std::max(
        PhysicsTelemetryData.DirtyFmN, PhysicsTelemetryData.FmDirtyEnqueueN);
  }
  PhysicsTelemetryData.FmDirtyDrainN =
      PhysicsTelemetryData.FmDirtyEnqueueN > 0
          ? PhysicsTelemetryData.MeshDirtyScheduleOkN
          : 0;
  PhysicsTelemetryData.DirtyRemeshN = GetMeshService().GetLastDirtyRemeshN();
  PhysicsTelemetryData.MovementSpeed = GetLastMovementSpeed();
  HarvestUnfinishedPrepTelem(PhysicsTelemetryData);

  // Hitch for streaming speed clamp / budgets: EMA stream+emerge (FZ2.6-Perf3).
  const double stream_hitch =
      PhysicsTelemetryData.StreamMs + PhysicsTelemetryData.MeshEmergeMs;
  static double stream_hitch_ema = 0.0;
  if (stream_hitch_ema <= 0.0)
  {
    stream_hitch_ema = stream_hitch;
  }
  else
  {
    stream_hitch_ema = 0.2 * stream_hitch + 0.8 * stream_hitch_ema;
  }
  if (stream_hitch_ema > GetLastMovementFrameMs())
  {
    SetLastMovementFrameMs(stream_hitch_ema);
  }
}

} // namespace cutum
