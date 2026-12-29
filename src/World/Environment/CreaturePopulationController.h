#ifndef CREATUREPOPULATIONCONTROLLER_H
#define CREATUREPOPULATIONCONTROLLER_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Spawning/CreatureLoadRecovery.h"
#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Creatures/Spawning/UCreatureSpawnPlanner.h"
#include <cstdint>
#include <glm/glm.hpp>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UCreature;
class UWorld;
class UWorldEnvironment;
struct CreatureDefinition;

/// Manages natural creature spawning, despawning, stuck/load position
/// recovery, and player-visibility placement checks for UWorldEnvironment.
class UCreaturePopulationController
{
public:
  using NearbyPrey = std::unordered_map<std::string, int>;

  UCreaturePopulationController(UWorld &owner, UWorldEnvironment &environment);

  void Initialize(uint64_t worldSeed);
  void Reset(uint64_t worldSeed);
  void MarkLoadedFromPersisted();
  void MarkAwaitingPositionCheck(CreatureId id);
  void OnCreatureRemoved(CreatureId id);

  CreaturePopulationCounts CountNaturalPopulation(const glm::vec3 &playerOrigin,
                                                  NearbyPrey *nearby);
  int HunterRoom(const CreatureDefinition &definition, const NearbyPrey &nearby,
                 const CreaturePopulationCounts &counts) const;
  int TryNaturalPopulationSpawn(
      const glm::vec3 &playerOrigin, const CreaturePopulationCounts &counts,
      const NearbyPrey &nearby,
      const std::vector<WeightedSpawnOption<const CreatureDefinition *>>
          &eligible,
      bool isNight);
  void DespawnDistantNaturalCreatures(const glm::vec3 &playerOrigin);
  void TickNaturalPopulation(float dt);
  void TickCreaturePositionRecovery(float dt);

  bool MoveCreatureUnseen(UCreature &creature, const glm::vec3 &beside);
  bool IsVisibleToPlayer(const glm::vec3 &origin, float height) const;

  std::optional<glm::vec3>
  FindRecoveredOrigin(const UCreature &creature,
                      const CreatureDefinition &definition,
                      const glm::vec3 &origin) const;
  static bool IsCreatureVolumeLoadedAt(const UWorld &world,
                                       const glm::vec3 &origin,
                                       const glm::vec3 &sizeBlocks);

private:
  float TerrainSurfaceYAt(const glm::vec3 &position) const;
  std::optional<float> FindNaturalSpawnFeetY(const glm::vec3 &candidate,
                                             float height) const;
  bool HostileLightAllowsAt(const glm::vec3 &origin, bool isNight) const;

  UWorld &Owner;
  UWorldEnvironment &Environment;
  float NaturalPopulationTimer{0.f};
  int NaturalPopulationBurstRemaining{8};
  bool LoadedFromPersistedCreatures{false};
  std::unordered_set<CreatureId> CreaturesAwaitingPositionCheck;
  UStuckCreatureWatch StuckCreatures;
  float PositionCheckTimer{0.f};
  float StuckCheckTimer{0.f};
  std::mt19937 NaturalPopulationRng{0xC0BA7AULL};
  UCreatureSpawnPlanner SpawnPlanner;
};

} // namespace cutum

#endif // CREATUREPOPULATIONCONTROLLER_H
