#ifndef WORLDENVIRONMENT_H
#define WORLDENVIRONMENT_H

#include "Activity/CreatureActivityDirector.h"
#include "Activity/CreatureActivityTypes.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Creatures/Bonds/CreatureBonds.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Ecology/CreatureEcology.h"
#include "Creatures/Factions/FactionSystem.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include "Pose/CreaturePosePresenterRegistry.h"
#include "World/Collision/IUCreatureCollisionQuery.h"
#include "World/Environment/CreatureAppearanceCache.h"
#include "World/Environment/CreaturePopulationController.h"
#include "World/Environment/CreatureRegistry.h"
#include <functional>
#include <map>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cutum
{

class UCreatureDefinitionStorage;
class USkinDefinitionStorage;
struct CreatureDefinition;
class UWorld;
class UUser;
class UCamera;
struct ResolvedCreatureAppearance;

class UWorldEnvironment : public IUCreatureCollisionQuery
{
  friend class ActorStorageCensus;

public:
  explicit UWorldEnvironment(UWorld &owner);

  void Initialize();

  void SetCreatureDefinitionStorage(
      std::shared_ptr<UCreatureDefinitionStorage> storage);
  void SetSkinDefinitionStorage(std::shared_ptr<USkinDefinitionStorage> storage);
  const std::shared_ptr<UCreatureDefinitionStorage> &
  GetCreatureDefinitionStorage() const
  {
    return CreatureDefinitions;
  }
  const std::shared_ptr<USkinDefinitionStorage> &GetSkinDefinitionStorage() const
  {
    return SkinDefinitions;
  }

  UCreatureRegistry &GetRegistry() { return Registry; }
  const UCreatureRegistry &GetRegistry() const { return Registry; }
  UCreaturePopulationController &GetPopulationController()
  {
    return Population;
  }
  const UCreaturePopulationController &GetPopulationController() const
  {
    return Population;
  }
  UCreatureAppearanceCache &GetAppearanceCache() { return AppearanceCache; }
  const UCreatureAppearanceCache &GetAppearanceCache() const
  {
    return AppearanceCache;
  }

  UCreature *GetCreature(CreatureId id);
  const UCreature *GetCreature(CreatureId id) const;
  UCreature *GetControlledCreature();
  const UCreature *GetControlledCreature() const;
  UCreature *GetPlayerCreature();
  const UCreature *GetPlayerCreature() const;

  CreatureId GetControlledCreatureId() const override
  {
    return Registry.GetControlledCreatureId();
  }
  CreatureId GetPlayerCreatureId() const
  {
    return Registry.GetPlayerCreatureId();
  }
  void SetPlayerCreatureId(CreatureId id) { Registry.SetPlayerCreatureId(id); }
  void SetControlledCreatureId(CreatureId id)
  {
    Registry.SetControlledCreatureId(id);
  }

  bool SetControlledCreature(CreatureId id);
  void RegisterDefaultActivityAgents();
  void SnapCreatureFeetToGround(UCreature &creature) const;

  std::optional<ControlledCreatureInfo> QueryControlledCreatureInfo() const;
  std::vector<ControlledCreatureInfo>
  QueryPlayersInRadius(const glm::vec3 &center, float radius) const;
  std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &center,
                                            float radius) const;
  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip_id) const;
  std::vector<CreatureNeighborView> QueryCreatureNeighborsOverlappingVolume(
      const CollisionVolume &vol, CreatureId skip_id) const;
  bool AnyCreatureVolumeOverlapsExcluding(const CollisionVolume &vol,
                                          CreatureId skipA,
                                          CreatureId skipB) const override;
  void QueryOverlappingNonPlayerCreatureVolumes(
      const CollisionVolume &vol, CreatureId skipCreatureId,
      CreatureId skipSecondId,
      std::vector<CreatureCollisionBox> &out) const override;

  std::optional<std::pair<CreatureId, float>>
  FindMountUnder(const glm::vec3 &feetPos, const glm::vec3 &halfExtents,
                 CreatureId skipId) const;

  CreatureId SpawnCreature(const std::string &speciesId,
                           const glm::vec3 &bodyOrigin,
                           const std::string &skinId = "",
                           CreatureSpawnSource source =
                               CreatureSpawnSource::CreativeManual,
                           CreatureId savedPlayerId = 0);
  bool SpawnCreatureByView(const std::string &speciesId);
  bool CanSpawnCreatureByView(const std::string &speciesId);
  std::string GetCreatureSpawnBlockedHint(const std::string &speciesId);
  std::optional<CreatureId> PickCreatureByView(const glm::vec3 &eye,
                                               const glm::vec3 &front,
                                               float maxDistance) const;
  bool TryApplySkin(CreatureId target, const std::string &skinId,
                    std::string *outError = nullptr);

  void RemoveCreature(CreatureId id);
  void FlushPendingCreatureRemovals();
  void ForEachCreature(const std::function<void(UCreature &)> &fn);
  void ForEachCreature(
      const std::function<void(const UCreature &)> &fn) const;

  void ClearCreatures();
  uint64_t GetCreatureGeneration() const { return Registry.GetGeneration(); }
  void ResetBeforeEntityLoad();

  void LinkUsersToPlayerCreatures(
      std::map<std::string, std::shared_ptr<UUser>> &users);

  void LoadCreatures(const std::string &file_name,
                     const nlohmann::json *staged = nullptr);
  void SaveCreatures(const std::string &file_name);
  void ReloadAllCreatureVisuals();

  void TickActivity(class IUWorldPerception &perception,
                    class UWorldCreatureActivitySink &sink, float dt,
                    CreatureFrameLoad load = CreatureFrameLoad::Calm);
  void SyncCreatureSpatialIndex();
  void UpdateCreatureInSpatialIndex(const UCreature &creature);

  using NearbyPrey = UCreaturePopulationController::NearbyPrey;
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
  int GetLastActivityAgentsTicked() const
  {
    return ActivityDirector.GetLastAgentsTicked();
  }
  int GetLastActivityAgentsDeferred() const
  {
    return ActivityDirector.GetLastAgentsDeferred();
  }

  bool CheckCreatureCollisionVolume(const CollisionVolume &vol,
                                    CreatureId skipCreatureId) const override;

  std::string ResolveAnimationTypeId(const UCreature &creature) const;
  const CreatureDefinition *
  GetCreatureDefinition(const std::string &typeId) const;
  ResolvedCreatureAppearance
  GetResolvedAppearance(const UCreature &creature) const;
  std::shared_ptr<const ResolvedCreatureAppearance>
  GetResolvedAppearanceShared(const UCreature &creature) const;
  std::string GetEffectiveAppearanceSkinId(const UCreature &creature) const;

  UCreatureActivityDirector &GetActivityDirector() { return ActivityDirector; }
  const UCreatureActivityDirector &GetActivityDirector() const
  {
    return ActivityDirector;
  }
  UCreatureGroupRegistry &GetCreatureGroups() { return CreatureGroups; }
  const UCreatureGroupRegistry &GetCreatureGroups() const
  {
    return CreatureGroups;
  }
  UCreatureEcology &GetCreatureEcology() { return Ecology; }
  const UCreatureEcology &GetCreatureEcology() const { return Ecology; }
  UCreatureBonds &GetCreatureBonds() { return Bonds; }
  const UCreatureBonds &GetCreatureBonds() const { return Bonds; }
  UFactionSystem &GetFactionSystem() { return Factions; }
  const UFactionSystem &GetFactionSystem() const { return Factions; }
  FactionId ResolveCreatureFaction(const UCreature &creature) const;
  void NoteCreatureHurtFactions(CreatureId attackerId, const UCreature &victim);
  void NoteCreatureKilledFactions(CreatureId killerId, const UCreature &victim);
  bool MoveCreatureUnseen(UCreature &creature, const glm::vec3 &beside);
  bool IsVisibleToPlayer(const glm::vec3 &origin, float height) const;
  UCreaturePosePresenterRegistry &GetPosePresenterRegistry()
  {
    return PosePresenterRegistry;
  }
  const UCreaturePosePresenterRegistry &GetPosePresenterRegistry() const
  {
    return PosePresenterRegistry;
  }

private:
  UWorld &Owner;
  UCreatureRegistry Registry;
  UCreatureAppearanceCache AppearanceCache;
  UCreaturePopulationController Population;
  std::shared_ptr<UCreatureDefinitionStorage> CreatureDefinitions;
  std::shared_ptr<USkinDefinitionStorage> SkinDefinitions;
  UCreatureActivityDirector ActivityDirector;
  UCreatureGroupRegistry CreatureGroups;
  UCreatureEcology Ecology;
  UCreatureBonds Bonds;
  UFactionSystem Factions;
  UCreaturePosePresenterRegistry PosePresenterRegistry;
};

/// Body origin `aheadBlocks` ahead of the viewer camera (falls back to the
/// world spawn point / player body). Shared by palette spawn, QA and /spawn.
glm::vec3 ComputeSpawnBodyOriginAhead(UWorld &world, float aheadBlocks = 3.0f);

} // namespace cutum

#endif // WORLDENVIRONMENT_H
