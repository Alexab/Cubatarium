#include "Game/InventorySessionService.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Game/ModePolicy.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"

#include <algorithm>
#include <functional>
#include <iostream>

namespace cutum
{

namespace
{

const UCreatureInventory *GetControlledInventory(const UWorld *world)
{
  if (!world)
  {
    return nullptr;
  }
  if (const UCreature *creature = world->GetControlledCreature())
  {
    return &creature->GetInventory();
  }
  return nullptr;
}

InventoryEntryKind CatalogEntryKind(ContentKind kind)
{
  switch (kind)
  {
  case ContentKind::Block:
    return InventoryEntryKind::Block;
  case ContentKind::Object:
    return InventoryEntryKind::Object;
  case ContentKind::UCreature:
    return InventoryEntryKind::UCreature;
  case ContentKind::Skin:
    return InventoryEntryKind::Skin;
  case ContentKind::Item:
    return InventoryEntryKind::Item;
  }
  return InventoryEntryRef{}.kind;
}

bool IsOwnedCatalogSlot(const HotbarSlot &slot, InventoryEntryKind kind,
                        const std::string &id)
{
  return !slot.empty && !slot.entry.empty && slot.entry.kind == kind &&
         slot.entry.Id == id;
}

} // namespace

std::vector<InventoryGroupView>
UInventorySessionService::GetGroups(const UContentTypeRegistry &catalog,
                                    ContentKind tab, InventoryMode mode) const
{
  std::vector<InventoryGroupView> groups;
  const auto ids = catalog.GetTypeIds(tab);
  for (const std::string &id : ids)
  {
    const auto entries = catalog.GetEntries(tab, id);
    if (mode == InventoryMode::Owned && entries.empty())
    {
      continue;
    }
    groups.push_back({id, catalog.GetTypeDisplayName(id), 0});
  }
  std::stable_sort(groups.begin(), groups.end(),
                   [](const InventoryGroupView &a, const InventoryGroupView &b)
                   {
                     if (a.Id == "misc")
                     {
                       return false;
                     }
                     if (b.Id == "misc")
                     {
                       return true;
                     }
                     return a.label < b.label;
                   });
  return groups;
}

size_t UInventorySessionService::GetInventorySignature(const UWorld *world) const
{
  const auto *inv = GetControlledInventory(world);
  if (!inv)
  {
    return 0;
  }
  size_t signature = inv->IsCreative() ? 1 : 0;
  auto mix = [&](size_t value)
  { signature ^= value + 0x9e3779b9u + (signature << 6) + (signature >> 2); };
  for (const auto &row : inv->GetHotbars())
  {
    for (const auto &slot : row.slots)
    {
      const auto &e = slot.entry;
      mix(e.instanceId);
      mix(static_cast<size_t>(e.form));
      mix(std::hash<std::string>{}(e.Id));
      mix(static_cast<size_t>(e.count));
      mix(std::hash<float>{}(e.wear));
      mix(e.broken);
      mix(static_cast<size_t>(e.contentsUnits));
    }
  }
  return signature;
}

bool UInventorySessionService::HasEntries(const UWorld *world,
                                          const UContentTypeRegistry &catalog,
                                          ContentKind tab,
                                          const std::string &groupId,
                                          InventoryMode mode) const
{
  const auto &entries = catalog.GetEntriesView(tab, groupId);
  if (mode == InventoryMode::Creative || tab == ContentKind::UCreature ||
      tab == ContentKind::Skin)
  {
    return !entries.empty();
  }
  const auto *inventory = GetControlledInventory(world);
  if (!inventory)
  {
    return false;
  }
  const auto kind = CatalogEntryKind(tab);
  for (const auto &entry : entries)
  {
    for (const auto &row : inventory->GetHotbars())
    {
      for (const auto &slot : row.slots)
      {
        if (IsOwnedCatalogSlot(slot, kind, entry.Id))
        {
          return true;
        }
      }
    }
  }
  return false;
}

std::vector<InventoryEntryView> UInventorySessionService::GetEntries(
    const UWorld *world, const UContentTypeRegistry &catalog, ContentKind tab,
    const std::string &groupId, InventoryMode mode) const
{
  std::vector<InventoryEntryView> result;
  const auto &entries = catalog.GetEntriesView(tab, groupId);
  const auto kind = CatalogEntryKind(tab);
  const UCreatureInventory *creatureInv = GetControlledInventory(world);
  const std::map<std::string, int> *inv =
      creatureInv ? &creatureInv->GetStorage() : nullptr;
  for (const auto &e : entries)
  {
    InventoryEntryRef ref;
    ref.kind = kind;
    ref.Id = e.Id;
    ref.empty = false;
    if (tab == ContentKind::UCreature || tab == ContentKind::Skin)
    {
      ref.count = 1;
      ref.form = InventoryEntryForm::CatalogReference;
      result.push_back({ref, e.displayName});
      continue;
    }
    if (mode == InventoryMode::Owned && creatureInv)
    {
      for (const auto &row : creatureInv->GetHotbars())
      {
        for (const auto &slot : row.slots)
        {
          if (IsOwnedCatalogSlot(slot, kind, e.Id))
          {
            result.push_back({slot.entry, e.displayName});
          }
        }
      }
      continue;
    }
    if (mode == InventoryMode::Creative)
    {
      ref.form = InventoryEntryForm::CatalogReference;
      ref.count = 1;
      result.push_back({ref, e.displayName});
      continue;
    }
    ref.count = 0;
    if (inv)
    {
      const auto it = inv->find(e.Id);
      if (it != inv->end())
      {
        ref.count = it->second;
      }
    }
    if (mode == InventoryMode::Owned && ref.count == 0)
    {
      continue;
    }
    result.push_back({ref, e.displayName});
  }
  std::sort(result.begin(), result.end(),
            [](const InventoryEntryView &a, const InventoryEntryView &b)
            {
              if (a.label == b.label)
              {
                return a.ref.Id < b.ref.Id;
              }
              return a.label < b.label;
            });
  return result;
}

bool UInventorySessionService::CanAssignToHotbar(
    const UWorld *world, const UContentTypeRegistry &catalog,
    int hotbarCountSetting, InventoryMode inventoryMode, WorldGameMode gameMode,
    const InventoryEntryRef &entry, size_t barIndex, size_t slotIndex) const
{
  if (entry.empty || entry.Id.empty() || slotIndex >= 10)
  {
    return false;
  }
  const UCreatureInventory *creatureInv = GetControlledInventory(world);
  if (!creatureInv)
  {
    return false;
  }
  const_cast<UCreatureInventory *>(creatureInv)
      ->EnsureHotbarCount(static_cast<size_t>(hotbarCountSetting));
  if (barIndex >= creatureInv->GetHotbarCount() || !world)
  {
    return false;
  }

  switch (entry.kind)
  {
  case InventoryEntryKind::Block:
    if (world->GetBlockRegistry().GetPackBlockIdByTypeName(entry.Id) ==
        BLOCK_AIR)
    {
      std::cerr
          << "GameSession: block not in registry, hotbar assign rejected: "
          << entry.Id << std::endl;
      return false;
    }
    if (inventoryMode == InventoryMode::Owned)
    {
      const auto &storage = creatureInv->GetStorage();
      const auto it = storage.find(entry.Id);
      return it != storage.end() && it->second != 0;
    }
    return true;

  case InventoryEntryKind::Item:
  {
    const UItemDefinitionStorage *items = world->GetItemDefinitionStorage();
    if (!items || items->Get(entry.Id) == nullptr)
    {
      return false;
    }
    if (inventoryMode == InventoryMode::Owned)
    {
      const auto &storage = creatureInv->GetStorage();
      const auto it = storage.find(entry.Id);
      return it != storage.end() && it->second != 0;
    }
    return true;
  }

  case InventoryEntryKind::Object:
  {
    bool inCatalog = false;
    for (const auto &typeId : catalog.GetTypeIds(ContentKind::Object))
    {
      for (const auto &e : catalog.GetEntries(ContentKind::Object, typeId))
      {
        if (e.Id == entry.Id)
        {
          inCatalog = true;
          break;
        }
      }
      if (inCatalog)
      {
        break;
      }
    }
    if (!inCatalog)
    {
      return false;
    }
    if (inventoryMode == InventoryMode::Owned)
    {
      const auto &storage = creatureInv->GetStorage();
      const auto it = storage.find(entry.Id);
      return it != storage.end() && it->second != 0;
    }
    return true;
  }

  case InventoryEntryKind::UCreature:
  case InventoryEntryKind::Skin:
  {
    if (inventoryMode == InventoryMode::Owned &&
        !ModePolicy::AllowsMobSpawnFromPalette(gameMode))
    {
      return false;
    }
    const ContentKind tab = (entry.kind == InventoryEntryKind::Skin)
                                ? ContentKind::Skin
                                : ContentKind::UCreature;
    for (const auto &typeId : catalog.GetTypeIds(tab))
    {
      for (const auto &e : catalog.GetEntries(tab, typeId))
      {
        if (e.Id == entry.Id)
        {
          return true;
        }
      }
    }
    const auto &inv = creatureInv->GetStorage();
    const auto it = inv.find(entry.Id);
    return it != inv.end() && it->second != 0;
  }

  default:
    return false;
  }
}

} // namespace cutum
