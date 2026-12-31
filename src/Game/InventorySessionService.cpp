#include "Game/InventorySessionService.h"

#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureInventory.h"
#include "ResourcePacks/BlockNameUtil.h"
#include "World/Core/World.h"
#include "World/Raycast/BlockRaycast.h"

#include <algorithm>

namespace cutum
{

namespace
{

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

} // namespace

size_t UInventorySessionService::GetBarCount(UWorld *world,
                                             int hotbarCountSetting) const
{
  UCreatureInventory *inv = GetControlledInventory(world);
  if (!inv)
  {
    return 0;
  }
  const size_t wanted = static_cast<size_t>(hotbarCountSetting);
  inv->EnsureHotbarCount(wanted);
  return std::min(inv->GetHotbarCount(), wanted);
}

std::array<HotbarSlotView, 10>
UInventorySessionService::GetBarSlots(UWorld *world, size_t barIndex) const
{
  std::array<HotbarSlotView, 10> slots{};
  UCreatureInventory *inv = GetControlledInventory(world);
  if (!inv || barIndex >= inv->GetHotbarCount())
  {
    return slots;
  }
  const HotbarBar &bar = inv->GetHotbar(barIndex);
  const size_t activeBar = inv->GetActiveBarIndex();
  const size_t activeIndex = inv->GetActiveSlotIndex(barIndex);
  for (size_t i = 0; i < slots.size(); ++i)
  {
    const HotbarSlot &slot = bar.slots[i];
    if (!slot.empty && !slot.entry.Id.empty())
    {
      slots[i].Entry = slot.entry;
      slots[i].Id = slot.entry.Id;
      slots[i].label = HumanizeBlockName(slot.entry.Id);
      slots[i].entryKind = slot.entry.kind;
      slots[i].isBlock = (slot.entry.kind == InventoryEntryKind::Block);
      slots[i].wear = slot.entry.wear;
      slots[i].broken = slot.entry.broken;
      slots[i].CountLabel = slot.entry.IsCatalogReference()
                                ? ""
                                : std::to_string(slot.entry.count);
    }
    slots[i].selected = (barIndex == activeBar) && (i == activeIndex);
    if (barIndex == 0)
    {
      slots[i].hotkey = static_cast<int>(i);
    }
  }
  return slots;
}

size_t UInventorySessionService::GetActiveHotbarRow(const UWorld *world) const
{
  const auto *inv = GetControlledInventory(world);
  return inv ? inv->GetActiveBarIndex() : 0;
}

size_t UInventorySessionService::GetSelectedSlot(const UWorld *world,
                                                 size_t barIndex) const
{
  const auto *inv = GetControlledInventory(world);
  if (!inv)
  {
    return 0;
  }
  const size_t slot = inv->GetActiveSlotIndex(barIndex);
  return slot < 10 ? slot : 0;
}

void UInventorySessionService::SelectSlot(UWorld *world, size_t barIndex,
                                          size_t slotIndex) const
{
  if (UCreatureInventory *inv = GetControlledInventory(world))
  {
    if (world && (inv->GetActiveBarIndex() != barIndex ||
                  inv->GetActiveSlotIndex() != slotIndex))
    {
      world->CancelBreakSession();
    }
    inv->SetActiveSlot(barIndex, slotIndex);
  }
}

bool UInventorySessionService::AssignSlot(
    UWorld *world, int hotbarCountSetting, InventoryMode mode, size_t barIndex,
    size_t slotIndex, const InventoryEntryRef &entry,
    const SessionFeedbackSink &feedback) const
{
  UCreatureInventory *inv = GetControlledInventory(world);
  if (!inv)
  {
    return false;
  }
  inv->EnsureHotbarCount(static_cast<size_t>(hotbarCountSetting));
  const bool ok = mode == InventoryMode::Creative && entry.IsCatalogReference()
                      ? inv->AssignToHotbar(barIndex, slotIndex, entry)
                      : inv->AssignOwned(barIndex, slotIndex, entry);
  if (!ok)
  {
    feedback.Emit("Cannot assign: item unavailable or inventory full");
  }
  return ok;
}

void UInventorySessionService::BeginPendingAssignment(
    const InventoryEntryRef &entry)
{
  PendingAssignment = entry;
}

bool UInventorySessionService::HasPendingAssignment() const
{
  return PendingAssignment.has_value() && !PendingAssignment->empty;
}

bool UInventorySessionService::ApplyPendingAssignment(
    UWorld *world, int hotbarCountSetting, InventoryMode mode,
    WorldGameMode gameMode, const UContentTypeRegistry &catalog,
    size_t barIndex, size_t slotIndex, const SessionFeedbackSink &feedback)
{
  if (!PendingAssignment.has_value())
  {
    return false;
  }
  if (!CanAssignToHotbar(world, catalog, hotbarCountSetting, mode, gameMode,
                         *PendingAssignment, barIndex, slotIndex))
  {
    return false;
  }
  const bool ok = AssignSlot(world, hotbarCountSetting, mode, barIndex,
                             slotIndex, *PendingAssignment, feedback);
  if (ok)
  {
    SelectSlot(world, barIndex, slotIndex);
    PendingAssignment.reset();
  }
  return ok;
}

void UInventorySessionService::ClearPendingAssignment()
{
  PendingAssignment.reset();
}

bool UInventorySessionService::OnPrimaryHotbarKey(
    UWorld *world, int hotbarCountSetting, InventoryMode mode,
    WorldGameMode gameMode, const UContentTypeRegistry &catalog, int slotIndex,
    const SessionFeedbackSink &feedback)
{
  if (slotIndex < 0 || slotIndex >= 10)
  {
    return false;
  }
  if (HasPendingAssignment())
  {
    const auto *inventory = GetControlledInventory(world);
    return ApplyPendingAssignment(
        world, hotbarCountSetting, mode, gameMode, catalog,
        inventory ? inventory->GetActiveBarIndex() : 0,
        static_cast<size_t>(slotIndex), feedback);
  }
  auto *inv = GetControlledInventory(world);
  SelectSlot(world, inv ? inv->GetActiveBarIndex() : 0,
             static_cast<size_t>(slotIndex));
  return true;
}

InventoryEntryRef
UInventorySessionService::GetHotbarEntryRef(const UWorld *world,
                                            size_t barIndex,
                                            size_t slotIndex) const
{
  InventoryEntryRef entry;
  const auto *inv = GetControlledInventory(world);
  if (!inv || barIndex >= inv->GetHotbarCount() || slotIndex >= 10)
  {
    return entry;
  }
  const HotbarSlot &slot = inv->GetHotbar(barIndex).slots[slotIndex];
  return (slot.empty || slot.entry.empty) ? entry : slot.entry;
}

InventoryEntryRef
UInventorySessionService::GetArmorEntryRef(const UWorld *world,
                                           size_t armorSlot) const
{
  InventoryEntryRef entry;
  const auto *inv = GetControlledInventory(world);
  if (!inv || armorSlot >= UCreatureInventory::kArmorSlotCount)
  {
    return entry;
  }
  return inv->GetEquippedArmor(armorSlot);
}

InventoryEntryRef
UInventorySessionService::GetOffhandEntryRef(const UWorld *world) const
{
  InventoryEntryRef entry;
  const auto *inv = GetControlledInventory(world);
  return inv ? inv->GetEquippedOffhand() : entry;
}

void UInventorySessionService::DeleteCreativeAssignment(UWorld *world)
{
  auto *inv = GetControlledInventory(world);
  if (!inv || !inv->IsCreative())
  {
    return;
  }
  const size_t row = inv->GetActiveBarIndex();
  const size_t slot = inv->GetActiveSlotIndex();
  if (!inv->GetSlot(row * 10 + slot).IsCatalogReference())
  {
    return;
  }
  CancelDrag();
  inv->ClearHotbarSlot(row, slot);
}

bool UInventorySessionService::PickBlockUnderCrosshair(
    UWorld *world, const SessionFeedbackSink &feedback) const
{
  if (!world)
  {
    return false;
  }
  const bool creative = world->GetGameMode() == WorldGameMode::Creative;
  auto *actor = world->GetControlledCreature();
  PlayerAimRay aim;
  if (!actor || actor->CarryHandCount || !world->GetPlayerAimRay(aim))
  {
    return false;
  }
  auto hit = world->RaycastAimBlock(aim, world->GetPlayerBlockReach(),
                                    BlockRaycastTargetMode::Pointable);
  if (!hit)
  {
    return false;
  }
  const auto id = world->GetBlockRegistry().GetTypeNameById(
      world->GetBlockWorld().GetBlock(hit->blockPos));
  auto &inv = actor->GetInventory();
  // In both Creative and Survival, pick an already-owned matching block slot.
  for (size_t i = 0; i < 40; ++i)
  {
    if (!inv.GetSlot(i).empty && inv.GetSlot(i).Id == id &&
        inv.GetSlot(i).kind == InventoryEntryKind::Block)
    {
      if (i < 10 || creative)
      {
        inv.SetActiveSlot(i / 10, i % 10);
      }
      else
      {
        const size_t active =
            inv.GetActiveBarIndex() * 10 + inv.GetActiveSlotIndex();
        inv.Move(i, active);
      }
      return true;
    }
  }
  if (!creative)
  {
    return false;
  }
  InventoryEntryRef ref;
  ref.empty = false;
  ref.kind = InventoryEntryKind::Block;
  ref.Id = id;
  ref.count = 1;
  ref.form = InventoryEntryForm::CatalogReference;
  auto assign = [&](size_t i)
  {
    inv.AssignToHotbar(i / 10, i % 10, ref);
    inv.SetActiveSlot(i / 10, i % 10);
    return true;
  };
  const size_t active = inv.GetActiveBarIndex() * 10 + inv.GetActiveSlotIndex();
  if (inv.GetSlot(active).empty || inv.GetSlot(active).IsCatalogReference())
  {
    return assign(active);
  }
  for (size_t i = 0; i < 40; ++i)
  {
    if (inv.GetSlot(i).empty)
    {
      return assign(i);
    }
  }
  feedback.Emit("Inventory full: free a slot to pick this block", 2.f);
  return false;
}

void UInventorySessionService::SortInventory(UWorld *world)
{
  CancelDrag();
  if (auto *inv = GetControlledInventory(world))
  {
    inv->Sort();
  }
}

void UInventorySessionService::RecoverInventory(
    UWorld *world, size_t index, const SessionFeedbackSink &feedback)
{
  CancelDrag();
  if (auto *inv = GetControlledInventory(world))
  {
    auto recover = [&](size_t slot)
    {
      if (slot >= inv->GetRecovery().size())
      {
        return;
      }
      const auto &entry = inv->GetRecovery()[slot];
      if (entry.kind == InventoryEntryKind::Block &&
          world->GetBlockRegistry().GetPackBlockIdByTypeName(entry.Id) ==
              BLOCK_AIR)
      {
        feedback.Emit(
            "Restore the missing resource pack before recovering this item");
        return;
      }
      const auto result = inv->Recover(slot);
      if (!result)
      {
        feedback.Emit(result.reason);
      }
    };
    if (index != static_cast<size_t>(-1))
    {
      recover(index);
      return;
    }
    for (size_t i = inv->GetRecovery().size(); i-- > 0;)
    {
      recover(i);
    }
  }
}

} // namespace cutum
