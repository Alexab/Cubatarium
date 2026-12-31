#include "Activity/Ecology/BondActions.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Activity/Helpers/MeleePursuit.h"
#include "Creatures/Bonds/CreatureBond.h"
#include <algorithm>

namespace cutum
{
namespace
{

constexpr float kFollowFrom = 5.f;
constexpr float kFollowTo = 2.8f;
constexpr float kHurryFrom = 9.f;

float HalfLength(const EcologyTurn &turn)
{
  return std::max(turn.snapshot.boundsSize.x, turn.snapshot.boundsSize.z) * 0.5f;
}

/// Straight there while the way is free, otherwise stands and looks.
void WalkUpTo(EcologyTurn &turn, const glm::vec3 &place, float stopAt)
{
  CreatureIntent intent;
  intent.clearOnApply = false;
  intent.suggestedAnim = LocomotionState::Idle;
  intent.lookAtWorld = place + glm::vec3(0.f, 1.f, 0.f);
  intent.lookAtWeight = 1.f;
  glm::vec3 to = place - turn.view.bodyOrigin;
  if (turn.snapshot.habitat != CreatureHabitat::Aquatic)
  {
    to.y = 0.f;
  }
  if (glm::length(to) > stopAt)
  {
    const glm::vec3 wish = glm::normalize(to);
    glm::vec3 dir = wish;
    if (PickApproachDirection(turn.perception, turn.snapshot.habitat,
                              turn.view.bodyOrigin, wish,
                              turn.snapshot.boundsSize, turn.view.Id, dir) &&
        glm::dot(dir, wish) >= 0.3f)
    {
      intent.moveDirWorld = dir;
      intent.moveSpeed = std::max(turn.snapshot.locomotion.walkSpeed,
                                  turn.snapshot.behavior.moveSpeed);
      intent.suggestedAnim = LocomotionState::Walk;
    }
  }
  turn.sink.SetIntent(turn.view.Id, intent);
}

} // namespace

float ULureAction::Consider(EcologyTurn &turn) const
{
  const auto player = turn.perception.QueryControlledCreatureInfo();
  if (!player || turn.snapshot.habitat == CreatureHabitat::Aerial ||
      turn.view.trust <= BondRules::kDistrust ||
      glm::distance(player->bodyOrigin, turn.view.bodyOrigin) >
          BondRules::kTreatSight ||
      !turn.sink.SeesTreat(turn.view.Id))
  {
    return 0.f;
  }
  return 2.5f;
}

bool ULureAction::Tick(EcologyTurn &turn) const
{
  const auto player = turn.perception.QueryControlledCreatureInfo();
  if (!player)
  {
    return false;
  }
  WalkUpTo(turn, player->bodyOrigin, HalfLength(turn) + 1.4f);
  return true;
}

float UCourtAction::Consider(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  if (!turn.view.courting || turn.snapshot.habitat == CreatureHabitat::Aerial)
  {
    state.mate = 0;
    return 0.f;
  }
  state.mateSec -= turn.dt;
  if (state.mateSec <= 0.f)
  {
    state.mateSec = 1.f;
    state.mate = turn.sink.FindMate(turn.view.Id);
  }
  return state.mate != 0 ? 2.8f : 0.f;
}

bool UCourtAction::Tick(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  const auto mate = turn.perception.GetCreatureBodyOrigin(state.mate);
  if (!mate)
  {
    state.mate = 0;
    return false;
  }
  const float close = HalfLength(turn) * 2.f + 0.8f;
  if (glm::distance(*mate, turn.view.bodyOrigin) <= close)
  {
    turn.sink.MeetMate(turn.view.Id, state.mate);
  }
  WalkUpTo(turn, *mate, close * 0.9f);
  return true;
}

float UPetAction::Consider(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  const auto owner = turn.perception.QueryControlledCreatureInfo();
  if (!turn.view.tame || (!turn.view.waiting && !owner))
  {
    state.following = false;
    return 0.f;
  }
  if (turn.view.waiting)
  {
    state.following = false;
    return 2.7f;
  }
  const float away = glm::distance(owner->bodyOrigin, turn.view.bodyOrigin);
  state.following = away > (state.following ? kFollowTo : kFollowFrom);
  return state.following ? 2.2f : 0.f;
}

bool UPetAction::Tick(EcologyTurn &turn) const
{
  const auto owner = turn.perception.QueryControlledCreatureInfo();
  if (turn.view.waiting || !owner)
  {
    CreatureIntent stay;
    stay.clearOnApply = false;
    stay.suggestedAnim = LocomotionState::Idle;
    if (owner &&
        glm::distance(owner->bodyOrigin, turn.view.bodyOrigin) < kHurryFrom)
    {
      stay.lookAtWorld = owner->eyePosition;
      stay.lookAtWeight = 1.f;
    }
    turn.sink.SetIntent(turn.view.Id, stay);
    return true;
  }
  const bool hurry = owner->gait == PlayerGait::Sprint ||
                     glm::distance(owner->bodyOrigin, turn.view.bodyOrigin) >
                         kHurryFrom;
  HeadFor(turn.memory, turn.view, turn.snapshot, turn.perception, turn.sink,
          turn.dt, owner->bodyOrigin, hurry ? 2.f : 1.2f);
  return true;
}

} // namespace cutum
