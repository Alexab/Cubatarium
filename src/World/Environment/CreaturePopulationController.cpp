#include "World/Environment/CreaturePopulationController.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Ecology/CreatureEcology.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Spawning/CreatureLoadRecovery.h"
#include "Creatures/Spawning/CreatureSpawnSelection.h"
#include "Creatures/Spawning/NaturalSpawnRules.h"
#include "World/Chunks/ChunkManager.h"
#include "World/Core/World.h"
#include "World/Diagnostics/CreatureTickTrace.h"
#include "World/Environment/WorldEnvironment.h"
#include "World/Math/CollisionVolume.h"
#include "World/Math/GridMath.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/View/IUWorldCameraView.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <map>

namespace cutum
{

UCreaturePopulationController::UCreaturePopulationController(
    UWorld &owner, UWorldEnvironment &environment)
    : Owner(owner), Environment(environment), SpawnPlanner(NaturalPopulationRng)
{
}

void UCreaturePopulationController::Initialize(uint64_t worldSeed)
{
  NaturalPopulationRng.seed(worldSeed);
}

void UCreaturePopulationController::Reset(uint64_t worldSeed)
{
  // Reseed so a world reloaded in one session does not replay the exact
  // same natural-population random stream.
  NaturalPopulationRng.seed(worldSeed);
  NaturalPopulationTimer = 0.f;
  NaturalPopulationBurstRemaining = 8;
  LoadedFromPersistedCreatures = false;
  CreaturesAwaitingPositionCheck.clear();
  StuckCreatures.Clear();
  PositionCheckTimer = 0.f;
  StuckCheckTimer = 0.f;
}

void UCreaturePopulationController::MarkLoadedFromPersisted()
{
  LoadedFromPersistedCreatures = true;
  NaturalPopulationBurstRemaining = 0;
}

void UCreaturePopulationController::MarkAwaitingPositionCheck(CreatureId id)
{
  CreaturesAwaitingPositionCheck.insert(id);
}

void UCreaturePopulationController::OnCreatureRemoved(CreatureId id)
{
  CreaturesAwaitingPositionCheck.erase(id);
  StuckCreatures.Forget(id);
}

bool UCreaturePopulationController::IsCreatureVolumeLoadedAt(
    const UWorld &world, const glm::vec3 &origin, const glm::vec3 &sizeBlocks)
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

CreaturePopulationCounts UCreaturePopulationController::CountNaturalPopulation(
    const glm::vec3 &playerOrigin, NearbyPrey *nearby)
{
  CreaturePopulationCounts counts;
  Environment.ForEachCreature(
      [&](UCreature &creature)
      {
        if (creature.IsPlayerCharacter() || creature.ExternalMotion)
        {
          return;
        }
        const CreatureDefinition *definition =
            Environment.GetCreatureDefinition(creature.GetTypeId());
        const PopulationClass kind =
            definition ? PopulationClassOf(definition->catalog.tags,
                                           definition->habitat)
                       : PopulationClass::Land;
        const bool local =
            glm::distance(creature.GetBodyOrigin(), playerOrigin) <=
            CreaturePopulationRules::LocalRadiusBlocks;
        if (nearby && local &&
            UCreatureEcology::IsAvailablePrey(Owner, creature))
        {
          ++(*nearby)[creature.GetTypeId()];
        }
        CreaturePopulationRules::Accumulate(counts, creature.GetSpawnSource(),
                                            kind, local);
      });
  return counts;
}

std::optional<glm::vec3> UCreaturePopulationController::FindRecoveredOrigin(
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

bool UCreaturePopulationController::MoveCreatureUnseen(UCreature &creature,
                                                       const glm::vec3 &beside)
{
  const CreatureDefinition *definition =
      Environment.GetCreatureDefinition(creature.GetTypeId());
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
  creature.ResetFallTracker();
  creature.ClearIntent();
  if (definition->habitat == CreatureHabitat::Terrestrial)
  {
    Environment.SnapCreatureFeetToGround(creature);
  }
  Environment.UpdateCreatureInSpatialIndex(creature);
  return true;
}

void UCreaturePopulationController::TickCreaturePositionRecovery(float dt)
{
  if (!Environment.GetCreatureDefinitionStorage())
  {
    return;
  }
  constexpr float kPositionCheckIntervalSec = 0.25f;
  constexpr float kStuckCheckIntervalSec = 1.f;

  StuckCheckTimer += std::max(0.f, dt);
  if (StuckCheckTimer >= kStuckCheckIntervalSec)
  {
    StuckCheckTimer = std::fmod(StuckCheckTimer, kStuckCheckIntervalSec);
    Environment.ForEachCreature(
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
    UCreature *const creature = Environment.GetCreature(*it);
    const CreatureDefinition *const definition =
        creature ? Environment.GetCreatureDefinition(creature->GetTypeId())
                 : nullptr;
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
        Environment.SnapCreatureFeetToGround(*creature);
      }
      Environment.UpdateCreatureInSpatialIndex(*creature);
    }
    StuckCreatures.Forget(*it);
    it = CreaturesAwaitingPositionCheck.erase(it);
  }
}

void UCreaturePopulationController::TickNaturalPopulation(float dt)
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
  const auto &creatureDefs = Environment.GetCreatureDefinitionStorage();
  if (steadyViews || Owner.IsPlayerDead() || !creatureDefs)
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
  for (const std::string &id : creatureDefs->ListSpawnable())
  {
    spawnable.push_back(creatureDefs->Get(id));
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

float UCreaturePopulationController::TerrainSurfaceYAt(
    const glm::vec3 &position) const
{
  const float generated = static_cast<float>(
      Owner.SampleBiomeEnvironmentAt(position).SurfaceHeight);
  // Dug-out terrain is lower than the generated one, a tree or a roof higher.
  const std::optional<int> top =
      Owner.FindHighestSolidY(WorldCoordToBlockIndex(position.x),
                              WorldCoordToBlockIndex(position.z));
  return top ? std::min(generated, static_cast<float>(*top)) : generated;
}

bool UCreaturePopulationController::IsVisibleToPlayer(const glm::vec3 &origin,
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

std::optional<float> UCreaturePopulationController::FindNaturalSpawnFeetY(
    const glm::vec3 &candidate, float height) const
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
  const UCreature *player = Owner.GetPlayerCreature();
  if (player && NaturalSpawnRules::IsUnderground(
                    player->GetBodyOrigin().y,
                    TerrainSurfaceYAt(player->GetBodyOrigin())))
  {
    return std::nullopt;
  }
  return Owner.QueryGroundFeetYColumn(x, z);
}

bool UCreaturePopulationController::HostileLightAllowsAt(
    const glm::vec3 &origin, bool isNight) const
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

void UCreaturePopulationController::DespawnDistantNaturalCreatures(
    const glm::vec3 &playerOrigin)
{
  float despawnRadiusBlocks = 96.f;
  if (const char *qaRadius = std::getenv("CUBA_QA_DESPAWN_RADIUS"))
  {
    const float parsed = static_cast<float>(std::atof(qaRadius));
    if (parsed > 0.f)
    {
      despawnRadiusBlocks = parsed;
    }
  }
  const bool isNight = Owner.IsNightTime();
  std::vector<CreatureId> toRemove;
  Environment.ForEachCreature(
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
            Environment.GetCreatureDefinition(creature.GetTypeId());
        const bool nightHostile =
            definition && definition->habitat != CreatureHabitat::Lava &&
            HasCreatureTag(definition->catalog.tags, "hostile") &&
            EffectiveNaturalActiveTime(definition->catalog.tags,
                                       definition->catalog.activeTime) ==
                CreatureActiveTime::Night;
        const bool hunting = creature.GetIntent().hunting;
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
    Environment.RemoveCreature(id);
  }
}

int UCreaturePopulationController::HunterRoom(
    const CreatureDefinition &definition, const NearbyPrey &nearby,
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

int UCreaturePopulationController::TryNaturalPopulationSpawn(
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
  { return HunterRoom(definition, nearby, counts); };
  for (int candidateIndex = 0; candidateIndex < 8 && spawned == 0;
       ++candidateIndex)
  {
    const glm::vec3 candidate = SpawnPlanner.NextCandidateOrigin(playerOrigin);
    const std::string dominantBiome = Owner.DominantBiomeIdAt(candidate);
    const std::optional<int> surfaceY =
        Owner.FindHighestSolidY(WorldCoordToBlockIndex(candidate.x),
                                WorldCoordToBlockIndex(candidate.z));
    const float terrainY = TerrainSurfaceYAt(candidate);
    const auto isUnderground = [&](const glm::vec3 &origin)
    { return NaturalSpawnRules::IsUnderground(origin.y, terrainY); };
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
        weight *= Environment.GetCreatureEcology().GetDepletion().Factor(origin);
        if (definition->ecology.diet &&
            !definition->ecology.diet->plants.empty())
        {
          if (!plants)
          {
            plants =
                Environment.GetCreatureEcology().SamplePlants(Owner, candidate);
          }
          weight *= Environment.GetCreatureEcology().GrazingFactor(
              Owner, *definition->ecology.diet, *plants);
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
              Environment.SpawnCreature(selected->Id, groupOrigin, "",
                                        CreatureSpawnSource::NaturalPopulation);
          born != 0)
      {
        ++spawned;
        if (Owner.IsCreatureGroupsEnabled() && selected->ecology.groupMax > 1 &&
            !Environment.GetCreatureGroups().Join(kin, born, selected->Id))
        {
          kin = Environment.GetCreatureGroups().Create(born, selected->Id);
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

} // namespace cutum
