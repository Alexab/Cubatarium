#pragma once
#include "Audio/AudioApi.h"
#include "Game/Inventory/InventoryTypes.h"
namespace cutum
{
// The caller owns the transaction: post only after committing its inventory.
// Item ids must come from the immutable definition, not the cleared slot.
template <class Creature>
inline void PostBreakAudio(const Creature &owner, std::string_view item)
{
  UAudioEvent ev;
  ev.Kind = AudioEventKind::BreakItem;
  ev.SetSubject(item);
  ev.EntityId = static_cast<uint32_t>(owner.GetId());
  auto p = owner.GetBodyOrigin();
  ev.X = p.x;
  ev.Y = p.y;
  ev.Z = p.z;
  UAudioApi::Post(ev);
}
// Both break policies are audible. ApplyItemWear itself returns true only
// for Destroy, and false for Broken as well as for ordinary wear.
template <class Wear>
bool BreaksOnWear(const InventoryEntryRef &item, Wear apply)
{
  if (item.empty || item.broken)
    return false;
  apply();
  return item.empty || item.broken;
}
} // namespace cutum
