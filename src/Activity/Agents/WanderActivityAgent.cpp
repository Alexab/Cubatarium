#include "Activity/Agents/WanderActivityAgent.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Creatures/Core/CreatureIntent.h"
#include "World/Diagnostics/CreatureMovementDiagnostics.h"
#include <algorithm>
#include <cmath>

namespace cutum
{

constexpr float kStuckTimeout = 0.6f;
constexpr float kStuckMinSpeed = 0.05f;
constexpr float kSeparationWeight = 0.5f;
constexpr float kIdleBlockDuration = 0.2f;

void NormalizeWanderIntervalRange(float rawMin, float rawMax, float &outMin,
                                  float &outMax)
{
  constexpr float kDefaultMin = 2.0f;
  constexpr float kDefaultMax = 4.0f;
  outMin = rawMin > 0.0f ? rawMin : kDefaultMin;
  outMax = rawMax > 0.0f ? rawMax : kDefaultMax;
  if (outMax < outMin)
  {
    std::swap(outMin, outMax);
  }
}

float PickWanderPause(float rawMin, float rawMax, float roll)
{
  const float low = std::max(0.0f, std::min(rawMin, rawMax));
  const float high = std::max(0.0f, std::max(rawMin, rawMax));
  return low + (high - low) * std::clamp(roll, 0.0f, 1.0f);
}

namespace
{

void RepickWanderDirection(IUWorldPerception &perception,
                           const CreatureActivityView &view,
                           const CreatureBehaviorSnapshot &snapshot,
                           WanderAgentState &st)
{
  glm::vec3 next_dir = st.direction;
  PickWanderDirectionPreferLand(perception, view, snapshot.habitat,
                                snapshot.boundsSize, next_dir);
  st.direction = next_dir;
}

} // namespace

void UWanderActivityAgent::OnCreatureAdded(
    CreatureId Id, const CreatureBehaviorParams &behavior)
{
  Members.insert(Id);
  WanderAgentState &st = State[Id];
  NormalizeWanderIntervalRange(behavior.wanderIntervalMin,
                               behavior.wanderIntervalMax, st.intervalMin,
                               st.intervalMax);
  ResetWanderState(Id, st.intervalMin, st.intervalMax);
  st.forceRepick = true;
  st.stuckTimer = 0.0f;
  st.idleTimer = 0.0f;
}

void UWanderActivityAgent::OnCreatureRemoved(CreatureId Id)
{
  Members.erase(Id);
  State.erase(Id);
}

void UWanderActivityAgent::ResetWanderState(CreatureId Id, float intervalMin,
                                            float intervalMax)
{
  const float span = intervalMax - intervalMin;
  WanderAgentState &st = State[Id];
  st.timer =
      intervalMin + std::uniform_real_distribution<float>(0.f, 1.f)(
                        ActivitySteeringRng()) * span;
}

void UWanderActivityAgent::Tick(IUWorldPerception &perception,
                                IUCreatureActivitySink &sink, float dt)
{
  for (const CreatureId Id : Members)
  {
    TickCreature(Id, perception, sink, dt);
  }
}


void UWanderActivityAgent::TickCreature(CreatureId Id,
                                        IUWorldPerception &perception,
                                        IUCreatureActivitySink &sink, float dt)
{
  {
    const std::optional<CreatureActivityView> view = sink.GetCreatureView(Id);
    if (!view || view->possessed || view->isPlayerCharacter)
    {
      return;
    }
    if (!perception.IsWithinActivityRange(view->bodyOrigin))
    {
      if (UCreatureMovementDiagnostics::IsEnabled())
      {
        CreatureMovementDiagRecord rec;
        rec.event = "activity_skip";
        rec.creatureId = Id;
        rec.typeId = view->typeId;
        rec.behavior = view->behaviorId;
        rec.body = view->bodyOrigin;
        rec.reason = "outside_activity_range";
        rec.activityTick = true;
        UCreatureMovementDiagnostics::Record(rec);
      }
      return;
    }
    const std::optional<CreatureBehaviorSnapshot> snapshot =
        sink.GetBehaviorSnapshot(Id);
    if (!snapshot)
    {
      return;
    }

    WanderAgentState &st = State[Id];
    NormalizeWanderIntervalRange(snapshot->behavior.wanderIntervalMin,
                                 snapshot->behavior.wanderIntervalMax,
                                 st.intervalMin, st.intervalMax);

    if (snapshot->habitat == CreatureHabitat::Aerial &&
        sink.HabitatSurvivalEnabled())
    {
      const auto player = perception.QueryControlledCreatureInfo();
      const FlightOrder order = FlightPlanner::Step(
          st.flight, perception, view->bodyOrigin, snapshot->boundsSize,
          snapshot->ecology, view->onGround,
          player ? std::optional<glm::vec3>(player->bodyOrigin) : std::nullopt,
          ActivitySteeringRng(), dt);
      CreatureIntent fly;
      fly.clearOnApply = false;
      fly.land = order.land;
      if (!order.land)
      {
        fly.moveDirWorld = BlendLocomotionDirection(
            order.dir,
            ComputeSeparationDirection(
                view->bodyOrigin, snapshot->boundsSize,
                perception.QueryCreatureNeighborsInRadius(
                    view->bodyOrigin,
                    SeparationQueryRadius(snapshot->boundsSize), view->Id),
                std::max(snapshot->boundsSize.x, snapshot->boundsSize.z) *
                    0.85f),
            0.3f);
        fly.moveSpeed = std::max(snapshot->locomotion.flySpeed,
                                 snapshot->locomotion.walkSpeed) *
                        order.speedScale;
        fly.suggestedAnim = LocomotionState::Fly;
      }
      sink.SetIntent(Id, fly);
      return;
    }

    const bool volume_blocked = !perception.CreaturesClearAt(
        view->bodyOrigin, snapshot->boundsSize, view->Id);
    if (st.forceRepick || volume_blocked)
    {
      st.forceRepick = false;
      st.timer = 0.0f;
    }

    if (glm::length(st.direction) > 1e-4f &&
        IsLocomotionStuck(st.lastBodyOrigin, view->bodyOrigin, dt,
                          kStuckMinSpeed))
    {
      st.stuckTimer += dt;
    }
    else
    {
      st.stuckTimer = 0.0f;
    }
    if (st.stuckTimer >= kStuckTimeout)
    {
      if (UCreatureMovementDiagnostics::IsEnabled())
      {
        CreatureMovementDiagRecord rec;
        rec.event = "stuck";
        rec.creatureId = Id;
        rec.typeId = view->typeId;
        rec.habitat = ToString(snapshot->habitat);
        rec.behavior = view->behaviorId;
        rec.body = view->bodyOrigin;
        rec.intentDir = st.direction;
        rec.intentSpeed = snapshot->behavior.moveSpeed;
        rec.reason = "stuck_timeout";
        rec.activityTick = true;
        UCreatureMovementDiagnostics::Record(rec);
      }
      st.stuckTimer = 0.0f;
      st.timer = 0.0f;
    }

    // A finished leg ends in a rest; being pushed or stuck ends the rest.
    const bool legFinished = st.timer > 0.0f && st.timer <= dt;
    if (volume_blocked)
    {
      st.pauseTimer = 0.0f;
    }
    else if (st.pauseTimer <= 0.0f && legFinished)
    {
      st.pauseTimer =
          PickWanderPause(snapshot->behavior.wanderPauseMin,
                          snapshot->behavior.wanderPauseMax,
                          std::uniform_real_distribution<float>(0.f, 1.f)(
                              ActivitySteeringRng()));
    }
    if (st.pauseTimer > 0.0f)
    {
      st.pauseTimer -= dt;
      st.timer = 0.0f;
      st.stuckTimer = 0.0f;
      st.lastBodyOrigin = view->bodyOrigin;
      CreatureIntent rest;
      rest.clearOnApply = false;
      rest.suggestedAnim = LocomotionState::Idle;
      sink.SetIntent(Id, rest);
      return;
    }

    st.timer -= dt;
    if (st.timer <= 0.0f)
    {
      ResetWanderState(Id, st.intervalMin, st.intervalMax);
      RepickWanderDirection(perception, *view, *snapshot, st);
    }

    const float sep_radius = SeparationQueryRadius(snapshot->boundsSize);
    const std::vector<CreatureNeighborView> neighbors =
        perception.QueryCreatureNeighborsInRadius(view->bodyOrigin, sep_radius,
                                                  view->Id);
    const float min_sep = std::max(snapshot->boundsSize.x, snapshot->boundsSize.z) *
                          0.85f;
    const glm::vec3 separation = ComputeSeparationDirection(
        view->bodyOrigin, snapshot->boundsSize, neighbors, min_sep);
    glm::vec3 move_dir =
        BlendLocomotionDirection(st.direction, separation, kSeparationWeight);
    // Swimmers look a body length ahead: they used to notice the shore with
    // the nose already on it.
    const float feeler =
        snapshot->habitat == CreatureHabitat::Aquatic
            ? std::max({0.85f, snapshot->boundsSize.x, snapshot->boundsSize.z})
            : 0.85f;
    move_dir = ApplyWallFeelers(perception, snapshot->habitat, view->bodyOrigin,
                                move_dir, snapshot->boundsSize, view->Id,
                                feeler);

    CreatureIntent intent;
    intent.moveDirWorld = move_dir;
    float move_speed = snapshot->behavior.moveSpeed;
    if (snapshot->habitat == CreatureHabitat::Aerial)
    {
      if (snapshot->locomotion.flySpeed > 0.0f)
      {
        move_speed = snapshot->locomotion.flySpeed;
      }
      else if (snapshot->locomotion.walkSpeed > 0.0f)
      {
        move_speed = snapshot->locomotion.walkSpeed;
      }
    }
    else if (snapshot->locomotion.walkSpeed > 0.0f)
    {
      move_speed = snapshot->locomotion.walkSpeed;
    }

    const float probe_dist = 0.65f;
    const glm::vec3 probe = view->bodyOrigin + move_dir * probe_dist;
    bool forward_clear =
        glm::length(move_dir) < 1e-4f ||
        (perception.CreaturesClearAt(probe, snapshot->boundsSize, view->Id) &&
         (snapshot->habitat == CreatureHabitat::Aerial ||
          perception.HabitatAllowsMovementAt(snapshot->habitat, probe,
                                             snapshot->boundsSize)));

    if (!forward_clear)
    {
      // Far/blocked probe: repick instead of idling every tick (mass
      // forward_probe_fail). Still apply motion so motor can step-up.
      RepickWanderDirection(perception, *view, *snapshot, st);
      move_dir =
          BlendLocomotionDirection(st.direction, separation, kSeparationWeight);
      move_dir =
          ApplyWallFeelers(perception, snapshot->habitat, view->bodyOrigin,
                           move_dir, snapshot->boundsSize, view->Id);
      intent.moveDirWorld = move_dir;
      const glm::vec3 retry_probe = view->bodyOrigin + move_dir * probe_dist;
      forward_clear =
          glm::length(move_dir) < 1e-4f ||
          (perception.CreaturesClearAt(retry_probe, snapshot->boundsSize,
                                       view->Id) &&
           (snapshot->habitat == CreatureHabitat::Aerial ||
            perception.HabitatAllowsMovementAt(snapshot->habitat, retry_probe,
                                               snapshot->boundsSize)));
      if (!forward_clear && glm::length(separation) > 1e-4f)
      {
        move_dir = separation;
        intent.moveDirWorld = move_dir;
        forward_clear = true;
      }
      else if (!forward_clear)
      {
        // Soft: keep walking in chosen dir; post-motor habitat/collision gate.
        if (glm::length(st.direction) > 1e-4f)
        {
          move_dir = st.direction;
          intent.moveDirWorld = move_dir;
          forward_clear = true;
        }
        if (UCreatureMovementDiagnostics::IsEnabled())
        {
          CreatureMovementDiagRecord rec;
          rec.event = "blocked";
          rec.creatureId = Id;
          rec.typeId = view->typeId;
          rec.habitat = ToString(snapshot->habitat);
          rec.behavior = view->behaviorId;
          rec.body = view->bodyOrigin;
          rec.intentDir = move_dir;
          rec.reason = "forward_probe_soft";
          rec.activityTick = true;
          UCreatureMovementDiagnostics::Record(rec);
        }
      }
    }

    if (!forward_clear)
    {
      st.stuckTimer = 0.0f;
      st.idleTimer += dt;
      if (st.idleTimer >= kIdleBlockDuration)
      {
        st.idleTimer = 0.0f;
        st.timer = 0.0f;
      }
      intent.moveDirWorld = glm::vec3(0.0f);
      intent.moveSpeed = 0.0f;
      intent.suggestedAnim = LocomotionState::Idle;
      intent.clearOnApply = false;
      sink.SetIntent(Id, intent);
      st.lastBodyOrigin = view->bodyOrigin;
      return;
    }
    else
    {
      st.idleTimer = 0.0f;
    }

    intent.moveSpeed = move_speed;
    if (glm::length(move_dir) > 1e-4f)
    {
      if (snapshot->habitat == CreatureHabitat::Aerial)
      {
        intent.suggestedAnim = LocomotionState::Fly;
      }
      else
      {
        intent.suggestedAnim = LocomotionState::Walk;
      }
    }
    intent.clearOnApply = false;
    sink.SetIntent(Id, intent);
    if (UCreatureMovementDiagnostics::IsEnabled())
    {
      CreatureMovementDiagRecord rec;
      rec.event = "intent";
      rec.creatureId = Id;
      rec.typeId = view->typeId;
      rec.habitat = ToString(snapshot->habitat);
      rec.behavior = view->behaviorId;
      rec.body = view->bodyOrigin;
      rec.intentDir = intent.moveDirWorld;
      rec.intentSpeed = intent.moveSpeed;
      rec.activityTick = true;
      UCreatureMovementDiagnostics::Record(rec);
    }
    st.lastBodyOrigin = view->bodyOrigin;
  }
}

} // namespace cutum
