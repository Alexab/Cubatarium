#include "Audio/ItemAudio.h"
#include "World/Interaction/BlockBreakService.h"
#include "Game/Survival/SurvivalSystems.h"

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

void UBlockBreakService::Start(glm::ivec3 blockPos, float pendingWearDelta,
                               std::string pendingToolId)
{
  SourceOwner = 0;
  SourceInstance = 0;
  SourceSlot = 0;
  DigSessionState session;
  session.Start(blockPos);
  session.pendingWearDelta = pendingWearDelta;
  session.pendingToolId = std::move(pendingToolId);
  Session = session;
}

void UBlockBreakService::Cancel()
{
  if (Session)
  {
    Session->Cancel();
  }
  Session.reset();
}

void UBlockBreakService::Tick(float dt, float durationSeconds)
{
  if (!Session)
  {
    return;
  }
  Session->Tick(dt, durationSeconds);
}

bool UBlockBreakService::Complete(UWorld &world)
{
  if (!Session)
  {
    return false;
  }
  const glm::ivec3 pos = Session->blockPos;
  const float wear_delta = Session->pendingWearDelta;
  const std::string tool_id = Session->pendingToolId;
  Session.reset();

  const BlockId removedId = world.GetBlockWorld().GetBlock(pos);
  if (removedId == BLOCK_AIR)
    return false;
  const auto blockTypeName =
      world.GetBlockRegistry().GetTypeNameById(removedId);
  auto *actor = world.GetControlledCreature();
  if (SourceOwner && (!actor || actor->GetId() != SourceOwner))
    return false;
  bool toolBroke = false;
  std::optional<UCreatureInventory> trial;
  if (actor)
  {
    auto &inv = actor->GetInventory();
    const auto *active = inv.GetActiveEntryRef();
    if (SourceOwner &&
        (inv.GetActiveBarIndex() * 10 + inv.GetActiveSlotIndex() !=
             SourceSlot ||
         (active ? active->instanceId : 0) != SourceInstance))
      return false;
    trial = inv;
    if (wear_delta > 0 && !tool_id.empty())
    {
      auto *entry = trial->GetActiveEntryRef();
      auto *items = world.GetItemDefinitionStorage();
      auto *def = items ? items->Get(tool_id) : nullptr;
      if (!entry || entry->Id != tool_id || entry->broken || !def)
        return false;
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
    return false;
  world.GetPhysicsTelemetryMutable().BreakCompleteN++;
  const auto material = world.ResolveAudioMaterialAt(pos);
  if (!world.DelBlockAt(pos))
  {
    world.GetPhysicsTelemetryMutable().BreakCompleteN--;
    return false;
  }
  if (actor && trial)
  {
    actor->GetInventory() = std::move(*trial);
    if (toolBroke)
      PostBreakAudio(*actor, tool_id);
  }
  UAudioEvent audio;
  audio.Kind = AudioEventKind::DigComplete;
  audio.X = pos.x + .5f;
  audio.Y = pos.y + .5f;
  audio.Z = pos.z + .5f;
  audio.MaterialId = material;
  if (actor)
    audio.EntityId = static_cast<std::uint32_t>(actor->GetId());
  UAudioApi::Post(audio);
  if (drops)
    USurvivalSystems::Instance().BlockDrops(world, pos, blockTypeName);
  return true;
}

float UBlockBreakService::GetProgress() const
{
  return Session ? Session->progress : 0.f;
}

std::optional<glm::ivec3> UBlockBreakService::GetBlockPos() const
{
  if (!Session)
  {
    return std::nullopt;
  }
  return Session->blockPos;
}

} // namespace cutum
