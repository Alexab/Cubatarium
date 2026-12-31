#ifndef PLANT_FOOD_H
#define PLANT_FOOD_H

#include "World/Math/BlockTypes.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cutum
{

/// One eatable plant block.
struct PlantFood
{
  /// Bit of the plant kind (grass, flowers...), as in a species' diet.
  uint32_t kind{0};
  /// Percent of a full stomach.
  float satiety{0.f};
  /// What stays in the cell; air when nothing does.
  BlockId leaves{BLOCK_AIR};
};

/// A plant an animal is going for.
struct ForageSpot
{
  glm::ivec3 cell{0};
  BlockId block{BLOCK_AIR};
};

/// `content/creature_food.json`: which blocks and items are food and of what
/// kind.
class UPlantFoodCatalog
{
public:
  using BlockNames = std::vector<std::pair<std::string, BlockId>>;

  /// `known` is every block of the world. A name in the file may end in '*'.
  /// Blocks the world does not have are skipped. Empty after a broken file:
  /// then nobody grazes.
  void Load(const std::string &json_text, const BlockNames &known);

  const PlantFood *Find(BlockId id) const
  {
    const auto it = Foods.find(id);
    return it != Foods.end() ? &it->second : nullptr;
  }
  /// An item of the player's hands: grain, meat...
  const PlantFood *FindItem(const std::string &item) const
  {
    const auto it = Items.find(item);
    return it != Items.end() ? &it->second : nullptr;
  }
  /// Bits of the kinds a species eats; unknown names give nothing.
  uint32_t MaskOf(const std::vector<std::string> &diet) const;
  bool Empty() const { return Foods.empty(); }

private:
  std::unordered_map<BlockId, PlantFood> Foods;
  std::unordered_map<std::string, PlantFood> Items;
  std::vector<std::string> Kinds;
};

} // namespace cutum

#endif
