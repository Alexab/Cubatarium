#include "Audio/ItemAudio.h"
#include "Game/Survival/SurvivalSystems.h"
#include "World/Interaction/BlockBreakService.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Game/Economy/ResourceEconomy.h"
#include "Game/ModePolicy.h"
#include "Game/WorldGameMode.h"
#include "Items/ItemDefinitionStorage.h"
#include "Items/ToolCapabilities.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Math/BlockTypes.h"

namespace cutum
{

void UBlockBreakService::StartForCreature(uint64_t actorId, glm::ivec3 blockPos,
                                          float pendingWearDelta,
                                          std::string pendingToolId)
{
  SessionEntry entry;
  entry.state.Start(blockPos);
  entry.state.pendingWearDelta = pendingWearDelta;
  entry.state.pendingToolId = std::move(pendingToolId);
  entry.sourceOwner = actorId;
  Sessions[actorId] = std::move(entry);
}

void UBlockBreakService::BindSourceForCreature(uint64_t actorId, size_t slot,
                                               uint64_t instance)
{
  auto it = Sessions.find(actorId);
  if (it == Sessions.end())
  {
    return;
  }
  it->second.sourceOwner = actorId;
  it->second.sourceSlot = slot;
  it->second.sourceInstance = instance;
}

void UBlockBreakService::CancelForCreature(uint64_t actorId)
{
  auto it = Sessions.find(actorId);
  if (it != Sessions.end())
  {
    it->second.state.Cancel();
    Sessions.erase(it);
  }
}

void UBlockBreakService::TickForCreature(uint64_t actorId, float dt,
                                         float durationSeconds)
{
  auto it = Sessions.find(actorId);
  if (it == Sessions.end())
  {
    return;
  }
  it->second.state.Tick(dt, durationSeconds);
}

bool UBlockBreakService::CompleteForCreature(UWorld &world, uint64_t actorId)
{
  auto it = Sessions.find(actorId);
  if (it == Sessions.end())
  {
    return false;
  }
  const SessionEntry entryCopy = std::move(it->second);
  Sessions.erase(it);

  const glm::ivec3 pos = entryCopy.state.blockPos;
  const float wear_delta = entryCopy.state.pendingWearDelta;
  const std::string tool_id = entryCopy.state.pendingToolId;

  const BlockId removedId = world.GetBlockWorld().GetBlock(pos);
  if (removedId == BLOCK_AIR)
  {
    return false;
  }
  const auto blockTypeName =
      world.GetBlockRegistry().GetTypeNameById(removedId);
  UCreature *actor = actorId != 0 ? world.GetCreature(actorId)
                                  : world.GetControlledCreature();
  if (entryCopy.sourceOwner && (!actor || actor->GetId() != entryCopy.sourceOwner))
  {
    return false;
  }
  bool toolBroke = false;
  std::optional<UCreatureInventory> trial;
  if (actor)
  {
    auto &inv = actor->GetInventory();
    const auto *active = inv.GetActiveEntryRef();
    if (entryCopy.sourceOwner && entryCopy.sourceInstance != 0 &&
        (inv.GetActiveBarIndex() * 10 + inv.GetActiveSlotIndex() !=
             entryCopy.sourceSlot ||
         (active ? active->instanceId : 0) != entryCopy.sourceInstance))
    {
      return false;
    }
    trial = inv;
    if (wear_delta > 0 && !tool_id.empty())
    {
      auto *entry = trial->GetActiveEntryRef();
      auto *items = world.GetItemDefinitionStorage();
      auto *def = items ? items->Get(tool_id) : nullptr;
      if (!entry || entry->Id != tool_id || entry->broken || !def)
      {
        return false;
      }
      toolBroke = BreaksOnWear(*entry, [&] {
        ApplyItemWear(
            *entry, *def, wear_delta,
            IsToolWearEnabled(world.GetGameMode(), world.GetDifficulty()));
      });
    }
  }
  bool harvestAllowed = true;
  if (world.GetGameMode() == WorldGameMode::Survival)
  {
    if (const auto *bdefs = world.GetBlockRegistry().GetDefinitions())
    {
      if (const BlockDefinition *bdef = bdefs->GetById(removedId))
      {
        const ItemDefinition *usedTool = nullptr;
        if (auto *items = world.GetItemDefinitionStorage();
            items && !tool_id.empty())
        {
          usedTool = items->Get(tool_id);
        }
        const CreatureAttributes attrs =
            actor ? actor->GetAttributes() : CreatureAttributes{};
        const DigParams check =
            ResolveDigParams(usedTool, *bdef, attrs, world.GetGameMode());
        harvestAllowed = check.HarvestAllowed;
      }
    }
  }
  const bool drops = !blockTypeName.empty() && harvestAllowed &&
                     ModePolicy::DropsBlocksOnBreak(world.GetGameMode());
  if (drops && !world.GetItemSystem().ReserveDrops(3))
  {
    return false;
  }
  if (actor && !actor->IsPlayerCharacter() &&
      world.GetBotWorldEditPolicy() == BotWorldEditPolicy::Role &&
      world.GetBlockStateStore().IsPlayerPlacedBlock(pos))
  {
    return false;
  }
  world.GetPhysicsTelemetryMutable().BreakCompleteN++;
  const auto material = world.ResolveAudioMaterialAt(pos);
  if (!world.DelBlockAt(pos))
  {
    world.GetPhysicsTelemetryMutable().BreakCompleteN--;
    return false;
  }
  // Drop all chest items into the world before clearing block state so breaking
  // a chest never silently destroys its contents.
  const auto chestDrops = world.GetBlockStateStore().TakeAllChestItems(pos);
  for (const auto &stack : chestDrops)
  {
    if (!stack.empty && stack.count > 0 && !stack.Id.empty())
    {
      world.GetItemSystem().SpawnStack(glm::vec3(pos) + glm::vec3(0.5f), stack,
                                       DomainForMode(world.GetGameMode()));
    }
  }
  world.GetBlockStateStore().RemoveAllAt(pos);
  world.GetBlockStateStore().ClearPlayerPlacedBlock(pos);
  if (blockTypeName == "wooden_door_upper")
  {
    world.GetBlockStateStore().RemoveDoor(pos - glm::ivec3(0, 1, 0));
  }
  if (actor && trial)
  {
    actor->GetInventory() = std::move(*trial);
    if (toolBroke)
    {
      PostBreakAudio(*actor, tool_id);
    }
  }
  UAudioEvent audio;
  audio.Kind = AudioEventKind::DigComplete;
  audio.X = pos.x + .5f;
  audio.Y = pos.y + .5f;
  audio.Z = pos.z + .5f;
  audio.MaterialId = material;
  if (actor)
  {
    audio.EntityId = static_cast<std::uint32_t>(actor->GetId());
  }
  UAudioApi::Post(audio);
  if (drops)
  {
    USurvivalSystems::Instance().BlockDrops(world, pos, blockTypeName);
  }
  return true;
}

float UBlockBreakService::GetProgressForCreature(uint64_t actorId) const
{
  const auto it = Sessions.find(actorId);
  return it != Sessions.end() ? it->second.state.progress : 0.f;
}

bool UBlockBreakService::HasSessionForCreature(uint64_t actorId) const
{
  return Sessions.find(actorId) != Sessions.end();
}

std::optional<glm::ivec3>
UBlockBreakService::GetBlockPosForCreature(uint64_t actorId) const
{
  const auto it = Sessions.find(actorId);
  if (it == Sessions.end())
  {
    return std::nullopt;
  }
  return it->second.state.blockPos;
}

void UBlockBreakService::Start(glm::ivec3 blockPos, float pendingWearDelta,
                               std::string pendingToolId)
{
  Sessions.erase(LegacyOwnerKey);
  LegacyOwnerKey = 0;
  StartForCreature(0, blockPos, pendingWearDelta, std::move(pendingToolId));
}

void UBlockBreakService::BindSource(uint64_t owner, size_t slot,
                                    uint64_t instance)
{
  if (owner != LegacyOwnerKey)
  {
    auto it = Sessions.find(LegacyOwnerKey);
    if (it != Sessions.end())
    {
      SessionEntry moved = std::move(it->second);
      Sessions.erase(it);
      moved.sourceOwner = owner;
      moved.sourceSlot = slot;
      moved.sourceInstance = instance;
      Sessions[owner] = std::move(moved);
      LegacyOwnerKey = owner;
      return;
    }
  }
  BindSourceForCreature(LegacyOwnerKey, slot, instance);
}

void UBlockBreakService::Cancel()
{
  CancelForCreature(LegacyOwnerKey);
}

void UBlockBreakService::Tick(float dt, float durationSeconds)
{
  TickForCreature(LegacyOwnerKey, dt, durationSeconds);
}

bool UBlockBreakService::Complete(UWorld &world)
{
  return CompleteForCreature(world, LegacyOwnerKey);
}

float UBlockBreakService::GetProgress() const
{
  return GetProgressForCreature(LegacyOwnerKey);
}

bool UBlockBreakService::HasSession() const
{
  return HasSessionForCreature(LegacyOwnerKey);
}

std::optional<glm::ivec3> UBlockBreakService::GetBlockPos() const
{
  return GetBlockPosForCreature(LegacyOwnerKey);
}

} // namespace cutum
