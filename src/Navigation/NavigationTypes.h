#ifndef NAVIGATIONTYPES_H
#define NAVIGATIONTYPES_H

#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace cutum
{

struct NavigationWaypoint
{
  glm::vec3 position{0.0f};
};

struct NavigationPath
{
  std::vector<NavigationWaypoint> waypoints;
  bool valid{false};
  /// True when corridor is closest-to-goal (goal unreachable / budget cut).
  bool partial{false};
  /// Empty when valid full path; start_invalid|goal_invalid|search_exhausted|
  /// budget_exhausted when invalid; "partial" when valid+partial.
  std::string failReason;
};

struct NavigationQuery
{
  int search_distance{32};
  float max_jump{1.0f};
  float max_drop{3.0f};
  float body_height{1.8f};
  /// Body XZ width for stand-clearance checks; 0.6 was hardcoded before
  /// per-species bounds existed in these queries (audit 4.6).
  float body_width{0.6f};
  /// Soft per-search expand cap (0 = default local max). Global tick budget
  /// still applies via UNavigationPathBudget.
  int max_expands{0};
  /// Terrestrial movers only: A* nodes whose body column touches fluid are
  /// rejected, so chase/flee paths never route across water.
  bool reject_fluid_nodes{false};
  /// Humanoids/bots capable of opening doors may route through closed door
  /// and gate blocks (the simulation tick opens doors on approach).
  bool can_open_doors{false};
};

} // namespace cutum

#endif
