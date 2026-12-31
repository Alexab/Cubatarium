#include "Activity/Agents/WanderActivityAgent.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Groups/GroupMembership.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Activity/Helpers/PlayerFear.h"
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
/// Body lengths companions keep between them: a school, not a ball.
constexpr float kCompanionGap = 1.4f;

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

void TickAerialWander(CreatureId Id, const CreatureActivityView &view,
                      const CreatureBehaviorSnapshot &snapshot,
                      const std::optional<GroupLead> &lead,
                      WanderAgentState &st, IUWorldPerception &perception,
                      IUCreatureActivitySink &sink, float dt)
{
  const auto player = perception.QueryControlledCreatureInfo();
  const FlightOrder order = FlightPlanner::Step(
      st.flight, perception, view.bodyOrigin, snapshot.boundsSize,
      snapshot.ecology, view.onGround,
      player ? std::optional<glm::vec3>(player->bodyOrigin) : std::nullopt,
      ActivitySteeringRng(), dt, lead,
      player && sink.BondsEnabled()
          ? PlayerFearRadius(view, snapshot, *player, sink)
          : FlightPlanner::kStartleBlocks);
  if (UCreatureGroupRegistry *groups =
          order.startled && player ? sink.Groups() : nullptr)
  {
    groups->RaiseAlarm(Id, player->Id, player->bodyOrigin, 2.5f);
  }
  CreatureIntent fly;
  fly.clearOnApply = false;
  fly.land = order.land;
  if (!order.land)
  {
    fly.moveDirWorld = BlendLocomotionDirection(
        order.dir,
        ComputeSeparationDirection(
            view.bodyOrigin, snapshot.boundsSize,
            perception.QueryCreatureNeighborsInRadius(
                view.bodyOrigin, SeparationQueryRadius(snapshot.boundsSize),
                view.Id),
            std::max(snapshot.boundsSize.x, snapshot.boundsSize.z) *
                (lead ? kCompanionGap : 0.85f)),
        0.3f);
    fly.moveSpeed = std::max(snapshot.locomotion.flySpeed,
                             snapshot.locomotion.walkSpeed) *
                    order.speedScale;
    fly.suggestedAnim = LocomotionState::Fly;
  }
  sink.SetIntent(Id, fly);
}

bool ApplyGroupFollowingSteer(const CreatureActivityView &view,
                              const CreatureBehaviorSnapshot &snapshot,
                              const GroupLead &lead, WanderAgentState &st,
                              IUWorldPerception &perception, float dt,
                              float &out_follow_speed)
{
  std::optional<GroupSteer> steer;
  if (snapshot.habitat == CreatureHabitat::Aquatic)
  {
    steer = GroupSteering::School(view.bodyOrigin, st.direction, lead,
                                  snapshot.boundsSize);
  }
  else
  {
    steer = GroupSteering::Herd(st.followingHerd, view.bodyOrigin, lead,
                                snapshot.boundsSize);
  }
  if (!steer)
  {
    st.followProgress.Reset();
    return false;
  }
  out_follow_speed = steer->speedScale;
  PickApproachDirection(perception, snapshot.habitat, view.bodyOrigin,
                        steer->dir, snapshot.boundsSize, view.Id, st.direction);
  st.pauseTimer = 0.0f;
  st.timer = std::max(st.timer, 1.0f);
  st.sideWaySec = std::max(0.0f, st.sideWaySec - dt);
  if (glm::dot(st.direction, steer->dir) < 0.3f)
  {
    // Only a way far to one side is open. It stays on the side it has
    // taken: in a corner it used to turn left and right on every tick.
    if (st.sideWaySec > 0.0f && glm::dot(st.direction, st.sideWay) < 0.0f &&
        ProbeLocomotionDirectionClear(perception, snapshot.habitat,
                                      view.bodyOrigin, st.sideWay,
                                      snapshot.boundsSize, view.Id))
    {
      st.direction = st.sideWay;
    }
    st.sideWay = st.direction;
    st.sideWaySec = 4.0f;
  }
  // Close by, no progress only means that the leader is turning.
  if (st.followProgress.Stalled(view.bodyOrigin, dt) &&
      glm::distance(lead.pos, view.bodyOrigin) >
          GroupSteering::HerdRadius(lead.groupSize, snapshot.boundsSize))
  {
    PickApproachDirection(perception, snapshot.habitat, view.bodyOrigin,
                          SidestepDirection(steer->dir), snapshot.boundsSize,
                          view.Id, st.direction);
    st.detourSec = std::uniform_real_distribution<float>(2.0f, 5.0f)(
        ActivitySteeringRng());
    st.timer = st.detourSec;
  }
  return true;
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

    const std::optional<GroupLead> lead = LeadFor(Id, sink);
    if (snapshot->habitat == CreatureHabitat::Aerial &&
        sink.HabitatSurvivalEnabled())
    {
      TickAerialWander(Id, *view, *snapshot, lead, st, perception, sink, dt);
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
      st.detourSec = 3.0f;
    }

    // Followers: a school keeps the leader's course all the time, a herd only
    // turns to the leader when it has drifted off.
    float follow_speed = 1.0f;
    bool following = false;
    st.detourSec = std::max(0.0f, st.detourSec - dt);
    if (lead && st.detourSec <= 0.0f)
    {
      following = ApplyGroupFollowingSteer(*view, *snapshot, *lead, st,
                                           perception, dt, follow_speed);
    }

    // A finished leg ends in a rest; being pushed or stuck ends the rest.
    const bool legFinished =
        !following && st.timer > 0.0f && st.timer <= dt;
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
      if (lead && st.detourSec <= 0.0f)
      {
        // Near the rim of the herd the next leg does not lead further out.
        const glm::vec3 to(lead->pos.x - view->bodyOrigin.x, 0.0f,
                           lead->pos.z - view->bodyOrigin.z);
        if (glm::length(to) > 0.6f * GroupSteering::HerdRadius(
                                         lead->groupSize,
                                         snapshot->boundsSize) &&
            glm::dot(to, st.direction) < 0.0f)
        {
          PickApproachDirection(perception, snapshot->habitat,
                                view->bodyOrigin, to, snapshot->boundsSize,
                                view->Id, st.direction);
        }
      }
    }

    const float sep_radius = SeparationQueryRadius(snapshot->boundsSize);
    const std::vector<CreatureNeighborView> neighbors =
        perception.QueryCreatureNeighborsInRadius(view->bodyOrigin, sep_radius,
                                                  view->Id);
    const float min_sep = std::max(snapshot->boundsSize.x, snapshot->boundsSize.z) *
                          (lead ? kCompanionGap : 0.85f);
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

    intent.moveSpeed = move_speed * follow_speed;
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
