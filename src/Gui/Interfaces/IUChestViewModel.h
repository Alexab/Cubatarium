#pragma once

#include <cstddef>
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace cutum
{

struct ChestSlotView
{
  size_t SlotIndex{0};
  std::string ItemId;
  std::string DisplayName;
  int Count{0};
};

struct ChestScreenSnapshot
{
  bool Valid{false};
  glm::ivec3 ChestPos{0};
  std::string HeldItemName;
  bool CanDepositHeld{false};
  std::vector<ChestSlotView> NonEmptySlots;
};

/// Decoupled ViewModel for UChestScreen (MP-0 #4 & #6: zero World.h in Gui).
class IUChestViewModel
{
public:
  virtual ~IUChestViewModel() = default;
  virtual bool HasActiveChest() const = 0;
  virtual ChestScreenSnapshot QuerySnapshot() const = 0;
  virtual std::string TakeSlot(size_t slotIndex, int count = 64) = 0;
  virtual std::string DepositHeldItem() = 0;
  virtual std::string TakeAll() = 0;
  virtual void RequestClose() = 0;
};

} // namespace cutum
