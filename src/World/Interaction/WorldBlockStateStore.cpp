#include "World/Interaction/WorldBlockStateStore.h"
#include "Creatures/Core/CreatureInventory.h"
#include <algorithm>
#include <limits>
#include <nlohmann/json.hpp>

namespace cutum
{

namespace
{

nlohmann::json PosJson(const glm::ivec3 &p) { return {p.x, p.y, p.z}; }

bool ReadPosJson(const nlohmann::json &j, glm::ivec3 &out)
{
  if (!j.is_array() || j.size() < 3 || !j[0].is_number_integer() ||
      !j[1].is_number_integer() || !j[2].is_number_integer())
    return false;
  out = glm::ivec3(j[0].get<int>(), j[1].get<int>(), j[2].get<int>());
  return true;
}

const char *EntryKindToString(InventoryEntryKind k) noexcept
{
  switch (k)
  {
  case InventoryEntryKind::Block:
    return "block";
  case InventoryEntryKind::Object:
    return "object";
  case InventoryEntryKind::UCreature:
    return "creature";
  case InventoryEntryKind::Skin:
    return "skin";
  case InventoryEntryKind::Item:
  default:
    return "item";
  }
}

InventoryEntryKind ParseEntryKind(const std::string &s) noexcept
{
  if (s == "block")
    return InventoryEntryKind::Block;
  if (s == "object")
    return InventoryEntryKind::Object;
  if (s == "creature")
    return InventoryEntryKind::UCreature;
  if (s == "skin")
    return InventoryEntryKind::Skin;
  return InventoryEntryKind::Item;
}

} // namespace

void UWorldBlockStateStore::BumpRevision(const glm::ivec3 &pos,
                                         BlockStateKind kind)
{
  ++StateRevision;
  if (OnChanged)
    OnChanged(pos, kind, StateRevision);
}

bool UWorldBlockStateStore::IsDoorOpen(const glm::ivec3 &pos) const noexcept
{
  if (OpenDoorCount == 0)
    return false;
  if (const auto it = Doors.find(pos); it != Doors.end() && it->second.Open)
    return true;
  const glm::ivec3 below(pos.x, pos.y - 1, pos.z);
  if (const auto it = Doors.find(below);
      it != Doors.end() && it->second.Open && it->second.DoubleTall)
    return true;
  return false;
}

const DoorBlockState *
UWorldBlockStateStore::GetDoor(const glm::ivec3 &pos) const noexcept
{
  const auto it = Doors.find(pos);
  return it == Doors.end() ? nullptr : &it->second;
}

DoorBlockState *
UWorldBlockStateStore::GetDoorMutable(const glm::ivec3 &pos) noexcept
{
  const auto it = Doors.find(pos);
  return it == Doors.end() ? nullptr : &it->second;
}

void UWorldBlockStateStore::DeferDoorClose(const glm::ivec3 &basePos,
                                           float extraSec)
{
  const auto it = Doors.find(basePos);
  if (it == Doors.end())
    return;
  if (!it->second.Open)
  {
    it->second.Open = true;
    ++OpenDoorCount;
  }
  it->second.AutoCloseTimerSec = std::max(0.25f, extraSec);
}

bool UWorldBlockStateStore::SetDoorOpen(const glm::ivec3 &basePos, bool open,
                                        CreatureId actorId, float autoCloseSec,
                                        bool doubleTall)
{
  auto &door = Doors[basePos];
  const bool wasOpen = door.Open;
  door.Open = open;
  door.DoubleTall = doubleTall;
  door.LastActorId = actorId;
  door.AutoCloseTimerSec = open ? std::max(0.f, autoCloseSec) : 0.f;
  if (!wasOpen && open)
    ++OpenDoorCount;
  else if (wasOpen && !open && OpenDoorCount > 0)
    --OpenDoorCount;
  if (wasOpen != open)
    BumpRevision(basePos, BlockStateKind::Door);
  return door.Open;
}

bool UWorldBlockStateStore::ToggleDoor(const glm::ivec3 &basePos,
                                       CreatureId actorId, float autoCloseSec,
                                       bool doubleTall)
{
  const auto it = Doors.find(basePos);
  const bool next = (it == Doors.end()) ? true : !it->second.Open;
  return SetDoorOpen(basePos, next, actorId, autoCloseSec, doubleTall);
}

void UWorldBlockStateStore::RemoveDoor(const glm::ivec3 &basePos)
{
  const auto it = Doors.find(basePos);
  if (it == Doors.end())
    return;
  if (it->second.Open && OpenDoorCount > 0)
    --OpenDoorCount;
  Doors.erase(it);
  BumpRevision(basePos, BlockStateKind::Door);
}

void UWorldBlockStateStore::RegisterBed(const glm::ivec3 &pos,
                                        uint64_t settlementId)
{
  auto &bed = Beds[pos];
  if (settlementId != 0)
    bed.SettlementId = settlementId;
  BumpRevision(pos, BlockStateKind::Bed);
}

const BedBlockState *
UWorldBlockStateStore::GetBed(const glm::ivec3 &pos) const noexcept
{
  const auto it = Beds.find(pos);
  return it == Beds.end() ? nullptr : &it->second;
}

bool UWorldBlockStateStore::ClaimBed(const glm::ivec3 &pos,
                                     CreatureId creatureId)
{
  if (creatureId == 0)
    return false;
  auto &bed = Beds[pos];
  if (bed.ClaimedBy != 0 && bed.ClaimedBy != creatureId)
    return false;
  bed.ClaimedBy = creatureId;
  BumpRevision(pos, BlockStateKind::Bed);
  return true;
}

bool UWorldBlockStateStore::SetBedOccupied(const glm::ivec3 &pos,
                                           CreatureId creatureId, bool occupied)
{
  auto &bed = Beds[pos];
  if (occupied)
  {
    if (bed.OccupiedBy != 0 && bed.OccupiedBy != creatureId)
      return false;
    bed.OccupiedBy = creatureId;
    if (bed.ClaimedBy == 0)
      bed.ClaimedBy = creatureId;
  }
  else
  {
    if (bed.OccupiedBy == creatureId || creatureId == 0)
      bed.OccupiedBy = 0;
  }
  BumpRevision(pos, BlockStateKind::Bed);
  return true;
}

std::optional<glm::ivec3>
UWorldBlockStateStore::FindUnclaimedBed(const glm::vec3 &nearPos,
                                        float radius) const
{
  std::optional<glm::ivec3> best;
  float bestDistSq = radius * radius;
  for (const auto &[pos, bed] : Beds)
  {
    if (bed.ClaimedBy != 0)
      continue;
    const glm::vec3 d(static_cast<float>(pos.x) + 0.5f - nearPos.x,
                      static_cast<float>(pos.y) - nearPos.y,
                      static_cast<float>(pos.z) + 0.5f - nearPos.z);
    const float distSq = d.x * d.x + d.y * d.y + d.z * d.z;
    if (distSq <= bestDistSq)
    {
      bestDistSq = distSq;
      best = pos;
    }
  }
  return best;
}

void UWorldBlockStateStore::ReleaseBedsForCreature(CreatureId creatureId)
{
  if (creatureId == 0)
    return;
  for (auto &[pos, bed] : Beds)
  {
    bool changed = false;
    if (bed.ClaimedBy == creatureId)
    {
      bed.ClaimedBy = 0;
      changed = true;
    }
    if (bed.OccupiedBy == creatureId)
    {
      bed.OccupiedBy = 0;
      changed = true;
    }
    if (changed)
      BumpRevision(pos, BlockStateKind::Bed);
  }
}

void UWorldBlockStateStore::RemapBedOwner(CreatureId oldId, CreatureId newId)
{
  if (oldId == 0 || newId == 0 || oldId == newId)
    return;
  for (auto &[pos, bed] : Beds)
  {
    bool changed = false;
    if (bed.ClaimedBy == oldId)
    {
      bed.ClaimedBy = newId;
      changed = true;
    }
    if (bed.OccupiedBy == oldId)
    {
      bed.OccupiedBy = newId;
      changed = true;
    }
    if (changed)
      BumpRevision(pos, BlockStateKind::Bed);
  }
}

ChestBlockState &UWorldBlockStateStore::EnsureChest(const glm::ivec3 &pos,
                                                    uint64_t settlementId)
{
  auto [it, inserted] = Chests.try_emplace(pos);
  if (inserted)
  {
    it->second.OwnerSettlementId = settlementId;
    it->second.Slots.resize(ChestBlockState::kSlotCount);
    BumpRevision(pos, BlockStateKind::Chest);
  }
  else if (settlementId != 0 && it->second.OwnerSettlementId == 0)
  {
    it->second.OwnerSettlementId = settlementId;
    BumpRevision(pos, BlockStateKind::Chest);
  }
  return it->second;
}

const ChestBlockState *
UWorldBlockStateStore::GetChest(const glm::ivec3 &pos) const noexcept
{
  const auto it = Chests.find(pos);
  return it == Chests.end() ? nullptr : &it->second;
}

bool UWorldBlockStateStore::TryLockChest(const glm::ivec3 &pos,
                                         CreatureId viewerId)
{
  if (viewerId == 0)
    return false;
  auto &chest = EnsureChest(pos);
  if (chest.LockedByViewer != 0 && chest.LockedByViewer != viewerId)
    return false;
  chest.LockedByViewer = viewerId;
  BumpRevision(pos, BlockStateKind::Chest);
  return true;
}

void UWorldBlockStateStore::UnlockChest(const glm::ivec3 &pos,
                                        CreatureId viewerId)
{
  const auto it = Chests.find(pos);
  if (it == Chests.end())
    return;
  if (viewerId == 0 || it->second.LockedByViewer == viewerId)
  {
    it->second.LockedByViewer = 0;
    BumpRevision(pos, BlockStateKind::Chest);
  }
}

CreatureId
UWorldBlockStateStore::GetChestLocker(const glm::ivec3 &pos) const noexcept
{
  const auto it = Chests.find(pos);
  return it == Chests.end() ? 0 : it->second.LockedByViewer;
}

int UWorldBlockStateStore::DepositItem(const glm::ivec3 &pos,
                                       InventoryEntryKind kind,
                                       const std::string &itemId, int count,
                                       CreatureId actorId)
{
  if (itemId.empty() || count <= 0)
    return 0;
  auto &chest = EnsureChest(pos);
  if (chest.LockedByViewer != 0 && actorId != 0 &&
      chest.LockedByViewer != actorId)
    return 0;

  constexpr int kStackLimit = 64;
  int remaining = count;
  for (auto &slot : chest.Slots)
  {
    if (!slot.empty && slot.kind == kind && slot.Id == itemId &&
        slot.count < kStackLimit)
    {
      const int add = std::min(remaining, kStackLimit - slot.count);
      slot.count += add;
      remaining -= add;
      if (remaining == 0)
        break;
    }
  }
  if (remaining > 0)
  {
    for (auto &slot : chest.Slots)
    {
      if (slot.empty)
      {
        const int add = std::min(remaining, kStackLimit);
        slot = InventoryEntryRef{};
        slot.kind = kind;
        slot.Id = itemId;
        slot.count = add;
        slot.empty = false;
        remaining -= add;
        if (remaining == 0)
          break;
      }
    }
  }
  const int deposited = count - remaining;
  if (deposited > 0)
    BumpRevision(pos, BlockStateKind::Chest);
  return deposited;
}

bool UWorldBlockStateStore::DepositEntry(const glm::ivec3 &pos,
                                         const InventoryEntryRef &entry,
                                         CreatureId actorId)
{
  if (entry.empty || entry.Id.empty() || entry.count <= 0)
    return false;
  auto &chest = EnsureChest(pos);
  if (chest.LockedByViewer != 0 && actorId != 0 &&
      chest.LockedByViewer != actorId)
    return false;

  const bool hasUniqueMeta =
      entry.wear > 0.f || entry.broken || !entry.contentsId.empty() ||
      entry.contentsUnits > 0;
  if (!hasUniqueMeta)
  {
    constexpr int kStackLimit = 64;
    for (auto &slot : chest.Slots)
    {
      const bool slotMeta = slot.wear > 0.f || slot.broken ||
                            !slot.contentsId.empty() || slot.contentsUnits > 0;
      if (!slot.empty && !slotMeta && slot.kind == entry.kind &&
          slot.Id == entry.Id && slot.count + entry.count <= kStackLimit)
      {
        slot.count += entry.count;
        BumpRevision(pos, BlockStateKind::Chest);
        return true;
      }
    }
  }
  for (auto &slot : chest.Slots)
  {
    if (slot.empty)
    {
      slot = entry;
      slot.empty = false;
      BumpRevision(pos, BlockStateKind::Chest);
      return true;
    }
  }
  return false;
}

bool UWorldBlockStateStore::WithdrawSlot(const glm::ivec3 &pos,
                                         size_t slotIndex, int count,
                                         InventoryEntryRef &outEntry,
                                         CreatureId actorId)
{
  outEntry = InventoryEntryRef{};
  if (count <= 0)
    return false;
  const auto it = Chests.find(pos);
  if (it == Chests.end())
    return false;
  auto &chest = it->second;
  if (chest.LockedByViewer != 0 && actorId != 0 &&
      chest.LockedByViewer != actorId)
    return false;
  if (slotIndex >= chest.Slots.size())
    return false;
  auto &slot = chest.Slots[slotIndex];
  if (slot.empty || slot.count <= 0)
    return false;
  const int take = std::min(count, slot.count);
  outEntry = slot;
  outEntry.count = take;
  outEntry.empty = false;
  slot.count -= take;
  if (slot.count <= 0)
    slot = InventoryEntryRef{};
  BumpRevision(pos, BlockStateKind::Chest);
  return true;
}

std::vector<InventoryEntryRef>
UWorldBlockStateStore::TakeAllChestItems(const glm::ivec3 &pos)
{
  std::vector<InventoryEntryRef> out;
  const auto it = Chests.find(pos);
  if (it == Chests.end())
    return out;
  for (auto &slot : it->second.Slots)
  {
    if (!slot.empty && slot.count > 0 && !slot.Id.empty())
    {
      out.push_back(slot);
      slot = InventoryEntryRef{};
    }
  }
  if (!out.empty())
    BumpRevision(pos, BlockStateKind::Chest);
  return out;
}

int UWorldBlockStateStore::WithdrawItem(const glm::ivec3 &pos,
                                        InventoryEntryKind kind,
                                        const std::string &itemId, int count,
                                        CreatureId actorId)
{
  if (itemId.empty() || count <= 0)
    return 0;
  const auto it = Chests.find(pos);
  if (it == Chests.end())
    return 0;
  auto &chest = it->second;
  if (chest.LockedByViewer != 0 && actorId != 0 &&
      chest.LockedByViewer != actorId)
    return 0;

  int remaining = count;
  for (auto &slot : chest.Slots)
  {
    if (!slot.empty && slot.kind == kind && slot.Id == itemId && slot.count > 0)
    {
      const int take = std::min(remaining, slot.count);
      slot.count -= take;
      remaining -= take;
      if (slot.count <= 0)
        slot = InventoryEntryRef{};
      if (remaining == 0)
        break;
    }
  }
  const int withdrawn = count - remaining;
  if (withdrawn > 0)
    BumpRevision(pos, BlockStateKind::Chest);
  return withdrawn;
}

bool UWorldBlockStateStore::TransferFromActorToChest(
    const glm::ivec3 &pos, UCreatureInventory &actorInv,
    InventoryEntryKind kind, const std::string &itemId, int count,
    CreatureId actorId)
{
  if (count <= 0 || actorInv.Count(kind, itemId) < count)
    return false;
  const int deposited = DepositItem(pos, kind, itemId, count, actorId);
  if (deposited <= 0)
    return false;
  if (!actorInv.Consume(kind, itemId, deposited))
  {
    WithdrawItem(pos, kind, itemId, deposited, actorId);
    return false;
  }
  return true;
}

bool UWorldBlockStateStore::TransferFromChestToActor(
    const glm::ivec3 &pos, UCreatureInventory &actorInv,
    InventoryEntryKind kind, const std::string &itemId, int count,
    CreatureId actorId)
{
  if (count <= 0)
    return false;
  const int withdrawn = WithdrawItem(pos, kind, itemId, count, actorId);
  if (withdrawn <= 0)
    return false;
  InventoryEntryRef entry;
  entry.kind = kind;
  entry.Id = itemId;
  entry.count = withdrawn;
  entry.empty = false;
  const auto res = actorInv.Insert(entry);
  if (res.remainder > 0)
  {
    DepositItem(pos, kind, itemId, res.remainder, actorId);
  }
  return res.transferred > 0;
}

int UWorldBlockStateStore::CountInChest(const glm::ivec3 &pos,
                                        InventoryEntryKind kind,
                                        const std::string &itemId) const
{
  const auto it = Chests.find(pos);
  if (it == Chests.end())
    return 0;
  int total = 0;
  for (const auto &slot : it->second.Slots)
    if (!slot.empty && slot.kind == kind && slot.Id == itemId)
      total += slot.count;
  return total;
}

void UWorldBlockStateStore::RemoveChest(const glm::ivec3 &pos)
{
  if (Chests.erase(pos) > 0)
    BumpRevision(pos, BlockStateKind::Chest);
}

CampfireBlockState &UWorldBlockStateStore::EnsureCampfire(const glm::ivec3 &pos,
                                                          bool lit)
{
  auto [it, inserted] = Campfires.try_emplace(pos);
  if (inserted)
  {
    it->second.Lit = lit;
    BumpRevision(pos, BlockStateKind::Campfire);
  }
  return it->second;
}

const CampfireBlockState *
UWorldBlockStateStore::GetCampfire(const glm::ivec3 &pos) const noexcept
{
  const auto it = Campfires.find(pos);
  return it == Campfires.end() ? nullptr : &it->second;
}

std::string
UWorldBlockStateStore::CookedResultForInput(const std::string &inputItemId)
{
  if (inputItemId == "raw_meat")
    return "cooked_meat";
  if (inputItemId == "raw_fish")
    return "cooked_fish";
  if (inputItemId == "grain")
    return "bread";
  return {};
}

bool UWorldBlockStateStore::StartCooking(const glm::ivec3 &pos,
                                         const std::string &inputItemId)
{
  if (CookedResultForInput(inputItemId).empty())
    return false;
  auto &cf = EnsureCampfire(pos, true);
  if (!cf.Lit || !cf.CookingInputId.empty() || !cf.CookedOutputId.empty())
    return false;
  cf.CookingInputId = inputItemId;
  cf.CookProgressSec = 0.f;
  BumpRevision(pos, BlockStateKind::Campfire);
  return true;
}

bool UWorldBlockStateStore::TakeCookedOutput(const glm::ivec3 &pos,
                                             std::string &outItemId)
{
  const auto it = Campfires.find(pos);
  if (it == Campfires.end() || it->second.CookedOutputId.empty())
    return false;
  outItemId = std::move(it->second.CookedOutputId);
  it->second.CookedOutputId.clear();
  BumpRevision(pos, BlockStateKind::Campfire);
  return true;
}

void UWorldBlockStateStore::MarkPlayerPlacedBlock(const glm::ivec3 &pos)
{
  PlayerPlacedBlocks.insert(pos);
}

void UWorldBlockStateStore::ClearPlayerPlacedBlock(const glm::ivec3 &pos)
{
  PlayerPlacedBlocks.erase(pos);
}

bool UWorldBlockStateStore::IsPlayerPlacedBlock(
    const glm::ivec3 &pos) const noexcept
{
  return PlayerPlacedBlocks.find(pos) != PlayerPlacedBlocks.end();
}

void UWorldBlockStateStore::RemoveAllAt(const glm::ivec3 &pos)
{
  RemoveDoor(pos);
  if (Beds.erase(pos) > 0)
    BumpRevision(pos, BlockStateKind::Bed);
  RemoveChest(pos);
  if (Campfires.erase(pos) > 0)
    BumpRevision(pos, BlockStateKind::Campfire);
}

void UWorldBlockStateStore::Tick(float dt)
{
  if (dt <= 0.f)
    return;
  for (auto &[pos, door] : Doors)
  {
    if (door.Open && door.AutoCloseTimerSec > 0.f)
    {
      door.AutoCloseTimerSec -= dt;
      if (door.AutoCloseTimerSec <= 0.f)
      {
        door.Open = false;
        door.AutoCloseTimerSec = 0.f;
        if (OpenDoorCount > 0)
          --OpenDoorCount;
        BumpRevision(pos, BlockStateKind::Door);
      }
    }
  }
  for (auto &[pos, cf] : Campfires)
  {
    if (!cf.Lit || cf.CookingInputId.empty())
      continue;
    cf.CookProgressSec += dt;
    if (cf.CookProgressSec >= cf.CookDurationSec)
    {
      cf.CookedOutputId = CookedResultForInput(cf.CookingInputId);
      cf.CookingInputId.clear();
      cf.CookProgressSec = 0.f;
      BumpRevision(pos, BlockStateKind::Campfire);
    }
  }
}

void UWorldBlockStateStore::Clear()
{
  Doors.clear();
  Beds.clear();
  Chests.clear();
  Campfires.clear();
  PlayerPlacedBlocks.clear();
  OpenDoorCount = 0;
  StateRevision = 0;
}

void UWorldBlockStateStore::Serialize(nlohmann::json &root) const
{
  if (Empty())
    return;
  nlohmann::json bs = nlohmann::json::object();
  bs["revision"] = StateRevision;

  nlohmann::json doorsArr = nlohmann::json::array();
  for (const auto &[pos, d] : Doors)
  {
    nlohmann::json dj = {{"pos", PosJson(pos)},
                         {"open", d.Open},
                         {"facing", d.Facing},
                         {"double_tall", d.DoubleTall}};
    if (d.AutoCloseTimerSec > 0.f)
      dj["auto_close_sec"] = d.AutoCloseTimerSec;
    if (!d.SavedLowerBlock.empty())
      dj["saved_lower"] = d.SavedLowerBlock;
    if (!d.SavedUpperBlock.empty())
      dj["saved_upper"] = d.SavedUpperBlock;
    doorsArr.push_back(std::move(dj));
  }
  bs["doors"] = std::move(doorsArr);

  nlohmann::json bedsArr = nlohmann::json::array();
  for (const auto &[pos, b] : Beds)
  {
    bedsArr.push_back({{"pos", PosJson(pos)},
                       {"claimed_by", b.ClaimedBy},
                       {"settlement_id", b.SettlementId}});
  }
  bs["beds"] = std::move(bedsArr);

  nlohmann::json chestsArr = nlohmann::json::array();
  for (const auto &[pos, c] : Chests)
  {
    nlohmann::json slots = nlohmann::json::array();
    for (size_t i = 0; i < c.Slots.size(); ++i)
    {
      const auto &s = c.Slots[i];
      if (s.empty || s.Id.empty() || s.count <= 0)
        continue;
      nlohmann::json sj = {{"slot", i},
                           {"kind", EntryKindToString(s.kind)},
                           {"id", s.Id},
                           {"count", s.count}};
      if (s.wear > 0.f)
        sj["wear"] = s.wear;
      if (s.broken)
        sj["broken"] = true;
      if (s.instanceId != 0)
        sj["instance_id"] = s.instanceId;
      if (!s.contentsId.empty())
        sj["contents_id"] = s.contentsId;
      if (s.contentsUnits > 0)
        sj["contents_units"] = s.contentsUnits;
      slots.push_back(std::move(sj));
    }
    chestsArr.push_back({{"pos", PosJson(pos)},
                         {"settlement_id", c.OwnerSettlementId},
                         {"slots", std::move(slots)}});
  }
  bs["chests"] = std::move(chestsArr);

  nlohmann::json cfArr = nlohmann::json::array();
  for (const auto &[pos, cf] : Campfires)
  {
    cfArr.push_back({{"pos", PosJson(pos)},
                     {"lit", cf.Lit},
                     {"fuel_sec", cf.FuelSec},
                     {"cooking_input", cf.CookingInputId},
                     {"cook_progress", cf.CookProgressSec},
                     {"cooked_output", cf.CookedOutputId}});
  }
  bs["campfires"] = std::move(cfArr);

  if (!PlayerPlacedBlocks.empty())
  {
    nlohmann::json ppArr = nlohmann::json::array();
    for (const auto &p : PlayerPlacedBlocks)
      ppArr.push_back(PosJson(p));
    bs["player_placed"] = std::move(ppArr);
  }

  root["block_states"] = std::move(bs);
}

void UWorldBlockStateStore::Deserialize(const nlohmann::json &root)
{
  Clear();
  const auto it = root.find("block_states");
  if (it == root.end() || !it->is_object())
    return;
  const auto &bs = *it;
  StateRevision = bs.value("revision", uint64_t{0});

  if (const auto dIt = bs.find("doors"); dIt != bs.end() && dIt->is_array())
  {
    for (const auto &row : *dIt)
    {
      glm::ivec3 pos;
      if (!row.is_object() || !row.contains("pos") ||
          !ReadPosJson(row["pos"], pos))
        continue;
      DoorBlockState d;
      d.Open = row.value("open", false);
      d.Facing = static_cast<uint8_t>(row.value("facing", 0));
      d.DoubleTall = row.value("double_tall", true);
      d.AutoCloseTimerSec = std::max(0.f, row.value("auto_close_sec", 0.f));
      d.SavedLowerBlock = row.value("saved_lower", std::string{});
      d.SavedUpperBlock = row.value("saved_upper", std::string{});
      if (d.Open)
        ++OpenDoorCount;
      Doors[pos] = d;
    }
  }
  if (const auto bIt = bs.find("beds"); bIt != bs.end() && bIt->is_array())
  {
    for (const auto &row : *bIt)
    {
      glm::ivec3 pos;
      if (!row.is_object() || !row.contains("pos") ||
          !ReadPosJson(row["pos"], pos))
        continue;
      BedBlockState b;
      b.ClaimedBy = row.value("claimed_by", CreatureId{0});
      b.SettlementId = row.value("settlement_id", uint64_t{0});
      Beds[pos] = b;
    }
  }
  if (const auto cIt = bs.find("chests"); cIt != bs.end() && cIt->is_array())
  {
    for (const auto &row : *cIt)
    {
      glm::ivec3 pos;
      if (!row.is_object() || !row.contains("pos") ||
          !ReadPosJson(row["pos"], pos))
        continue;
      ChestBlockState c;
      c.OwnerSettlementId = row.value("settlement_id", uint64_t{0});
      c.Slots.resize(ChestBlockState::kSlotCount);
      if (row.contains("slots") && row["slots"].is_array())
      {
        for (const auto &s : row["slots"])
        {
          if (!s.is_object())
            continue;
          const size_t idx = s.value("slot", ChestBlockState::kSlotCount);
          const std::string id = s.value("id", std::string{});
          const int cnt = s.value("count", 0);
          if (idx < c.Slots.size() && !id.empty() && cnt > 0)
          {
            c.Slots[idx].kind = ParseEntryKind(s.value("kind", std::string{"item"}));
            c.Slots[idx].Id = id;
            c.Slots[idx].count = cnt;
            c.Slots[idx].wear = s.value("wear", 0.f);
            c.Slots[idx].broken = s.value("broken", false);
            c.Slots[idx].instanceId = s.value("instance_id", uint64_t{0});
            c.Slots[idx].contentsId = s.value("contents_id", std::string{});
            c.Slots[idx].contentsUnits = s.value("contents_units", 0);
            c.Slots[idx].empty = false;
          }
        }
      }
      Chests[pos] = std::move(c);
    }
  }
  if (const auto fIt = bs.find("campfires"); fIt != bs.end() && fIt->is_array())
  {
    for (const auto &row : *fIt)
    {
      glm::ivec3 pos;
      if (!row.is_object() || !row.contains("pos") ||
          !ReadPosJson(row["pos"], pos))
        continue;
      CampfireBlockState cf;
      cf.Lit = row.value("lit", true);
      cf.FuelSec = row.value("fuel_sec", 300.f);
      cf.CookingInputId = row.value("cooking_input", std::string{});
      cf.CookProgressSec = row.value("cook_progress", 0.f);
      cf.CookedOutputId = row.value("cooked_output", std::string{});
      Campfires[pos] = std::move(cf);
    }
  }
  if (const auto pIt = bs.find("player_placed");
      pIt != bs.end() && pIt->is_array())
  {
    for (const auto &row : *pIt)
    {
      glm::ivec3 pos;
      if (ReadPosJson(row, pos))
        PlayerPlacedBlocks.insert(pos);
    }
  }
}

} // namespace cutum
