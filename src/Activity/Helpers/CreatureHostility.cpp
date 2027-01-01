#include "Activity/Helpers/CreatureHostility.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Definition/CreatureDefinition.h"
#include "Game/ModePolicy.h"
#include "World/Core/World.h"

namespace cutum
{

namespace
{

const CreatureDefinition *DefinitionOf(const UWorld &world,
                                       const UCreature &creature)
{
  return world.GetCreatureDefinition(creature.GetTypeId());
}

bool HasMonsterTag(const CreatureDefinition &def)
{
  for (const auto &tag : def.catalog.tags)
  {
    if (tag == "hostile" || tag == "monster" || tag == "mobs_monster")
    {
      return true;
    }
  }
  return false;
}

/// The candidate creature when it passes the engagement guard, else null.
const UCreature *EngageableOther(const UWorld &world, CreatureId selfId,
                                 CreatureId candidateId)
{
  if (candidateId == 0 || candidateId == selfId)
  {
    return nullptr;
  }
  const UCreature *self = world.GetCreature(selfId);
  const UCreature *other = world.GetCreature(candidateId);
  if (!self || !other)
  {
    return nullptr;
  }
  if (other->IsPlayerCharacter() || other->IsPossessed())
  {
    return nullptr;
  }
  const bool otherIsHostileBandit =
      other->IsScenarioNpc() &&
      world.ResolveCreatureFaction(*other) == FactionId::Bandits;
  if (!otherIsHostileBandit &&
      (other->GetTypeId() == "bot" || other->GetTypeId() == self->GetTypeId()))
  {
    return nullptr;
  }
  const CreatureDefinition *def = DefinitionOf(world, *other);
  if (!def)
  {
    return nullptr;
  }
  if ((!otherIsHostileBandit && def->role == CreatureRole::Bot) ||
      def->role == CreatureRole::ControlledDefault)
  {
    return nullptr;
  }
  return other;
}

} // namespace

bool IsHostileSpecies(const UWorld &world, const std::string &typeId)
{
  const CreatureDefinition *def = world.GetCreatureDefinition(typeId);
  if (!def)
  {
    return false;
  }
  return def->behavior.Id == "melee_attack" || HasMonsterTag(*def);
}

bool IsEngageableMob(const UWorld &world, CreatureId selfId,
                     CreatureId candidateId)
{
  return EngageableOther(world, selfId, candidateId) != nullptr;
}

bool IsMeleeFallbackTarget(const UWorld &world, CreatureId selfId,
                           CreatureId candidateId)
{
  const UCreature *other = EngageableOther(world, selfId, candidateId);
  // No monster infighting: hostile species are not fallback prey.
  return other && !IsHostileSpecies(world, other->GetTypeId());
}

bool IsHostileEngagementTarget(const UWorld &world, CreatureId selfId,
                               CreatureId candidateId)
{
  const UCreature *self = world.GetCreature(selfId);
  const UCreature *other = world.GetCreature(candidateId);
  if (!self || !other || selfId == candidateId)
  {
    return false;
  }
  const FactionId selfFaction = world.ResolveCreatureFaction(*self);
  const FactionId otherFaction = world.ResolveCreatureFaction(*other);
  const bool allowAggro =
      !world.IsPlayerDead() &&
      ModePolicy::AllowsHostileAggro(world.GetGameMode(), world.GetDifficulty());
  const bool involvesPlayerSide =
      other->IsPlayerCharacter() || self->IsPlayerCharacter() ||
      otherFaction == FactionId::Player || selfFaction == FactionId::Player;
  CreatureId playerId = 0;
  if (other->IsPlayerCharacter())
    playerId = candidateId;
  else if (self->IsPlayerCharacter())
    playerId = selfId;
  else if (self->IsScenarioNpc() && self->GetNpcProfile().OwnerId != 0)
    playerId = self->GetNpcProfile().OwnerId;
  uint64_t settlementId = 0;
  if (self->IsScenarioNpc() && self->GetNpcProfile().SettlementId != 0)
    settlementId = self->GetNpcProfile().SettlementId;
  else if (other->IsScenarioNpc() && other->GetNpcProfile().SettlementId != 0)
    settlementId = other->GetNpcProfile().SettlementId;
  if (world.GetFactionSystem().IsHostile(selfFaction, otherFaction, playerId,
                                         settlementId, involvesPlayerSide,
                                         allowAggro))
  {
    return true;
  }
  const UCreature *engageable = EngageableOther(world, selfId, candidateId);
  if (!engageable)
  {
    return false;
  }
  // An animal becomes an enemy by biting the player, not by its species.
  const UCreature *player = world.GetPlayerCreature();
  return IsHostileSpecies(world, engageable->GetTypeId()) ||
         (player && player->GetDamageMemorySec() > 0.f &&
          player->GetLastAttackerId() == candidateId);
}

} // namespace cutum
