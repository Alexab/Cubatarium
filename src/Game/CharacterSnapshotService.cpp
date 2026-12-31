#include "Game/CharacterSnapshotService.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Influence/StatusEffectSystem.h"
#include "Creatures/Player/User.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"

#include <algorithm>
#include <array>
#include <climits>

namespace cutum
{

namespace
{

const std::string &ControlledDisplayName(const UWorld &world,
                                         const UCreature &creature)
{
  if (const auto *definition =
          world.GetCreatureDefinition(creature.GetTypeId()))
  {
    return definition->displayName;
  }
  return creature.GetTypeId();
}

void ReadCharacterLook(const UWorld &world, const UCreature &creature,
                       CharacterLookSnapshot &snap)
{
  snap.valid = true;
  snap.OwnerId = creature.GetId();
  snap.typeId = creature.GetTypeId();
  snap.skinId = world.GetEffectiveAppearanceSkinId(creature);
  snap.humanAppearance = creature.GetHumanAppearance();

  const auto &inventory = creature.GetInventory();
  for (size_t i = 0; i < snap.equippedArmor.size(); ++i)
  {
    const auto &entry = inventory.GetEquippedArmor(i);
    auto &slot = snap.equippedArmor[i];
    if (!entry.empty)
    {
      slot.itemId = entry.Id;
    }
    slot.wear = entry.wear;
    slot.broken = entry.broken;
  }

  const auto readTool = [](const InventoryEntryRef &entry,
                           CharacterLookSnapshot::EquippedSlotSnapshot &slot)
  {
    if (!entry.empty && !entry.Id.empty())
    {
      slot.itemId = entry.Id;
      slot.wear = entry.wear;
      slot.broken = entry.broken;
      slot.isBlock = entry.kind == InventoryEntryKind::Block;
    }
  };
  if (const auto *active = inventory.GetActiveEntryRef();
      active && (active->kind == InventoryEntryKind::Item ||
                 active->kind == InventoryEntryKind::Block))
  {
    readTool(*active, snap.equippedTools[0]);
  }
  readTool(inventory.GetEquippedOffhand(), snap.equippedTools[1]);
}

void ReadCharacterPage(const UWorld &world, const UCreature &creature,
                       size_t recoveryStart, size_t recoveryLimit,
                       CharacterPageSnapshot &snap)
{
  ReadCharacterLook(world, creature, snap);
  snap.displayName = ControlledDisplayName(world, creature);
  snap.vitals = creature.GetVitals();
  const int fleshyRating =
      creature.GetInventory().GetEquippedArmorGroups().Get("fleshy");
  const float equippedMitigationPct =
      fleshyRating > 0 && fleshyRating < 100
          ? static_cast<float>(100 - fleshyRating)
          : 0.f;
  snap.vitals.armor = std::max(snap.vitals.armor, equippedMitigationPct);
  snap.attributes = StatusEffectSystem::GetEffectiveAttributes(creature);
  snap.effects = creature.GetStatusEffects();
  snap.movementMultiplier = StatusEffectSystem::GetMoveSpeedMultiplier(creature);

  const auto &inventory = creature.GetInventory();
  snap.activeRow = inventory.GetActiveBarIndex();
  snap.activeSlot = inventory.GetActiveSlotIndex();
  for (size_t i = 0; i < snap.slots.size(); ++i)
  {
    snap.slots[i] = inventory.GetSlot(i);
  }

  const auto &recovery = inventory.GetRecovery();
  snap.recoveryCount = recovery.size();
  const auto start = std::min(recoveryStart, recovery.size());
  const auto count = std::min(recoveryLimit, recovery.size() - start);
  if (count)
  {
    snap.recovery.assign(recovery.begin() + start,
                         recovery.begin() + start + count);
  }
}

void ReadCarriedItems(const UItemDefinitionStorage &items,
                      CharacterStatsSnapshot &snap)
{
  std::array<const InventoryEntryRef *, UCreatureInventory::kSlotCount>
      entries{};
  size_t count = 0;
  for (const auto &slot : snap.slots)
  {
    if (!slot.empty && slot.count && items.Get(slot.Id))
    {
      entries[count++] = &slot;
    }
  }
  std::sort(entries.begin(), entries.begin() + count,
            [](const auto *a, const auto *b) { return a->Id < b->Id; });
  for (size_t i = 0; i < count; ++i)
  {
    const auto &entry = *entries[i];
    if (snap.carriedItems.empty() || snap.carriedItems.back().id != entry.Id)
    {
      snap.carriedItems.push_back({entry.Id, 0});
    }
    auto &total = snap.carriedItems.back().count;
    if (total >= 0)
    {
      total = entry.IsCatalogReference()
                  ? -1
                  : static_cast<int>(std::min<long long>(
                        INT_MAX, static_cast<long long>(total) + entry.count));
    }
  }
}

} // namespace

std::string_view
UCharacterSnapshotService::GetControlledDisplayName(const UWorld *world)
{
  if (world)
  {
    if (const auto *creature = world->GetControlledCreature())
    {
      return ControlledDisplayName(*world, *creature);
    }
  }
  return {};
}

std::optional<CreatureVitals>
UCharacterSnapshotService::GetControlledVitals(const UWorld *world)
{
  if (world)
  {
    if (const auto *creature = world->GetControlledCreature())
    {
      return creature->GetVitals();
    }
  }
  return std::nullopt;
}

size_t UCharacterSnapshotService::GetRecoveryCount(const UWorld *world)
{
  if (!world)
  {
    return 0;
  }
  if (const auto *creature = world->GetControlledCreature())
  {
    return creature->GetInventory().GetRecovery().size();
  }
  return 0;
}

CharacterLookSnapshot
UCharacterSnapshotService::GetLookSnapshot(const UWorld *world)
{
  CharacterLookSnapshot snap;
  if (world)
  {
    if (const auto *creature = world->GetControlledCreature())
    {
      ReadCharacterLook(*world, *creature, snap);
    }
  }
  return snap;
}

CharacterPageSnapshot UCharacterSnapshotService::GetPageSnapshot(
    const UWorld *world, WorldGameMode gameMode, WorldDifficulty difficulty,
    size_t start, size_t count)
{
  CharacterPageSnapshot snap;
  snap.gameMode = gameMode;
  snap.difficulty = difficulty;
  if (world)
  {
    if (const auto *creature = world->GetControlledCreature())
    {
      ReadCharacterPage(*world, *creature, start,
                        std::min(count, snap.slots.size()), snap);
      snap.fleshyProtection = creature->GetArmorRating("fleshy");
    }
  }
  return snap;
}

CharacterStatsSnapshot
UCharacterSnapshotService::GetStatsSnapshot(const UWorld *world,
                                            WorldGameMode gameMode,
                                            WorldDifficulty difficulty)
{
  CharacterStatsSnapshot snap;
  snap.gameMode = gameMode;
  snap.difficulty = difficulty;
  if (world)
  {
    if (const auto *creature = world->GetControlledCreature())
    {
      ReadCharacterPage(*world, *creature, 0, SIZE_MAX, snap);
      snap.protection = creature->GetArmorGroups();
      snap.fleshyProtection = snap.protection.Get("fleshy");
      if (const auto *items = world->GetItemDefinitionStorage())
      {
        ReadCarriedItems(*items, snap);
      }
    }
  }
  return snap;
}

bool UCharacterSnapshotService::ApplyHumanAppearance(
    UWorld *world, const HumanAppearance &value, const std::string &skin)
{
  if (!world)
  {
    return false;
  }
  auto *actor = world->GetControlledCreature();
  auto user = world->GetCurrentUser();
  if (!actor || !user || actor->GetTypeId() != "human")
  {
    return false;
  }
  if (!skin.empty())
  {
    auto defs = world->GetSkinDefinitionStorage();
    const auto *def = defs ? defs->Get(skin) : nullptr;
    if (!def || def->creatureId != "human")
    {
      return false;
    }
  }
  actor->SetHumanAppearance(value);
  actor->SetSkinId(skin);
  user->SetHumanAppearance(value);
  user->SetSelectedSkinId(skin);
  user->SetSelectedAppearanceTypeId(skin);
  return true;
}

} // namespace cutum
