#include "Game/InventorySessionService.h"

#include "Audio/AudioApi.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "Game/Inventory/InventoryOperations.h"
#include "Items/ItemDefinitionStorage.h"
#include "World/Core/World.h"
#include "World/Items/WorldItemSystem.h"
#include "World/Raycast/BlockRaycast.h"

#include <algorithm>

namespace cutum
{

namespace
{

void PostInventoryClickAudio(AudioEventKind kind)
{
  UAudioEvent audio;
  audio.Kind = kind;
  UAudioApi::Post(audio);
}

UCreatureInventory *GetControlledInventory(UWorld *world)
{
  if (!world)
  {
    return nullptr;
  }
  if (UCreature *creature = world->GetControlledCreature())
  {
    auto &inv = creature->GetInventory();
    inv.SetItemDefinitions(world->GetItemDefinitionStorage());
    inv.SetCreative(world->GetGameMode() == WorldGameMode::Creative);
    return &inv;
  }
  return nullptr;
}

bool SameSlotAddress(const SlotAddress &a, const SlotAddress &b)
{
  if (a.surface != b.surface)
  {
    return false;
  }
  if (a.surface == SlotSurface::Hotbar)
  {
    return a.bar == b.bar && a.slot == b.slot;
  }
  if (a.surface == SlotSurface::PaletteGrid)
  {
    return a.paletteKind == b.paletteKind && a.entryId == b.entryId;
  }
  if (a.surface == SlotSurface::CharacterArmor)
  {
    return a.slot == b.slot;
  }
  return true;
}

} // namespace

void UInventorySessionService::BeginDragFromSlot(
    UWorld *world, const SlotAddress &source, const InventoryEntryRef &entry)
{
  if (entry.empty)
  {
    return;
  }
  PendingAssignment.reset();
  Drag.Active = true;
  Drag.entry = entry;
  Drag.source = source;
  if (auto *inv = GetControlledInventory(world))
  {
    Drag.sourceRevision = inv->GetRevision();
    Drag.sourceCreative = inv->IsCreative();
  }
  if (world && world->GetControlledCreature())
  {
    Drag.sourceOwner = world->GetControlledCreature()->GetId();
  }
  PostInventoryClickAudio(AudioEventKind::UiClick);
}

bool UInventorySessionService::DropOnSlot(UWorld *world,
                                          const SlotAddress &target, int units,
                                          const SessionFeedbackSink &feedback)
{
  if (!Drag.Active || target.surface == SlotSurface::None)
  {
    CancelDrag();
    return false;
  }
  const DragState drag = Drag;
  CancelDrag();
  auto *inventory = GetControlledInventory(world);
  const auto *items = world ? world->GetItemDefinitionStorage() : nullptr;
  if (!inventory || !items)
  {
    return false;
  }
  if (drag.source.surface == SlotSurface::PaletteGrid &&
      !inventory->IsCreative())
  {
    return false;
  }
  if (drag.source.surface != SlotSurface::PaletteGrid &&
      (!UInventoryOperations::Matches(*inventory, drag.sourceRevision,
                                      drag.sourceCreative) ||
       !world->GetControlledCreature() ||
       world->GetControlledCreature()->GetId() != drag.sourceOwner))
  {
    return false;
  }
  if (SameSlotAddress(target, drag.source))
  {
    return true;
  }
  auto trial = *inventory;
  auto destination = target;
  const auto entry = drag.entry;
  if (destination.surface == SlotSurface::CharacterDoll)
  {
    const auto *def =
        entry.kind == InventoryEntryKind::Item ? items->Get(entry.Id) : nullptr;
    if (def && !def->Armor.Slots.empty())
    {
      const char *names[] = {"head", "chest", "legs", "feet"};
      for (size_t i = 0; i < 4; ++i)
      {
        if (def->Armor.Slots.front() == names[i])
        {
          destination.surface = SlotSurface::CharacterArmor;
          destination.slot = i;
          break;
        }
      }
    }
    if (destination.surface == SlotSurface::CharacterDoll)
    {
      destination.surface = SlotSurface::Hotbar;
      destination.bar = trial.GetActiveBarIndex();
      destination.slot = trial.GetActiveSlotIndex();
    }
  }
  const auto releaseSource = [&]()
  {
    if (drag.source.surface == SlotSurface::CharacterArmor)
    {
      trial.UnequipArmor(drag.source.slot, *items);
      return trial.GetEquippedArmor(drag.source.slot).empty;
    }
    if (drag.source.surface == SlotSurface::CharacterOffhand)
    {
      trial.UnequipOffhand(*items);
      return trial.GetEquippedOffhand().empty;
    }
    return true;
  };
  bool ok = false;
  if (destination.surface == SlotSurface::Hotbar)
  {
    if (drag.source.surface == SlotSurface::Hotbar)
    {
      const size_t from = drag.source.bar * 10 + drag.source.slot;
      const auto actual = trial.GetSlot(from);
      if (actual.instanceId != entry.instanceId || actual.empty)
      {
        return false;
      }
      int amount = units > 0 ? std::min(units, entry.count) : entry.count;
      auto result = trial.Move(from, destination.bar * 10 + destination.slot,
                               actual.count == amount ? -1 : amount);
      ok = result.transferred > 0;
      if (ok && amount < entry.count && !trial.GetSlot(from).empty)
      {
        Drag = drag;
        Drag.entry = trial.GetSlot(from);
        Drag.entry.count = entry.count - result.transferred;
      }
    }
    else if (releaseSource())
    {
      ok = drag.source.surface == SlotSurface::PaletteGrid && trial.IsCreative()
               ? trial.AssignToHotbar(destination.bar, destination.slot, entry)
               : trial.AssignOwned(destination.bar, destination.slot, entry);
    }
    if (ok)
    {
      trial.SetActiveSlot(destination.bar, destination.slot);
    }
  }
  else if (destination.surface == SlotSurface::CharacterArmor)
  {
    if (releaseSource())
    {
      ok = trial.EquipArmor(destination.slot, entry, *items);
    }
  }
  else if (destination.surface == SlotSurface::CharacterOffhand)
  {
    if (releaseSource())
    {
      ok = trial.EquipOffhand(entry, *items);
    }
  }
  else if (destination.surface == SlotSurface::BackpackReturn)
  {
    if (drag.source.surface == SlotSurface::Hotbar)
    {
      for (size_t i = 10; i < UCreatureInventory::kSlotCount; ++i)
      {
        if (trial.GetSlot(i).empty)
        {
          ok = static_cast<bool>(
              trial.Move(drag.source.bar * 10 + drag.source.slot, i));
          break;
        }
      }
    }
    else
    {
      ok = releaseSource();
    }
  }
  if (ok)
  {
    *inventory = std::move(trial);
    PostInventoryClickAudio(AudioEventKind::UiClick);
  }
  else
  {
    feedback.Emit("Cannot move or equip: check compatibility and free space");
  }
  return ok;
}

void UInventorySessionService::InventoryClick(
    UWorld *world, size_t slot, bool half, bool quick, bool collect,
    const SessionFeedbackSink &feedback)
{
  auto *inv = GetControlledInventory(world);
  if (!inv || slot >= 40)
  {
    return;
  }
  SlotAddress address;
  address.surface = SlotSurface::Hotbar;
  address.bar = slot / 10;
  address.slot = slot % 10;
  if (collect && IsDragging() && SameSlotAddress(Drag.source, address))
  {
    CancelDrag();
    inv->CollectMatching(slot);
    return;
  }
  if (IsDragging())
  {
    DropOnSlot(world, address, half ? 1 : -1, feedback);
    return;
  }
  const auto entry = inv->GetSlot(slot);
  if (entry.empty)
  {
    return;
  }
  if (collect)
  {
    inv->CollectMatching(slot);
    return;
  }
  if (quick)
  {
    const auto *items = world->GetItemDefinitionStorage();
    const auto *def =
        entry.kind == InventoryEntryKind::Item ? items->Get(entry.Id) : nullptr;
    if (def && !def->Armor.Slots.empty())
    {
      const char *names[] = {"head", "chest", "legs", "feet"};
      for (size_t i = 0; i < 4; ++i)
      {
        if (def->Armor.Slots.front() == names[i])
        {
          inv->EquipArmor(i, entry, *items);
          return;
        }
      }
    }
    inv->QuickMove(slot);
    return;
  }
  auto selection = entry;
  if (half && selection.count > 0)
  {
    selection.count = (selection.count + 1) / 2;
  }
  BeginDragFromSlot(world, address, selection);
}

void UInventorySessionService::DiscardInventory(
    UWorld *world, const SessionFeedbackSink &feedback)
{
  auto *inv = GetControlledInventory(world);
  auto *actor = world ? world->GetControlledCreature() : nullptr;
  if (!inv || !actor)
  {
    return;
  }
  SlotSurface surface = SlotSurface::Hotbar;
  size_t index = inv->GetActiveBarIndex() * 10 + inv->GetActiveSlotIndex();
  int count = 1;
  if (Drag.Active)
  {
    if (!UInventoryOperations::Matches(*inv, Drag.sourceRevision,
                                       Drag.sourceCreative) ||
        Drag.sourceOwner != actor->GetId())
    {
      CancelDrag();
      return;
    }
    surface = Drag.source.surface;
    index = surface == SlotSurface::Hotbar
                ? Drag.source.bar * 10 + Drag.source.slot
                : Drag.source.slot;
    count = std::max(1, Drag.entry.count);
  }
  InventoryEntryRef actual;
  if (surface == SlotSurface::Hotbar)
  {
    actual = inv->GetSlot(index);
  }
  else if (surface == SlotSurface::CharacterArmor)
  {
    actual = inv->GetEquippedArmor(index);
  }
  else if (surface == SlotSurface::CharacterOffhand)
  {
    actual = inv->GetEquippedOffhand();
  }
  else
  {
    return;
  }
  if (actual.empty || (actual.kind != InventoryEntryKind::Item &&
                       actual.kind != InventoryEntryKind::Block))
  {
    return;
  }
  auto &physics = UWorldItemSystem::Instance();
  if (!physics.CanActivate() || !physics.ReserveDrops(1))
  {
    feedback.Emit("Physical body budget is busy");
    return;
  }
  std::string reason;
  auto publish = [&](const InventoryEntryRef &out)
  { return physics.DropFromActor(*world, *actor, out, reason); };
  const auto result =
      surface == SlotSurface::Hotbar
          ? UInventoryOperations::TransferToWorld(*inv, index, count, publish)
          : UInventoryOperations::TransferEquipmentToWorld(
                *inv, surface == SlotSurface::CharacterOffhand, index, publish);
  if (result)
  {
    CancelDrag();
  }
  else
  {
    feedback.Emit(reason.empty() ? result.reason : reason);
  }
}

} // namespace cutum
