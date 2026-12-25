#include "Activity/Helpers/MeleePursuit.h"
#include "Activity/Groups/CreatureGroupRegistry.h"
#include "Activity/Groups/GroupSteering.h"
#include "Activity/Helpers/CreatureActivityNavigation.h"
#include "Activity/Helpers/CreatureActivitySteering.h"
#include "Creatures/Combat/CreatureCombat.h"
#include "Creatures/Core/Creature.h"
#include "Creatures/Core/CreatureReach.h"
#include "Creatures/Influence/InfluenceIntentUtil.h"
#include "Navigation/NavigationTypes.h"
#include "World/Core/World.h"
#include "World/Diagnostics/CreatureMovementDiagnostics.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace cutum
{

namespace
{

const char *FsmStateName(CreatureFsmState state)
{
  switch (state)
  {
  case CreatureFsmState::Idle:
    return "Idle";
  case CreatureFsmState::Flee:
    return "Flee";
  case CreatureFsmState::Chase:
    return "Chase";
  case CreatureFsmState::Attack:
    return "Attack";
  }
  return "Unknown";
}

} // namespace

void RecordBrainIntent(CreatureId self_id, const CreatureActivityView &view,
                       const CreatureBehaviorSnapshot &snapshot,
                       CreatureFsmState state, const CreatureIntent &intent,
                       const char *reason)
{
  if (!UCreatureMovementDiagnostics::IsEnabled())
  {
    return;
  }
  CreatureMovementDiagRecord rec;
  rec.event = "intent";
  rec.creatureId = self_id;
  rec.typeId = view.typeId;
  rec.habitat = ToString(snapshot.habitat);
  rec.behavior = view.behaviorId;
  rec.fsmState = FsmStateName(state);
  rec.body = view.bodyOrigin;
  rec.intentDir = intent.moveDirWorld;
  rec.intentSpeed = intent.moveSpeed;
  rec.activityTick = true;
  if (reason)
  {
    rec.reason = reason;
  }
  UCreatureMovementDiagnostics::Record(rec);
}

glm::vec3 SteerWithFeelersAndSeparation(
    IUWorldPerception &perception, const CreatureActivityView &view,
    const CreatureBehaviorSnapshot &snapshot, const glm::vec3 &raw_dir,
    float separation_weight)
{
  const bool overlapped = !perception.CreaturesClearAt(
      view.bodyOrigin, snapshot.boundsSize, view.Id);
  float sep_weight = separation_weight;
  if (overlapped)
  {
    sep_weight = std::max(sep_weight, 0.85f);
  }
  glm::vec3 move_dir = raw_dir;
  if (!overlapped)
  {
    move_dir = ApplyWallFeelers(perception, snapshot.habitat, view.bodyOrigin,
                                raw_dir, snapshot.boundsSize, view.Id);
  }
  const float sep_radius = SeparationQueryRadius(snapshot.boundsSize);
  const std::vector<CreatureNeighborView> neighbors =
      perception.QueryCreatureNeighborsInRadius(view.bodyOrigin, sep_radius,
                                                view.Id);
  const float min_sep =
      std::max(snapshot.boundsSize.x, snapshot.boundsSize.z) *
      (overlapped ? 1.15f : 0.85f);
  const glm::vec3 separation = ComputeSeparationDirection(
      view.bodyOrigin, snapshot.boundsSize, neighbors, min_sep);
  if (overlapped && glm::length(separation) > 1e-4f)
  {
    // Escape first; chase wish resumes once clear.
    return BlendLocomotionDirection(separation, move_dir, 0.25f);
  }
  return BlendLocomotionDirection(move_dir, separation, sep_weight);
}

/// Melee distance to a target body: edge to edge for wide bodies (see
/// MeleeDistanceXZ); falls back to the center distance when the target is gone.
float MeleeDistanceToTarget(const UWorld &world,
                            const CreatureActivityView &view,
                            const CreatureBehaviorSnapshot &snapshot,
                            CreatureId targetId, const glm::vec3 &targetBody)
{
  if (const UCreature *target = world.GetCreature(targetId))
  {
    return MeleeDistanceXZ(view.bodyOrigin, snapshot.boundsSize, targetBody,
                           target->GetBounds().profile.restSizeBlocks);
  }
  return HorizontalDistanceXZ(view.bodyOrigin, targetBody);
}

float ResolveIntentMoveSpeed(const CreatureBehaviorSnapshot &snapshot)
{
  float speed = snapshot.behavior.moveSpeed;
  if (snapshot.locomotion.walkSpeed > speed)
  {
    speed = snapshot.locomotion.walkSpeed;
  }
  return speed;
}

namespace
{

/// Along a path, or straight there while the search has none to offer.
std::optional<glm::vec3> FindGroundWay(UCreatureActivityBlackboard &blackboard,
                                       const CreatureActivityView &view,
                                       const CreatureBehaviorSnapshot &snapshot,
                                       IUWorldPerception &perception,
                                       const UWorld &world, float dt,
                                       const glm::vec3 &goal,
                                       const glm::vec3 &straight)
{
  NavigationQuery query;
  query.search_distance = 32;
  query.body_height = NavigationBodyHeightForBounds(snapshot.boundsSize.y);
  query.body_width = NavigationBodyWidthForBounds(snapshot.boundsSize);
  query.max_jump = snapshot.locomotion.jumpHeightBlocks;
  // Land mobs must not path across water: a lake-floor A* route ends at the
  // post-motor habitat gate (habitat_reject) or strands the mob at the shore.
  query.reject_fluid_nodes = snapshot.habitat == CreatureHabitat::Terrestrial;
  const CreatureNavigationSteerResult steer =
      SteerCreatureAlongPath(blackboard.navigation, world, view.bodyOrigin,
                             goal, query, dt, 0.45f, view.Id, view.typeId);
  glm::vec3 way = steer.move_dir;
  if (!steer.has_path || glm::length(way) < 1e-4f)
  {
    if (!PickApproachDirection(perception, snapshot.habitat, view.bodyOrigin,
                               XzDirectionFromTo(view.bodyOrigin, straight),
                               snapshot.boundsSize, view.Id, way))
    {
      return std::nullopt;
    }
  }
  return way;
}

} // namespace

void HeadFor(UCreatureActivityBlackboard &blackboard,
             const CreatureActivityView &view,
             const CreatureBehaviorSnapshot &snapshot,
             IUWorldPerception &perception, IUCreatureActivitySink &sink,
             float dt, const glm::vec3 &goal, float speed_scale)
{
  CreatureIntent intent;
  intent.clearOnApply = false;
  intent.suggestedAnim = LocomotionState::Idle;
  if (const auto way = FindGroundWay(blackboard, view, snapshot, perception,
                                     sink.GetWorld(), dt, goal, goal))
  {
    intent.moveDirWorld = SteerWithFeelersAndSeparation(
        perception, view, snapshot, *way, 0.45f);
    intent.moveSpeed = ResolveIntentMoveSpeed(snapshot) * speed_scale;
    intent.suggestedAnim =
        speed_scale > 1.5f ? LocomotionState::Run : LocomotionState::Walk;
  }
  sink.SetIntent(view.Id, intent);
  RecordBrainIntent(view.Id, view, snapshot, blackboard.state, intent,
                    "head_for");
}

void PursueAndStrike(UCreatureActivityBlackboard &blackboard,
                     CreatureId self_id, IUWorldPerception &perception,
                     IUCreatureActivitySink &sink, float dt,
                     const CreatureActivityView &view,
                     const CreatureBehaviorSnapshot &snapshot,
                     const PursuitTarget &target, float speed_scale)
{
  const UWorld &world = sink.GetWorld();
  UCreatureGroupRegistry *groups = sink.Groups();
  const auto *pack = groups ? groups->Find(self_id) : nullptr;
  CreatureIntent intent;
  intent.clearOnApply = false;
  const float dy = target.goal.y - view.bodyOrigin.y;
  const float melee_dist = target.lost
                               ? std::numeric_limits<float>::max()
                               : MeleeDistanceToTarget(world, view, snapshot,
                                                       target.id, target.body);
  bool blockedByWall = false;
  if (melee_dist <= snapshot.behavior.attackRange && std::abs(dy) <= 1.15f)
  {
    const UCreature *selfCreature = world.GetCreature(self_id);
    const UCreature *targetCreature = world.GetCreature(target.id);
    if (selfCreature && targetCreature &&
        !CreatureMeleeLineOfSight(world, *selfCreature, *targetCreature))
    {
      blockedByWall = true;
    }
  }
  if (!blockedByWall && melee_dist <= snapshot.behavior.attackRange &&
      std::abs(dy) <= 1.15f)
  {
    blackboard.state = CreatureFsmState::Attack;
    intent.hunting = true;
    intent.moveDirWorld = glm::vec3(0.0f);
    intent.moveSpeed = 0.0f;
    // Strike only off cooldown; attackCooldown from the catalog paces melee
    // mobs (the resolver still enforces its own bare-hand interval on top).
    if (blackboard.actionTimer <= 0.0f)
    {
      SetMeleeInfluenceIntent(intent, target.id);
      intent.suggestedAnim = LocomotionState::Action;
      blackboard.actionTimer = snapshot.behavior.attackCooldown;
    }
    sink.SetIntent(self_id, intent);
    RecordBrainIntent(self_id, view, snapshot, blackboard.state, intent,
                      "melee_attack_mob");
    return;
  }
  blackboard.state = CreatureFsmState::Chase;
  intent.hunting = true;
  if (snapshot.habitat != CreatureHabitat::Terrestrial &&
      snapshot.habitat != CreatureHabitat::Lava)
  {
    // Straight at the prey in all three axes: ground paths kept a flyer at
    // its own height, circling above prey it could never reach.
    const glm::vec3 to_prey = target.goal - view.bodyOrigin;
    if (glm::length(to_prey) > 1e-4f)
    {
      intent.moveDirWorld = SteerWithFeelersAndSeparation(
          perception, view, snapshot, glm::normalize(to_prey), 0.35f);
      intent.moveSpeed = ResolveIntentMoveSpeed(snapshot) * speed_scale;
      intent.suggestedAnim = LocomotionState::Run;
    }
    sink.SetIntent(self_id, intent);
    RecordBrainIntent(self_id, view, snapshot, blackboard.state, intent,
                      "chase_mob_aerial");
    return;
  }
  const auto way = FindGroundWay(
      blackboard, view, snapshot, perception, world, dt,
      pack ? GroupSteering::PackApproach(view.bodyOrigin, target.goal,
                                         groups->IndexOf(self_id))
           : target.goal,
      target.goal);
  if (!way)
  {
    intent.moveDirWorld = glm::vec3(0.0f);
    intent.moveSpeed = 0.0f;
    intent.suggestedAnim = LocomotionState::Idle;
    sink.SetIntent(self_id, intent);
    return;
  }
  intent.moveDirWorld =
      SteerWithFeelersAndSeparation(perception, view, snapshot, *way, 0.45f);
  intent.moveSpeed = ResolveIntentMoveSpeed(snapshot) * speed_scale;
  intent.suggestedAnim = LocomotionState::Run;
  sink.SetIntent(self_id, intent);
  RecordBrainIntent(self_id, view, snapshot, blackboard.state, intent,
                    target.lost   ? "chase_mob_last_seen"
                    : blockedByWall ? "chase_mob_no_los"
                                    : "chase_mob");
}

} // namespace cutum
