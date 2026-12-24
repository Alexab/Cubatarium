#include "Activity/Helpers/HabitatEscape.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Creatures/Stats/CreatureExposure.h"

namespace cutum
{
namespace
{

constexpr float kSearchIntervalSec = 1.5f;

} // namespace

bool TryEscapeToHabitat(HabitatEscapeState &state,
                        const CreatureActivityView &view,
                        const CreatureBehaviorSnapshot &snapshot,
                        IUWorldPerception &perception,
                        IUCreatureActivitySink &sink, float dt)
{
  const CreatureSurroundings at =
      perception.SampleSurroundings(view.bodyOrigin, snapshot.boundsSize);
  if (!CreatureExposure::IsOutOfHabitat(snapshot.habitat, snapshot.ecology, at))
  {
    state = HabitatEscapeState{};
    return false;
  }

  CreatureIntent intent;
  intent.clearOnApply = false;
  const float speed = snapshot.locomotion.walkSpeed;
  if (snapshot.habitat == CreatureHabitat::Aerial)
  {
    intent.moveDirWorld = glm::vec3(0.f, 1.f, 0.f);
    intent.moveSpeed = speed;
    intent.suggestedAnim = LocomotionState::Fly;
    sink.SetIntent(view.Id, intent);
    return true;
  }

  state.searchSec -= dt;
  if (state.searchSec <= 0.f)
  {
    state.searchSec = kSearchIntervalSec;
    state.refuge = perception.FindRefuge(snapshot.habitat, view.bodyOrigin,
                                         snapshot.boundsSize);
  }
  glm::vec3 dir(0.f);
  if (state.refuge)
  {
    dir = *state.refuge - view.bodyOrigin;
    dir.y = 0.f;
    dir = glm::length(dir) > 1e-3f ? glm::normalize(dir) : glm::vec3(0.f);
  }

  if (snapshot.habitat == CreatureHabitat::Aquatic &&
      snapshot.ecology.landMotion != CreatureLandMotion::Walk)
  {
    const bool still = snapshot.ecology.landMotion == CreatureLandMotion::Still;
    intent.moveDirWorld = dir;
    intent.moveSpeed = glm::length(dir) > 0.f ? speed * (still ? 0.1f : 0.6f)
                                              : 0.f;
    if (!still)
    {
      // Flopping: a hop every second or so, towards the water if it is near.
      state.hopSec -= dt;
      if (state.hopSec <= 0.f)
      {
        state.hopSec = std::uniform_real_distribution<float>(0.5f, 1.2f)(
            ActivitySteeringRng());
        intent.hopHeight = 0.45f;
      }
    }
    intent.suggestedAnim = LocomotionState::Idle;
    sink.SetIntent(view.Id, intent);
    return true;
  }

  if (glm::length(dir) < 1e-3f)
  {
    // No way out in reach: keep trying different directions.
    if (state.hopSec <= 0.f)
    {
      state.hopSec = 2.f;
      state.refuge = view.bodyOrigin +
                     8.f * RandomLocomotionDirection(CreatureHabitat::Terrestrial);
    }
    state.hopSec -= dt;
  }
  state.sidestepSec = std::max(0.f, state.sidestepSec - dt);
  if (state.sidestepSec <= 0.f && glm::length(dir) > 0.f &&
      state.progress.Stalled(view.bodyOrigin, dt))
  {
    state.sidestepDir = SidestepDirection(dir);
    state.sidestepSec = std::uniform_real_distribution<float>(1.5f, 3.5f)(
        ActivitySteeringRng());
    state.searchSec = 0.f; // from the new place another bank may be nearer
  }
  if (state.sidestepSec > 0.f)
  {
    dir = state.sidestepDir;
  }
  intent.moveDirWorld = dir;
  intent.moveSpeed = glm::length(dir) > 0.f ? speed : 0.f;
  intent.suggestedAnim = LocomotionState::Walk;
  sink.SetIntent(view.Id, intent);
  return true;
}

} // namespace cutum
