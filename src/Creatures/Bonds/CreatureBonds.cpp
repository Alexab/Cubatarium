#include "Creatures/Bonds/CreatureBonds.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Audio/AudioApi.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Creatures/Environment/CreatureEnvironment.h"
#include "Game/Economy/ResourceEconomy.h"
#include "World/Core/World.h"
#include "World/Math/GridMath.h"
#include <cmath>
#include <random>

namespace cutum
{
namespace
{

constexpr float kGuardSec = 10.f;
constexpr float kPetHealth = 2.f;
constexpr float kPi = 3.14159265f;
/// A pet left behind for this long is brought to its owner.
constexpr float kLostDistance = 20.f;
constexpr float kFarAwayDistance = 48.f;
constexpr float kLostSec = 4.f;
/// With this many creatures in the world nobody has young.
constexpr std::size_t kFullWorld = 96;

float Roll(float low, float high)
{
  return std::uniform_real_distribution<float>(low, high)(
      ActivitySteeringRng());
}

const CreatureDefinition *AnimalDefinition(const UWorld &world,
                                           const UCreature &creature)
{
  if (!world.IsCreatureBondsEnabled() || creature.IsPlayerCharacter() ||
      creature.IsPossessed())
  {
    return nullptr;
  }
  const CreatureDefinition *def =
      world.GetCreatureDefinition(creature.GetTypeId());
  return def && def->ecology.diet ? def : nullptr;
}

/// Percent of a full stomach the held item gives this species, 0: not food.
float HeldFood(const UWorld &world, const UCreature &actor,
               const CreatureDefinition &def)
{
  const InventoryEntryRef *held = actor.GetInventory().GetActiveEntryRef();
  if (!held || held->empty || held->broken || actor.CarryHandCount > 0)
  {
    return 0.f;
  }
  return world.GetCreatureEcology().TreatValue(
      world, *held, *def.ecology.diet);
}

bool NeedsFood(const UCreature &animal)
{
  const CreatureVitals &vitals = animal.GetVitals();
  return vitals.satiety < vitals.maxSatiety * 0.95f ||
         vitals.health < vitals.maxHealth;
}

} // namespace

UCreatureBonds::Offer UCreatureBonds::WhatUseDoes(const UWorld &world,
                                                  const UCreature &actor,
                                                  const UCreature &target) const
{
  const CreatureDefinition *def = AnimalDefinition(world, target);
  if (!def || target.ExternalMotion || &actor == &target ||
      actor.CarryHandCount > 0)
  {
    return Offer::None;
  }
  const CreatureBond &bond = target.GetBond();
  // A pet that has had enough listens instead.
  if (HeldFood(world, actor, *def) > 0.f &&
      (!bond.tame || bond.chewSec > 0.f ||
       BondRules::Takes(bond, NeedsFood(target), def->ecology.tameable)))
  {
    return Offer::Feed;
  }
  return !bond.tame      ? Offer::None
         : bond.waiting ? Offer::TellToFollow
                        : Offer::TellToWait;
}

std::string UCreatureBonds::Use(UWorld &world, UCreature &actor,
                                UCreature &target)
{
  const Offer offer = WhatUseDoes(world, actor, target);
  if (offer == Offer::None)
  {
    return {};
  }
  const CreatureDefinition &def =
      *world.GetCreatureDefinition(target.GetTypeId());
  CreatureBond &bond = target.GetBond();
  if (offer != Offer::Feed)
  {
    bond.waiting = offer == Offer::TellToWait;
    return def.displayName + (bond.waiting ? " waits here" : " follows you");
  }
  if (bond.chewSec > 0.f)
  {
    return def.displayName + " is still eating";
  }
  const InventoryEntryRef held = *actor.GetInventory().GetActiveEntryRef();
  const float value = HeldFood(world, actor, def);
  CreatureVitals &vitals = target.GetVitals();
  CreatureBond after = bond;
  const BondRules::Fed fed =
      BondRules::Feed(after, NeedsFood(target), def.ecology.tameable);
  if (fed == BondRules::Fed::Refused)
  {
    return def.displayName + " is not hungry";
  }
  if (!ResourceEconomyService::ConsumeUnits(world.GetGameMode(),
                                            actor.GetInventory(), held.kind,
                                            held.Id, 1))
  {
    return "Nothing to give";
  }
  bond = after;
  vitals.satiety = std::min(vitals.maxSatiety,
                            vitals.satiety + vitals.maxSatiety * value / 100.f);
  vitals.health =
      std::min(vitals.maxHealth, vitals.health + vitals.maxHealth * 0.1f);
  // Somebody cares for it: it stays when the player goes away.
  if (target.GetSpawnSource() == CreatureSpawnSource::NaturalPopulation)
  {
    target.SetSpawnSource(CreatureSpawnSource::Kept);
  }
  UAudioEvent audio;
  audio.Kind = AudioEventKind::Eat;
  const glm::vec3 at = target.GetBodyOrigin();
  audio.X = at.x;
  audio.Y = at.y;
  audio.Z = at.z;
  audio.EntityId = static_cast<std::uint32_t>(target.GetId());
  UAudioApi::Post(audio);
  switch (fed)
  {
  case BondRules::Fed::Tamed:
    MakePet(world, target, actor.GetId());
    return def.displayName + " is your pet now";
  case BondRules::Fed::Courting:
    return def.displayName + " looks for a mate";
  default:
    return def.displayName +
           (def.ecology.tameable && !bond.tame ? " trusts you more" : " is fed");
  }
}

void UCreatureBonds::MakePet(UWorld &world, UCreature &animal,
                             CreatureId ownerId)
{
  CreatureBond &bond = animal.GetBond();
  bond.tame = true;
  bond.trust = 1.f;
  if (ownerId != 0)
  {
    bond.ownerId = ownerId;
  }
  if (CountsTowardNaturalPopulationLimit(animal.GetSpawnSource()))
  {
    animal.SetSpawnSource(CreatureSpawnSource::Kept);
  }
  world.GetCreatureGroups().Leave(animal.GetId());
  CreatureVitals &vitals = animal.GetVitals();
  vitals.maxHealth *= kPetHealth;
  vitals.health = vitals.maxHealth;
}

const UCreature *UCreatureBonds::ResolveOwner(const UWorld &world,
                                              const CreatureBond &bond)
{
  if (bond.ownerId != 0)
  {
    return world.GetCreature(bond.ownerId);
  }
  return world.GetControlledCreature();
}

bool UCreatureBonds::SeesTreatFrom(const UWorld &world, const UCreature &animal,
                                   const UCreature &actor) const
{
  if (&actor == &animal ||
      (actor.IsPlayerCharacter() && world.IsPlayerDead()) ||
      glm::distance(actor.GetBodyOrigin(), animal.GetBodyOrigin()) >
          BondRules::kTreatSight)
  {
    return false;
  }
  const CreatureDefinition *def = AnimalDefinition(world, animal);
  return def && HeldFood(world, actor, *def) > 0.f;
}

bool UCreatureBonds::SeesTreat(const UWorld &world,
                               const UCreature &animal) const
{
  if (const UCreature *owner = ResolveOwner(world, animal.GetBond());
      owner && SeesTreatFrom(world, animal, *owner))
  {
    return true;
  }
  const UCreature *player = world.GetControlledCreature();
  return player && player->IsPlayerCharacter() &&
         SeesTreatFrom(world, animal, *player);
}

void UCreatureBonds::NoteHurt(UWorld &world, CreatureId attacker,
                              UCreature &victim)
{
  const CreatureId player = world.GetControlledCreatureId();
  const auto guard = [&](CreatureId ownerId, CreatureId enemy)
  {
    if (ownerId == 0 || enemy == 0 || ownerId == enemy)
      return;
    OwnerGuards[ownerId] = OwnerGuardState{enemy, kGuardSec};
    if (ownerId == player)
    {
      Enemy = enemy;
      GuardSec = kGuardSec;
    }
  };
  if (victim.GetId() == player || victim.IsPlayerCharacter() ||
      victim.IsScenarioNpc())
  {
    const UCreature *enemy = world.GetCreature(attacker);
    if (enemy && attacker != victim.GetId() &&
        (!enemy->GetBond().tame || enemy->GetBond().ownerId != victim.GetId()))
    {
      guard(victim.GetId(), attacker);
    }
    if (victim.GetId() == player || victim.IsPlayerCharacter())
      return;
  }
  const UCreature *attackerCreature =
      attacker != 0 ? world.GetCreature(attacker) : nullptr;
  const bool attackerCanOwnPets =
      attacker == player ||
      (attackerCreature && (attackerCreature->IsPlayerCharacter() ||
                            attackerCreature->IsScenarioNpc()));
  if (!attackerCanOwnPets)
  {
    return;
  }
  const CreatureDefinition *def =
      world.GetCreatureDefinition(victim.GetTypeId());
  if (def && HasCreatureTag(def->catalog.tags, "hostile"))
  {
    guard(attacker, victim.GetId());
    return;
  }
  if (attacker != player)
  {
    return;
  }
  BondRules::Hurt(victim.GetBond(), BondRules::kHurtTrust);
  if (!world.IsCreatureGroupsEnabled())
  {
    return;
  }
  if (const auto *herd = world.GetCreatureGroups().Find(victim.GetId()))
  {
    for (const CreatureId id : herd->members)
    {
      if (UCreature *mate =
              id != victim.GetId() ? world.GetCreature(id) : nullptr)
      {
        BondRules::Hurt(mate->GetBond(), BondRules::kWitnessTrust);
      }
    }
  }
}

CreatureId UCreatureBonds::FindMate(const UWorld &world,
                                    const UCreature &animal) const
{
  if (animal.GetBond().IsYoung())
  {
    return 0;
  }
  CreatureId best = 0;
  float nearest = 0.f;
  for (const CreatureNeighborView &kin : world.QueryCreatureNeighborsInRadius(
           animal.GetBodyOrigin(), 10.f, animal.GetId()))
  {
    const UCreature *other = world.GetCreature(kin.Id);
    if (!other || other->GetTypeId() != animal.GetTypeId() ||
        other->GetBond().IsYoung() || other->GetBond().courtSec <= 0.f ||
        other->ExternalMotion)
    {
      continue;
    }
    const float d = glm::distance(kin.bodyOrigin, animal.GetBodyOrigin());
    if (best == 0 || d < nearest)
    {
      best = kin.Id;
      nearest = d;
    }
  }
  return best;
}

void UCreatureBonds::NoteMeeting(CreatureId first, CreatureId second)
{
  if (Meetings.empty())
  {
    Meetings.emplace_back(first, second);
  }
}

bool UCreatureBonds::Breed(UWorld &world, UCreature &first, UCreature &second)
{
  CreatureBond &a = first.GetBond();
  CreatureBond &b = second.GetBond();
  const CreatureDefinition *def = AnimalDefinition(world, first);
  if (!def || a.IsYoung() || b.IsYoung() ||
      a.courtSec <= 0.f || b.courtSec <= 0.f ||
      first.GetTypeId() != second.GetTypeId())
  {
    return false;
  }
  int kin = 0;
  std::size_t all = 0;
  world.ForEachCreature(
      [&](const UCreature &creature)
      {
        ++all;
        kin += creature.GetTypeId() == first.GetTypeId() &&
                       glm::distance(creature.GetBodyOrigin(),
                                     first.GetBodyOrigin()) <=
                           BondRules::kCrowdRadius
                   ? 1
                   : 0;
      });
  if (kin >= BondRules::kCrowd || all >= kFullWorld)
  {
    a.courtSec = b.courtSec = 0.f;
    return false;
  }
  const glm::vec3 middle =
      (first.GetBodyOrigin() + second.GetBodyOrigin()) * 0.5f;
  const glm::vec3 size = def->bounds.restSizeBlocks;
  const float reach = std::max(size.x, size.z);
  const float start = Roll(-kPi, kPi);
  for (int n = 0; n < 16; ++n)
  {
    const float angle = start + kPi * 0.25f * static_cast<float>(n);
    const glm::vec3 at =
        middle + glm::vec3(std::cos(angle), 0.f, std::sin(angle)) * reach *
                     (n < 8 ? 1.2f : 2.f);
    if (!CanSpawnCreatureAt(world, *def, at))
    {
      continue;
    }
    UCreature *young = world.GetCreature(
        world.SpawnCreature(first.GetTypeId(), at, first.GetSkinId(),
                            CreatureSpawnSource::Kept));
    if (!young)
    {
      continue;
    }
    CreatureBond &bond = young->GetBond();
    bond.growSec = BondRules::kGrowSec;
    young->SetBodyScale(*def, BondRules::BodyScale(bond));
    bond.trust = std::max(0.f, std::min(a.trust, b.trust));
    if (a.tame && b.tame)
    {
      const CreatureId inheritedOwner = a.ownerId != 0 ? a.ownerId : b.ownerId;
      MakePet(world, *young, inheritedOwner);
    }
    if (!bond.tame && world.IsCreatureGroupsEnabled())
    {
      UCreatureGroupRegistry &groups = world.GetCreatureGroups();
      const auto herd = groups.GroupOf(first.GetId());
      groups.Join(herd ? herd : groups.Create(first.GetId(), first.GetTypeId()),
                  young->GetId(), first.GetTypeId());
    }
    a.courtSec = b.courtSec = 0.f;
    a.restSec = b.restSec = BondRules::kRestSec;
    ++Born;
    return true;
  }
  return false; // crowded in: they try again until the time is up
}

bool UCreatureBonds::BringPet(UWorld &world, UCreature &pet) const
{
  const UCreature *owner = ResolveOwner(world, pet.GetBond());
  if (!owner)
  {
    return false;
  }
  for (int n = 0; n < 4; ++n)
  {
    const float angle = Roll(-kPi, kPi);
    if (world.MoveCreatureUnseen(
            pet, owner->GetBodyOrigin() +
                     glm::vec3(std::cos(angle), 0.f, std::sin(angle)) *
                         Roll(3.f, 6.f)))
    {
      return true;
    }
  }
  return false;
}

/// Never advance the saved stage beyond the size that physically fits.
static bool Grow(const UWorld &world, UCreature &creature, float scale)
{
  if (scale == creature.GetBodyScale())
  {
    return true;
  }
  const CreatureDefinition *def =
      world.GetCreatureDefinition(creature.GetTypeId());
  if (!def)
  {
    return false;
  }
  const glm::vec3 size = creature.GetCollisionSize();
  const glm::vec3 bigger = size * (scale / creature.GetBodyScale());
  // Against a wall the bigger box takes a small step aside, or one that is
  // kept in a corner would stay small.
  const glm::vec3 step = (bigger - size) * 0.5f + glm::vec3(0.02f);
  for (const glm::vec2 side : {glm::vec2(0.f), glm::vec2(1.f, 0.f),
                               glm::vec2(-1.f, 0.f), glm::vec2(0.f, 1.f),
                               glm::vec2(0.f, -1.f), glm::vec2(1.f, 1.f),
                               glm::vec2(1.f, -1.f), glm::vec2(-1.f, 1.f),
                               glm::vec2(-1.f, -1.f)})
  {
    const glm::vec3 at = creature.GetBodyOrigin() +
                         glm::vec3(side.x * step.x, 0.f, side.y * step.z);
    if (world.IsCollisionReadyAtFeet(WorldPosToBlock(at)) &&
        !world.CheckCollisionVolume(
            InsetCollisionVolumeForSpawn(CollisionVolumeFromBody(at, bigger)),
            creature.GetId()))
    {
      creature.SetBodyOrigin(at);
      creature.SetBodyScale(*def, scale);
      return true;
    }
  }
  return false;
}

void UCreatureBonds::AdvanceGrowth(const UWorld &world, UCreature &creature,
                                   float dt)
{
  CreatureBond &bond = creature.GetBond();
  if (bond.IsYoung() && dt > 0.f)
  {
    CreatureBond next = bond;
    BondRules::Tick(next, dt);
    if (Grow(world, creature, BondRules::BodyScale(next)))
    {
      bond.growSec = next.growSec;
    }
  }
}

CreatureId UCreatureBonds::GuardTargetForOwner(CreatureId ownerId) const
{
  if (ownerId != 0)
  {
    if (const auto it = OwnerGuards.find(ownerId);
        it != OwnerGuards.end() && it->second.RemainingSec > 0.f)
    {
      return it->second.Enemy;
    }
    return 0;
  }
  return GuardTarget();
}

void UCreatureBonds::RemapOwner(CreatureId oldOwnerId, CreatureId newOwnerId)
{
  if (oldOwnerId == 0 || newOwnerId == 0 || oldOwnerId == newOwnerId)
    return;
  if (const auto it = OwnerGuards.find(oldOwnerId); it != OwnerGuards.end())
  {
    const OwnerGuardState state = it->second;
    OwnerGuards.erase(it);
    OwnerGuards[newOwnerId] = state;
  }
}

void UCreatureBonds::Tick(UWorld &world, float dt)
{
  const float stepDt = std::max(0.f, dt);
  GuardSec = std::max(0.f, GuardSec - stepDt);
  for (auto it = OwnerGuards.begin(); it != OwnerGuards.end();)
  {
    it->second.RemainingSec -= stepDt;
    if (it->second.RemainingSec <= 0.f)
      it = OwnerGuards.erase(it);
    else
      ++it;
  }
  for (const auto &[one, other] : std::exchange(Meetings, {}))
  {
    UCreature *first = world.GetCreature(one);
    UCreature *second = world.GetCreature(other);
    if (first && second)
    {
      Breed(world, *first, *second);
    }
  }
  SecondSec += std::max(0.f, dt);
  if (SecondSec < 1.f)
  {
    return;
  }
  const float elapsed = std::exchange(SecondSec, 0.f);
  std::vector<CreatureId> lost;
  world.ForEachCreature(
      [&](UCreature &creature)
      {
        CreatureBond &bond = creature.GetBond();
        if (creature.IsPlayerCharacter())
        {
          return;
        }
        const float previousAge = bond.growSec;
        BondRules::Tick(bond, elapsed);
        if (previousAge > 0.f && !Grow(world, creature, BondRules::BodyScale(bond)))
        {
          bond.growSec = previousAge;
        }
        const UCreature *owner = ResolveOwner(world, bond);
        const float away =
            owner && bond.tame && !bond.waiting && !creature.ExternalMotion
                ? glm::distance(owner->GetBodyOrigin(),
                                creature.GetBodyOrigin())
                : 0.f;
        bond.lostSec = away > kLostDistance ? bond.lostSec + elapsed : 0.f;
        // Never under the player's eyes, unless it is a dot in the distance.
        if (bond.lostSec >= kLostSec &&
            (away > kFarAwayDistance ||
             !world.IsVisibleToPlayer(creature.GetBodyOrigin(),
                                      creature.GetCollisionSize().y)))
        {
          lost.push_back(creature.GetId());
        }
      });
  for (const CreatureId id : lost)
  {
    if (UCreature *pet = world.GetCreature(id); pet && BringPet(world, *pet))
    {
      pet->GetBond().lostSec = 0.f;
    }
  }
}

void UCreatureBonds::Clear() { *this = UCreatureBonds{}; }

} // namespace cutum
