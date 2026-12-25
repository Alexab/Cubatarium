#include "Creatures/Ecology/PlantFood.h"
#include <algorithm>
#include <iostream>
#include <nlohmann/json.hpp>

namespace cutum
{

void UPlantFoodCatalog::Load(const std::string &json_text,
                             const BlockNames &known)
{
  const auto id_of = [&](const std::string &name)
  {
    const auto it = std::find_if(known.begin(), known.end(),
                                 [&](const auto &e) { return e.first == name; });
    return it != known.end() ? it->second : BLOCK_AIR;
  };
  Foods.clear();
  Items.clear();
  Kinds.clear();
  try
  {
    const auto root = nlohmann::json::parse(json_text);
    for (const auto &entry : root.at("plants"))
    {
      const auto kind = entry.at("kind").get<std::string>();
      auto it = std::find(Kinds.begin(), Kinds.end(), kind);
      if (it == Kinds.end())
      {
        if (Kinds.size() >= 32)
        {
          std::cerr << "creature_food: more than 32 kinds" << std::endl;
          break;
        }
        it = Kinds.insert(Kinds.end(), kind);
      }
      PlantFood food;
      food.kind = 1u << (it - Kinds.begin());
      food.satiety = std::clamp(entry.value("satiety", 20.f), 1.f, 100.f);
      for (const auto &item :
           entry.value("items", std::vector<std::string>{}))
      {
        Items[item] = food;
      }
      if (const auto leaves = entry.value("leaves", std::string());
          !leaves.empty())
      {
        food.leaves = id_of(leaves);
        if (food.leaves == BLOCK_AIR)
        {
          std::cerr << "creature_food: unknown block '" << leaves << "'"
                    << std::endl;
          continue; // a hole instead of water would drain a lake
        }
      }
      for (const auto &name : entry.value("blocks", nlohmann::json::array()))
      {
        auto pattern = name.get<std::string>();
        const bool prefix = !pattern.empty() && pattern.back() == '*';
        if (prefix)
        {
          pattern.pop_back();
        }
        for (const auto &[block, id] : known)
        {
          if (id != BLOCK_AIR && (prefix ? block.rfind(pattern, 0) == 0
                                         : block == pattern))
          {
            Foods[id] = food;
          }
        }
      }
    }
  }
  catch (const std::exception &error)
  {
    std::cerr << "creature_food: " << error.what() << std::endl;
    Foods.clear();
    Items.clear();
    Kinds.clear();
  }
}

uint32_t UPlantFoodCatalog::MaskOf(const std::vector<std::string> &diet) const
{
  uint32_t mask = 0;
  for (const std::string &kind : diet)
  {
    const auto it = std::find(Kinds.begin(), Kinds.end(), kind);
    if (it != Kinds.end())
    {
      mask |= 1u << (it - Kinds.begin());
    }
  }
  return mask;
}

} // namespace cutum
