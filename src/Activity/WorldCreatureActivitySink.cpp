#include "Activity/WorldCreatureActivitySink.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/Helpers/CreatureHostility.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Definition/CreatureDefinitionStorage.h"
#include "Game/ModePolicy.h"
#include "World/Core/World.h"
#include <algorithm>
#include <unordered_map>

namespace cutum
{

namespace
{

/// Snapshot cache (audit 4.5): GetBehaviorSnapshot used to re-run a
/// string-keyed definition lookup, copy the whole snapshot and reapply the
/// perception aggro multiplier on every agent query. Entries validate
/// against creature/definition pointer identity, current perception and the
/// storage revision, so reloads and stat changes invalidate naturally.
/// Single-threaded world sim; size-capped against slow id churn.
struct CachedSnapshot
{
  const UCreature *creature{nullptr};
  const CreatureDefinition *def{nullptr};
  int perception{0};
  uint64_t defsRevision{0};
  CreatureBehaviorSnapshot snapshot;
};

constexpr size_t kSnapshotCacheMaxEntries = 1024;
std::unordered_map<CreatureId, CachedSnapshot> gBehaviorSnapshotCache;

} // namespace

UWorldCreatureActivitySink::UWorldCreatureActivitySink(UWorld &world)
    : World(world)
{
}

std::optional<CreatureActivityView>
UWorldCreatureActivitySink::GetCreatureView(CreatureId Id) const
{
  const UCreature *creature = World.GetCreature(Id);
  if (!creature)
  {
    return std::nullopt;
  }
  CreatureActivityView view;
  view.Id = creature->GetId();
  view.bodyOrigin = creature->GetBodyOrigin();
  view.typeId = creature->GetTypeId();
  view.possessed = creature->IsPossessed() || creature->ExternalMotion;
  view.isPlayerCharacter = creature->IsPlayerCharacter();
  view.onGround = creature->GetLocomotion().IsOnGround();
  const CreatureVitals &vitals = creature->GetVitals();
  view.satiety = vitals.satiety / std::max(1.f, vitals.maxSatiety);
  view.attacker =
      creature->GetDamageMemorySec() > 0.f ? creature->GetLastAttackerId() : 0;
  if (World.IsCreatureBondsEnabled())
  {
    const CreatureBond &bond = creature->GetBond();
    view.trust = bond.trust;
    view.tame = bond.tame;
    view.waiting = bond.waiting;
    view.courting = bond.courtSec > 0.f;
  }
  if (const CreatureDefinition *def =
          World.GetCreatureDefinition(creature->GetTypeId()))
  {
    view.behaviorId = def->behavior.Id;
  }
  return view;
}

std::optional<CreatureBehaviorSnapshot>
UWorldCreatureActivitySink::GetBehaviorSnapshot(CreatureId Id) const
{
  const UCreature *creature = World.GetCreature(Id);
  if (!creature)
  {
    gBehaviorSnapshotCache.erase(Id);
    return std::nullopt;
  }
  const CreatureDefinition *def =
      World.GetCreatureDefinition(creature->GetTypeId());
  if (!def)
  {
    gBehaviorSnapshotCache.erase(Id);
    return std::nullopt;
  }
  const auto &storage = World.GetCreatureDefinitionStorage();
  const uint64_t revision =
      storage ? storage->Revision.load(std::memory_order_relaxed) : 0;
  const int perception = creature->GetAttributes().perception;
  if (const auto it = gBehaviorSnapshotCache.find(Id);
      it != gBehaviorSnapshotCache.end() && it->second.creature == creature &&
      it->second.def == def && it->second.perception == perception &&
      it->second.defsRevision == revision)
  {
    // Live box, not the species box: it turns with the body (X/Z swap).
    CreatureBehaviorSnapshot cached = it->second.snapshot;
    cached.boundsSize = creature->GetBounds().profile.restSizeBlocks;
    return cached;
  }

  CreatureBehaviorSnapshot snapshot;
  snapshot.behavior = def->behavior;
  snapshot.locomotion = def->locomotion;
  snapshot.habitat = def->habitat;
  snapshot.ecology = def->ecology;
  snapshot.boundsSize = creature->GetBounds().profile.restSizeBlocks;
  const float perceptionMul = 0.5f + static_cast<float>(perception) / 20.f;
  snapshot.behavior.aggroRadius *= perceptionMul;

  if (gBehaviorSnapshotCache.size() >= kSnapshotCacheMaxEntries)
  {
    gBehaviorSnapshotCache.clear();
  }
  CachedSnapshot &entry = gBehaviorSnapshotCache[Id];
  entry.creature = creature;
  entry.def = def;
  entry.perception = perception;
  entry.defsRevision = revision;
  entry.snapshot = snapshot;
  return snapshot;
}

UCreatureGroupRegistry *UWorldCreatureActivitySink::Groups()
{
  return World.IsCreatureGroupsEnabled() ? &World.GetCreatureGroups() : nullptr;
}

std::optional<glm::vec3>
UWorldCreatureActivitySink::LeaderOrigin(CreatureId Id) const
{
  const UCreature *creature = World.GetCreature(Id);
  if (!creature || creature->ExternalMotion || creature->IsPossessed())
  {
    return std::nullopt;
  }
  return creature->GetBodyOrigin();
}

bool UWorldCreatureActivitySink::HabitatSurvivalEnabled() const
{
  return World.IsCreatureHabitatSurvivalEnabled();
}

bool UWorldCreatureActivitySink::EcologyEnabled() const
{
  return World.IsCreatureEcologyEnabled();
}

bool UWorldCreatureActivitySink::EatPlant(CreatureId Id, const ForageSpot &spot)
{
  UCreature *creature = World.GetCreature(Id);
  return creature &&
         World.GetCreatureEcology().EatPlant(World, *creature, spot);
}

bool UWorldCreatureActivitySink::IsPrey(CreatureId hunter,
                                        CreatureId other) const
{
  const UCreature *self = World.GetCreature(hunter);
  const UCreature *prey = World.GetCreature(other);
  if (!self || !prey || !UCreatureEcology::IsAvailablePrey(World, *prey))
  {
    return false;
  }
  const CreatureDefinition *def =
      World.GetCreatureDefinition(self->GetTypeId());
  return def && def->ecology.diet &&
         def->ecology.diet->Hunts(prey->GetTypeId());
}

bool UWorldCreatureActivitySink::MayFight(CreatureId self,
                                          CreatureId other) const
{
  const UCreature *enemy = World.GetCreature(other);
  if (!enemy || other == self)
  {
    return false;
  }
  if (const UCreature *own = World.GetCreature(self);
      own && own->GetBond().tame &&
      (enemy->IsPlayerCharacter() || enemy->GetBond().tame))
  {
    return false;
  }
  if (enemy->IsPlayerCharacter() ||
      other == World.GetControlledCreatureId())
  {
    return !World.IsPlayerDead() &&
           ModePolicy::AllowsHostileAggro(World.GetGameMode(),
                                          World.GetDifficulty());
  }
  return true;
}

bool UWorldCreatureActivitySink::IsHostileTarget(CreatureId self,
                                                 CreatureId other) const
{
  return IsHostileEngagementTarget(World, self, other);
}

glm::vec3 UWorldCreatureActivitySink::SteerAlongPath(
    CreatureNavigationState &nav, CreatureId id, const std::string &typeId,
    const glm::vec3 &bodyOrigin, const glm::vec3 &goal,
    const NavigationQuery &query, float dt, float arriveRadius) const
{
  return SteerCreatureAlongPath(nav, World, bodyOrigin, goal, query, dt,
                                arriveRadius, id, typeId)
      .move_dir;
}

bool UWorldCreatureActivitySink::BondsEnabled() const
{
  return World.IsCreatureBondsEnabled();
}

bool UWorldCreatureActivitySink::SeesTreat(CreatureId Id) const
{
  const UCreature *animal = World.GetCreature(Id);
  return animal && World.GetCreatureBonds().SeesTreat(World, *animal);
}

CreatureId UWorldCreatureActivitySink::GuardTarget() const
{
  return World.GetCreatureBonds().GuardTarget();
}

CreatureId UWorldCreatureActivitySink::FindMate(CreatureId Id) const
{
  const UCreature *animal = World.GetCreature(Id);
  return animal ? World.GetCreatureBonds().FindMate(World, *animal) : 0;
}

void UWorldCreatureActivitySink::MeetMate(CreatureId self, CreatureId mate)
{
  World.GetCreatureBonds().NoteMeeting(self, mate);
}

void UWorldCreatureActivitySink::SetIntent(CreatureId Id,
                                           const CreatureIntent &intent)
{
  if (UCreature *creature = World.GetCreature(Id))
  {
    creature->SetIntent(intent);
    if (UCreatureGroupRegistry *groups = Groups())
    {
      // Every order of a leader passes here, whichever brain gave it.
      groups->PublishCourse(Id, {intent.moveDirWorld, intent.moveSpeed > 0.f,
                                 intent.land});
    }
  }
}

} // namespace cutum
