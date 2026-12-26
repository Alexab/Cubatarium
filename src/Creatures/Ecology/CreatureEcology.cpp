#include "Creatures/Ecology/CreatureEcology.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Blocks/BlockDefinitionStorage.h"
#include "Blocks/BlockRegistry.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Game/Inventory/InventoryTypes.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>

namespace cutum
{
namespace
{

constexpr int kSearchColumns = 24;
constexpr int kSearchHeights[] = {0, 1, -1, 2, -2, 3, -3};
constexpr float kChewSec = 2.f;
constexpr float kFeastRadius = 10.f;
/// Longer frames leave no time for an edit.
constexpr double kCalmFrameSec = 0.040;

class UWorldForageGround : public IUForageGround
{
public:
  explicit UWorldForageGround(UWorld &world) : World(world) {}

  BlockId BlockAt(const glm::ivec3 &cell) const override
  {
    return World.GetBlockWorld().GetBlock(cell);
  }
  bool Ready(const glm::ivec3 &cell) const override
  {
    const glm::ivec3 chunk = UChunkManager::WorldToChunk(cell);
    return World.HasPlantEditRoom() &&
           World.GetBlockWorld().GetChunkManager().HasChunk(chunk) &&
           World.IsColumnLitReady(glm::ivec3(chunk.x, 0, chunk.z));
  }
  bool InSight(const glm::ivec3 &cell) const override
  {
    return World.IsVisibleToPlayer(
        glm::vec3(cell) - glm::vec3(0.f, 0.5f, 0.f), 1.f);
  }
  bool Replace(const glm::ivec3 &cell, BlockId id) override
  {
    return World.ReplacePlantAt(cell, id);
  }

private:
  UWorld &World;
};

} // namespace

const UPlantFoodCatalog &UCreatureEcology::Plants(const UWorld &world) const
{
  const UBlockDefinitionStorage *blocks =
      PlantsLoaded ? nullptr : world.GetBlockRegistry().GetDefinitions();
  if (blocks)
  {
    PlantsLoaded = true;
    std::ifstream file("content/creature_food.json");
    if (!file)
    {
      std::cerr << "creature_food.json not found: no grazing" << std::endl;
      return PlantCatalog;
    }
    UPlantFoodCatalog::BlockNames known;
    for (const auto &[id, definition] : blocks->GetCatalogSnapshot()->ById)
    {
      known.emplace_back(definition.Name, id);
    }
    PlantCatalog.Load(std::string(std::istreambuf_iterator<char>(file), {}),
                      known);
  }
  return PlantCatalog;
}

void UCreatureEcology::Tick(UWorld &world, float dt)
{
  SecondSec += std::max(0.f, dt);
  if (SecondSec >= 1.f)
  {
    const float elapsed = std::exchange(SecondSec, 0.f);
    Depletion.Tick(elapsed);
    world.ForEachCreature(
        [&](UCreature &creature)
        {
          if (creature.IsPlayerCharacter() || creature.IsPossessed() ||
              creature.NeedsNeedsTick())
          {
            return;
          }
          const CreatureDefinition *def =
              world.GetCreatureDefinition(creature.GetTypeId());
          if (def && def->ecology.diet)
          {
            CreatureVitals &vitals = creature.GetVitals();
            vitals.satiety =
                std::max(0.f, vitals.satiety - vitals.maxSatiety * elapsed /
                                                   def->ecology.diet->hungerSec);
          }
        });
  }
  UWorldForageGround ground(world);
  Forage.Tick(ground, dt, world.GetWallFrameDelta() < kCalmFrameSec,
              ActivitySteeringRng());
}

std::optional<ForageSpot>
UCreatureEcology::FindForage(const UWorld &world, const CreatureDiet &diet,
                             const glm::vec3 &position, float radius) const
{
  const UPlantFoodCatalog &plants = Plants(world);
  const uint32_t eats = plants.MaskOf(diet.plants);
  if (eats == 0)
  {
    return std::nullopt;
  }
  const UBlockWorld &blocks = world.GetBlockWorld();
  const UBlockRegistry &registry = world.GetBlockRegistry();
  // Water plants stand on the bottom, however high the swimmer is above it.
  const bool swims =
      registry.IsLiquid(blocks.GetBlock(WorldPosToBlock(position)));
  std::uniform_real_distribution<float> offset(-radius, radius);
  std::optional<ForageSpot> best;
  float nearest = radius * radius + 1.f;
  for (int n = 0; n < kSearchColumns; ++n)
  {
    const glm::vec3 to(offset(ActivitySteeringRng()), 0.f,
                       offset(ActivitySteeringRng()));
    const float d = glm::dot(to, to);
    if (d >= nearest)
    {
      continue;
    }
    glm::ivec3 column = WorldPosToBlock(position + to);
    if (swims)
    {
      const auto bottom = world.FindHighestSolidY(column.x, column.z);
      column.y = bottom ? *bottom + 1 : column.y;
    }
    for (const int up : kSearchHeights)
    {
      const glm::ivec3 cell = column + glm::ivec3(0, up, 0);
      const BlockId id = blocks.GetBlock(cell);
      const PlantFood *food = id == BLOCK_AIR ? nullptr : plants.Find(id);
      if (!food || (food->kind & eats) == 0 || Forage.IsTaken(cell))
      {
        continue;
      }
      // The lower part of a tall plant would leave the rest in the air.
      const BlockId above = blocks.GetBlock(cell + glm::ivec3(0, 1, 0));
      if (above != BLOCK_AIR && !registry.IsLiquid(above) &&
          food->leaves == BLOCK_AIR)
      {
        continue;
      }
      best = ForageSpot{cell, id};
      nearest = d;
      break;
    }
  }
  return best;
}

bool UCreatureEcology::EatPlant(UWorld &world, UCreature &creature,
                                const ForageSpot &spot)
{
  const PlantFood *food = Plants(world).Find(spot.block);
  if (!food || Forage.IsTaken(spot.cell) ||
      world.GetBlockWorld().GetBlock(spot.cell) != spot.block)
  {
    return false;
  }
  CreatureVitals &vitals = creature.GetVitals();
  vitals.satiety = std::min(vitals.maxSatiety,
                            vitals.satiety +
                                vitals.maxSatiety * food->satiety / 100.f);
  Forage.Bite(spot, food->leaves, kChewSec);
  return true;
}

float UCreatureEcology::TreatValue(const UWorld &world,
                                   const InventoryEntryRef &held,
                                   const CreatureDiet &diet) const
{
  const UPlantFoodCatalog &foods = Plants(world);
  const PlantFood *food =
      held.kind == InventoryEntryKind::Item ? foods.FindItem(held.Id)
      : held.kind == InventoryEntryKind::Block
          ? foods.Find(world.GetBlockRegistry().GetIdByTypeName(held.Id))
          : nullptr;
  static const std::vector<std::string> kMeat{"meat"};
  return food && (food->kind & (foods.MaskOf(diet.plants) |
                                (diet.prey.empty() ? 0u : foods.MaskOf(kMeat))))
             ? food->satiety
             : 0.f;
}

void UCreatureEcology::NoteKill(UWorld &world, CreatureId killer,
                                const UCreature &victim)
{
  if (victim.IsPlayerCharacter())
  {
    return;
  }
  if (victim.GetSpawnSource() == CreatureSpawnSource::NaturalPopulation)
  {
    Depletion.NoteKill(victim.GetBodyOrigin());
  }
  UCreature *hunter = world.GetCreature(killer);
  const CreatureDefinition *def =
      hunter ? world.GetCreatureDefinition(hunter->GetTypeId()) : nullptr;
  if (!def || !def->ecology.diet ||
      !def->ecology.diet->Hunts(victim.GetTypeId()))
  {
    return;
  }
  ++HunterKills;
  hunter->GetVitals().satiety = hunter->GetVitals().maxSatiety;
  if (!world.IsCreatureGroupsEnabled())
  {
    return;
  }
  const auto *pack = world.GetCreatureGroups().Find(killer);
  if (!pack)
  {
    return;
  }
  for (const CreatureId id : pack->members)
  {
    UCreature *mate = id == killer ? nullptr : world.GetCreature(id);
    if (mate && glm::distance(mate->GetBodyOrigin(), victim.GetBodyOrigin()) <=
                    kFeastRadius)
    {
      mate->GetVitals().satiety = mate->GetVitals().maxSatiety;
    }
  }
}

bool UCreatureEcology::IsAvailablePrey(const UWorld &world, const UCreature &prey)
{
  return !prey.IsPlayerCharacter() && !prey.IsPossessed() &&
         !prey.ExternalMotion && !prey.GetBond().tame &&
         !(world.GetGameMode() == WorldGameMode::Creative &&
           prey.GetSpawnSource() == CreatureSpawnSource::CreativeManual);
}

float UCreatureEcology::BirthSatiety(CreatureSpawnSource source)
{
  if (source == CreatureSpawnSource::NaturalPopulation)
  {
    return std::uniform_real_distribution<float>(0.45f, 1.f)(
        ActivitySteeringRng());
  }
  if (source == CreatureSpawnSource::Qa)
  {
    if (const char *value = std::getenv("CUBA_QA_SATIETY"))
    {
      return std::clamp(std::strtof(value, nullptr), 0.f, 1.f);
    }
  }
  return 1.f;
}

UCreatureEcology::PlantSample
UCreatureEcology::SamplePlants(const UWorld &world,
                               const glm::vec3 &position) const
{
  constexpr float kRadius = 12.f;
  const UPlantFoodCatalog &plants = Plants(world);
  std::uniform_real_distribution<float> offset(-kRadius, kRadius);
  PlantSample sample{};
  for (uint32_t &kinds : sample)
  {
    glm::ivec3 column =
        WorldPosToBlock(position + glm::vec3(offset(ActivitySteeringRng()), 0.f,
                                             offset(ActivitySteeringRng())));
    const auto bottom = world.FindHighestSolidY(column.x, column.z);
    if (!bottom)
    {
      continue;
    }
    column.y = *bottom + 1;
    if (const PlantFood *food =
            plants.Find(world.GetBlockWorld().GetBlock(column)))
    {
      kinds = food->kind;
    }
  }
  return sample;
}

float UCreatureEcology::GrazingFactor(const UWorld &world,
                                      const CreatureDiet &diet,
                                      const PlantSample &sample) const
{
  const uint32_t eats = Plants(world).MaskOf(diet.plants);
  if (eats == 0)
  {
    return 1.f;
  }
  const auto found = std::count_if(sample.begin(), sample.end(),
                                   [&](uint32_t kinds)
                                   { return (kinds & eats) != 0; });
  return SpawnEcology::GrazerFactor(static_cast<int>(found),
                                    static_cast<int>(sample.size()));
}

void UCreatureEcology::Save(const UWorld &world, nlohmann::json &root) const
{
  const UBlockRegistry &registry = world.GetBlockRegistry();
  auto regrowing = nlohmann::json::array();
  for (const UForageService::Regrowth &at : Forage.GetRegrowing())
  {
    regrowing.push_back({{"cell", {at.cell.x, at.cell.y, at.cell.z}},
                         {"plant", registry.GetTypeNameById(at.plant)},
                         {"leaves", registry.GetTypeNameById(at.leaves)},
                         {"ground", registry.GetTypeNameById(at.ground)},
                         {"sec", std::max(0.f, at.sec)}});
  }
  auto depleted = nlohmann::json::array();
  Depletion.ForEach([&](const glm::ivec2 &region, float kills)
                    { depleted.push_back({region.x, region.y, kills}); });
  if (!regrowing.empty() || !depleted.empty())
  {
    root["creature_ecology_v1"] = {{"regrowing", regrowing},
                                   {"depleted", depleted}};
  }
}

void UCreatureEcology::Load(const UWorld &world, const nlohmann::json &root)
{
  Clear();
  const auto saved = root.find("creature_ecology_v1");
  if (saved == root.end() || !saved->is_object())
  {
    return;
  }
  const UBlockRegistry &registry = world.GetBlockRegistry();
  const auto id_of = [&](const nlohmann::json &entry, const char *key)
  {
    const auto name = entry.value(key, std::string());
    return name.empty() || name == "air" ? BLOCK_AIR
                                         : registry.GetIdByTypeName(name);
  };
  for (const auto &entry : saved->value("regrowing", nlohmann::json::array()))
  {
    const auto cell = entry.at("cell").get<std::vector<int>>();
    if (cell.size() == 3)
    {
      Forage.RestoreRegrowth({{cell[0], cell[1], cell[2]},
                              id_of(entry, "plant"),
                              id_of(entry, "leaves"),
                              id_of(entry, "ground"),
                              entry.value("sec", 0.f)});
    }
  }
  for (const auto &entry : saved->value("depleted", nlohmann::json::array()))
  {
    if (entry.is_array() && entry.size() == 3)
    {
      Depletion.Restore({entry[0].get<int>(), entry[1].get<int>()},
                        entry[2].get<float>());
    }
  }
}

void UCreatureEcology::Clear()
{
  Forage.Clear();
  Depletion.Clear();
  SecondSec = 0.f;
  HunterKills = 0;
}

} // namespace cutum
