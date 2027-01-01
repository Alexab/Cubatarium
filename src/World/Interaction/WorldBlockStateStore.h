#pragma once

#include "Activity/CreatureActivityTypes.h"
#include "Game/Inventory/InventoryTypes.h"
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UCreatureInventory;

enum class BlockStateKind : uint8_t
{
  Door = 0,
  Bed = 1,
  Chest = 2,
  Campfire = 3
};

struct IVec3StateHash
{
  size_t operator()(const glm::ivec3 &v) const noexcept
  {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](int32_t x)
    {
      h ^= static_cast<uint64_t>(static_cast<uint32_t>(x));
      h *= 1099511628211ULL;
    };
    mix(v.x);
    mix(v.y);
    mix(v.z);
    return static_cast<size_t>(h);
  }
};

struct DoorBlockState
{
  bool Open{false};
  uint8_t Facing{0};
  bool DoubleTall{true};
  CreatureId LastActorId{0};
  float AutoCloseTimerSec{0.f};
  std::string SavedLowerBlock;
  std::string SavedUpperBlock;
};

struct BedBlockState
{
  CreatureId ClaimedBy{0};
  CreatureId OccupiedBy{0};
  uint64_t SettlementId{0};
};

struct ChestBlockState
{
  static constexpr size_t kSlotCount = 27;
  uint64_t OwnerSettlementId{0};
  /// Active single-writer viewer/locker creature ID (MP-0 #4).
  CreatureId LockedByViewer{0};
  std::vector<InventoryEntryRef> Slots;
};

struct CampfireBlockState
{
  bool Lit{true};
  float FuelSec{300.f};
  std::string CookingInputId;
  float CookProgressSec{0.f};
  float CookDurationSec{6.f};
  std::string CookedOutputId;
};

/// World-owned sparse interactive block state store (MP-0 #1 & #4).
/// Keeps UChunk binary format unchanged while supporting doors, beds, chests,
/// and campfires with monotonic StateRevision and change notifications.
class UWorldBlockStateStore
{
public:
  using BlockStateChangedFn =
      std::function<void(const glm::ivec3 &, BlockStateKind, uint64_t)>;

  uint64_t GetStateRevision() const noexcept { return StateRevision; }
  void SetOnBlockStateChanged(BlockStateChangedFn cb)
  {
    OnChanged = std::move(cb);
  }

  // --- Doors & Gates ---
  bool HasOpenDoors() const noexcept { return OpenDoorCount > 0; }
  /// True when `pos` (or its lower half at `pos - (0,1,0)` for double-tall
  /// doors) is an open door/gate that should not block collision.
  bool IsDoorOpen(const glm::ivec3 &pos) const noexcept;
  const DoorBlockState *GetDoor(const glm::ivec3 &pos) const noexcept;
  DoorBlockState *GetDoorMutable(const glm::ivec3 &pos) noexcept;
  void DeferDoorClose(const glm::ivec3 &basePos, float extraSec);
  bool SetDoorOpen(const glm::ivec3 &basePos, bool open,
                   CreatureId actorId = 0, float autoCloseSec = 0.f,
                   bool doubleTall = true);
  bool ToggleDoor(const glm::ivec3 &basePos, CreatureId actorId = 0,
                  float autoCloseSec = 0.f, bool doubleTall = true);
  void RemoveDoor(const glm::ivec3 &basePos);

  // --- Beds ---
  void RegisterBed(const glm::ivec3 &pos, uint64_t settlementId = 0);
  const BedBlockState *GetBed(const glm::ivec3 &pos) const noexcept;
  bool ClaimBed(const glm::ivec3 &pos, CreatureId creatureId);
  bool SetBedOccupied(const glm::ivec3 &pos, CreatureId creatureId,
                      bool occupied);
  std::optional<glm::ivec3> FindUnclaimedBed(const glm::vec3 &nearPos,
                                             float radius) const;
  void ReleaseBedsForCreature(CreatureId creatureId);
  void RemapBedOwner(CreatureId oldId, CreatureId newId);

  // --- Chests (with MP-0 #4 active viewer lock) ---
  ChestBlockState &EnsureChest(const glm::ivec3 &pos,
                               uint64_t settlementId = 0);
  const ChestBlockState *GetChest(const glm::ivec3 &pos) const noexcept;
  bool TryLockChest(const glm::ivec3 &pos, CreatureId viewerId);
  void UnlockChest(const glm::ivec3 &pos, CreatureId viewerId);
  CreatureId GetChestLocker(const glm::ivec3 &pos) const noexcept;
  int DepositItem(const glm::ivec3 &pos, InventoryEntryKind kind,
                  const std::string &itemId, int count,
                  CreatureId actorId = 0);
  bool DepositEntry(const glm::ivec3 &pos, const InventoryEntryRef &entry,
                    CreatureId actorId = 0);
  int WithdrawItem(const glm::ivec3 &pos, InventoryEntryKind kind,
                   const std::string &itemId, int count,
                   CreatureId actorId = 0);
  bool WithdrawSlot(const glm::ivec3 &pos, size_t slotIndex, int count,
                    InventoryEntryRef &outEntry, CreatureId actorId = 0);
  std::vector<InventoryEntryRef> TakeAllChestItems(const glm::ivec3 &pos);
  bool TransferFromActorToChest(const glm::ivec3 &pos,
                                UCreatureInventory &actorInv,
                                InventoryEntryKind kind,
                                const std::string &itemId, int count,
                                CreatureId actorId = 0);
  bool TransferFromChestToActor(const glm::ivec3 &pos,
                                UCreatureInventory &actorInv,
                                InventoryEntryKind kind,
                                const std::string &itemId, int count,
                                CreatureId actorId = 0);
  int CountInChest(const glm::ivec3 &pos, InventoryEntryKind kind,
                   const std::string &itemId) const;
  void RemoveChest(const glm::ivec3 &pos);

  // --- Campfires ---
  CampfireBlockState &EnsureCampfire(const glm::ivec3 &pos, bool lit = true);
  const CampfireBlockState *GetCampfire(const glm::ivec3 &pos) const noexcept;
  static std::string CookedResultForInput(const std::string &inputItemId);
  bool StartCooking(const glm::ivec3 &pos, const std::string &inputItemId);
  bool TakeCookedOutput(const glm::ivec3 &pos, std::string &outItemId);

  // --- Player-placed block protection for bot_world_edits == "role" ---
  void MarkPlayerPlacedBlock(const glm::ivec3 &pos);
  void ClearPlayerPlacedBlock(const glm::ivec3 &pos);
  bool IsPlayerPlacedBlock(const glm::ivec3 &pos) const noexcept;

  // --- Block removal cleanup & simulation ---
  void RemoveAllAt(const glm::ivec3 &pos);
  void Tick(float dt);
  void Clear();
  bool Empty() const noexcept
  {
    return Doors.empty() && Beds.empty() && Chests.empty() &&
           Campfires.empty() && PlayerPlacedBlocks.empty();
  }

  void Serialize(nlohmann::json &root) const;
  void Deserialize(const nlohmann::json &root);

private:
  void BumpRevision(const glm::ivec3 &pos, BlockStateKind kind);

  uint64_t StateRevision{0};
  BlockStateChangedFn OnChanged;
  size_t OpenDoorCount{0};
  std::unordered_map<glm::ivec3, DoorBlockState, IVec3StateHash> Doors;
  std::unordered_map<glm::ivec3, BedBlockState, IVec3StateHash> Beds;
  std::unordered_map<glm::ivec3, ChestBlockState, IVec3StateHash> Chests;
  std::unordered_map<glm::ivec3, CampfireBlockState, IVec3StateHash> Campfires;
  std::unordered_set<glm::ivec3, IVec3StateHash> PlayerPlacedBlocks;
};

} // namespace cutum
