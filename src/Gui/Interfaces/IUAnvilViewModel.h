#ifndef IU_ANVIL_VIEW_MODEL_H
#define IU_ANVIL_VIEW_MODEL_H

#include "Game/Inventory/InventoryTypes.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace cutum
{

struct ItemDefinition;

struct AnvilActiveItemSnapshot
{
  enum class State
  {
    NoWorld,
    NoActor,
    NoItem,
    Item
  };

  State Display{State::NoWorld};
  const InventoryEntryRef *Entry{nullptr};
  const ItemDefinition *Definition{nullptr};
  const void *DefinitionsToken{nullptr};
  uint64_t DefinitionsRevision{0};
  bool Creative{false};
};

struct AnvilRepairTarget
{
  uint64_t Actor{0};
  uint64_t Instance{0};
  size_t Row{0};
  size_t Slot{0};
  bool Valid{false};
};

class IUAnvilViewModel
{
public:
  virtual ~IUAnvilViewModel() = default;
  virtual bool HasActiveWorld() const = 0;
  virtual AnvilActiveItemSnapshot QueryActiveItem() const = 0;
  virtual AnvilRepairTarget CaptureRepairTarget() const = 0;
  virtual std::string ExecuteRepair(const AnvilRepairTarget &target) = 0;
};

} // namespace cutum

#endif // IU_ANVIL_VIEW_MODEL_H
