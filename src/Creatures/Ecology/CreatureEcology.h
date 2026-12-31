#ifndef CREATURE_ECOLOGY_H
#define CREATURE_ECOLOGY_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Core/CreatureSpawnSource.h"
#include "Creatures/Ecology/ForageService.h"
#include "Creatures/Ecology/PlantFood.h"
#include "Creatures/Ecology/SpawnEcology.h"
#include <array>
#include <cstddef>
#include <glm/glm.hpp>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace cutum
{

struct InventoryEntryRef;
class UCreature;
class UWorld;

/// Hunger, plants and killing of one world. Owned by its environment; brains
/// reach it through perception and sink.
class UCreatureEcology
{
public:
  void Tick(UWorld &world, float dt);

  /// Tries a limited number of random columns, never whole chunks.
  std::optional<ForageSpot> FindForage(const UWorld &world,
                                       const CreatureDiet &diet,
                                       const glm::vec3 &position,
                                       float radius) const;
  bool EatPlant(UWorld &world, UCreature &creature, const ForageSpot &spot);
  /// Percent of a full stomach this held item gives, 0 when it is not food.
  float TreatValue(const UWorld &world, const InventoryEntryRef &held,
                   const CreatureDiet &diet) const;
  /// Called before the body is removed. Feeds the hunter and its pack.
  void NoteKill(UWorld &world, CreatureId killer, const UCreature &victim);

  /// Target selection and hunter population must count the same prey.
  static bool IsAvailablePrey(const UWorld &world, const UCreature &prey);

  /// Share of a full stomach an animal comes into the world with.
  static float BirthSatiety(CreatureSpawnSource source);
  /// Plant kinds in random columns around a place, on the ground or on the
  /// bottom of the water; one sample serves every species.
  using PlantSample = std::array<uint32_t, 24>;
  PlantSample SamplePlants(const UWorld &world,
                           const glm::vec3 &position) const;
  /// Spawn weight factor of a species there, 1 when it does not graze.
  float GrazingFactor(const UWorld &world, const CreatureDiet &diet,
                      const PlantSample &sample) const;
  const URegionDepletion &GetDepletion() const { return Depletion; }

  void Save(const UWorld &world, nlohmann::json &root) const;
  void Load(const UWorld &world, const nlohmann::json &root);
  void Clear();

  const UForageService &GetForage() const { return Forage; }
  std::size_t KillsByHunters() const { return HunterKills; }

private:
  const UPlantFoodCatalog &Plants(const UWorld &world) const;

  mutable UPlantFoodCatalog PlantCatalog;
  mutable bool PlantsLoaded{false};
  UForageService Forage;
  URegionDepletion Depletion;
  float SecondSec{0.f};
  std::size_t HunterKills{0};
};

} // namespace cutum

#endif
