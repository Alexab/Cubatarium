#include "World/Environment/WorldEnvironment.h"
#include "Game/Survival/SurvivalSystems.h"
#include "World/Items/WorldItemSystem.h"
#include <unordered_set>

#include "Activity/CreatureActivityRegistry.h"
#include "Activity/CreatureActivityTypes.h"
#include "Activity/IUWorldPerception.h"
#include "Activity/WorldCreatureActivitySink.h"
#include "Creatures/Bonds/CreatureBondJson.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreaturePersistenceJson.h"
#include "Creatures/Core/CreatureReach.h"
#include "Creatures/Core/UCreatureFactory.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Environment/CreatureSpawnPlacement.h"
#include "Creatures/Player/Player.h"
#include "Creatures/Player/User.h"
#include "Creatures/Spawning/CreatureLoadRecovery.h"
#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Creatures/Spawning/CreatureSpawnSelection.h"
#include "Creatures/Spawning/NaturalSpawnRules.h"
#include "Creatures/Stats/CreatureStatsJson.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureVisualFactory.h"
#include "Game/ModePolicy.h"
#include "Game/WorldGameMode.h"
#include "Pose/CreaturePosePresenterRegistry.h"
#include "World/View/IUWorldCameraView.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Diagnostics/CreatureTickTrace.h"
#include "World/IO/ChunkStorageService.h"
#include "World/Math/CollisionVolume.h"
#include "World/Math/GridMath.h"
#include "World/Raycast/BlockRaycast.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include "World/Persistence/OwnershipSnapshot.h"
#include <vector>

namespace cutum
{

namespace
{

/// Bumped when creatures.json layout changes; old versions keep loading via
/// the migration notes in LoadCreatures.
constexpr int kCreatureSaveFormatVersion = 2;

/// Hard ceiling on simultaneously existing creatures, on top of the mode and
/// population rules in CreaturePopulationRules.h.
constexpr size_t kAbsoluteCreatureLimit = 128;

} // namespace

using json = nlohmann::json;

namespace
{
bool IsCreatureVolumeLoadedAt(const UWorld &world, const glm::vec3 &origin,
                              const glm::vec3 &sizeBlocks)
{
  const CollisionVolume volume = CollisionVolumeFromBody(origin, sizeBlocks);
  const glm::ivec3 minChunk = UChunkManager::WorldToChunk(
      WorldPosToBlock(volume.center - volume.halfExtents));
  const glm::ivec3 maxChunk = UChunkManager::WorldToChunk(
      WorldPosToBlock(volume.center + volume.halfExtents));
  const UChunkManager &chunks = world.GetBlockWorld().GetChunkManager();
  for (int x = minChunk.x; x <= maxChunk.x; ++x)
  {
    for (int y = minChunk.y; y <= maxChunk.y; ++y)
    {
      for (int z = minChunk.z; z <= maxChunk.z; ++z)
      {
        if (!chunks.HasChunk(glm::ivec3(x, y, z)))
        {
          return false;
        }
      }
    }
  }
  return true;
}

} // namespace

namespace
{
uint64_t NextCreatureGeneration()
{
  static std::atomic<uint64_t> counter{0};
  return ++counter;
}
} // namespace

UWorldEnvironment::UWorldEnvironment(UWorld &owner)
    : Owner(owner), SpawnPlanner(NaturalPopulationRng)
{
  CreatureGeneration = NextCreatureGeneration();
}

void UWorldEnvironment::Initialize()
{
  RegisterDefaultCreaturePosePresenters(PosePresenterRegistry);
  NaturalPopulationRng.seed(Owner.GetWorldSeed());
}

void UWorldEnvironment::SetCreatureDefinitionStorage(
    std::shared_ptr<UCreatureDefinitionStorage> storage)
{
  CreatureDefinitions = std::move(storage);
  RegisterDefaultActivityAgents();
}

void UWorldEnvironment::SetSkinDefinitionStorage(
    std::shared_ptr<USkinDefinitionStorage> storage)
{
  SkinDefinitions = std::move(storage);
}

void UWorldEnvironment::RegisterDefaultActivityAgents()
{
  struct RebindActivity
  {
    CreatureId Id{0};
    std::string behaviorId;
    CreatureBehaviorParams behavior;
  };
  std::vector<RebindActivity> rebind;
  for (const auto &entry : Creatures)
  {
    if (!entry.second)
    {
      continue;
    }
    const CreatureDefinition *def =
        GetCreatureDefinition(entry.second->GetTypeId());
    if (!def || def->role == CreatureRole::ControlledDefault ||
        def->behavior.Id.empty() || def->behavior.Id == "none")
    {
      continue;
    }
    rebind.push_back({entry.first, def->behavior.Id, def->behavior});
  }
  ActivityDirector.Clear();
  RegisterDefaultCreatureActivityAgents(ActivityDirector);
  for (const auto &pair : rebind)
  {
    ActivityDirector.OnCreatureAdded(pair.Id, pair.behaviorId, &pair.behavior);
  }
}

std::optional<ControlledCreatureInfo>
UWorldEnvironment::QueryControlledCreatureInfo() const
{
  if (ControlledCreatureId == 0)
  {
    return std::nullopt;
  }
  const UCreature *controlled = GetControlledCreature();
  if (!controlled)
  {
    return std::nullopt;
  }
  ControlledCreatureInfo info;
  info.Id = ControlledCreatureId;
  info.eyePosition = controlled->GetEyePosition();
  info.bodyOrigin = controlled->GetBodyOrigin();
  const CreatureLocomotionFacts &facts = controlled->GetLocomotionFacts();
  info.gait = facts.state == LocomotionState::Crouch ? PlayerGait::Crouch
              : facts.state == LocomotionState::Run  ? PlayerGait::Sprint
              : facts.horizontalSpeed > 0.3f         ? PlayerGait::Walk
                                                     : PlayerGait::Still;
  return info;
}

void UWorldEnvironment::SyncCreatureSpatialIndex()
{
  std::unordered_set<CreatureId> alive;
  ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.IsPlayerCharacter() || creature.ExternalMotion)
        {
          return;
        }
        const CreatureId id = creature.GetId();
        alive.insert(id);
        const CollisionVolume vol = creature.GetCollisionVolume();
        CreatureSpatialIndex.Upsert(id, creature.GetBodyOrigin(),
                                    vol.halfExtents);
      });
  CreatureSpatialIndex.PruneExcept(alive);
  CreatureSpatialIndexReady = true;
}

void UWorldEnvironment::UpdateCreatureInSpatialIndex(const UCreature &creature)
{
  if (creature.IsPlayerCharacter())
  {
    return;
  }
  const CollisionVolume vol = creature.GetCollisionVolume();
  CreatureSpatialIndex.Upsert(creature.GetId(), creature.GetBodyOrigin(),
                              vol.halfExtents);
  CreatureSpatialIndexReady = true;
}

std::vector<CreatureId>
UWorldEnvironment::CreaturesInRadius(const glm::vec3 &center,
                                     float radius) const
{
  if (CreatureSpatialIndexReady)
  {
    return CreatureSpatialIndex.QueryRadius(center, radius, 0);
  }
  std::vector<CreatureId> out;
  const float radius_sq = radius * radius;
  ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.IsPlayerCharacter() || creature.ExternalMotion)
        {
          return;
        }
        const glm::vec3 delta = creature.GetBodyOrigin() - center;
        const float dist_sq = delta.x * delta.x + delta.z * delta.z;
        if (dist_sq <= radius_sq)
        {
          out.push_back(creature.GetId());
        }
      });
  return out;
}

std::vector<CreatureNeighborView>
UWorldEnvironment::QueryCreatureNeighborsOverlappingVolume(
    const CollisionVolume &vol, CreatureId skip_id) const
{
  if (CreatureSpatialIndexReady)
  {
    return CreatureSpatialIndex.QueryNeighborsOverlappingVolume(vol, skip_id);
  }
  std::vector<CreatureNeighborView> out;
  for (const auto &entry : Creatures)
  {
    if (entry.first == skip_id || CreatureRemovals.IsPending(entry.first))
    {
      continue;
    }
    const CollisionVolume other = entry.second->GetCollisionVolume();
    if (AabbOverlap(vol.center, vol.halfExtents, other.center,
                                  other.halfExtents))
    {
      CreatureNeighborView view;
      view.Id = entry.first;
      view.bodyOrigin = entry.second->GetBodyOrigin();
      out.push_back(view);
    }
  }
  return out;
}

bool UWorldEnvironment::AnyCreatureVolumeOverlapsExcluding(
    const CollisionVolume &vol, CreatureId skipA, CreatureId skipB) const
{
  for (const CreatureNeighborView &neighbor :
       QueryCreatureNeighborsOverlappingVolume(vol, skipA))
  {
    if (neighbor.Id == skipB)
    {
      continue;
    }
    return true;
  }
  return false;
}

void UWorldEnvironment::QueryOverlappingNonPlayerCreatureVolumes(
    const CollisionVolume &vol, CreatureId skipCreatureId,
    CreatureId skipSecondId, std::vector<CreatureCollisionBox> &out) const
{
  out.clear();
  for (const CreatureNeighborView &neighbor :
       QueryCreatureNeighborsOverlappingVolume(vol, skipCreatureId))
  {
    if (neighbor.Id == skipSecondId)
    {
      continue;
    }
    const UCreature *other = GetCreature(neighbor.Id);
    if (!other || other->IsPlayerCharacter())
    {
      continue;
    }
    out.push_back({neighbor.Id, other->GetCollisionVolume()});
  }
}

std::optional<std::pair<CreatureId, float>>
UWorldEnvironment::FindMountUnder(const glm::vec3 &feetPos,
                                  const glm::vec3 &halfExtents,
                                  CreatureId skipId) const
{
  // Any collidable body can carry a rider (collision already makes it solid
  // underfoot); only specks too small to stand on are excluded.
  constexpr float kMinMountHeightBlocks = 0.3f;
  constexpr float kMinMountWidthBlocks = 0.3f;
  // The rider resting exactly on a back does not overlap it, and a fast fall
  // can end a few tenths above/inside it: search the band around the feet.
  constexpr float kMountTopToleranceDown = 0.6f;
  constexpr float kMountTopToleranceUp = 0.5f;

  CollisionVolume riderVol;
  riderVol.center = feetPos + glm::vec3(0.f, halfExtents.y, 0.f);
  riderVol.halfExtents = halfExtents;
  // Neighbor query volume: the rider body stretched down by the tolerance so
  // a creature whose back is just below the feet still overlaps it.
  CollisionVolume queryVol = riderVol;
  queryVol.halfExtents.y += kMountTopToleranceDown * 0.5f;
  queryVol.center.y -= kMountTopToleranceDown * 0.5f;
  std::optional<std::pair<CreatureId, float>> best;
  for (const CreatureNeighborView &neighbor :
       QueryCreatureNeighborsOverlappingVolume(queryVol, skipId))
  {
    const UCreature *candidate = GetCreature(neighbor.Id);
    if (!candidate || candidate->IsPlayerCharacter() ||
        candidate->IsPossessed())
    {
      continue;
    }
    const CollisionVolume body = candidate->GetCollisionVolume();
    if (body.halfExtents.y * 2.f < kMinMountHeightBlocks ||
        std::max(body.halfExtents.x, body.halfExtents.z) * 2.f <
            kMinMountWidthBlocks)
    {
      continue;
    }
    const float backY = body.center.y + body.halfExtents.y;
    if (backY < feetPos.y - kMountTopToleranceDown ||
        backY > feetPos.y + kMountTopToleranceUp)
    {
      continue;
    }
    const float overlapX = riderVol.halfExtents.x + body.halfExtents.x -
                           std::abs(riderVol.center.x - body.center.x);
    const float overlapZ = riderVol.halfExtents.z + body.halfExtents.z -
                           std::abs(riderVol.center.z - body.center.z);
    if (overlapX < 0.05f || overlapZ < 0.05f)
    {
      continue;
    }
    if (!best || backY > best->second)
    {
      best = std::make_pair(neighbor.Id, backY);
    }
  }
  return best;
}

std::vector<CreatureNeighborView>
UWorldEnvironment::QueryCreatureNeighborsInRadius(const glm::vec3 &center,
                                                  float radius,
                                                  CreatureId skip_id) const
{
  if (CreatureSpatialIndexReady)
  {
    return CreatureSpatialIndex.QueryNeighbors(center, radius, skip_id);
  }
  std::vector<CreatureNeighborView> out;
  const float radius_sq = radius * radius;
  ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.GetId() == skip_id || creature.IsPlayerCharacter())
        {
          return;
        }
        const glm::vec3 origin = creature.GetBodyOrigin();
        const glm::vec3 delta = origin - center;
        const float dist_sq = delta.x * delta.x + delta.z * delta.z;
        if (dist_sq <= radius_sq)
        {
          CreatureNeighborView neighbor;
          neighbor.Id = creature.GetId();
          neighbor.bodyOrigin = origin;
          out.push_back(neighbor);
        }
      });
  return out;
}

void UWorldEnvironment::ClearCreatures()
{
  ActivityDirector.Clear();
  CreatureGroups.Clear();
  Ecology.Clear();
  Bonds.Clear();
  CreatureRemovals.Clear();
  Creatures.clear();
  CreatureGeneration = NextCreatureGeneration();
  // Reseed so a world reloaded in one session does not replay the exact
  // same natural-population random stream.
  NaturalPopulationRng.seed(Owner.GetWorldSeed());
  NaturalPopulationTimer = 0.f;
  NaturalPopulationBurstRemaining = 8;
  LoadedFromPersistedCreatures = false;
  CreaturesAwaitingPositionCheck.clear();
  StuckCreatures.Clear();
  PositionCheckTimer = 0.f;
  StuckCheckTimer = 0.f;
  CreatureSpatialIndex.Clear();
  CreatureSpatialIndexReady = false;
  NextCreatureId = 1;
  PlayerCreatureId = 0;
  ControlledCreatureId = 0;
}

void UWorldEnvironment::ResetBeforeEntityLoad() { ClearCreatures(); }

UCreature *UWorldEnvironment::GetCreature(CreatureId id)
{
  if (CreatureRemovals.IsPending(id))
  {
    return nullptr;
  }
  const auto it = Creatures.find(id);
  return it != Creatures.end() ? it->second.get() : nullptr;
}

const UCreature *UWorldEnvironment::GetCreature(CreatureId id) const
{
  if (CreatureRemovals.IsPending(id))
  {
    return nullptr;
  }
  const auto it = Creatures.find(id);
  return it != Creatures.end() ? it->second.get() : nullptr;
}

UCreature *UWorldEnvironment::GetControlledCreature()
{
  return GetCreature(ControlledCreatureId);
}

const UCreature *UWorldEnvironment::GetControlledCreature() const
{
  return GetCreature(ControlledCreatureId);
}

UCreature *UWorldEnvironment::GetPlayerCreature()
{
  return GetCreature(PlayerCreatureId);
}

const UCreature *UWorldEnvironment::GetPlayerCreature() const
{
  return GetCreature(PlayerCreatureId);
}

bool UWorldEnvironment::SetControlledCreature(CreatureId id)
{
  if (id == 0 || !GetCreature(id))
  {
    return false;
  }
  if (ControlledCreatureId != 0)
  {
    if (UCreature *prev = GetCreature(ControlledCreatureId))
    {
      prev->SetPossessed(false);
    }
  }
  ControlledCreatureId = id;
  if (UCreature *creature = GetCreature(id))
  {
    creature->SetPossessed(true);
    if (const CreatureDefinition *def =
            GetCreatureDefinition(creature->GetTypeId()))
    {
      if (auto camera = Owner.GetCurrentCameraView())
      {
        Owner.ApplyLocomotionDefinitionToCamera(*camera, *def);
      }
    }
  }
  return true;
}

void UWorldEnvironment::SnapCreatureFeetToGround(UCreature &creature) const
{
  const glm::vec3 origin = creature.GetBodyOrigin();
  const int gx = WorldCoordToBlockIndex(origin.x);
  const int gz = WorldCoordToBlockIndex(origin.z);
  if (const std::optional<float> feetY =
          cutum::ResolveTerrestrialFootprintFeetY(
              Owner, origin, creature.GetBounds().profile.restSizeBlocks))
  {
    creature.SetBodyOrigin(glm::vec3(origin.x, *feetY, origin.z));
  }
  else if (const std::optional<float> feetY =
               Owner.QueryGroundFeetYColumn(gx, gz))
  {
    creature.SetBodyOrigin(glm::vec3(origin.x, *feetY, origin.z));
  }
}

CreatureId UWorldEnvironment::SpawnCreature(const std::string &speciesId,
                                            const glm::vec3 &bodyOrigin,
                                            const std::string &skinId,
                                            CreatureSpawnSource source, CreatureId savedPlayerId)
{
  const CreatureDefinition *def =
      CreatureDefinitions ? CreatureDefinitions->Get(speciesId) : nullptr;
  if (!def)
  {
    std::cerr << "SpawnCreature: unknown species '" << speciesId << "'"
              << std::endl;
    return 0;
  }

  const bool controlledDefault = def->role == CreatureRole::ControlledDefault;
  if (controlledDefault && PlayerCreatureId != 0)
  {
    return 0;
  }
  if (!controlledDefault && Owner.IsHardcoreDead())
  {
    return 0;
  }
  if (!controlledDefault &&
      (!ModePolicy::AllowsCreatureSpawn(Owner.GetGameMode(), source) ||
       !def->catalog.spawnable))
  {
    return 0;
  }
  if (source == CreatureSpawnSource::NaturalPopulation &&
      (!def->catalog.naturalSpawnable ||
       (HasCreatureTag(def->catalog.tags, "hostile") &&
        !ModePolicy::AllowsHostileSpawning(Owner.GetGameMode(),
                                           Owner.GetDifficulty()))))
  {
    return 0;
  }
  if (source == CreatureSpawnSource::NaturalPopulation)
  {
    const UCreature *player = Owner.GetPlayerCreature();
    if (!player)
    {
      return 0;
    }
    const auto kind = PopulationClassOf(def->catalog.tags, def->habitat);
    NearbyPrey nearby;
    const CreaturePopulationCounts counts = CountNaturalPopulation(
        player->GetBodyOrigin(), Owner.IsCreatureEcologyEnabled() &&
                                          kind == PopulationClass::Predator
                                      ? &nearby
                                      : nullptr);
    if (!CreaturePopulationRules::CanAddNaturalCreature(
            counts, kind, Owner.GetDifficulty(), Owner.GetGameMode(),
            Owner.IsCreatureEcologyEnabled()) ||
        HunterRoom(*def, nearby, counts) <= 0)
    {
      return 0;
    }
  }
  if (!controlledDefault && Creatures.size() >= kAbsoluteCreatureLimit)
  {
    return 0;
  }

  const glm::vec3 spawnOrigin = AdjustSpawnBodyOrigin(Owner, *def, bodyOrigin);
  const glm::vec3 spawnSize = def->bounds.restSizeBlocks;
  glm::vec3 resolvedSpawn = cutum::TryDepenetrateSpawnOrigin(
      Owner, def->habitat, spawnOrigin, spawnSize, 0);
  if (def->role != CreatureRole::ControlledDefault)
  {
    if (source == CreatureSpawnSource::NaturalPopulation &&
        !IsCreatureVolumeLoadedAt(Owner, resolvedSpawn, spawnSize))
    {
      return 0;
    }
    if (!cutum::HabitatAllowsAtForSpawn(Owner, def->habitat, resolvedSpawn,
                                        spawnSize))
    {
      std::cerr << "SpawnCreature: invalid habitat for '" << speciesId << "'"
                << std::endl;
      return 0;
    }
    const CollisionVolume spawnVol = InsetCollisionVolumeForSpawn(
        CollisionVolumeFromBody(resolvedSpawn, spawnSize));
    if (Owner.CheckCreatureCollisionVolume(spawnVol, 0) ||
        Owner.CheckBlockCollisionVolume(spawnVol))
    {
      std::cerr << "SpawnCreature: no space for '" << speciesId << "'"
                << std::endl;
      return 0;
    }
  }

  if (NextCreatureId == UINT64_MAX ||
      (savedPlayerId && (!controlledDefault || savedPlayerId == UINT64_MAX ||
                         Creatures.count(savedPlayerId))))
    return 0;
  const CreatureId id = savedPlayerId ? savedPlayerId : NextCreatureId;
  NextCreatureId = std::max(NextCreatureId, id + 1);

  CreatureBuildParams buildParams;
  buildParams.Id = id;
  buildParams.bodyOrigin = resolvedSpawn;
  buildParams.Source = source;
  buildParams.SkinId = skinId;
  buildParams.AllowFlight =
      ModePolicy::AllowsFlight(Owner.GetGameMode(), def->habitat);
  Creatures[id] = UCreatureFactory::Build(*def, buildParams);
  if (def->ecology.diet && Owner.IsCreatureEcologyEnabled())
  {
    CreatureVitals &vitals = Creatures[id]->GetVitals();
    vitals.satiety = vitals.maxSatiety * UCreatureEcology::BirthSatiety(source);
  }
  Creatures[id]->GetInventory().SetItemDefinitions(
      Owner.GetItemDefinitionStorage());
  Creatures[id]->GetInventory().SetCreative(Owner.GetGameMode() ==
                                            WorldGameMode::Creative);
  if (def->habitat == CreatureHabitat::Terrestrial)
  {
    SnapCreatureFeetToGround(*Creatures[id]);
  }
  else if (def->habitat == CreatureHabitat::Amphibious)
  {
    const EnvironmentSample env = ProbeEnvironmentAt(
        Owner, Creatures[id]->GetBodyOrigin(), def->bounds.restSizeBlocks);
    if (!env.inWater)
    {
      SnapCreatureFeetToGround(*Creatures[id]);
    }
  }
  if (def->role != CreatureRole::ControlledDefault)
  {
    ActivityDirector.OnCreatureAdded(id, def->behavior.Id, &def->behavior);
  }
  if (!Creatures[id]->IsPlayerCharacter())
  {
    const CollisionVolume vol = Creatures[id]->GetCollisionVolume();
    CreatureSpatialIndex.Upsert(id, Creatures[id]->GetBodyOrigin(),
                                vol.halfExtents);
    CreatureSpatialIndexReady = true;
  }
  return id;
}

CreaturePopulationCounts
UWorldEnvironment::CountNaturalPopulation(const glm::vec3 &playerOrigin,
                                          NearbyPrey *nearby)
{
  // Single scan shared by cap checks and the population tick (audit S4 —
  // the loop was duplicated in SpawnCreature and TickNaturalPopulation).
  CreaturePopulationCounts counts;
  ForEachCreature(
      [&](UCreature &creature)
      {
        if (creature.IsPlayerCharacter() || creature.ExternalMotion)
        {
          return;
        }
        const CreatureDefinition *definition =
            GetCreatureDefinition(creature.GetTypeId());
        const PopulationClass kind =
            definition ? PopulationClassOf(definition->catalog.tags,
                                           definition->habitat)
                       : PopulationClass::Land;
        const bool local =
            glm::distance(creature.GetBodyOrigin(), playerOrigin) <=
            CreaturePopulationRules::LocalRadiusBlocks;
        if (nearby && local && UCreatureEcology::IsAvailablePrey(Owner, creature))
        {
          ++(*nearby)[creature.GetTypeId()];
        }
        CreaturePopulationRules::Accumulate(counts, creature.GetSpawnSource(),
                                            kind, local);
      });
  return counts;
}

void UWorldEnvironment::RemoveCreature(CreatureId id)
{
  if (ControlledCreatureId == id)
  {
    ControlledCreatureId = PlayerCreatureId;
  }
  if (PlayerCreatureId == id)
  {
    PlayerCreatureId = 0;
  }
  if (Creatures.find(id) == Creatures.end() || CreatureRemovals.IsPending(id))
  {
    return;
  }
  ActivityDirector.OnCreatureRemoved(id);
  CreatureGroups.Leave(id);
  CreatureSpatialIndex.Remove(id);
  CreaturesAwaitingPositionCheck.erase(id);
  StuckCreatures.Forget(id);
  if (CreatureRemovals.IsIterating())
  {
    // Killed inside a creature loop (melee in the NPC tick): erasing now
    // would destroy a map entry mid-iteration.
    CreatureRemovals.Defer(id);
    return;
  }
  Creatures.erase(id);
}

void UWorldEnvironment::FlushPendingCreatureRemovals()
{
  if (CreatureRemovals.IsIterating())
  {
    return;
  }
  for (const CreatureId id : CreatureRemovals.TakePending())
  {
    Creatures.erase(id);
  }
}

void UWorldEnvironment::ForEachCreature(
    const std::function<void(UCreature &)> &fn)
{
  CreatureRemovals.BeginIteration();
  for (auto &entry : Creatures)
  {
    if (entry.second && !CreatureRemovals.IsPending(entry.first))
    {
      fn(*entry.second);
    }
  }
  if (CreatureRemovals.EndIteration())
  {
    FlushPendingCreatureRemovals();
  }
}

void UWorldEnvironment::ForEachCreature(
    const std::function<void(const UCreature &)> &fn) const
{
  CreatureRemovals.BeginIteration();
  for (const auto &entry : Creatures)
  {
    if (entry.second && !CreatureRemovals.IsPending(entry.first))
    {
      fn(*entry.second);
    }
  }
  // A removal requested here waits for the next non-const iteration or an
  // explicit FlushPendingCreatureRemovals.
  CreatureRemovals.EndIteration();
}

std::string
UWorldEnvironment::ResolveAnimationTypeId(const UCreature &creature) const
{
  if (creature.IsPlayerCharacter())
  {
    if (auto user = Owner.GetCurrentUser())
    {
      const std::string &appearance = user->GetSelectedAppearanceTypeId();
      if (!appearance.empty())
      {
        return appearance;
      }
    }
  }
  return creature.GetTypeId();
}

const CreatureDefinition *
UWorldEnvironment::GetCreatureDefinition(const std::string &typeId) const
{
  if (!CreatureDefinitions)
  {
    return nullptr;
  }
  return CreatureDefinitions->Get(typeId);
}

namespace
{
const std::string &RequestedCreatureSkin(const UCreature &creature, const UUser *user)
{
  if (user)
  {
    if (!user->GetSelectedSkinId().empty())
      return user->GetSelectedSkinId();
    return user->GetSelectedAppearanceTypeId();
  }
  return creature.GetSkinId();
}
}

std::string UWorldEnvironment::GetEffectiveAppearanceSkinId(const UCreature &creature) const
{
  if (!CreatureDefinitions)
    return creature.GetSkinId();
  const auto user = creature.GetSkinId().empty() && creature.IsPlayerCharacter()
                        ? Owner.GetCurrentUser() : nullptr;
  const auto &skinId = RequestedCreatureSkin(creature, user.get());
  if (CreatureDefinitions->Get(creature.GetTypeId()) &&
      FindCreatureVisualSkin(SkinDefinitions.get(), creature.GetTypeId(), skinId))
    return skinId;
  return {};
}

ResolvedCreatureAppearance
UWorldEnvironment::GetResolvedAppearance(const UCreature &creature) const
{
  const auto shared = GetResolvedAppearanceShared(creature);
  return shared ? *shared : ResolvedCreatureAppearance{};
}

std::shared_ptr<const ResolvedCreatureAppearance>
UWorldEnvironment::GetResolvedAppearanceShared(const UCreature &creature) const
{
  if (!CreatureDefinitions)
  {
    return nullptr;
  }
  const USkinDefinitionStorage *skins = SkinDefinitions.get();
  const uint64_t defsRevision =
      CreatureDefinitions->Revision.load(std::memory_order_relaxed);
  const uint64_t skinsRevision =
      skins ? skins->Revision.load(std::memory_order_relaxed) : 0;
  if (defsRevision != AppearanceCacheDefsRevision ||
      skinsRevision != AppearanceCacheSkinsRevision ||
      CreatureDefinitions.get() != AppearanceCacheDefsPtr ||
      skins != AppearanceCacheSkinsPtr)
  {
    CreatureAppearanceCache.clear();
    AppearanceCacheDefsRevision = defsRevision;
    AppearanceCacheSkinsRevision = skinsRevision;
    AppearanceCacheDefsPtr = CreatureDefinitions.get();
    AppearanceCacheSkinsPtr = skins;
  }
  const auto user = creature.GetSkinId().empty() && creature.IsPlayerCharacter()
                        ? Owner.GetCurrentUser() : nullptr;
  const auto &skinId = RequestedCreatureSkin(creature, user.get());
  // Resolving rebuilds part lists with storage lookups; cache per
  // (species, effective skin) — this used to run per creature per frame
  // (audit V6). The key is built in a reused buffer and the hit is shared,
  // not copied: this used to allocate the key and copy the whole appearance
  // (strings and part list) for every visible creature every frame.
  AppearanceKeyScratch.assign(creature.GetTypeId());
  AppearanceKeyScratch += '\x1f';
  AppearanceKeyScratch += skinId;
  if (creature.GetTypeId() == "human")
    AppearanceKeyScratch += '\x1f' + creature.GetHumanAppearance().Key();
  if (const auto it = CreatureAppearanceCache.find(AppearanceKeyScratch);
      it != CreatureAppearanceCache.end())
  {
    return it->second;
  }
  static const USkinDefinitionStorage kNoSkins;
  const USkinDefinitionStorage &skinStorage = skins ? *skins : kNoSkins;
  auto resolved = std::make_shared<const ResolvedCreatureAppearance>(
      ResolveCreatureAppearance(*CreatureDefinitions, skinStorage,
                                creature.GetTypeId(), skinId,
                                creature.GetHumanAppearance()));
  CreatureAppearanceCache[AppearanceKeyScratch] = resolved;
  return resolved;
}

glm::vec3 ComputeSpawnBodyOriginAhead(UWorld &world, float aheadBlocks)
{
  const float eyeHeight = ResolveViewerEyeHeight(world);
  const glm::vec3 eyeOffset(0.0f, eyeHeight, 0.0f);
  glm::vec3 bodyOrigin = world.GetSpawnPoint();
  bodyOrigin.y -= eyeOffset.y;
  if (auto camera = world.GetCurrentCameraView())
  {
    glm::vec3 forward = camera->GetFront();
    forward.y = 0.0f;
    if (glm::length(forward) > 0.01f)
    {
      bodyOrigin = camera->GetPosition() - eyeOffset +
                   glm::normalize(forward) * aheadBlocks;
    }
    else
    {
      bodyOrigin = camera->GetPosition() - eyeOffset +
                   glm::vec3(aheadBlocks, 0.0f, 0.0f);
    }
  }
  else if (UCreature *player = world.GetPlayerCreature())
  {
    bodyOrigin = player->GetBodyOrigin() + glm::vec3(aheadBlocks, 0.0f, 0.0f);
  }
  return bodyOrigin;
}

namespace
{

/// Viewer body (feet origin + size) that spawn candidates must keep clear
/// of. Taken from the camera when there is one: the view is what the spawn
/// is placed against.
void ResolveSpawnViewer(UWorld &world, glm::vec3 &origin, glm::vec3 &size)
{
  size = glm::vec3(0.6f, 1.8f, 0.6f);
  const UCreature *player = world.GetPlayerCreature();
  if (player)
  {
    size = player->GetBounds().profile.restSizeBlocks;
    origin = player->GetBodyOrigin();
  }
  else
  {
    origin = world.GetSpawnPoint();
  }
  if (auto camera = world.GetCurrentCameraView())
  {
    origin = camera->GetPosition() -
             glm::vec3(0.0f, ResolveViewerEyeHeight(world), 0.0f);
  }
}

glm::vec3 ComputeSpawnProbeOrigin(UWorld &world, const CreatureDefinition &def)
{
  glm::vec3 viewerOrigin;
  glm::vec3 viewerSize;
  ResolveSpawnViewer(world, viewerOrigin, viewerSize);
  const glm::vec3 viewProbe = ComputeSpawnBodyOriginAhead(
      world, SpawnAheadDistance(0.5f * std::max(viewerSize.x, viewerSize.z),
                                def.bounds.restSizeBlocks));
  return SnapSpawnProbeToHabitat(world, def, viewProbe);
}

std::vector<glm::vec3> BuildSpawnProbeCandidates(UWorld &world,
                                                 const CreatureDefinition &def,
                                                 const glm::vec3 &baseOrigin)
{
  glm::vec3 viewerOrigin;
  glm::vec3 viewerSize;
  ResolveSpawnViewer(world, viewerOrigin, viewerSize);
  return BuildSizedSpawnCandidates(baseOrigin, def.bounds.restSizeBlocks,
                                   viewerOrigin, viewerSize);
}

void RemapLegacySpeciesType(std::string &type)
{
  if (type == "test_mob" || type == "scout")
  {
    type = "sheep";
  }
  else if (type == "brute")
  {
    type = "sand_monster";
  }
  else if (type == "drifter")
  {
    type = "wolf";
  }
}

void RemapLegacySkinId(std::string &skinId)
{
  if (skinId == "scout_golden")
  {
    skinId = "sheep_wool_golden";
  }
  else if (skinId == "drifter_ice")
  {
    skinId = "wolf_snow";
  }
  else if (skinId == "brute_rust")
  {
    skinId.clear();
  }
}

} // namespace

bool UWorldEnvironment::SpawnCreatureByView(const std::string &speciesId)
{
  if (!ModePolicy::AllowsCreatureSpawn(Owner.GetGameMode(),
                                       CreatureSpawnSource::CreativeManual))
  {
    return false;
  }
  const CreatureDefinition *def =
      CreatureDefinitions ? CreatureDefinitions->Get(speciesId) : nullptr;
  if (!def)
  {
    return false;
  }
  if (!def->catalog.spawnable && def->role != CreatureRole::ControlledDefault)
  {
    return false;
  }
  const glm::vec3 baseOrigin = ComputeSpawnProbeOrigin(Owner, *def);
  for (const glm::vec3 &probe :
       BuildSpawnProbeCandidates(Owner, *def, baseOrigin))
  {
    if (SpawnCreature(speciesId, probe, "",
                      CreatureSpawnSource::CreativeManual) != 0)
    {
      return true;
    }
  }
  return false;
}

bool UWorldEnvironment::CanSpawnCreatureByView(const std::string &speciesId)
{
  if (!ModePolicy::AllowsCreatureSpawn(Owner.GetGameMode(),
                                       CreatureSpawnSource::CreativeManual))
  {
    return false;
  }
  if (Owner.IsHardcoreDead() || Creatures.size() >= kAbsoluteCreatureLimit)
  {
    return false;
  }
  const CreatureDefinition *def =
      CreatureDefinitions ? CreatureDefinitions->Get(speciesId) : nullptr;
  if (!def)
  {
    return false;
  }
  if (!def->catalog.spawnable && def->role != CreatureRole::ControlledDefault)
  {
    return false;
  }
  const glm::vec3 baseOrigin = ComputeSpawnProbeOrigin(Owner, *def);
  for (const glm::vec3 &probe :
       BuildSpawnProbeCandidates(Owner, *def, baseOrigin))
  {
    if (CanSpawnCreatureAt(Owner, *def, probe))
    {
      return true;
    }
  }
  return false;
}

std::string
UWorldEnvironment::GetCreatureSpawnBlockedHint(const std::string &speciesId)
{
  if (!ModePolicy::AllowsCreatureSpawn(Owner.GetGameMode(),
                                       CreatureSpawnSource::CreativeManual))
  {
    return "Creature palette spawning is only available in Creative";
  }
  if (Owner.IsHardcoreDead())
  {
    return "Creature spawning is disabled in a completed Hardcore world";
  }
  if (Creatures.size() >= kAbsoluteCreatureLimit)
  {
    return "Creature population limit reached";
  }
  const CreatureDefinition *def =
      CreatureDefinitions ? CreatureDefinitions->Get(speciesId) : nullptr;
  if (!def)
  {
    return u8"Неизвестный вид";
  }
  if (!def->catalog.spawnable && def->role != CreatureRole::ControlledDefault)
  {
    return u8"Нельзя спавнить";
  }
  const glm::vec3 baseOrigin = ComputeSpawnProbeOrigin(Owner, *def);
  for (const glm::vec3 &probe :
       BuildSpawnProbeCandidates(Owner, *def, baseOrigin))
  {
    if (CanSpawnCreatureAt(Owner, *def, probe))
    {
      return {};
    }
  }
  return ::cutum::GetCreatureSpawnBlockedHint(Owner, *def, baseOrigin);
}

std::optional<CreatureId> UWorldEnvironment::PickCreatureByView(
    const glm::vec3 &eye, const glm::vec3 &front, float maxDistance) const
{
  if (glm::length(front) < 1e-4f)
  {
    return std::nullopt;
  }
  const glm::vec3 dir = glm::normalize(front);
  // Creatures behind a wall are not in view: the first solid block bounds
  // the pick (skins and melee used to land through terrain).
  float reach = maxDistance;
  if (const std::optional<BlockRayHit> blockHit =
          RaycastSolidBlocks(Owner.GetBlockWorld(), Owner.GetBlockRegistry(),
                             eye, dir, maxDistance))
  {
    reach = std::min(reach, blockHit->distance);
  }
  float bestT = std::numeric_limits<float>::max();
  CreatureId bestId = 0;
  ForEachCreature(
      [&](const UCreature &creature)
      {
        // The viewer's own eye sits inside its body box (t = 0), so it won
        // every pick and melee/skin-by-view never reached another creature.
        if (creature.GetId() == ControlledCreatureId)
        {
          return;
        }
        const glm::vec3 size = creature.GetBounds().profile.restSizeBlocks;
        const glm::vec3 center =
            BoundsCollisionCenter(creature.GetBodyOrigin(), size);
        const glm::vec3 half = size * 0.5f;
        const glm::vec3 boxMin = center - half;
        const glm::vec3 boxMax = center + half;
        float t = 0.0f;
        if (!RayIntersectsAabb(eye, dir, boxMin, boxMax, reach, t))
        {
          return;
        }
        if (t < bestT)
        {
          bestT = t;
          bestId = creature.GetId();
        }
      });
  if (bestId == 0)
  {
    return std::nullopt;
  }
  return bestId;
}

bool UWorldEnvironment::TryApplySkin(CreatureId target,
                                     const std::string &skinId,
                                     std::string *outError)
{
  auto setError = [&](const std::string &msg)
  {
    if (outError)
    {
      *outError = msg;
    }
  };
  UCreature *creature = GetCreature(target);
  if (!creature)
  {
    setError("UCreature not found");
    return false;
  }
  if (!SkinDefinitions)
  {
    setError("Skin catalog not loaded");
    return false;
  }
  const SkinDefinition *skin = SkinDefinitions->Get(skinId);
  if (!skin)
  {
    setError("Unknown skin");
    return false;
  }
  if (!SkinDefinitions->IsCompatible(skinId, creature->GetTypeId()))
  {
    setError("Skin is not compatible with this species");
    return false;
  }
  creature->SetSkinId(skinId);
  if (const CreatureDefinition *def =
          GetCreatureDefinition(creature->GetTypeId()))
  {
    creature->SetVisual(CreateCreatureVisual(*def));
  }
  return true;
}

void UWorldEnvironment::LinkUsersToPlayerCreatures(
    std::map<std::string, std::shared_ptr<UUser>> &users)
{
  for (auto &entry : users)
  {
    if (entry.second && entry.second->GetPlayerCreatureId() == 0 &&
        PlayerCreatureId != 0)
    {
      entry.second->SetPlayerCreatureId(PlayerCreatureId);
    }
  }
}

void UWorldEnvironment::LoadCreatures(const std::string &file_name, const json *staged)
{
  if (!staged && !std::filesystem::exists(file_name))
    return;
  try
  {
    json data = staged ? *staged : ReadOwnershipJson(file_name);
    if (!staged && ownership::Validate(data, json::object(), false))
      BackupOwnership(std::filesystem::path(file_name).parent_path());
    if (!data.at("creatures").empty() && !CreatureDefinitions)
      throw std::runtime_error("Creature definitions unavailable");
    LoadedFromPersistedCreatures = true;
    NaturalPopulationBurstRemaining = 0;
    bool legacyInventory = data.contains("world_physical_v1");
    for (const auto &saved : data["creatures"])
      legacyInventory |= saved.value("inventory_version", 0) < 4;
    if (legacyInventory && !staged)
    {
      std::error_code backupError;
      std::filesystem::copy_file(file_name, file_name + ".inventory-pre-v4.bak",
                                 std::filesystem::copy_options::skip_existing,
                                 backupError);
      if (backupError)
        throw std::runtime_error("Creature inventory backup failed: " +
                                 backupError.message());
    }
    const int formatVersion = data.value("format_version", 0);
    if (formatVersion == 0)
    {
      std::cerr << "LoadCreatures: no format_version in " << file_name
                << "; loading as pre-versioning save" << std::endl;
    }
    ActivityDirector.Clear();
    std::vector<UCreatureGroupRegistry::SavedMember> savedMembers;
    for (const auto &c : data["creatures"])
    {
      const auto id = c.at("id").get<CreatureId>();
      ownership::Check(!Creatures.count(id), "identifier belongs to an existing actor");
      std::string type = c.at("type").get<std::string>();
      RemapLegacySpeciesType(type);
      ownership::Check(type != "player", "unexpected player in creature list");
      std::string skin = c.value("skin_id", "");
      RemapLegacySkinId(skin);
      const glm::vec3 bodyOrigin = ReadCreatureBodyOrigin(c, glm::vec3(0.0f));
      const CreatureDefinition *def = CreatureDefinitions->Get(type);
      if (!def)
        throw std::runtime_error("Unknown saved creature: " + type);
      CreatureBuildParams buildParams;
      buildParams.Id = id;
      buildParams.bodyOrigin = bodyOrigin;
      buildParams.Source = ReadCreatureSpawnSource(c);
      buildParams.SkinId = skin;
      // Restored creatures clamp flight exactly like fresh spawns (audit S3).
      buildParams.AllowFlight =
          ModePolicy::AllowsFlight(Owner.GetGameMode(), def->habitat);
      buildParams.SavedState = &c;
      buildParams.AllowPlayerRole = false;
      auto creature = UCreatureFactory::Build(*def, buildParams);
      ownership::Check(creature != nullptr, "could not build a saved creature");
      if (c.contains("human_appearance"))
        creature->SetHumanAppearance(
            c["human_appearance"].get<HumanAppearance>());
      // Resolve the position with the saved collision size, even before
      // terrain has streamed in. A juvenile may fit where an adult cannot.
      creature->GetBond() = ReadCreatureBond(c);
      if (creature->GetBond().tame &&
          CountsTowardNaturalPopulationLimit(creature->GetSpawnSource()))
      {
        creature->SetSpawnSource(CreatureSpawnSource::Kept);
      }
      if (const float scale = BondRules::BodyScale(creature->GetBond());
          scale != 1.f)
      {
        creature->SetBodyScale(*def, scale);
      }
      // Cooperative loading restores entities before it reads terrain chunks.
      // Only resolve collision/habitat now if this entity's chunk is present;
      // otherwise retain its saved position and retry as streaming loads it.
      glm::vec3 loaded_origin = creature->GetBodyOrigin();
      bool safePositionResolved = false;
      if (const auto recovered =
              FindRecoveredOrigin(*creature, *def, loaded_origin))
      {
        loaded_origin = *recovered;
        safePositionResolved = true;
      }
      else
      {
        CreaturesAwaitingPositionCheck.insert(id);
      }
      creature->SetBodyOrigin(loaded_origin);
      if (safePositionResolved && def->habitat == CreatureHabitat::Terrestrial)
      {
        SnapCreatureFeetToGround(*creature);
      }
      // Saved yaw: turn the collision box with the body before the index
      // sees it (a whale saved facing +X was restored 11 long along Z).
      creature->UpdateFootprintOrientation(Owner);
      ReadCreatureEffects(c, creature->GetStatusEffects());
      creature->GetInventory().SetItemDefinitions(
          Owner.GetItemDefinitionStorage());
      Creatures[id] = std::move(creature);
      ActivityDirector.OnCreatureAdded(id, def->behavior.Id, &def->behavior);
      if (const auto group = c.value("group_id", uint64_t{0});
          group && !Creatures.at(id)->GetBond().tame)
      {
        const auto rank = c.find("group_order");
        const bool valid = rank != c.end() && rank->is_number_integer() &&
                           (rank->is_number_unsigned() || rank->get<int64_t>() >= 0);
        savedMembers.push_back(
            {group, id, type, valid ? rank->get<uint64_t>() : UINT64_MAX});
      }
      NextCreatureId = std::max(NextCreatureId, id + 1);
    }
    CreatureGroups.RestoreMembers(std::move(savedMembers));
    if (PlayerCreatureId != 0 && ControlledCreatureId == 0)
    {
      ControlledCreatureId = PlayerCreatureId;
    }
    UWorldItemSystem::Instance().Deserialize(data);
    USurvivalSystems::Instance().Deserialize(data);
    Ecology.Load(Owner, data);
    SyncCreatureSpatialIndex();
  }
  catch (const std::exception &e)
  {
    std::cerr << "LoadCreatures: " << e.what() << std::endl;
    throw;
  }
}

void UWorldEnvironment::SaveCreatures(const std::string &file_name)
{
  Owner.RequireOwnershipWrite();
  FlushPendingCreatureRemovals();
  json root;
  root["format_version"] = kCreatureSaveFormatVersion;
  json arr = json::array();
  for (const auto &entry : Creatures)
  {
    if (!entry.second || entry.second->IsPlayerCharacter())
    {
      continue;
    }
    const UCreature &creature = *entry.second;
    json item;
    item["id"] = creature.GetId();
    item["type"] = creature.GetTypeId();
    if (creature.GetTypeId() == "human")
      item["human_appearance"] = creature.GetHumanAppearance();
    WriteCreatureSpawnSource(item, creature.GetSpawnSource());
    if (!creature.GetSkinId().empty())
    {
      item["skin_id"] = creature.GetSkinId();
    }
    WriteCreatureBodyOrigin(item, creature.GetBodyOrigin());
    item["yaw"] = creature.GetYaw();
    item["pitch"] = creature.GetPitch();
    if (creature.IsFootprintSwapped())
    {
      item["footprint_swapped"] = true;
    }
    if (const auto *group = CreatureGroups.Find(creature.GetId());
        group && group->members.size() > 1)
    {
      item["group_id"] = CreatureGroups.GroupOf(creature.GetId());
      item["group_order"] = CreatureGroups.IndexOf(creature.GetId());
    }
    item["movement_mode"] =
        creature.GetMovementMode() == CreatureMovementMode::Flying ? "flying"
                                                                   : "walking";
    WriteCreatureEffects(item, creature.GetStatusEffects());
    WriteCreatureBond(item, creature.GetBond());
    creature.GetInventory().SerializeToJson(item);
    CreatureStatsJson::Write(item, creature.GetVitals(),
                             creature.GetAttributes());
    arr.push_back(item);
  }
  root["creatures"] = arr;
  USurvivalSystems::Instance().Serialize(root);
  Ecology.Save(Owner, root);
  UWorldItemSystem::Instance().Serialize(root);
  ownership::Validate(root, json::object(), false);

  const auto text = root.dump(2);
  std::error_code failure;
  if (!Owner.GetChunkStorage().WriteBytesAtomically(
          file_name, std::vector<uint8_t>(text.begin(), text.end()), &failure,
          WorldFileDurability::Flushed))
    throw std::filesystem::filesystem_error(
        "Cannot save creature ownership snapshot", file_name, failure);

}

void UWorldEnvironment::ReloadAllCreatureVisuals()
{
  ForEachCreature(
      [this](UCreature &creature)
      {
        const CreatureDefinition *def =
            GetCreatureDefinition(creature.GetTypeId());
        if (!def)
        {
          return;
        }
        creature.SetVisual(CreateCreatureVisual(*def));
      });
}

void UWorldEnvironment::TickActivity(IUWorldPerception &perception,
                                     UWorldCreatureActivitySink &sink, float dt,
                                     CreatureFrameLoad load)
{
  // The index is maintained incrementally: spawn/remove and per-move upserts
  // keep it exact, so there is no per-tick rebuild (audit S7).
  if (load != CreatureFrameLoad::Hitch)
  {
    // Its search for free space has no time limit.
    TickCreaturePositionRecovery(dt);
  }
  CreatureGroups.Tick(dt);
  ActivityDirector.TickAgents(perception, sink, dt, load);
}

std::optional<glm::vec3> UWorldEnvironment::FindRecoveredOrigin(
    const UCreature &creature, const CreatureDefinition &definition,
    const glm::vec3 &origin) const
{
  const glm::vec3 size = creature.GetBounds().profile.restSizeBlocks;
  return RecoverCreatureOrigin(
      origin, definition.habitat == CreatureHabitat::Terrestrial,
      [&](const glm::vec3 &candidate)
      { return AdjustSpawnBodyOrigin(Owner, definition, candidate); },
      [&](const glm::vec3 &candidate)
      { return IsCreatureVolumeLoadedAt(Owner, candidate, size); },
      [&](const glm::vec3 &candidate)
      {
        if (!HabitatAllowsAtForSpawn(Owner, definition.habitat, candidate,
                                     size))
        {
          return false;
        }
        const CollisionVolume volume = InsetCollisionVolumeForSpawn(
            CollisionVolumeFromBody(candidate, size));
        return !Owner.CheckBlockCollisionVolume(volume) &&
               !Owner.CheckCreatureCollisionVolume(volume, creature.GetId());
      });
}

bool UWorldEnvironment::MoveCreatureUnseen(UCreature &creature,
                                           const glm::vec3 &beside)
{
  const CreatureDefinition *definition =
      GetCreatureDefinition(creature.GetTypeId());
  const auto place =
      definition ? FindRecoveredOrigin(creature, *definition, beside)
                 : std::nullopt;
  if (!place || glm::distance(*place, beside) > 3.f ||
      IsVisibleToPlayer(*place, creature.GetCollisionSize().y))
  {
    return false;
  }
  RecordCreatureRelocation(creature, creature.GetBodyOrigin(), *place);
  creature.SetBodyOrigin(*place);
  creature.ClearIntent();
  if (definition->habitat == CreatureHabitat::Terrestrial)
  {
    SnapCreatureFeetToGround(creature);
  }
  UpdateCreatureInSpatialIndex(creature);
  return true;
}

void UWorldEnvironment::TickCreaturePositionRecovery(float dt)
{
  if (!CreatureDefinitions)
  {
    return;
  }
  constexpr float kPositionCheckIntervalSec = 0.25f;
  constexpr float kStuckCheckIntervalSec = 1.f;

  StuckCheckTimer += std::max(0.f, dt);
  if (StuckCheckTimer >= kStuckCheckIntervalSec)
  {
    StuckCheckTimer = std::fmod(StuckCheckTimer, kStuckCheckIntervalSec);
    ForEachCreature(
        [this](UCreature &creature)
        {
          if (creature.IsPlayerCharacter() || creature.ExternalMotion)
          {
            return;
          }
          const bool blocked = Owner.CheckBlockCollisionVolume(
              InsetCollisionVolumeForSpawn(creature.GetCollisionVolume()));
          if (StuckCreatures.Observe(creature.GetId(),
                                     creature.GetBodyOrigin(), blocked))
          {
            CreaturesAwaitingPositionCheck.insert(creature.GetId());
          }
        });
  }

  PositionCheckTimer += std::max(0.f, dt);
  if (PositionCheckTimer < kPositionCheckIntervalSec)
  {
    return;
  }
  PositionCheckTimer = std::fmod(PositionCheckTimer, kPositionCheckIntervalSec);
  for (auto it = CreaturesAwaitingPositionCheck.begin();
       it != CreaturesAwaitingPositionCheck.end();)
  {
    UCreature *const creature = GetCreature(*it);
    const CreatureDefinition *const definition =
        creature ? GetCreatureDefinition(creature->GetTypeId()) : nullptr;
    if (!definition || creature->IsPlayerCharacter() ||
        creature->ExternalMotion)
    {
      it = CreaturesAwaitingPositionCheck.erase(it);
      continue;
    }
    const glm::vec3 before = creature->GetBodyOrigin();
    const auto recovered = FindRecoveredOrigin(*creature, *definition, before);
    if (!recovered)
    {
      ++it;
      continue;
    }
    if (glm::distance(*recovered, before) >= 1e-3f)
    {
      RecordCreatureRelocation(*creature, before, *recovered);
      creature->SetBodyOrigin(*recovered);
      if (definition->habitat == CreatureHabitat::Terrestrial)
      {
        SnapCreatureFeetToGround(*creature);
      }
      UpdateCreatureInSpatialIndex(*creature);
    }
    StuckCreatures.Forget(*it);
    it = CreaturesAwaitingPositionCheck.erase(it);
  }
}

void UWorldEnvironment::TickNaturalPopulation(float dt)
{
  const char *spawnLogPath = std::getenv("CUBA_QA_SPAWNLOG");
  const auto SpawnLog = [spawnLogPath](const std::string &line)
  {
    if (spawnLogPath)
    {
      std::ofstream log(spawnLogPath, std::ios::app);
      log << line << "\n";
    }
  };
  // Gate flights compare pictures, a wandering animal would fail them.
  static const bool steadyViews = []
  {
    const char *value = std::getenv("CUBA_FLIGHT_STEADY_VIEWS");
    return value && value[0] == '1' && !value[1];
  }();
  if (steadyViews || Owner.IsPlayerDead() || !CreatureDefinitions)
  {
    NaturalPopulationTimer = 0.f;
    return;
  }
  const UCreature *player = Owner.GetPlayerCreature();
  if (!player)
  {
    return;
  }

  NaturalPopulationTimer += std::max(0.f, dt);
  // Fresh worlds fill up fast (short interval while the initial burst has
  // groups left and nothing was loaded from a save); steady state ticks the
  // spawner every 6 seconds.
  const bool initialBurst =
      NaturalPopulationBurstRemaining > 0 && !LoadedFromPersistedCreatures;
  const float populationIntervalSec = initialBurst ? 1.5f : 6.f;
  if (NaturalPopulationTimer < populationIntervalSec)
  {
    return;
  }
  NaturalPopulationTimer =
      std::fmod(NaturalPopulationTimer, populationIntervalSec);

  const glm::vec3 playerOrigin = player->GetBodyOrigin();
  DespawnDistantNaturalCreatures(playerOrigin);
  NearbyPrey nearby;
  const CreaturePopulationCounts currentCounts = CountNaturalPopulation(
      playerOrigin, Owner.IsCreatureEcologyEnabled() ? &nearby : nullptr);
  SpawnLog(
      "timer fired naturalWorld=" + std::to_string(currentCounts.naturalWorld) +
      " local=" + std::to_string(currentCounts.LocalAnimals()));
  std::array<bool, kPopulationClasses> room{};
  for (std::size_t kind = 0; kind < room.size(); ++kind)
  {
    room[kind] = CreaturePopulationRules::CanAddNaturalCreature(
        currentCounts, static_cast<PopulationClass>(kind),
        Owner.GetDifficulty(), Owner.GetGameMode(),
        Owner.IsCreatureEcologyEnabled());
  }
  if (std::none_of(room.begin(), room.end(), [](bool free) { return free; }))
  {
    SpawnLog("early: cannot add creature");
    return;
  }
  const WorldDifficultyProfile profile =
      WorldDifficultyProfileFor(Owner.GetDifficulty());

  std::vector<const CreatureDefinition *> spawnable;
  for (const std::string &id : CreatureDefinitions->ListSpawnable())
  {
    spawnable.push_back(CreatureDefinitions->Get(id));
  }
  const auto eligible = SpawnPlanner.BuildEligibleOptions(
      spawnable, room, profile.HostileSpawnPressureMultiplier);
  if (eligible.empty() || TotalSpawnOptionWeight(eligible) <= 0.f)
  {
    SpawnLog("early: eligible empty (spawnable=" +
             std::to_string(spawnable.size()) + ")");
    return;
  }
  const int spawnedGroups = TryNaturalPopulationSpawn(
      playerOrigin, currentCounts, nearby, eligible, Owner.IsNightTime());
  if (initialBurst && spawnedGroups > 0)
  {
    NaturalPopulationBurstRemaining =
        std::max(0, NaturalPopulationBurstRemaining - spawnedGroups);
  }
  if (const char *logPath = std::getenv("CUBA_QA_SPAWNLOG"))
  {
    std::ofstream log(logPath, std::ios::app);
    log << "tick naturalWorld=" << currentCounts.naturalWorld
        << " land=" << currentCounts.Local(PopulationClass::Land)
        << " water=" << currentCounts.Local(PopulationClass::Water)
        << " air=" << currentCounts.Local(PopulationClass::Air)
        << " predators=" << currentCounts.Local(PopulationClass::Predator)
        << " monsters=" << currentCounts.Local(PopulationClass::Monster)
        << " eligible=" << eligible.size() << " night=" << Owner.IsNightTime()
        << " burst=" << NaturalPopulationBurstRemaining
        << " spawnedGroups=" << spawnedGroups << "\n";
  }
}

float UWorldEnvironment::TerrainSurfaceYAt(const glm::vec3 &position) const
{
  const float generated = static_cast<float>(
      Owner.SampleBiomeEnvironmentAt(position).SurfaceHeight);
  // Dug-out terrain is lower than the generated one, a tree or a roof higher.
  const std::optional<int> top =
      Owner.FindHighestSolidY(WorldCoordToBlockIndex(position.x),
                              WorldCoordToBlockIndex(position.z));
  return top ? std::min(generated, static_cast<float>(*top)) : generated;
}

bool UWorldEnvironment::IsVisibleToPlayer(const glm::vec3 &origin,
                                          float height) const
{
  const auto camera = Owner.GetCurrentCameraView();
  if (!camera)
  {
    return false;
  }
  const glm::vec3 eye = camera->GetPosition();
  const glm::vec3 front = camera->GetFront();
  for (const float part : {0.15f, 0.9f})
  {
    const glm::vec3 point = origin + glm::vec3(0.f, height * part, 0.f);
    const float distance = glm::distance(eye, point);
    if (distance < 1.f)
    {
      return true;
    }
    if (NaturalSpawnRules::IsInViewCone(eye, front, point) &&
        !RaycastSolidBlocks(Owner.GetBlockWorld(), Owner.GetBlockRegistry(),
                            eye, (point - eye) / distance, distance))
    {
      return true;
    }
  }
  return false;
}

std::optional<float>
UWorldEnvironment::FindNaturalSpawnFeetY(const glm::vec3 &candidate,
                                         float height) const
{
  const int x = WorldCoordToBlockIndex(candidate.x);
  const int z = WorldCoordToBlockIndex(candidate.z);
  const auto floor = NaturalSpawnRules::FindFloorNear(
      WorldCoordToBlockIndex(candidate.y),
      std::max(1, static_cast<int>(std::ceil(height))),
      [&](int y)
      {
        return Owner.GetBlockRegistry().IsSolid(
            Owner.GetBlockWorld().GetBlock(glm::ivec3(x, y, z)));
      });
  if (floor)
  {
    return BlockTopY(*floor);
  }
  // Steep country: the surface is out of reach of the search. Not for a player
  // in a cave: creatures far overhead would use up the room for cave ones.
  const UCreature *player = Owner.GetPlayerCreature();
  if (player && NaturalSpawnRules::IsUnderground(
                    player->GetBodyOrigin().y,
                    TerrainSurfaceYAt(player->GetBodyOrigin())))
  {
    return std::nullopt;
  }
  return Owner.QueryGroundFeetYColumn(x, z);
}

bool UWorldEnvironment::HostileLightAllowsAt(const glm::vec3 &origin,
                                             bool isNight) const
{
  const glm::ivec3 cell = WorldPosToBlock(origin + glm::vec3(0.f, 0.5f, 0.f));
  const glm::ivec3 coord = UChunkManager::WorldToChunk(cell);
  std::optional<NaturalSpawnRules::CellLight> light;
  if (const UChunk *chunk =
          Owner.GetBlockWorld().GetChunkManager().GetChunk(coord);
      chunk && Owner.IsColumnLitReady(glm::ivec3(coord.x, 0, coord.z)))
  {
    const glm::ivec3 local = UChunkManager::WorldToLocal(cell);
    light = NaturalSpawnRules::CellLight{chunk->GetBlockLightLocal(local),
                                         chunk->GetSkyLightLocal(local)};
  }
  return NaturalSpawnRules::HostileLightAllows(light, isNight);
}

void UWorldEnvironment::DespawnDistantNaturalCreatures(
    const glm::vec3 &playerOrigin)
{
  // Natural spawns exist to keep the surroundings alive; far away they only
  // occupy the (world-wide) population budget and the save file. Manual,
  // command, QA and legacy-save creatures stay forever. A ridden mount is
  // always at the player, so the distance check keeps it by construction.
  // CUBA_QA_DESPAWN_RADIUS shrinks the radius for QA scenarios only.
  float despawnRadiusBlocks = 96.f;
  if (const char *qaRadius = std::getenv("CUBA_QA_DESPAWN_RADIUS"))
  {
    const float parsed = std::atof(qaRadius);
    if (parsed > 0.f)
    {
      despawnRadiusBlocks = parsed;
    }
  }
  const bool isNight = Owner.IsNightTime();
  std::vector<CreatureId> toRemove;
  ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.IsPlayerCharacter() ||
            creature.GetSpawnSource() != CreatureSpawnSource::NaturalPopulation)
        {
          return;
        }
        const glm::vec3 origin = creature.GetBodyOrigin();
        const float distance = glm::distance(origin, playerOrigin);
        if (distance > despawnRadiusBlocks)
        {
          toRemove.push_back(creature.GetId());
          return;
        }
        const CreatureDefinition *definition =
            GetCreatureDefinition(creature.GetTypeId());
        const bool nightHostile =
            definition && definition->habitat != CreatureHabitat::Lava &&
            HasCreatureTag(definition->catalog.tags, "hostile") &&
            EffectiveNaturalActiveTime(definition->catalog.tags,
                                       definition->catalog.activeTime) ==
                CreatureActiveTime::Night;
        const bool hunting = creature.GetIntent().hunting;
        // Cheap conditions first: the last two sample the world.
        if (!NaturalSpawnRules::ShouldDespawnInDaylight(
                nightHostile, isNight, false, hunting, distance, false))
        {
          return;
        }
        if (NaturalSpawnRules::ShouldDespawnInDaylight(
                nightHostile, isNight,
                NaturalSpawnRules::IsUnderground(origin.y,
                                                 TerrainSurfaceYAt(origin)),
                hunting, distance,
                IsVisibleToPlayer(origin, creature.GetCollisionSize().y)))
        {
          toRemove.push_back(creature.GetId());
        }
      });
  for (const CreatureId id : toRemove)
  {
    RemoveCreature(id);
  }
}

// The planner and the final admission of each pack member share the same rule.
int UWorldEnvironment::HunterRoom(const CreatureDefinition &definition,
                                  const NearbyPrey &nearby,
                                  const CreaturePopulationCounts &counts) const
{
  if (!Owner.IsCreatureEcologyEnabled() || !definition.ecology.diet ||
      PopulationClassOf(definition.catalog.tags, definition.habitat) !=
          PopulationClass::Predator)
  {
    return std::numeric_limits<int>::max();
  }
  int prey = 0;
  for (const std::string &species : definition.ecology.diet->prey)
  {
    const auto it = nearby.find(species);
    prey += it != nearby.end() ? it->second : 0;
  }
  return SpawnEcology::HunterRoom(
      prey, static_cast<int>(counts.Local(PopulationClass::Predator)));
}

int UWorldEnvironment::TryNaturalPopulationSpawn(
    const glm::vec3 &playerOrigin, const CreaturePopulationCounts &counts,
    const NearbyPrey &nearby,
    const std::vector<WeightedSpawnOption<const CreatureDefinition *>>
        &eligible,
    bool isNight)
{
  struct SpawnPlacement
  {
    const CreatureDefinition *definition{nullptr};
    glm::vec3 origin{0.f};
  };
  size_t spawned = 0;
  const bool ecology = Owner.IsCreatureEcologyEnabled();
  const auto hunterRoom = [&](const CreatureDefinition &definition)
  {
    return HunterRoom(definition, nearby, counts);
  };
  for (int candidateIndex = 0; candidateIndex < 8 && spawned == 0;
       ++candidateIndex)
  {
    const glm::vec3 candidate = SpawnPlanner.NextCandidateOrigin(playerOrigin);
    // Zone gating (per candidate, cheap after the biome-sample cache warms):
    // species only spawn in their biomes, caves having their own; night
    // hostiles only at night or underground, and never in the light; flyers
    // need open sky above.
    const std::string dominantBiome = Owner.DominantBiomeIdAt(candidate);
    const std::optional<int> surfaceY =
        Owner.FindHighestSolidY(WorldCoordToBlockIndex(candidate.x),
                                WorldCoordToBlockIndex(candidate.z));
    const float terrainY = TerrainSurfaceYAt(candidate);
    const auto isUnderground = [&](const glm::vec3 &origin)
    { return NaturalSpawnRules::IsUnderground(origin.y, terrainY); };
    // Floors differ with the clearance a species needs; one search per height.
    std::map<int, std::optional<float>> feetByClearance;
    std::map<int, UWorld::CaveBiomeIds> caveBiomes;
    std::map<int, bool> darkByHeight;
    std::optional<UCreatureEcology::PlantSample> plants;
    const auto darkEnough = [&](const glm::vec3 &origin)
    {
      const int y = WorldCoordToBlockIndex(origin.y);
      auto dark = darkByHeight.find(y);
      if (dark == darkByHeight.end())
      {
        dark =
            darkByHeight.emplace(y, HostileLightAllowsAt(origin, isNight)).first;
      }
      return dark->second;
    };
    const auto allowedInBiome =
        [&](const CreatureDefinition &definition, const glm::vec3 &origin)
    {
      if (isUnderground(origin))
      {
        const int y = WorldCoordToBlockIndex(origin.y);
        auto cave = caveBiomes.find(y);
        if (cave == caveBiomes.end())
        {
          cave = caveBiomes.emplace(y, Owner.CaveBiomeAt(origin)).first;
        }
        if (!cave->second.base.empty())
        {
          return SpeciesAllowedInBiome(definition.catalog, cave->second.key) ||
                 SpeciesAllowedInBiome(definition.catalog, cave->second.base);
        }
      }
      return SpeciesAllowedInBiome(definition.catalog, dominantBiome);
    };
    std::vector<WeightedSpawnOption<SpawnPlacement>> placements;
    placements.reserve(eligible.size());
    for (const WeightedSpawnOption<const CreatureDefinition *> &entry :
         eligible)
    {
      const CreatureDefinition *definition = entry.value;
      glm::vec3 origin = candidate;
      if (definition->habitat == CreatureHabitat::Terrestrial)
      {
        const float height = definition->bounds.restSizeBlocks.y;
        const int clearance = static_cast<int>(std::ceil(height));
        auto feet = feetByClearance.find(clearance);
        if (feet == feetByClearance.end())
        {
          feet = feetByClearance
                     .emplace(clearance, FindNaturalSpawnFeetY(origin, height))
                     .first;
        }
        if (!feet->second)
        {
          continue;
        }
        origin.y = *feet->second;
      }
      if (!allowedInBiome(*definition, origin))
      {
        continue;
      }
      if (!AllowsNaturalSpawnTime(definition->catalog.tags,
                                  definition->catalog.activeTime, isNight,
                                  isUnderground(origin)))
      {
        continue;
      }
      if (definition->habitat == CreatureHabitat::Aerial && surfaceY &&
          candidate.y < static_cast<float>(*surfaceY))
      {
        continue;
      }
      if (definition->habitat != CreatureHabitat::Lava &&
          HasCreatureTag(definition->catalog.tags, "hostile") &&
          !darkEnough(origin))
      {
        continue;
      }
      float weight = entry.weight;
      if (ecology && !HasCreatureTag(definition->catalog.tags, "hostile"))
      {
        if (hunterRoom(*definition) <= 0)
        {
          continue;
        }
        weight *= Ecology.GetDepletion().Factor(origin);
        if (definition->ecology.diet && !definition->ecology.diet->plants.empty())
        {
          if (!plants)
          {
            plants = Ecology.SamplePlants(Owner, candidate);
          }
          weight *= Ecology.GrazingFactor(Owner, *definition->ecology.diet,
                                          *plants);
        }
      }
      placements.push_back({SpawnPlacement{definition, origin}, weight});
    }
    const auto viable = FilterViableSpawnOptions(
        placements,
        [&](const SpawnPlacement &placement)
        {
          return IsCreatureVolumeLoadedAt(
                     Owner, placement.origin,
                     placement.definition->bounds.restSizeBlocks) &&
                 HabitatAllowsAtForSpawn(
                     Owner, placement.definition->habitat, placement.origin,
                     placement.definition->bounds.restSizeBlocks);
        });
    const float viableWeight = TotalSpawnOptionWeight(viable);
    if (const char *logPath = std::getenv("CUBA_QA_SPAWNLOG"))
    {
      std::ofstream log(logPath, std::ios::app);
      log << "cand " << candidateIndex << " pos=" << candidate.x << ","
          << candidate.y << "," << candidate.z << " biome=" << dominantBiome
          << " surfaceY=" << (surfaceY ? std::to_string(*surfaceY) : "none")
          << " placements=" << placements.size() << " viable=" << viable.size()
          << " viableWeight=" << viableWeight << "\n";
    }
    if (viableWeight <= 0.f)
    {
      continue;
    }
    const auto *choice = ChooseWeightedSpawnOption(
        viable, SpawnPlanner.NextWeightRoll(viableWeight));
    if (!choice)
    {
      continue;
    }
    const CreatureDefinition *selected = choice->value.definition;
    const glm::vec3 spawnOrigin = choice->value.origin;
    const int requestedGroupSize =
        std::min(hunterRoom(*selected),
                 SpawnPlanner.NextGroupSize(selected->catalog.spawnGroupMin,
                                            selected->catalog.spawnGroupMax));
    const PopulationClass kind =
        PopulationClassOf(selected->catalog.tags, selected->habitat);
    const bool selectedHostile =
        HasCreatureTag(selected->catalog.tags, "hostile");
    const float spread = UCreatureSpawnPlanner::GroupSpread(
        requestedGroupSize, selected->bounds.restSizeBlocks);
    UCreatureGroupRegistry::GroupId kin = 0;

    for (int groupIndex = 0; groupIndex < requestedGroupSize; ++groupIndex)
    {
      CreaturePopulationCounts beforeSpawn = counts;
      beforeSpawn.naturalWorld += spawned;
      beforeSpawn.Local(kind) += spawned;
      beforeSpawn.World(kind) += spawned;
      if (!CreaturePopulationRules::CanAddNaturalCreature(
              beforeSpawn, kind, Owner.GetDifficulty(), Owner.GetGameMode(),
              ecology))
      {
        break;
      }
      glm::vec3 groupOrigin = spawnOrigin;
      if (groupIndex > 0)
      {
        groupOrigin.x += SpawnPlanner.NextGroupJitter(spread);
        groupOrigin.z += SpawnPlanner.NextGroupJitter(spread);
        if (selected->habitat == CreatureHabitat::Terrestrial)
        {
          const std::optional<float> ground = FindNaturalSpawnFeetY(
              groupOrigin, selected->bounds.restSizeBlocks.y);
          if (!ground)
          {
            continue;
          }
          groupOrigin.y = *ground;
        }
      }
      const glm::ivec3 groupChunk =
          UChunkManager::WorldToChunk(WorldPosToBlock(groupOrigin));
      if (!Owner.GetBlockWorld().GetChunkManager().HasChunk(groupChunk) ||
          !IsCreatureVolumeLoadedAt(Owner, groupOrigin,
                                    selected->bounds.restSizeBlocks) ||
          !HabitatAllowsAtForSpawn(Owner, selected->habitat, groupOrigin,
                                   selected->bounds.restSizeBlocks) ||
          (selectedHostile && selected->habitat != CreatureHabitat::Lava &&
           !HostileLightAllowsAt(groupOrigin, isNight)) ||
          IsVisibleToPlayer(groupOrigin, selected->bounds.restSizeBlocks.y))
      {
        continue;
      }
      if (const CreatureId born =
              SpawnCreature(selected->Id, groupOrigin, "",
                            CreatureSpawnSource::NaturalPopulation);
          born != 0)
      {
        ++spawned;
        if (Owner.IsCreatureGroupsEnabled() && selected->ecology.groupMax > 1 &&
            !CreatureGroups.Join(kin, born, selected->Id))
        {
          kin = CreatureGroups.Create(born, selected->Id);
        }
        if (const char *logPath = std::getenv("CUBA_QA_SPAWNLOG"))
        {
          std::ofstream log(logPath, std::ios::app);
          log << "spawned " << selected->Id << " pos=" << groupOrigin.x << ","
              << groupOrigin.y << "," << groupOrigin.z
              << " surface=" << TerrainSurfaceYAt(groupOrigin)
              << " underground=" << isUnderground(groupOrigin)
              << " hostile=" << selectedHostile << "\n";
        }
      }
    }
  }
  return spawned > 0 ? 1 : 0;
}

bool UWorldEnvironment::CheckCreatureCollisionVolume(
    const CollisionVolume &vol, CreatureId skipCreatureId) const
{
  if (CreatureSpatialIndexReady)
  {
    return CreatureSpatialIndex.AnyCreatureVolumeOverlaps(vol, skipCreatureId);
  }
  for (const auto &entry : Creatures)
  {
    if (entry.first == skipCreatureId)
    {
      continue;
    }
    const CollisionVolume other = entry.second->GetCollisionVolume();
    if (AabbOverlap(vol.center, vol.halfExtents, other.center,
                                  other.halfExtents))
    {
      return true;
    }
  }
  return false;
}

} // namespace cutum
