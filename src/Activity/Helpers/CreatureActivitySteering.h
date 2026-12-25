#ifndef CREATUREACTIVITYSTEERING_H
#define CREATUREACTIVITYSTEERING_H

#include "Activity/CreatureActivityTypes.h"
#include "Activity/IUWorldPerception.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <glm/glm.hpp>
#include <random>
#include <vector>

namespace cutum
{

glm::vec3 RandomLocomotionDirection(CreatureHabitat habitat);

/// Seeded RNG for activity steering and wander timing — replaces the
/// unseedable global std::rand() (audit M6). Single-threaded world sim.
std::mt19937 &ActivitySteeringRng();

bool PickLocomotionDirection(IUWorldPerception &perception,
                             const CreatureActivityView &view,
                             CreatureHabitat habitat,
                             const glm::vec3 &bounds_size,
                             glm::vec3 &out_direction);

/// Wander direction pick with amphibious land preference: amphibious
/// wanderers first look for a dry-land direction (their habitat accepts
/// water, but every random walk otherwise drifts into the lake trap) and
/// only fall back to their own habitat — or a purely random direction —
/// when no land direction exists.
bool PickWanderDirectionPreferLand(IUWorldPerception &perception,
                                   const CreatureActivityView &view,
                                   CreatureHabitat habitat,
                                   const glm::vec3 &bounds_size,
                                   glm::vec3 &out_direction);

/// True when a short forward probe along `dir` is volume+habitat clear.
bool ProbeLocomotionDirectionClear(IUWorldPerception &perception,
                                   CreatureHabitat habitat,
                                   const glm::vec3 &body_origin,
                                   const glm::vec3 &dir,
                                   const glm::vec3 &bounds_size,
                                   CreatureId skip_id,
                                   float probe_distance = 0.65f);

/// Prefer `preferred` (chase/flee), then yaw offsets, before random slide.
bool PickApproachDirection(IUWorldPerception &perception,
                           CreatureHabitat habitat,
                           const glm::vec3 &body_origin,
                           const glm::vec3 &preferred_dir,
                           const glm::vec3 &bounds_size, CreatureId skip_id,
                           glm::vec3 &out_direction);

/// Past an obstacle: well to one side of `blocked_dir`, or to the other, far
/// enough round to clear a corner. Random, so a second try differs.
glm::vec3 SidestepDirection(const glm::vec3 &blocked_dir);

/// Local wall feelers (±30/60°) along desiredDir; returns bent free dir.
glm::vec3 ApplyWallFeelers(IUWorldPerception &perception,
                           CreatureHabitat habitat,
                           const glm::vec3 &body_origin,
                           const glm::vec3 &desired_dir,
                           const glm::vec3 &bounds_size, CreatureId skip_id,
                           float feeler_length = 0.85f);

/// A* clearance height: slightly shorter than visual AABB so 2-block gaps and
/// light foliage do not exhaust search for tall bipeds (zombie 1.85).
float NavigationBodyHeightForBounds(float bounds_height_blocks);

/// A* clearance width: the footprint swaps X/Z as the body turns (audit
/// P1-B), so the wider axis governs — a long body must fit the corridor in
/// both orientations. Floor 0.6 keeps humanoids at the classic width.
float NavigationBodyWidthForBounds(const glm::vec3 &bounds_size_blocks);

glm::vec3 ComputeSeparationDirection(
    const glm::vec3 &self_origin, const glm::vec3 &bounds_size,
    const std::vector<CreatureNeighborView> &neighbors, float min_distance);

glm::vec3 BlendLocomotionDirection(const glm::vec3 &base_dir,
                                   const glm::vec3 &separation_dir,
                                   float separation_weight);

bool IsLocomotionStuck(const glm::vec3 &prev_origin,
                       const glm::vec3 &cur_origin, float dt,
                       float min_speed);

float SeparationQueryRadius(const glm::vec3 &bounds_size);

} // namespace cutum

#endif
