#include "World/Environment/WorldEnvironment.h"
#include "World/Environment/BotSpawnService.h"
#include "Activity/CreatureActivityRegistry.h"
#include "Activity/IUWorldPerception.h"
#include "Activity/WorldCreatureActivitySink.h"
#include "Creatures/Core/CreatureReach.h"
#include "Creatures/Core/UCreatureFactory.h"
#include "Creatures/Player/User.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Creatures/Definition/SkinDefinitionStorage.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Creatures/Environment/CreatureSpawnPlacement.h"
#include "Creatures/Spawning/CreaturePopulationRules.h"
#include "Creatures/Visual/CreatureAppearance.h"
#include "Creatures/Visual/CreatureVisualFactory.h"
#include "Game/ModePolicy.h"
#include "Game/WorldGameMode.h"
#include "Pose/CreaturePosePresenterRegistry.h"
#include "World/Core/World.h"
#include "World/Environment/CreaturePersistence.h"
#include "World/Poi/WorldPoiRegistry.h"
#include "World/Math/CollisionVolume.h"
#include "World/Math/GridMath.h"
#include "World/Raycast/BlockRaycast.h"
#include "World/View/IUWorldCameraView.h"
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

namespace cutum
{

namespace
{

/// Hard ceiling on simultaneously existing creatures, on top of the mode and
/// population rules in CreaturePopulationRules.h.
constexpr size_t kAbsoluteCreatureLimit =
    CreaturePopulationRules::AbsoluteCreatureLimit;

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

} // namespace

UWorldEnvironment::UWorldEnvironment(UWorld &owner)
    : Owner(owner), Population(owner, *this)
{
}

void UWorldEnvironment::Initialize()
{
  RegisterDefaultCreaturePosePresenters(PosePresenterRegistry);
  Population.Initialize(Owner.GetWorldSeed());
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
    std::string BehaviorId;
    CreatureBehaviorParams Behavior;
  };
  std::vector<RebindActivity> rebind;
  Registry.ForEach(
      [&](const UCreature &creature)
      {
        const CreatureDefinition *def =
            GetCreatureDefinition(creature.GetTypeId());
        if (!def || def->role == CreatureRole::ControlledDefault)
        {
          return;
        }
        const std::string behaviorId =
            creature.IsScenarioNpc() ? std::string("npc_role") : def->behavior.Id;
        if (behaviorId.empty() || behaviorId == "none")
        {
          return;
        }
        rebind.push_back({creature.GetId(), behaviorId, def->behavior});
      });
  ActivityDirector.Clear();
  RegisterDefaultCreatureActivityAgents(ActivityDirector);
  for (const auto &pair : rebind)
  {
    ActivityDirector.OnCreatureAdded(pair.Id, pair.BehaviorId, &pair.Behavior);
  }
}

std::optional<ControlledCreatureInfo>
UWorldEnvironment::QueryControlledCreatureInfo() const
{
  return Registry.QueryControlledCreatureInfo();
}

std::vector<ControlledCreatureInfo>
UWorldEnvironment::QueryPlayersInRadius(const glm::vec3 &center,
                                        float radius) const
{
  return Registry.QueryPlayersInRadius(center, radius);
}

void UWorldEnvironment::SyncCreatureSpatialIndex()
{
  Registry.SyncSpatialIndex();
}

void UWorldEnvironment::UpdateCreatureInSpatialIndex(const UCreature &creature)
{
  Registry.UpdateInSpatialIndex(creature);
}

std::vector<CreatureId>
UWorldEnvironment::CreaturesInRadius(const glm::vec3 &center,
                                     float radius) const
{
  return Registry.CreaturesInRadius(center, radius);
}

std::vector<CreatureNeighborView>
UWorldEnvironment::QueryCreatureNeighborsOverlappingVolume(
    const CollisionVolume &vol, CreatureId skip_id) const
{
  return Registry.QueryNeighborsOverlappingVolume(vol, skip_id);
}

bool UWorldEnvironment::AnyCreatureVolumeOverlapsExcluding(
    const CollisionVolume &vol, CreatureId skipA, CreatureId skipB) const
{
  return Registry.AnyVolumeOverlapsExcluding(vol, skipA, skipB);
}

void UWorldEnvironment::QueryOverlappingNonPlayerCreatureVolumes(
    const CollisionVolume &vol, CreatureId skipCreatureId,
    CreatureId skipSecondId, std::vector<CreatureCollisionBox> &out) const
{
  Registry.QueryOverlappingNonPlayerVolumes(vol, skipCreatureId, skipSecondId,
                                            out);
}

std::optional<std::pair<CreatureId, float>>
UWorldEnvironment::FindMountUnder(const glm::vec3 &feetPos,
                                  const glm::vec3 &halfExtents,
                                  CreatureId skipId) const
{
  return Registry.FindMountUnder(feetPos, halfExtents, skipId);
}

std::vector<CreatureNeighborView>
UWorldEnvironment::QueryCreatureNeighborsInRadius(const glm::vec3 &center,
                                                  float radius,
                                                  CreatureId skip_id) const
{
  return Registry.QueryNeighborsInRadius(center, radius, skip_id);
}

void UWorldEnvironment::ClearCreatures()
{
  ActivityDirector.Clear();
  CreatureGroups.Clear();
  Ecology.Clear();
  Bonds.Clear();
  Factions.Clear();
  Registry.Clear();
  Population.Reset(Owner.GetWorldSeed());
}

FactionId UWorldEnvironment::ResolveCreatureFaction(
    const UCreature &creature) const
{
  if (creature.IsPlayerCharacter() || creature.IsPossessed())
    return FactionId::Player;
  if (creature.IsScenarioNpc())
    return creature.GetNpcProfile().Faction;
  if (creature.GetBond().tame)
    return FactionId::Player;
  if (creature.GetTypeId() == "bot")
    return FactionId::Player;
  if (const CreatureDefinition *def = GetCreatureDefinition(creature.GetTypeId()))
  {
    if (def->role == CreatureRole::Bot)
      return FactionId::Player;
    if (def->behavior.Id == "melee_attack" ||
        HasCreatureTag(def->catalog.tags, "hostile") ||
        HasCreatureTag(def->catalog.tags, "monster"))
      return FactionId::Monsters;
  }
  return FactionId::Wildlife;
}

void UWorldEnvironment::NoteCreatureHurtFactions(CreatureId attackerId,
                                                 const UCreature &victim)
{
  if (attackerId == 0 || attackerId == victim.GetId())
    return;
  const UCreature *attacker = GetCreature(attackerId);
  if (!attacker)
    return;
  const FactionId attackerFaction = ResolveCreatureFaction(*attacker);
  const FactionId victimFaction = ResolveCreatureFaction(victim);
  if (attackerFaction == victimFaction)
    return;

  // Player attacking villagers/traders lowers per-player reputation (MP-0 #2)
  // and alerts nearby guards/allies within 28 blocks.
  if (attacker->IsPlayerCharacter() &&
      (victimFaction == FactionId::Villagers ||
       victimFaction == FactionId::Traders))
  {
    Factions.AdjustReputation(attackerId, victimFaction, -15);
    if (victim.IsScenarioNpc() && victim.GetNpcProfile().SettlementId != 0)
    {
      Factions.AdjustSettlementReputation(
          attackerId, victim.GetNpcProfile().SettlementId, -15);
    }
    Factions.RaiseAlarm(victimFaction, victim.GetBodyOrigin(), attackerId,
                        28.f, 25.f);
    Owner.PushHudMessage(std::string("Guards alerted! Reputation with ") +
                         FactionIdToString(victimFaction) + " decreased.");
    return;
  }

  // Hostile attack on villagers, traders, player, or bandits raises allied alarm.
  if (victimFaction == FactionId::Villagers ||
      victimFaction == FactionId::Traders ||
      victimFaction == FactionId::Bandits ||
      victimFaction == FactionId::Player)
  {
    const float radius =
        (victimFaction == FactionId::Villagers || victimFaction == FactionId::Traders)
            ? 32.f
            : 28.f;
    Factions.RaiseAlarm(victimFaction, victim.GetBodyOrigin(), attackerId,
                        radius, 20.f);
  }
}

void UWorldEnvironment::NoteCreatureKilledFactions(CreatureId killerId,
                                                   const UCreature &victim)
{
  Owner.GetBlockStateStore().ReleaseBedsForCreature(victim.GetId());
  Owner.GetPoiRegistry().MarkCreatureKilled(victim.GetId());
  if (killerId == 0 || killerId == victim.GetId())
    return;
  const UCreature *killer = GetCreature(killerId);
  if (!killer || !killer->IsPlayerCharacter())
    return;
  const FactionId victimFaction = ResolveCreatureFaction(victim);
  if (victimFaction == FactionId::Villagers || victimFaction == FactionId::Traders)
  {
    Factions.AdjustReputation(killerId, victimFaction, -30);
    if (victim.IsScenarioNpc() && victim.GetNpcProfile().SettlementId != 0)
    {
      Factions.AdjustSettlementReputation(
          killerId, victim.GetNpcProfile().SettlementId, -30);
    }
    Factions.RaiseAlarm(victimFaction, victim.GetBodyOrigin(), killerId,
                        32.f, 30.f);
  }
  else if (victimFaction == FactionId::Bandits ||
           victimFaction == FactionId::Monsters)
  {
    // Defending villagers/traders improves reputation with Villagers/settlement.
    const auto nearby = QueryCreatureNeighborsInRadius(victim.GetBodyOrigin(),
                                                       32.f, victim.GetId());
    bool helpedVillagers = false;
    uint64_t settlementId = 0;
    for (const auto &n : nearby)
    {
      if (const UCreature *c = GetCreature(n.Id))
      {
        const FactionId f = ResolveCreatureFaction(*c);
        if (f == FactionId::Villagers || f == FactionId::Traders)
        {
          helpedVillagers = true;
          if (c->IsScenarioNpc() && c->GetNpcProfile().SettlementId != 0)
            settlementId = c->GetNpcProfile().SettlementId;
          break;
        }
      }
    }
    if (helpedVillagers)
    {
      Factions.AdjustReputation(killerId, FactionId::Villagers, 5);
      if (settlementId != 0)
        Factions.AdjustSettlementReputation(killerId, settlementId, 5);
      Owner.PushHudMessage("Villagers thank you! Reputation +5");
    }
  }
}

void UWorldEnvironment::ResetBeforeEntityLoad() { ClearCreatures(); }

UCreature *UWorldEnvironment::GetCreature(CreatureId id)
{
  return Registry.GetCreature(id);
}

const UCreature *UWorldEnvironment::GetCreature(CreatureId id) const
{
  return Registry.GetCreature(id);
}

UCreature *UWorldEnvironment::GetControlledCreature()
{
  return Registry.GetControlledCreature();
}

const UCreature *UWorldEnvironment::GetControlledCreature() const
{
  return Registry.GetControlledCreature();
}

UCreature *UWorldEnvironment::GetPlayerCreature()
{
  return Registry.GetPlayerCreature();
}

const UCreature *UWorldEnvironment::GetPlayerCreature() const
{
  return Registry.GetPlayerCreature();
}

bool UWorldEnvironment::SetControlledCreature(CreatureId id)
{
  if (id == 0 || !GetCreature(id))
  {
    return false;
  }
  const CreatureId previousId = Registry.GetControlledCreatureId();
  if (previousId != 0)
  {
    if (UCreature *prev = GetCreature(previousId))
    {
      prev->SetPossessed(false);
    }
  }
  Registry.SetControlledCreatureId(id);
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
                                            CreatureSpawnSource source,
                                            CreatureId savedPlayerId)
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
  if (controlledDefault && Registry.GetPlayerCreatureId() != 0)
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
  if (!controlledDefault && Registry.Count() >= kAbsoluteCreatureLimit)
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
        !UCreaturePopulationController::IsCreatureVolumeLoadedAt(
            Owner, resolvedSpawn, spawnSize))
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

  if (Registry.GetNextCreatureId() == UINT64_MAX ||
      (savedPlayerId && (!controlledDefault || savedPlayerId == UINT64_MAX ||
                         Registry.ContainsRaw(savedPlayerId))))
  {
    return 0;
  }
  const CreatureId id =
      savedPlayerId ? savedPlayerId : Registry.GetNextCreatureId();
  Registry.AdvanceNextCreatureId(id + 1);

  CreatureBuildParams buildParams;
  buildParams.Id = id;
  buildParams.bodyOrigin = resolvedSpawn;
  buildParams.Source = source;
  buildParams.SkinId = skinId;
  buildParams.AllowFlight =
      ModePolicy::AllowsFlight(Owner.GetGameMode(), def->habitat);
  auto built = UCreatureFactory::Build(*def, buildParams);
  if (def->ecology.diet && Owner.IsCreatureEcologyEnabled())
  {
    CreatureVitals &vitals = built->GetVitals();
    vitals.satiety = vitals.maxSatiety * UCreatureEcology::BirthSatiety(source);
  }
  built->GetInventory().SetItemDefinitions(Owner.GetItemDefinitionStorage());
  built->GetInventory().SetCreative(Owner.GetGameMode() ==
                                    WorldGameMode::Creative);
  if (def->habitat == CreatureHabitat::Terrestrial)
  {
    SnapCreatureFeetToGround(*built);
  }
  else if (def->habitat == CreatureHabitat::Amphibious)
  {
    const EnvironmentSample env = ProbeEnvironmentAt(
        Owner, built->GetBodyOrigin(), def->bounds.restSizeBlocks);
    if (!env.inWater)
    {
      SnapCreatureFeetToGround(*built);
    }
  }
  UCreature *raw = built.get();
  Registry.Insert(id, std::move(built));
  if (def->role != CreatureRole::ControlledDefault)
  {
    ActivityDirector.OnCreatureAdded(id, def->behavior.Id, &def->behavior);
  }
  Registry.UpdateInSpatialIndex(*raw);
  return id;
}

CreaturePopulationCounts
UWorldEnvironment::CountNaturalPopulation(const glm::vec3 &playerOrigin,
                                          NearbyPrey *nearby)
{
  return Population.CountNaturalPopulation(playerOrigin, nearby);
}

void UWorldEnvironment::RemoveCreature(CreatureId id)
{
  const bool existed =
      Registry.ContainsRaw(id) && !Registry.IsRemovalPending(id);
  if (existed)
  {
    ActivityDirector.OnCreatureRemoved(id);
    CreatureGroups.Leave(id);
    Population.OnCreatureRemoved(id);
  }
  Registry.MarkRemoved(id);
}

void UWorldEnvironment::FlushPendingCreatureRemovals()
{
  Registry.FlushPendingRemovals();
}

void UWorldEnvironment::ForEachCreature(
    const std::function<void(UCreature &)> &fn)
{
  Registry.ForEach(fn);
}

void UWorldEnvironment::ForEachCreature(
    const std::function<void(const UCreature &)> &fn) const
{
  Registry.ForEach(fn);
}

namespace
{

const UUser *LocalUserForCreature(const UWorld &owner,
                                  const UCreature &creature)
{
  if (!creature.IsPlayerCharacter())
  {
    return nullptr;
  }
  const auto user = owner.GetCurrentUser();
  return (user && user->GetPlayerCreatureId() == creature.GetId())
             ? user.get()
             : nullptr;
}

} // namespace

std::string
UWorldEnvironment::ResolveAnimationTypeId(const UCreature &creature) const
{
  return AppearanceCache.ResolveAnimationTypeId(
      creature, LocalUserForCreature(Owner, creature),
      CreatureDefinitions.get());
}

const CreatureDefinition *
UWorldEnvironment::GetCreatureDefinition(const std::string &typeId) const
{
  return CreatureDefinitions ? CreatureDefinitions->Get(typeId) : nullptr;
}

std::string UWorldEnvironment::GetEffectiveAppearanceSkinId(
    const UCreature &creature) const
{
  const UUser *user = creature.GetSkinId().empty()
                          ? LocalUserForCreature(Owner, creature)
                          : nullptr;
  return AppearanceCache.GetEffectiveAppearanceSkinId(
      creature, CreatureDefinitions.get(), SkinDefinitions.get(), user);
}

ResolvedCreatureAppearance
UWorldEnvironment::GetResolvedAppearance(const UCreature &creature) const
{
  const UUser *user = creature.GetSkinId().empty()
                          ? LocalUserForCreature(Owner, creature)
                          : nullptr;
  return AppearanceCache.GetResolvedAppearance(
      creature, CreatureDefinitions.get(), SkinDefinitions.get(), user);
}

std::shared_ptr<const ResolvedCreatureAppearance>
UWorldEnvironment::GetResolvedAppearanceShared(const UCreature &creature) const
{
  const UUser *user = creature.GetSkinId().empty()
                          ? LocalUserForCreature(Owner, creature)
                          : nullptr;
  return AppearanceCache.GetResolvedAppearanceShared(
      creature, CreatureDefinitions.get(), SkinDefinitions.get(), user);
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

bool UWorldEnvironment::SpawnCreatureByView(const std::string &speciesId)
{
  if (!ModePolicy::AllowsCreatureSpawn(Owner.GetGameMode(),
                                       CreatureSpawnSource::CreativeManual))
  {
    return false;
  }
  const bool isRoleBot =
      speciesId == "bot" || speciesId.rfind("bot:", 0) == 0;
  const std::string baseSpecies = isRoleBot ? std::string("bot") : speciesId;
  const std::string roleId =
      speciesId.rfind("bot:", 0) == 0 ? speciesId.substr(4) : "companion";
  const CreatureDefinition *def =
      CreatureDefinitions ? CreatureDefinitions->Get(baseSpecies) : nullptr;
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
    if (isRoleBot)
    {
      BotSpawnSpec spec;
      spec.RoleId = roleId;
      spec.BodyOrigin = probe;
      if (roleId == "companion")
        spec.OwnerId = Owner.GetPlayerCreatureId();
      spec.Source = CreatureSpawnSource::CreativeManual;
      if (UBotSpawnService::SpawnRoleBot(Owner, spec) != 0)
        return true;
      continue;
    }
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
  if (Owner.IsHardcoreDead() || Registry.Count() >= kAbsoluteCreatureLimit)
  {
    return false;
  }
  const std::string baseSpecies =
      speciesId.rfind("bot:", 0) == 0 ? std::string("bot") : speciesId;
  const CreatureDefinition *def =
      CreatureDefinitions ? CreatureDefinitions->Get(baseSpecies) : nullptr;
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
  if (Registry.Count() >= kAbsoluteCreatureLimit)
  {
    return "Creature population limit reached";
  }
  const CreatureDefinition *def =
      CreatureDefinitions ? CreatureDefinitions->Get(speciesId) : nullptr;
  if (!def)
  {
    return "Unknown species";
  }
  if (!def->catalog.spawnable && def->role != CreatureRole::ControlledDefault)
  {
    return "Cannot spawn this species";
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
  float reach = maxDistance;
  if (const std::optional<BlockRayHit> blockHit =
          RaycastSolidBlocks(Owner.GetBlockWorld(), Owner.GetBlockRegistry(),
                             eye, dir, maxDistance))
  {
    reach = std::min(reach, blockHit->distance);
  }
  float bestT = std::numeric_limits<float>::max();
  CreatureId bestId = 0;
  const CreatureId controlledId = Registry.GetControlledCreatureId();
  ForEachCreature(
      [&](const UCreature &creature)
      {
        if (creature.GetId() == controlledId)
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
  UCreaturePersistence::LinkUsersToPlayerCreatures(*this, users);
}

void UWorldEnvironment::LoadCreatures(const std::string &file_name,
                                      const nlohmann::json *staged)
{
  UCreaturePersistence::LoadCreatures(Owner, *this, file_name, staged);
}

void UWorldEnvironment::SaveCreatures(const std::string &file_name)
{
  UCreaturePersistence::SaveCreatures(Owner, *this, file_name);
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
  if (load != CreatureFrameLoad::Hitch)
  {
    TickCreaturePositionRecovery(dt);
  }
  CreatureGroups.Tick(dt);
  ActivityDirector.TickAgents(perception, sink, dt, load);
}

bool UWorldEnvironment::MoveCreatureUnseen(UCreature &creature,
                                           const glm::vec3 &beside)
{
  return Population.MoveCreatureUnseen(creature, beside);
}

bool UWorldEnvironment::IsVisibleToPlayer(const glm::vec3 &origin,
                                          float height) const
{
  return Population.IsVisibleToPlayer(origin, height);
}

void UWorldEnvironment::TickCreaturePositionRecovery(float dt)
{
  Population.TickCreaturePositionRecovery(dt);
}

void UWorldEnvironment::TickNaturalPopulation(float dt)
{
  Population.TickNaturalPopulation(dt);
}

void UWorldEnvironment::DespawnDistantNaturalCreatures(
    const glm::vec3 &playerOrigin)
{
  Population.DespawnDistantNaturalCreatures(playerOrigin);
}

int UWorldEnvironment::HunterRoom(const CreatureDefinition &definition,
                                  const NearbyPrey &nearby,
                                  const CreaturePopulationCounts &counts) const
{
  return Population.HunterRoom(definition, nearby, counts);
}

int UWorldEnvironment::TryNaturalPopulationSpawn(
    const glm::vec3 &playerOrigin, const CreaturePopulationCounts &counts,
    const NearbyPrey &nearby,
    const std::vector<WeightedSpawnOption<const CreatureDefinition *>>
        &eligible,
    bool isNight)
{
  return Population.TryNaturalPopulationSpawn(playerOrigin, counts, nearby,
                                              eligible, isNight);
}

bool UWorldEnvironment::CheckCreatureCollisionVolume(
    const CollisionVolume &vol, CreatureId skipCreatureId) const
{
  return Registry.CheckCreatureCollisionVolume(vol, skipCreatureId);
}

} // namespace cutum
