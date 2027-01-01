#include "World/Interaction/BlockPlacementService.h"

#include "Audio/AudioApi.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Player/PlayerCapsule.h"
#include "Game/Economy/ResourceEconomy.h"
#include "Game/Inventory/InventoryTypes.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/View/IUWorldCameraView.h"
#include "World/Collision/WorldCollision.h"
#include "World/Core/World.h"
#include "World/Core/WorldViewBinding.h"
#include "World/Math/BlockTypes.h"
#include "World/Math/GridMath.h"

namespace cutum
{

namespace
{

/// Thud right after the block appears; material of the block itself.
void PostPlaceAudio(UWorld &world, const glm::ivec3 &blockPos)
{
  UAudioEvent audio;
  audio.Kind = AudioEventKind::Place;
  audio.X = static_cast<float>(blockPos.x) + 0.5f;
  audio.Y = static_cast<float>(blockPos.y) + 0.5f;
  audio.Z = static_cast<float>(blockPos.z) + 0.5f;
  audio.MaterialId = world.ResolveAudioMaterialAt(blockPos);
  UAudioApi::Post(audio);
}

/// Zero-copy trial for block/item placement consumption: validates availability
/// on the active inventory without cloning UCreatureInventory, and commits the
/// consumption in-place only after world placement succeeds.
struct ActiveSlotsTrial
{
  WorldGameMode Mode;
  UCreatureInventory &Inventory;
  InventoryEntryKind Kind;
  std::string Id;
  int Units{1};

  bool CanCommit() const
  {
    return ResourceEconomyService::CanConsumeUnits(Mode, Inventory, Kind, Id,
                                                   Units);
  }

  bool Commit() const
  {
    return ResourceEconomyService::ConsumeUnits(Mode, Inventory, Kind, Id,
                                                Units);
  }
};

} // namespace

bool UBlockPlacementService::AddObjectByView(UWorld &world,
                                             const glm::vec3 &position,
                                             const glm::vec3 &front)
{
  auto user = world.GetCurrentUser();
  if (!user)
  {
    return false;
  }

  UCreature *controlled = world.GetControlledCreature();
  if (!controlled)
  {
    return false;
  }
  const InventoryEntryRef *activeEntry =
      controlled->GetInventory().GetActiveEntryRef();
  if (!activeEntry || activeEntry->empty ||
      activeEntry->kind != InventoryEntryKind::Block || activeEntry->Id.empty())
  {
    return false;
  }
  const std::string &blockType = activeEntry->Id;
  const InventoryEntryRef entryCopy = *activeEntry;
  if (!ResourceEconomyService::CanPlace(world.GetGameMode(),
                                        controlled->GetInventory(), entryCopy))
  {
    return false;
  }

  PlayerCapsule cap = world.ViewBinding
                          ? world.ViewBinding->ResolvePlacementCapsule(world)
                          : PlayerCapsule::Standing();

  // Reach is eye -> hit point for every camera mode (InteractionReach.h).
  const float reach = world.GetPlayerBlockReach();
  glm::vec3 player_eye = position;
  if (auto camera = world.GetCurrentCameraView())
  {
    player_eye = camera->GetPosition();
  }
  const BlockPlacementResolve resolved = world.Collision.ResolveBlockPlacement(
      position, front, cap, reach, player_eye);
  if (!resolved.place_block_pos)
  {
    return false;
  }
  const ActiveSlotsTrial trial{world.GetGameMode(), controlled->GetInventory(),
                               entryCopy.kind, entryCopy.Id, 1};
  if (!trial.CanCommit())
  {
    return false;
  }
  if (world.AddObject(blockType, BlockCenter(*resolved.place_block_pos)))
  {
    (void)trial.Commit();
    world.GetBlockStateStore().MarkPlayerPlacedBlock(*resolved.place_block_pos);
    PostPlaceAudio(world, *resolved.place_block_pos);
    world.UpdateIntersection(position, front);
    return true;
  }
  return false;
}

bool UBlockPlacementService::PlaceBlockFromHeldItem(UWorld &world,
                                                    const glm::vec3 &position,
                                                    const glm::vec3 &front,
                                                    const std::string &blockId)
{
  UCreature *controlled = world.GetControlledCreature();
  if (!controlled || blockId.empty())
  {
    return false;
  }
  auto &inventory = controlled->GetInventory();
  const auto *source = inventory.GetActiveEntryRef();
  if (!source || source->empty || source->kind != InventoryEntryKind::Item ||
      controlled->CarryHandCount > 0)
    return false;
  const ActiveSlotsTrial trial{world.GetGameMode(), inventory,
                               InventoryEntryKind::Item, source->Id, 1};
  if (!trial.CanCommit())
    return false;
  PlayerCapsule cap = world.ViewBinding
                          ? world.ViewBinding->ResolvePlacementCapsule(world)
                          : PlayerCapsule::Standing();
  // Reach is eye -> hit point for every camera mode (InteractionReach.h).
  const float reach = world.GetPlayerBlockReach();
  glm::vec3 player_eye = position;
  if (auto camera = world.GetCurrentCameraView())
  {
    player_eye = camera->GetPosition();
  }
  const BlockPlacementResolve resolved = world.Collision.ResolveBlockPlacement(
      position, front, cap, reach, player_eye);
  if (!resolved.place_block_pos)
  {
    return false;
  }
  if (!world.AddObject(blockId, BlockCenter(*resolved.place_block_pos)))
  {
    return false;
  }
  (void)trial.Commit();
  world.GetBlockStateStore().MarkPlayerPlacedBlock(*resolved.place_block_pos);
  PostPlaceAudio(world, *resolved.place_block_pos);
  world.UpdateIntersection(position, front);
  return true;
}

bool UBlockPlacementService::PlaceActiveObjectByView(UWorld &world,
                                                     const glm::vec3 &position,
                                                     const glm::vec3 &front)
{
  auto user = world.GetCurrentUser();
  if (!user)
  {
    return false;
  }

  UCreature *controlled = world.GetControlledCreature();
  if (!controlled)
  {
    return false;
  }
  const std::string &prefabName =
      controlled->GetInventory().GetActiveObjectName();
  if (prefabName.empty())
  {
    return false;
  }

  // Prefab anchors follow the same reach as blocks.
  {
    const float len = glm::length(front);
    if (!(len > 1.0e-6f))
    {
      return false;
    }
    PlayerAimRay ray;
    ray.Origin = position;
    ray.Dir = front / len;
    ray.Eye = position;
    if (auto camera = world.GetCurrentCameraView())
    {
      ray.Eye = camera->GetPosition();
    }
    if (!world.RaycastAimBlock(ray, world.GetPlayerBlockReach(),
                               BlockRaycastTargetMode::SolidOnly))
    {
      return false;
    }
  }
  const auto anchor = world.FindObjectAnchorFromView(position, front);
  if (!anchor.has_value())
  {
    return false;
  }
  const ActiveSlotsTrial trial{world.GetGameMode(), controlled->GetInventory(),
                               InventoryEntryKind::Object, prefabName, 1};
  if (!trial.CanCommit())
  {
    return false;
  }
  if (world.PlaceObject(prefabName, anchor.value()))
  {
    trial.Commit();
    world.UpdateIntersection(position, front);
    return true;
  }
  return false;
}

bool UBlockPlacementService::PlaceBlockForCreature(UWorld &world,
                                                   UCreature &actor,
                                                   const glm::ivec3 &blockPos,
                                                   const std::string &blockId,
                                                   bool consumeInventory,
                                                   bool autonomousExpansion)
{
  if (!actor.IsPlayerCharacter())
  {
    if (!actor.GetActorCapabilities().canPlaceBlocks)
    {
      return false;
    }
    if (!AllowsBotWorldEdit(world.GetBotWorldEditPolicy(), autonomousExpansion))
    {
      return false;
    }
    if (glm::distance(actor.GetEyePosition(), BlockCenter(blockPos)) > 6.5f)
    {
      return false;
    }
    if (world.GetBotWorldEditPolicy() == BotWorldEditPolicy::Role &&
        world.GetBlockStateStore().IsPlayerPlacedBlock(blockPos))
    {
      return false;
    }
  }
  std::string resolvedBlock = blockId;
  InventoryEntryKind consumeKind = InventoryEntryKind::Block;
  std::string consumeId = blockId;
  if (resolvedBlock.empty())
  {
    const auto *active = actor.GetInventory().GetActiveEntryRef();
    if (!active || active->empty || active->Id.empty())
    {
      return false;
    }
    if (active->kind == InventoryEntryKind::Block)
    {
      resolvedBlock = active->Id;
      consumeKind = InventoryEntryKind::Block;
      consumeId = active->Id;
    }
    else if (active->kind == InventoryEntryKind::Item)
    {
      const auto *items = world.GetItemDefinitionStorage();
      const auto *def = items ? items->Get(active->Id) : nullptr;
      if (!def || def->Use.Action != ItemUseActionKind::PlaceBlock)
      {
        return false;
      }
      resolvedBlock =
          def->Use.PlaceBlockId.empty() ? active->Id : def->Use.PlaceBlockId;
      consumeKind = InventoryEntryKind::Item;
      consumeId = active->Id;
    }
    else
    {
      return false;
    }
  }
  const BlockId existing = world.GetBlockWorld().GetBlock(blockPos);
  if (existing != BLOCK_AIR)
  {
    const auto &reg = world.GetBlockRegistry();
    const bool replaceable =
        !reg.BlocksMovement(existing) && !reg.IsLiquid(existing);
    if (!replaceable)
    {
      return false;
    }
  }
  // Never bury the actor itself or another creature inside a solid block.
  const CollisionVolume blockVol{BlockCenter(blockPos), glm::vec3(0.49f)};
  const CollisionVolume actorVol = actor.GetCollisionVolume();
  if (std::abs(blockVol.center.x - actorVol.center.x) <
          (blockVol.halfExtents.x + actorVol.halfExtents.x) &&
      std::abs(blockVol.center.y - actorVol.center.y) <
          (blockVol.halfExtents.y + actorVol.halfExtents.y) &&
      std::abs(blockVol.center.z - actorVol.center.z) <
          (blockVol.halfExtents.z + actorVol.halfExtents.z))
  {
    return false;
  }
  if (world.CheckCreatureCollisionVolume(blockVol, actor.GetId()))
  {
    return false;
  }
  if (consumeInventory)
  {
    const ActiveSlotsTrial trial{world.GetGameMode(), actor.GetInventory(),
                                 consumeKind, consumeId, 1};
    if (!trial.CanCommit())
    {
      return false;
    }
    if (!world.AddObject(resolvedBlock, BlockCenter(blockPos)))
    {
      return false;
    }
    (void)trial.Commit();
  }
  else if (!world.AddObject(resolvedBlock, BlockCenter(blockPos)))
  {
    return false;
  }
  PostPlaceAudio(world, blockPos);
  return true;
}

} // namespace cutum
