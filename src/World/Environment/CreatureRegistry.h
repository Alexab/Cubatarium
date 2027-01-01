#ifndef CREATUREREGISTRY_H
#define CREATUREREGISTRY_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureRemovalQueue.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "World/Collision/IUCreatureCollisionQuery.h"
#include "World/Environment/CreatureSpatialIndex.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace cutum
{

/// Owns the live creature map, deferred-removal iteration guard, spatial index,
/// player/controlled ids, world-scoped generation counter, and TTL environment
/// probe memo (bound to this world's generation instead of a process global).
class UCreatureRegistry
{
public:
  UCreatureRegistry();

  UCreature *GetCreature(CreatureId id);
  const UCreature *GetCreature(CreatureId id) const;
  UCreature *GetControlledCreature();
  const UCreature *GetControlledCreature() const;
  UCreature *GetPlayerCreature();
  const UCreature *GetPlayerCreature() const;

  CreatureId GetControlledCreatureId() const { return ControlledCreatureId; }
  CreatureId GetPlayerCreatureId() const { return PlayerCreatureId; }
  const std::unordered_set<CreatureId> &GetPlayerCreatureIds() const
  {
    return PlayerCreatureIds;
  }
  void SetPlayerCreatureId(CreatureId id);
  void AddPlayerCreatureId(CreatureId id);
  void RemovePlayerCreatureId(CreatureId id);
  void SetControlledCreatureId(CreatureId id) { ControlledCreatureId = id; }

  uint64_t GetGeneration() const { return CreatureGeneration; }
  size_t Count() const { return Creatures.size(); }
  bool ContainsRaw(CreatureId id) const { return Creatures.count(id) != 0; }
  bool IsRemovalPending(CreatureId id) const
  {
    return CreatureRemovals.IsPending(id);
  }
  CreatureId GetNextCreatureId() const { return NextCreatureId; }
  void AdvanceNextCreatureId(CreatureId minNext);

  void Insert(CreatureId id, std::unique_ptr<UCreature> creature);
  bool MarkRemoved(CreatureId id);
  void FlushPendingRemovals();
  void ForEach(const std::function<void(UCreature &)> &fn);
  void ForEach(const std::function<void(const UCreature &)> &fn) const;
  void Clear();

  void SyncSpatialIndex();
  void UpdateInSpatialIndex(const UCreature &creature);
  void RemoveFromSpatialIndex(CreatureId id);

  std::optional<ControlledCreatureInfo> QueryControlledCreatureInfo() const;
  std::vector<ControlledCreatureInfo>
  QueryPlayersInRadius(const glm::vec3 &center, float radius) const;
  std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &center,
                                            float radius) const;
  std::vector<CreatureNeighborView>
  QueryNeighborsInRadius(const glm::vec3 &center, float radius,
                         CreatureId skip_id) const;
  std::vector<CreatureNeighborView>
  QueryNeighborsOverlappingVolume(const CollisionVolume &vol,
                                  CreatureId skip_id) const;
  bool AnyVolumeOverlapsExcluding(const CollisionVolume &vol, CreatureId skipA,
                                  CreatureId skipB) const;
  void QueryOverlappingNonPlayerVolumes(
      const CollisionVolume &vol, CreatureId skipCreatureId,
      CreatureId skipSecondId, std::vector<CreatureCollisionBox> &out) const;
  bool CheckCreatureCollisionVolume(const CollisionVolume &vol,
                                    CreatureId skipCreatureId) const;
  std::optional<std::pair<CreatureId, float>>
  FindMountUnder(const glm::vec3 &feetPos, const glm::vec3 &halfExtents,
                 CreatureId skipId) const;

  /// World-epoch-scoped TTL environment probe cache (replaces global gProbeMemo).
  EnvironmentSample ProbeEnvironmentMemoized(
      const glm::vec3 &bodyOrigin, const glm::vec3 &sizeBlocks,
      const std::function<EnvironmentSample()> &compute) const;
  void ClearEnvironmentProbeMemo() const;

private:
  struct ProbeMemoKey
  {
    int32_t X{0};
    int32_t Y{0};
    int32_t Z{0};
    int32_t Sx{0};
    int32_t Sy{0};
    int32_t Sz{0};
    uint64_t Generation{0};

    bool operator==(const ProbeMemoKey &o) const
    {
      return X == o.X && Y == o.Y && Z == o.Z && Sx == o.Sx && Sy == o.Sy &&
             Sz == o.Sz && Generation == o.Generation;
    }
  };

  struct ProbeMemoKeyHash
  {
    size_t operator()(const ProbeMemoKey &k) const
    {
      size_t h = 1469598103934665603ull;
      for (const int32_t v : {k.X, k.Y, k.Z, k.Sx, k.Sy, k.Sz})
      {
        h ^= static_cast<uint32_t>(v);
        h *= 1099511628211ull;
      }
      h ^= k.Generation;
      h *= 1099511628211ull;
      return h;
    }
  };

  struct ProbeMemoEntry
  {
    EnvironmentSample Sample;
    std::chrono::steady_clock::time_point Timestamp;
  };

  std::unordered_map<CreatureId, std::unique_ptr<UCreature>> Creatures;
  mutable UCreatureRemovalQueue CreatureRemovals;
  uint64_t CreatureGeneration{0};
  CreatureId NextCreatureId{1};
  CreatureId PlayerCreatureId{0};
  std::unordered_set<CreatureId> PlayerCreatureIds;
  CreatureId ControlledCreatureId{0};
  UCreatureSpatialIndex CreatureSpatialIndex;
  bool CreatureSpatialIndexReady{false};
  mutable std::unordered_map<ProbeMemoKey, ProbeMemoEntry, ProbeMemoKeyHash>
      EnvironmentProbeMemo;
};

} // namespace cutum

#endif // CREATUREREGISTRY_H
