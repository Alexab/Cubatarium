#include "Navigation/UNavigationPathfinder.h"
#include "Navigation/NavigationPathBudget.h"
#include "World/Math/GridMath.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace cutum
{

namespace
{

using NodeKey = UNavigationPathfinder::NodeKey;
using NodeKeyHash = UNavigationPathfinder::NodeKeyHash;
using OpenEntry = UNavigationPathfinder::OpenEntry;

struct OpenCompare
{
  bool operator()(const OpenEntry &a, const OpenEntry &b) const
  {
    return a.F > b.F;
  }
};

NodeKey ToKey(const NavigationStandNode &node)
{
  NodeKey key;
  key.X = node.x;
  key.GroundY = node.ground_y;
  key.Z = node.z;
  return key;
}

NavigationStandNode ToNode(const NodeKey &key)
{
  NavigationStandNode node;
  node.x = key.X;
  node.ground_y = key.GroundY;
  node.z = key.Z;
  return node;
}

NavigationStandNode StandNodeFromBody(const glm::vec3 &body_origin)
{
  NavigationStandNode node;
  node.x = WorldCoordToBlockIndex(body_origin.x);
  node.z = WorldCoordToBlockIndex(body_origin.z);
  node.ground_y = WorldCoordToBlockIndex(body_origin.y - 0.05f);
  return node;
}

glm::vec3 BodyOriginFromNode(const NavigationStandNode &node)
{
  return glm::vec3(static_cast<float>(node.x), BlockTopY(node.ground_y),
                   static_cast<float>(node.z));
}

NavigationStandNode SnapStandNode(const IUWorldNavigation &navigation,
                                  NavigationStandNode node, float body_height,
                                  float body_width,
                                  const glm::vec3 &body_origin,
                                  float max_snap_blocks,
                                  bool reject_fluid_nodes)
{
  const float max_delta = std::max(0.5f, max_snap_blocks) + 0.05f;
  auto accept = [&](const NavigationStandNode &trial) -> bool
  {
    if (!navigation.IsTerrestrialStandNode(trial, body_height, body_width,
                                           reject_fluid_nodes))
    {
      return false;
    }
    // Reject snaps that would "fix" an eye-height goal down to feet.
    return std::abs(BlockTopY(trial.ground_y) - body_origin.y) <= max_delta;
  };

  if (accept(node))
  {
    return node;
  }
  const int base_y = node.ground_y;
  const int base_x = node.x;
  const int base_z = node.z;
  // Vertical first (common float / half-block mismatch).
  for (int dy = 1; dy <= 2; ++dy)
  {
    for (const int sign : {-1, 1})
    {
      NavigationStandNode trial = node;
      trial.ground_y = base_y + sign * dy;
      if (accept(trial))
      {
        return trial;
      }
    }
  }
  // XZ neighbors: bodies near cell edges where integer-center clearance fails.
  for (int dx = -1; dx <= 1; ++dx)
  {
    for (int dz = -1; dz <= 1; ++dz)
    {
      if (dx == 0 && dz == 0)
      {
        continue;
      }
      for (int dy = -2; dy <= 2; ++dy)
      {
        NavigationStandNode trial;
        trial.x = base_x + dx;
        trial.z = base_z + dz;
        trial.ground_y = base_y + dy;
        if (accept(trial))
        {
          return trial;
        }
      }
    }
  }
  return node;
}

float Heuristic(const NodeKey &a, const NodeKey &b)
{
  const float dx = static_cast<float>(a.X - b.X);
  const float dy = static_cast<float>(a.GroundY - b.GroundY);
  const float dz = static_cast<float>(a.Z - b.Z);
  // Admissible under road StepCostMultiplier (0.72f minimum horizontal step).
  return (std::abs(dx) + std::abs(dz)) * 0.72f + std::abs(dy) * 1.5f;
}

NavigationPath ReconstructPath(
    const NodeKey &start_key, const NodeKey &end_key,
    const std::unordered_map<NodeKey, NodeKey, NodeKeyHash> &came_from,
    std::vector<NodeKey> &reversed, int max_waypoints, bool partial)
{
  NavigationPath result;
  reversed.clear();
  NodeKey walk = end_key;
  reversed.push_back(walk);
  while (walk != start_key)
  {
    const auto it = came_from.find(walk);
    if (it == came_from.end())
    {
      return result;
    }
    walk = it->second;
    reversed.push_back(walk);
  }
  result.valid = true;
  result.partial = partial;
  if (partial)
  {
    result.failReason = "partial";
  }
  result.waypoints.reserve(
      std::min(reversed.size(), static_cast<size_t>(max_waypoints)));
  for (auto it = reversed.rbegin(); it != reversed.rend(); ++it)
  {
    if (result.waypoints.size() >= static_cast<size_t>(max_waypoints))
    {
      break;
    }
    result.waypoints.push_back({BodyOriginFromNode(ToNode(*it))});
  }
  return result;
}

} // namespace

NavigationPath UNavigationPathfinder::FindTerrestrialPath(
    const IUWorldNavigation &navigation, const glm::vec3 &start_body,
    const glm::vec3 &goal_body, const NavigationQuery &query,
    UNavigationPathBudget &budget)
{
  PathfindScratch scratch;
  return FindTerrestrialPath(navigation, start_body, goal_body, query, budget,
                             scratch);
}

NavigationPath UNavigationPathfinder::FindTerrestrialPath(
    const IUWorldNavigation &navigation, const glm::vec3 &start_body,
    const glm::vec3 &goal_body, const NavigationQuery &query,
    UNavigationPathBudget &budget, PathfindScratch &scratch)
{
  NavigationPath result;
  if (!budget.HasRemainingBudget())
  {
    result.failReason = "budget_exhausted";
    return result;
  }

  NavigationStandNode start =
      SnapStandNode(navigation, StandNodeFromBody(start_body),
                    query.body_height, query.body_width, start_body,
                    query.max_jump, query.reject_fluid_nodes);
  NavigationStandNode goal =
      SnapStandNode(navigation, StandNodeFromBody(goal_body),
                    query.body_height, query.body_width, goal_body,
                    query.max_jump, query.reject_fluid_nodes);
  const auto isValidEndpoint = [&](const NavigationStandNode &node) -> bool
  {
    if (navigation.IsTerrestrialStandNode(node, query.body_height,
                                          query.body_width,
                                          query.reject_fluid_nodes))
      return true;
    return query.can_open_doors &&
           navigation.CanTraverseDoorAt(node, query.body_height);
  };
  if (!isValidEndpoint(start))
  {
    result.failReason = "start_invalid";
    return result;
  }
  if (!isValidEndpoint(goal))
  {
    result.failReason = "goal_invalid";
    return result;
  }

  const NodeKey start_key = ToKey(start);
  const NodeKey goal_key = ToKey(goal);
  if (start_key == goal_key)
  {
    result.valid = true;
    result.waypoints.push_back({BodyOriginFromNode(goal)});
    return result;
  }

  scratch.Clear();
  auto &open = scratch.OpenHeap;
  auto &came_from = scratch.CameFrom;
  auto &g_score = scratch.GScore;
  auto &closed = scratch.Closed;
  const OpenCompare open_cmp{};

  const auto push_open = [&](const NodeKey &key)
  {
    const float g = g_score[key];
    open.push_back({g + Heuristic(key, goal_key), key});
    std::push_heap(open.begin(), open.end(), open_cmp);
  };

  g_score[start_key] = 0.0f;
  push_open(start_key);

  constexpr int kMaxWaypoints = 256;
  constexpr int kDefaultMaxExpands = kMaxWaypoints * 32;
  const int local_max =
      query.max_expands > 0 ? query.max_expands : kDefaultMaxExpands;
  int expanded = 0;
  bool budget_cut = false;

  NodeKey best_key = start_key;
  float best_h = Heuristic(start_key, goal_key);

  while (!open.empty() && expanded < local_max)
  {
    std::pop_heap(open.begin(), open.end(), open_cmp);
    const NodeKey current = open.back().Key;
    open.pop_back();
    if (closed.count(current) != 0)
    {
      continue;
    }
    if (!budget.TryConsumeExpand())
    {
      budget_cut = true;
      break;
    }
    closed.insert(current);
    ++expanded;

    const float h = Heuristic(current, goal_key);
    if (h < best_h - 1e-4f ||
        (std::abs(h - best_h) <= 1e-4f &&
         g_score[current] < g_score[best_key]))
    {
      best_h = h;
      best_key = current;
    }

    if (current == goal_key)
    {
      return ReconstructPath(start_key, current, came_from, scratch.Reversed,
                             kMaxWaypoints, false);
    }

    const NavigationStandNode from = ToNode(current);
    const int search = query.search_distance;
    for (int dx = -1; dx <= 1; ++dx)
    {
      for (int dz = -1; dz <= 1; ++dz)
      {
        if (std::abs(dx) + std::abs(dz) != 1)
        {
          continue;
        }
        for (int dy = -static_cast<int>(query.max_drop);
             dy <= static_cast<int>(std::ceil(query.max_jump)); ++dy)
        {
          NavigationStandNode to{from.x + dx, from.ground_y + dy, from.z + dz};
          if (std::abs(to.x - start.x) > search ||
              std::abs(to.z - start.z) > search)
          {
            continue;
          }
          const bool canStep = navigation.CanStepTerrestrial(
              from, to, query.max_jump, query.max_drop, query.body_height,
              query.body_width, query.reject_fluid_nodes);
          const bool canDoorStep =
              !canStep && query.can_open_doors &&
              std::abs(to.ground_y - from.ground_y) <= 1 &&
              navigation.CanTraverseDoorAt(to, query.body_height);
          if (!canStep && !canDoorStep)
          {
            continue;
          }
          const NodeKey neighbor = ToKey(to);
          if (closed.count(neighbor) != 0)
          {
            continue;
          }
          const float terrainMult =
              std::clamp(navigation.StepCostMultiplier(to), 0.72f, 4.0f);
          const float baseCost =
              1.0f + std::abs(static_cast<float>(dy)) * 0.35f +
              (canDoorStep ? 0.15f : 0.0f);
          const float step_cost = baseCost * terrainMult;
          const float tentative = g_score[current] + step_cost;
          if (g_score.find(neighbor) == g_score.end() ||
              tentative < g_score[neighbor])
          {
            came_from[neighbor] = current;
            g_score[neighbor] = tentative;
            push_open(neighbor);
          }
        }
      }
    }
  }

  // Partial / closest path (MC-style): usable corridor toward goal.
  if (best_key != start_key)
  {
    NavigationPath partial = ReconstructPath(start_key, best_key, came_from,
                                             scratch.Reversed, kMaxWaypoints,
                                             true);
    if (partial.valid && partial.waypoints.size() >= 2)
    {
      return partial;
    }
  }

  result.failReason = budget_cut ? "budget_exhausted" : "search_exhausted";
  return result;
}

} // namespace cutum
