#include "Activity/Ecology/FeedingActions.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include <algorithm>
#include <cmath>

namespace cutum
{
namespace
{

constexpr float kSearchRadius = 8.f;
constexpr float kStarvingSearchRadius = 16.f;
constexpr float kMaxWalkSec = 16.f;

float Roll(float low, float high)
{
  return std::uniform_real_distribution<float>(low, high)(
      ActivitySteeringRng());
}

} // namespace

float UGrazeAction::Consider(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  const auto &diet = turn.snapshot.ecology.diet;
  if (!diet || diet->plants.empty())
  {
    return 0.f;
  }
  if (turn.view.satiety >= kFull && state.chewSec <= 0.f)
  {
    state.feeding = false;
    state.spot.reset();
    return 0.f;
  }
  state.feeding = state.feeding || turn.view.satiety < kHungry;
  if (state.spot)
  {
    return 1.f;
  }
  if (!state.feeding)
  {
    return 0.f;
  }
  state.searchSec -= turn.dt;
  if (state.searchSec > 0.f)
  {
    return 0.f;
  }
  state.searchSec = Roll(2.f, 4.f);
  state.spot = turn.perception.FindForage(
      *diet, turn.view.bodyOrigin,
      turn.view.satiety < kStarving ? kStarvingSearchRadius : kSearchRadius);
  state.walkSec = 0.f;
  state.walk.Reset();
  return state.spot ? 1.f : 0.f;
}

bool UGrazeAction::Tick(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  const glm::vec3 plant(state.spot->cell);
  const glm::vec3 &self = turn.view.bodyOrigin;
  const glm::vec3 &size = turn.snapshot.boundsSize;
  const bool swims = turn.snapshot.habitat == CreatureHabitat::Aquatic;
  glm::vec3 to = plant - self;
  const float height = std::abs(to.y);
  if (!swims)
  {
    to.y = 0.f;
  }
  const float reach = std::max(size.x, size.z) * 0.5f + 0.7f;

  CreatureIntent intent;
  intent.clearOnApply = false;
  intent.suggestedAnim = LocomotionState::Idle;
  if (glm::length(to) <= reach && height <= 1.6f)
  {
    if (state.chewSec <= 0.f)
    {
      if (!turn.sink.EatPlant(turn.view.Id, *state.spot))
      {
        state.spot.reset(); // somebody was faster
        return false;
      }
      state.chewSec = Roll(2.5f, 4.f);
    }
    state.chewSec -= turn.dt;
    if (state.chewSec <= 0.f)
    {
      state.spot.reset();
      state.searchSec = Roll(0.5f, 1.5f);
    }
    intent.lookAtWorld = plant;
    intent.lookAtWeight = 1.f;
    turn.sink.SetIntent(turn.view.Id, intent);
    return true;
  }
  state.chewSec = 0.f;
  state.walkSec += turn.dt;
  if (state.walkSec > kMaxWalkSec || state.walk.Stalled(self, turn.dt))
  {
    state.spot.reset();
    state.searchSec = Roll(3.f, 6.f);
    return false;
  }
  const glm::vec3 wish =
      glm::length(to) > 1e-3f ? glm::normalize(to) : glm::vec3(0.f);
  glm::vec3 dir = wish;
  if (!PickApproachDirection(turn.perception, turn.snapshot.habitat, self, wish,
                             size, turn.view.Id, dir) ||
      glm::dot(dir, wish) < 0.3f)
  {
    // Something stands in the way. Stepping back and trying again would only
    // turn it to and fro; there are other plants.
    state.spot.reset();
    state.searchSec = Roll(1.f, 2.f);
    return false;
  }
  intent.moveDirWorld = dir;
  intent.moveSpeed = std::max(turn.snapshot.locomotion.walkSpeed,
                              turn.snapshot.behavior.moveSpeed);
  intent.suggestedAnim = LocomotionState::Walk;
  turn.sink.SetIntent(turn.view.Id, intent);
  return true;
}

float UTrekAction::Consider(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  if (!turn.snapshot.ecology.diet || turn.view.satiety >= kStarving ||
      turn.view.tame ||
      turn.snapshot.habitat == CreatureHabitat::Aerial)
  {
    state.trekSec = 0.f;
    state.trekDir = glm::vec3(0.f);
    return 0.f;
  }
  const UCreatureGroupRegistry *groups = turn.sink.Groups();
  return groups && groups->LeaderToFollow(turn.view.Id) != 0 ? 0.f : 0.5f;
}

bool UTrekAction::Tick(EcologyTurn &turn) const
{
  EcologyState &state = turn.memory.ecology;
  state.trekSec -= turn.dt;
  const bool stalled = state.trek.Stalled(turn.view.bodyOrigin, turn.dt);
  if (state.trekSec <= 0.f || stalled)
  {
    state.trekSec = Roll(8.f, 15.f);
    state.trek.Reset();
    const glm::vec3 before = state.trekDir;
    PickLocomotionDirection(turn.perception, turn.view, turn.snapshot.habitat,
                            turn.snapshot.boundsSize, state.trekDir);
    // On, not back to where there was nothing.
    if (!stalled && glm::dot(before, state.trekDir) < 0.f)
    {
      state.trekDir = -state.trekDir;
    }
  }
  CreatureIntent intent;
  intent.clearOnApply = false;
  // Round an obstacle it keeps the new course.
  PickApproachDirection(turn.perception, turn.snapshot.habitat,
                        turn.view.bodyOrigin, state.trekDir,
                        turn.snapshot.boundsSize, turn.view.Id, state.trekDir);
  intent.moveDirWorld = state.trekDir;
  intent.moveSpeed = std::max(turn.snapshot.locomotion.walkSpeed,
                              turn.snapshot.behavior.moveSpeed);
  intent.suggestedAnim = LocomotionState::Walk;
  turn.sink.SetIntent(turn.view.Id, intent);
  return true;
}

} // namespace cutum
