#ifndef FLIGHT_PLANNER_H
#define FLIGHT_PLANNER_H

#include "Activity/Groups/GroupSteering.h"
#include "Activity/IUWorldPerception.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include <glm/glm.hpp>
#include <optional>
#include <random>

namespace cutum
{

enum class FlightPhase : uint8_t
{
  Cruise,
  Approach,
  Perched
};

struct FlightState
{
  FlightPhase phase{FlightPhase::Cruise};
  bool started{false};
  float yaw{0.f};
  float wantedYaw{0.f};
  /// Blocks above the surface this leg aims for.
  float altitude{4.f};
  float legSec{0.f};
  /// Cruise: time until the next landing. Approach: time to give up.
  /// Perched: time until take-off.
  float phaseSec{0.f};
  float stillSec{0.f};
  glm::vec3 lastPos{0.f};
  glm::vec3 perch{0.f};
};

struct FlightOrder
{
  glm::vec3 dir{0.f};
  float speedScale{1.f};
  /// Give up flying: gravity puts the body on the ground below.
  bool land{false};
  /// Sent up by the player: worth telling the flock.
  bool startled{false};
};

/// Undirected flight: legs at a height band over the ground, smooth turns,
/// blocks seen ahead, and for birds a rest on the ground or a tree now and
/// then. A flyer that is neither perched nor moving gets a new course.
/// With a leader it keeps the leader's course and height, and sits down and
/// takes off when the leader does.
struct FlightPlanner
{
  static constexpr float kTurnRadPerSec = 2.4f;
  static constexpr float kStillLimitSec = 1.5f;
  static constexpr float kStartleBlocks = 6.f;

  static FlightOrder Step(FlightState &state,
                          const IUWorldPerception &perception,
                          const glm::vec3 &pos, const glm::vec3 &size,
                          const CreatureEcologyParams &ecology, bool onGround,
                          const std::optional<glm::vec3> &player,
                          std::mt19937 &rng, float dt,
                          const std::optional<GroupLead> &lead = std::nullopt,
                          float startleBlocks = kStartleBlocks);
};

} // namespace cutum

#endif
