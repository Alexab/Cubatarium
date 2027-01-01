#include "Activity/Ecology/FightingActions.h"
#include "Activity/Ecology/FeedingActions.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Activity/Helpers/MeleePursuit.h"
#include <algorithm>
#include <limits>

namespace cutum
{
namespace
{

/// A chase that does not end in this time is given up for a while.
constexpr float kMaxChaseSec = 25.f;
constexpr float kRestAfterMissSec = 40.f;
constexpr float kShareTargetSec = 4.f;
/// Prey this close to a hunter notices it, and its herd too.
constexpr float kNoticeDistance = 7.f;
constexpr float kFrightSec = 2.f;
/// A pet goes this far for its owner.
constexpr float kGuardDistance = 20.f;

float Roll(float low, float high)
{
  return std::uniform_real_distribution<float>(low, high)(
      ActivitySteeringRng());
}

void Take(EcologyState &state, CreatureId prey, bool joined)
{
  if (state.prey != prey)
  {
    state.chaseSec = 0.f;
  }
  state.prey = prey;
  state.joinedHunt = joined;
}

CreatureId PackTarget(EcologyTurn &turn)
{
  const UCreatureGroupRegistry *groups = turn.sink.Groups();
  const auto *pack = groups ? groups->Find(turn.view.Id) : nullptr;
  return pack ? pack->target : 0;
}

/// Prey that sees the hunter come does not wait for the first bite.
void Frighten(EcologyTurn &turn, CreatureId prey, const glm::vec3 &at)
{
  UCreatureGroupRegistry *groups = turn.sink.Groups();
  if (!groups || glm::distance(at, turn.view.bodyOrigin) > kNoticeDistance)
  {
    return;
  }
  const auto view = turn.sink.GetCreatureView(prey);
  if (!view || view->isPlayerCharacter || view->possessed)
  {
    return;
  }
  if (!groups->Find(prey))
  {
    groups->Create(prey, view->typeId);
  }
  groups->RaiseAlarm(prey, turn.view.Id, turn.view.bodyOrigin, kFrightSec);
}

/// `share`: calls the pack. A helper does not, or a quarrel would never end.
bool Chase(EcologyTurn &turn, CreatureId target, bool share)
{
  const auto body = turn.perception.GetCreatureBodyOrigin(target);
  if (!body)
  {
    return false;
  }
  if (UCreatureGroupRegistry *groups = share ? turn.sink.Groups() : nullptr)
  {
    groups->ShareTarget(turn.view.Id, target, kShareTargetSec);
  }
  Frighten(turn, target, *body);
  turn.memory.targetId = target;
  turn.memory.actionTimer -= turn.dt;
  turn.memory.lastSeenPos = *body;
  const auto &diet = turn.snapshot.ecology.diet;
  PursueAndStrike(turn.memory, turn.view.Id, turn.perception, turn.sink,
                  turn.dt, turn.view, turn.snapshot, {target, *body, *body, false},
                  diet ? diet->huntSpeed : 1.25f);
  return true;
}

/// A starving bold hunter dares: a pack on land, a swimmer against a player in
/// the water.
bool MayGoForPlayer(EcologyTurn &turn, const ControlledCreatureInfo &player)
{
  if (turn.snapshot.ecology.temper != CreatureTemper::Bold || turn.view.tame ||
      turn.view.satiety >= kStarving ||
      !turn.sink.MayFight(turn.view.Id, player.Id) ||
      glm::distance(player.bodyOrigin, turn.view.bodyOrigin) >
          turn.snapshot.behavior.aggroRadius)
  {
    return false;
  }
  if (turn.snapshot.habitat == CreatureHabitat::Aquatic)
  {
    return turn.perception
        .SampleSurroundings(player.bodyOrigin, glm::vec3(0.6f, 1.8f, 0.6f))
        .inWater;
  }
  const UCreatureGroupRegistry *groups = turn.sink.Groups();
  const auto *pack = groups ? groups->Find(turn.view.Id) : nullptr;
  return pack && pack->members.size() >= 2;
}

} // namespace

float UDefendAction::Consider(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  state.enemy = 0;
  if (UEcologyBrain::StandsUp(turn.view, turn.snapshot, turn.sink))
  {
    state.enemy = turn.view.attacker;
    return 3.f;
  }
  if (turn.view.tame)
  {
    const CreatureId guard =
        turn.view.waiting ? 0 : turn.sink.GuardTargetForCreature(turn.view.Id);
    const auto at = turn.perception.GetCreatureBodyOrigin(guard);
    if (at && turn.snapshot.ecology.guards &&
        glm::distance(*at, turn.view.bodyOrigin) <= kGuardDistance &&
        turn.sink.MayFight(turn.view.Id, guard))
    {
      state.enemy = guard;
      return 3.f;
    }
    return 0.f;
  }
  // The pack is onto something that is not food: it defends a companion, or
  // hunger has driven it to the player.
  const CreatureId target = PackTarget(turn);
  const bool own = target == state.prey && !state.joinedHunt;
  if (target != 0 && !own &&
      turn.snapshot.ecology.temper != CreatureTemper::Timid &&
      !turn.sink.IsPrey(turn.view.Id, target) &&
      turn.sink.MayFight(turn.view.Id, target))
  {
    state.enemy = target;
    return 3.f;
  }
  return 0.f;
}

bool UDefendAction::Tick(EcologyTurn &turn) const
{
  const CreatureId enemy = turn.memory.ecology.enemy;
  return Chase(turn, enemy, enemy == turn.view.attacker);
}

float UHuntAction::Consider(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  const auto &diet = turn.snapshot.ecology.diet;
  // A pet is fed by hand: loose among the owner's sheep it would be a pest.
  if (!diet || diet->prey.empty() || turn.view.tame)
  {
    state.prey = 0;
    return 0.f;
  }
  state.restSec = std::max(0.f, state.restSec - turn.dt);
  const auto player = turn.perception.QueryControlledCreatureInfo();
  if (state.prey != 0)
  {
    const bool food = turn.view.satiety < kFull &&
                      turn.sink.IsPrey(turn.view.Id, state.prey);
    const bool wanted = food || (player && state.prey == player->Id &&
                                 MayGoForPlayer(turn, *player));
    if (wanted && state.chaseSec < kMaxChaseSec)
    {
      return 2.f;
    }
    if (wanted)
    {
      state.restSec = kRestAfterMissSec;
    }
    Take(state, 0, false);
  }
  if (state.restSec > 0.f || turn.view.satiety >= kFull)
  {
    return 0.f;
  }
  if (const CreatureId shared = PackTarget(turn);
      shared != 0 && turn.sink.IsPrey(turn.view.Id, shared))
  {
    Take(state, shared, true);
    return 2.f;
  }
  state.lookSec -= turn.dt;
  if (turn.view.satiety >= kHungry || state.lookSec > 0.f)
  {
    return 0.f;
  }
  state.lookSec = Roll(1.f, 2.f);
  const float radius = turn.snapshot.behavior.aggroRadius *
                       (turn.view.satiety < kStarving ? 1.6f : 1.f);
  CreatureId best = 0;
  float nearest = std::numeric_limits<float>::max();
  for (const CreatureNeighborView &other :
       turn.perception.QueryCreatureNeighborsInRadius(turn.view.bodyOrigin,
                                                      radius, turn.view.Id))
  {
    const float d = glm::distance(other.bodyOrigin, turn.view.bodyOrigin);
    if (d < nearest && turn.sink.IsPrey(turn.view.Id, other.Id))
    {
      nearest = d;
      best = other.Id;
    }
  }
  if (best == 0 && player && MayGoForPlayer(turn, *player))
  {
    best = player->Id;
  }
  Take(state, best, false);
  return best != 0 ? 2.f : 0.f;
}

bool UHuntAction::Tick(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  state.chaseSec += turn.dt;
  return Chase(turn, state.prey, !state.joinedHunt);
}

} // namespace cutum
