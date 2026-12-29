#include "World/Interaction/WorldAimService.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Creatures/Player/User.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include "World/Core/WorldViewBinding.h"
#include "World/View/IUWorldCameraView.h"
#include <cmath>

namespace cutum
{

void UWorldAimService::UpdateIntersection(UWorld &world,
                                          const glm::vec3 &position,
                                          const glm::vec3 &front)
{
  const PlayerCapsule cap =
      world.ViewBinding ? world.ViewBinding->ResolvePlacementCapsule(world)
                        : PlayerCapsule::Standing();
  PlayerAimRay ray;
  ray.Origin = position;
  ray.Dir = front;
  ray.Eye = position;
  bool isometric = false;
  auto camera = world.GetCurrentCameraView();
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
  const float reach =
      InteractionReach::BlockReach(world.GetGameMode(), isometric);
  const BlockPlacementResolve resolved = world.Collision.ResolveBlockPlacement(
      ray.Origin, ray.Dir, cap, reach, ray.Eye);

  world.HasIntersectionBlock = resolved.break_hit.has_value();
  world.BreakTargetInReach = resolved.break_in_reach;
  world.PlaceTargetActive = resolved.place_block_pos.has_value();
  world.IntersectionBlockPos =
      resolved.break_hit ? resolved.break_hit->blockPos : glm::ivec3(0);
  world.PlaceBlockPos = resolved.place_block_pos.value_or(glm::ivec3(0));

  if (auto user = world.GetCurrentUser())
  {
    if (camera)
    {
      user->SetPosition(camera->GetPosition());
      user->SetCameraOrientation(camera->GetYaw(), camera->GetPitch());
    }
  }
}

bool UWorldAimService::GetPlayerAimRay(const UWorld &world, PlayerAimRay &out)
{
  const auto camera = world.GetCurrentCameraView();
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

float UWorldAimService::GetPlayerBlockReach(const UWorld &world)
{
  const auto camera = world.GetCurrentCameraView();
  return InteractionReach::BlockReach(
      world.GetGameMode(), camera && camera->IsIsometricProjection());
}

float UWorldAimService::GetPlayerToolReach(const UWorld &world)
{
  const auto camera = world.GetCurrentCameraView();
  return InteractionReach::ToolReach(
      world.GetGameMode(), camera && camera->IsIsometricProjection());
}

std::optional<BlockRayHit>
UWorldAimService::RaycastAimBlock(const UWorld &world, const PlayerAimRay &ray,
                                  float reach, BlockRaycastTargetMode mode)
{
  if (!world.BlockRegistry)
  {
    return std::nullopt;
  }
  const float cast = InteractionReach::AimRayCastDistance(ray, reach);
  if (!(cast > 0.0f))
  {
    return std::nullopt;
  }
  auto hit = RaycastSolidBlocks(world.BlockWorld, *world.BlockRegistry,
                                ray.Origin, ray.Dir, cast, mode);
  if (!hit || !InteractionReach::IsAimHitInReach(ray, hit->distance, reach))
  {
    return std::nullopt;
  }
  return hit;
}

bool UWorldAimService::IsHoldingPlaceableBlock(const UWorld &world)
{
  const UCreature *controlled = world.GetControlledCreature();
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
  const UItemDefinitionStorage *items = world.GetItemDefinitionStorage();
  const ItemDefinition *def = items ? items->Get(active->Id) : nullptr;
  return def && (def->Use.Action == ItemUseActionKind::PlaceBlock ||
                 !def->Use.PlaceBlockId.empty());
}

glm::vec3 UWorldAimService::GetPlayerAimDirectionFromEye(const UWorld &world,
                                                         const PlayerAimRay &ray,
                                                         float maxDistance)
{
  float t = maxDistance;
  if (world.BlockRegistry)
  {
    if (const auto hit = RaycastSolidBlocks(
            world.BlockWorld, *world.BlockRegistry, ray.Origin, ray.Dir,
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

std::optional<CreatureId>
UWorldAimService::PickAimCreature(const UWorld &world, const PlayerAimRay &ray,
                                  float reach)
{
  const float cast = InteractionReach::AimRayCastDistance(ray, reach);
  if (!(cast > 0.0f))
  {
    return std::nullopt;
  }
  const auto id = world.PickCreatureByView(ray.Origin, ray.Dir, cast);
  if (!id)
  {
    return std::nullopt;
  }
  const UCreature *creature = world.GetCreature(*id);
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

bool UWorld::AddObjectByView()
{
  PlayerAimRay ray;
  return GetPlayerAimRay(ray) && AddObjectByView(ray.Origin, ray.Dir);
}

bool UWorld::DelObjectByView()
{
  PlayerAimRay ray;
  return GetPlayerAimRay(ray) && DelObjectByView(ray.Origin, ray.Dir);
}

bool UWorld::PlaceActiveObjectByView()
{
  PlayerAimRay ray;
  return GetPlayerAimRay(ray) && PlaceActiveObjectByView(ray.Origin, ray.Dir);
}

void UWorld::UpdateIntersection(const glm::vec3 &position,
                                const glm::vec3 &front)
{
  UWorldAimService::UpdateIntersection(*this, position, front);
}

bool UWorld::GetPlayerAimRay(PlayerAimRay &out) const
{
  return UWorldAimService::GetPlayerAimRay(*this, out);
}

float UWorld::GetPlayerBlockReach() const
{
  return UWorldAimService::GetPlayerBlockReach(*this);
}

float UWorld::GetPlayerToolReach() const
{
  return UWorldAimService::GetPlayerToolReach(*this);
}

std::optional<BlockRayHit>
UWorld::RaycastAimBlock(const PlayerAimRay &ray, float reach,
                        BlockRaycastTargetMode mode) const
{
  return UWorldAimService::RaycastAimBlock(*this, ray, reach, mode);
}

bool UWorld::IsHoldingPlaceableBlock() const
{
  return UWorldAimService::IsHoldingPlaceableBlock(*this);
}

glm::vec3 UWorld::GetPlayerAimDirectionFromEye(const PlayerAimRay &ray,
                                               float maxDistance) const
{
  return UWorldAimService::GetPlayerAimDirectionFromEye(*this, ray,
                                                        maxDistance);
}

std::optional<CreatureId> UWorld::PickAimCreature(const PlayerAimRay &ray,
                                                  float reach) const
{
  return UWorldAimService::PickAimCreature(*this, ray, reach);
}

} // namespace cutum
