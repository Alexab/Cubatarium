#include "World/Environment/BotSpawnService.h"
#include "Core/Platform/IUPlatformPaths.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/RoleAppearancePreset.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"

namespace cutum
{

namespace
{

void GiveItemIfKnown(UCreatureInventory &inv,
                     const UItemDefinitionStorage *items,
                     const std::string &itemId, int count = 1)
{
  if (count <= 0)
    return;
  if (!items || items->Get(itemId) != nullptr)
    inv.AddItem(itemId, count);
}

void GiveBlock(UCreatureInventory &inv, const std::string &blockId,
               int count = 1)
{
  if (count <= 0 || blockId.empty())
    return;
  InventoryEntryRef e;
  e.kind = InventoryEntryKind::Block;
  e.Id = blockId;
  e.count = count;
  e.empty = false;
  inv.Insert(e);
}

void GiveFilledWaterskin(UCreatureInventory &inv,
                         const UItemDefinitionStorage *items)
{
  if (items && items->Get("waterskin") == nullptr)
    return;
  InventoryEntryRef e;
  e.kind = InventoryEntryKind::Item;
  e.Id = "waterskin";
  e.count = 1;
  e.empty = false;
  e.contentsId = "water";
  e.contentsUnits = 4;
  inv.Insert(e);
}

void EquipArmorIfKnown(UCreatureInventory &inv,
                       const UItemDefinitionStorage *items, size_t slot,
                       const std::string &itemId)
{
  if (!items || !items->Get(itemId))
    return;
  inv.EquipArmor(slot, {InventoryEntryKind::Item, itemId, 1, false}, *items,
                 false);
}

void EquipOffhandIfKnown(UCreatureInventory &inv,
                         const UItemDefinitionStorage *items,
                         const std::string &itemId)
{
  if (!items || !items->Get(itemId))
    return;
  inv.EquipOffhand({InventoryEntryKind::Item, itemId, 1, false}, *items, false);
}

} // namespace

void UBotSpawnService::ApplyRoleStarterKit(UWorld &world, UCreature &creature,
                                           const std::string &roleId)
{
  auto &inv = creature.GetInventory();
  const auto *items = world.GetItemDefinitionStorage();
  inv.SetItemDefinitions(items);

  if (roleId == "companion")
  {
    GiveItemIfKnown(inv, items, "stone_sword", 1);
    GiveItemIfKnown(inv, items, "wood_bow", 1);
    GiveItemIfKnown(inv, items, "arrow", 24);
    GiveItemIfKnown(inv, items, "bread", 4);
    GiveItemIfKnown(inv, items, "cooked_meat", 2);
    EquipOffhandIfKnown(inv, items, "wood_shield");
  }
  else if (roleId == "farmer")
  {
    GiveItemIfKnown(inv, items, "wood_hoe", 1);
    GiveItemIfKnown(inv, items, "seeds", 8);
    GiveItemIfKnown(inv, items, "grain", 4);
    GiveItemIfKnown(inv, items, "bread", 3);
  }
  else if (roleId == "shepherd")
  {
    GiveItemIfKnown(inv, items, "shears", 1);
    GiveItemIfKnown(inv, items, "grain", 6);
    GiveItemIfKnown(inv, items, "wool", 2);
    GiveItemIfKnown(inv, items, "bread", 3);
  }
  else if (roleId == "hunter")
  {
    GiveItemIfKnown(inv, items, "wood_bow", 1);
    GiveItemIfKnown(inv, items, "arrow", 32);
    GiveItemIfKnown(inv, items, "stone_sword", 1);
    GiveItemIfKnown(inv, items, "cooked_meat", 3);
  }
  else if (roleId == "fisherman")
  {
    GiveItemIfKnown(inv, items, "fishing_rod", 1);
    GiveItemIfKnown(inv, items, "wood_spear", 1);
    GiveItemIfKnown(inv, items, "cooked_fish", 3);
    GiveItemIfKnown(inv, items, "cord", 2);
    GiveItemIfKnown(inv, items, "coin", 6);
  }
  else if (roleId == "trader" || roleId == "wandering_trader")
  {
    GiveItemIfKnown(inv, items, "coin", 24);
    GiveItemIfKnown(inv, items, "bread", 6);
    GiveItemIfKnown(inv, items, "apple", 6);
    GiveItemIfKnown(inv, items, "cooked_fish", 4);
    GiveItemIfKnown(inv, items, "leather", 4);
    GiveItemIfKnown(inv, items, "wood_torch", 4);
  }
  else if (roleId == "guard")
  {
    GiveItemIfKnown(inv, items, "iron_sword", 1);
    GiveItemIfKnown(inv, items, "bread", 4);
    EquipArmorIfKnown(inv, items, 0, "iron_head");
    EquipArmorIfKnown(inv, items, 1, "iron_chest");
    EquipOffhandIfKnown(inv, items, "iron_shield");
  }
  else if (roleId == "bandit" || roleId == "bandit_raider")
  {
    GiveItemIfKnown(inv, items, "copper_sword", 1);
    GiveItemIfKnown(inv, items, "cooked_meat", 2);
    GiveItemIfKnown(inv, items, "coin", 4);
    EquipArmorIfKnown(inv, items, 1, "leather_chest");
  }
  else if (roleId == "bandit_archer")
  {
    GiveItemIfKnown(inv, items, "wood_bow", 1);
    GiveItemIfKnown(inv, items, "arrow", 28);
    GiveItemIfKnown(inv, items, "wood_sword", 1);
    GiveItemIfKnown(inv, items, "cooked_meat", 2);
    GiveItemIfKnown(inv, items, "coin", 3);
  }
  else if (roleId == "bandit_leader")
  {
    GiveItemIfKnown(inv, items, "iron_sword", 1);
    GiveItemIfKnown(inv, items, "cooked_meat", 4);
    GiveItemIfKnown(inv, items, "coin", 10);
    EquipArmorIfKnown(inv, items, 1, "copper_chest");
    EquipArmorIfKnown(inv, items, 2, "leather_legs");
    EquipOffhandIfKnown(inv, items, "wood_shield");
  }
  else if (roleId == "woodcutter")
  {
    GiveItemIfKnown(inv, items, "stone_axe", 1);
    GiveItemIfKnown(inv, items, "bread", 3);
  }
  else if (roleId == "miner")
  {
    GiveItemIfKnown(inv, items, "stone_pickaxe", 1);
    GiveItemIfKnown(inv, items, "wood_torch", 8);
    GiveItemIfKnown(inv, items, "bread", 3);
  }
  else if (roleId == "blacksmith")
  {
    GiveItemIfKnown(inv, items, "iron_pickaxe", 1);
    GiveItemIfKnown(inv, items, "raw_iron", 4);
    GiveItemIfKnown(inv, items, "iron_ingot", 4);
    GiveItemIfKnown(inv, items, "stick", 4);
    GiveItemIfKnown(inv, items, "coal", 6);
    GiveItemIfKnown(inv, items, "coin", 16);
    GiveItemIfKnown(inv, items, "bread", 3);
  }
  else if (roleId == "builder")
  {
    GiveItemIfKnown(inv, items, "stone_axe", 1);
    GiveItemIfKnown(inv, items, "stone_pickaxe", 1);
    GiveItemIfKnown(inv, items, "stone_shovel", 1);
    GiveBlock(inv, "mtg_cobble", 24);
    GiveBlock(inv, "wood", 16);
    GiveItemIfKnown(inv, items, "bread", 3);
  }
  else
  {
    GiveItemIfKnown(inv, items, "bread", 2);
    GiveItemIfKnown(inv, items, "apple", 2);
  }
  GiveFilledWaterskin(inv, items);
  inv.SetActiveSlot(0, 0);
  if (items)
    inv.RefreshEquipment(*items);
}

bool UBotSpawnService::ApplyRoleToCreature(
    UWorld &world, UCreature &creature, const std::string &roleId,
    uint64_t seed, std::optional<FactionId> factionOverride,
    bool grantStarterKit)
{
  const std::string resolvedRole = roleId.empty() ? "companion" : roleId;
  const uint64_t effectiveSeed =
      seed != 0
          ? seed
          : (static_cast<uint64_t>(creature.GetId()) * 0x9e3779b97f4a7c15ULL ^
             static_cast<uint64_t>(world.GetWorldSeed()));

  const RoleAppearancePreset *loadedPreset = nullptr;
  if (const auto &skins = world.GetSkinDefinitionStorage())
  {
    loadedPreset = skins->GetRolePresets().Find(resolvedRole);
  }
  const RoleAppearancePreset fallbackPreset =
      MakeBuiltinRoleAppearancePreset(resolvedRole);
  const RoleAppearancePreset &preset =
      loadedPreset ? *loadedPreset : fallbackPreset;

  const HumanAppearance look = RollAppearanceFromPreset(preset, effectiveSeed);
  creature.SetHumanAppearance(look);
  if (!preset.BaseSkinId.empty())
    creature.SetSkinId(preset.BaseSkinId);
  else
    creature.SetSkinId("");

  NpcProfile profile = creature.GetNpcProfile();
  const bool roleChanged = profile.RoleId != resolvedRole;
  profile.RoleId = resolvedRole;
  profile.Faction =
      factionOverride.value_or(DefaultFactionForRole(resolvedRole));
  profile.AppearanceSeed = effectiveSeed;
  if (profile.DisplayName.empty() || roleChanged)
  {
    profile.DisplayName =
        GenerateNpcDisplayName(resolvedRole, look.bodyVariant, effectiveSeed);
  }
  if (!profile.HasHome)
  {
    profile.HomePos = creature.GetBodyOrigin();
    profile.HasHome = true;
  }
  if (profile.TradeSeed == 0)
    profile.TradeSeed = effectiveSeed ^ 0x517cc1b727220a95ULL;
  creature.SetNpcProfile(std::move(profile));
  creature.SetControlKind(ActorControlKind::AutonomousBot);

  if (grantStarterKit)
  {
    creature.GetInventory().ClearAll();
    ApplyRoleStarterKit(world, creature, resolvedRole);
  }

  // Rebind onto unified `"npc_role"` activity agent.
  const CreatureDefinition *def =
      world.GetCreatureDefinition(creature.GetTypeId());
  auto &director = world.GetCreatureActivityDirector();
  director.OnCreatureRemoved(creature.GetId());
  director.OnCreatureAdded(creature.GetId(), "npc_role",
                           def ? &def->behavior : nullptr);
  return true;
}

CreatureId UBotSpawnService::SpawnRoleBot(UWorld &world,
                                          const BotSpawnSpec &spec)
{
  const CreatureId id =
      world.SpawnCreature("bot", spec.BodyOrigin, "", spec.Source);
  if (id == 0)
    return 0;
  UCreature *creature = world.GetCreature(id);
  if (!creature)
    return 0;

  NpcProfile &profile = creature->GetNpcProfileMutable();
  profile.OwnerId = spec.OwnerId;
  profile.SettlementId = spec.SettlementId;
  if (spec.HomePos)
  {
    profile.HomePos = *spec.HomePos;
    profile.HasHome = true;
  }
  else
  {
    profile.HomePos = spec.BodyOrigin;
    profile.HasHome = true;
  }
  if (spec.WorkPos)
  {
    profile.WorkPos = *spec.WorkPos;
    profile.HasWork = true;
  }
  if (spec.BedPos)
  {
    profile.BedPos = *spec.BedPos;
    profile.HasBed = true;
  }
  profile.PatrolRoute = spec.PatrolRoute;

  ApplyRoleToCreature(world, *creature, spec.RoleId, spec.Seed,
                      spec.FactionOverride, true);
  return id;
}

} // namespace cutum
