#include "Test/TestSupport.h"
#include "Navigation/UNavigationPathfinder.h"
#include "Navigation/UWaypointFollower.h"
#include "Navigation/NavigationPathBudget.h"
#include "Navigation/WorldNavigationQueries.h"

#include <glm/glm.hpp>

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <iostream>
#include <unordered_set>

namespace
{

class UFlatNavigationMock : public cutum::IUWorldNavigation
{
public:
  explicit UFlatNavigationMock(int ground_y) : GroundY(ground_y) {}

  bool IsTerrestrialStandNode(const cutum::NavigationStandNode &node,
                              float /*body_height*/, float /*body_width*/,
                              bool /*reject_fluid_nodes*/) const override
  {
    return node.ground_y == GroundY;
  }

  bool CanStepTerrestrial(const cutum::NavigationStandNode &from,
                          const cutum::NavigationStandNode &to,
                          float max_jump, float max_drop,
                          float /*body_height*/, float /*body_width*/,
                          bool /*reject_fluid_nodes*/) const override
  {
    const int dx = std::abs(to.x - from.x);
    const int dz = std::abs(to.z - from.z);
    if (dx + dz != 1)
    {
      return false;
    }
    if (to.ground_y != GroundY)
    {
      return false;
    }
    const float dy = static_cast<float>(to.ground_y - from.ground_y);
    return dy <= max_jump + 0.01f && dy >= -max_drop - 0.01f;
  }

private:
  int GroundY;
};

/// Flat stands everywhere, but cannot step onto x >= 3 (wall).
class UWalledNavigationMock : public cutum::IUWorldNavigation
{
public:
  bool IsTerrestrialStandNode(const cutum::NavigationStandNode &node,
                              float /*body_height*/, float /*body_width*/,
                              bool /*reject_fluid_nodes*/) const override
  {
    return node.ground_y == 64;
  }

  bool CanStepTerrestrial(const cutum::NavigationStandNode &from,
                          const cutum::NavigationStandNode &to,
                          float max_jump, float max_drop,
                          float /*body_height*/, float /*body_width*/,
                          bool /*reject_fluid_nodes*/) const override
  {
    const int dx = std::abs(to.x - from.x);
    const int dz = std::abs(to.z - from.z);
    if (dx + dz != 1)
    {
      return false;
    }
    if (to.ground_y != 64 || to.x >= 3)
    {
      return false;
    }
    const float dy = static_cast<float>(to.ground_y - from.ground_y);
    return dy <= max_jump + 0.01f && dy >= -max_drop - 0.01f;
  }
};

} // namespace

static constexpr cutum::test::FatalExpectations Expect{"navigation_pathfinder_test"};

int main()
{
  cutum::UNavigationPathBudget budget;
  cutum::UNavigationPathfinder::PathfindScratch scratch;
  budget.SetExpandsPerTick(100000);
  budget.BeginActivityTick();

  UFlatNavigationMock navigation(64);
  cutum::NavigationQuery query;
  query.search_distance = 8;
  query.body_height = 1.8f;
  query.max_jump = 1.0f;

  const cutum::NavigationPath path = cutum::UNavigationPathfinder::FindTerrestrialPath(
      navigation, glm::vec3(0.0f, 64.5f, 0.0f), glm::vec3(3.0f, 64.5f, 0.0f),
      query, budget, scratch);
  Expect(path.valid, "path on flat plane should succeed");
  Expect(!path.partial, "reachable goal should not be partial");
  Expect(path.waypoints.size() >= 2, "path should contain start and goal");

  // Eye-height goal (~1.62 above feet) must not be treated as a stand node.
  const glm::vec3 feet_body(0.0f, 64.5f, 0.0f);
  const glm::vec3 eye_goal(3.0f, 64.5f + 1.62f, 0.0f);
  const cutum::NavigationPath eye_path =
      cutum::UNavigationPathfinder::FindTerrestrialPath(
          navigation, feet_body, eye_goal, query, budget, scratch);
  Expect(!eye_path.valid,
         "path to eye-height goal should fail on feet-anchored stand nodes");
  Expect(eye_path.failReason == "goal_invalid",
         "eye-height goal should report goal_invalid");

  const glm::vec3 body_goal(3.0f, 64.5f, 0.0f);
  const cutum::NavigationPath body_path =
      cutum::UNavigationPathfinder::FindTerrestrialPath(
          navigation, feet_body, body_goal, query, budget, scratch);
  Expect(body_path.valid, "path to body/feet goal should succeed");

  // Start slightly above stand Y within jumpHeight must snap (zombie float).
  const cutum::NavigationPath float_start =
      cutum::UNavigationPathfinder::FindTerrestrialPath(
          navigation, glm::vec3(0.0f, 64.5f + 0.4f, 0.0f), body_goal, query,
          budget, scratch);
  Expect(float_start.valid,
         "start floating within jumpHeight should snap to stand node");

  int waypoint_index = 0;
  const cutum::WaypointFollowResult follow = cutum::UWaypointFollower::Update(
      glm::vec3(0.0f, 64.5f, 0.0f), path, 0.45f, waypoint_index);
  Expect(glm::length(follow.move_dir) > 0.1f, "follower should emit direction");

  // Neighbor-cell snap: start stand invalid at (0,*), valid only at (1,*).
  class UEdgeNavigationMock : public cutum::IUWorldNavigation
  {
  public:
    bool IsTerrestrialStandNode(const cutum::NavigationStandNode &node,
                                float /*body_height*/, float /*body_width*/,
                                bool /*reject_fluid_nodes*/) const override
    {
      return node.ground_y == 64 && node.x == 1 && node.z == 0;
    }
    bool CanStepTerrestrial(const cutum::NavigationStandNode & /*from*/,
                            const cutum::NavigationStandNode &to,
                            float /*max_jump*/, float /*max_drop*/,
                            float body_height, float body_width,
                            bool /*reject_fluid_nodes*/) const override
    {
      return IsTerrestrialStandNode(to, body_height, body_width, false);
    }
  };
  UEdgeNavigationMock edge_nav;
  const cutum::NavigationPath edge_path =
      cutum::UNavigationPathfinder::FindTerrestrialPath(
          edge_nav, glm::vec3(0.2f, 64.5f, 0.0f), glm::vec3(1.0f, 64.5f, 0.0f),
          query, budget, scratch);
  Expect(edge_path.valid,
         "start on invalid cell should snap to XZ neighbor stand node");

  // Partial path: goal beyond wall at x>=3.
  budget.BeginActivityTick();
  UWalledNavigationMock walled;
  const cutum::NavigationPath partial =
      cutum::UNavigationPathfinder::FindTerrestrialPath(
          walled, glm::vec3(0.0f, 64.5f, 0.0f), glm::vec3(5.0f, 64.5f, 0.0f),
          query, budget, scratch);
  Expect(partial.valid, "blocked goal should yield partial corridor");
  Expect(partial.partial, "blocked goal path should be marked partial");
  Expect(partial.waypoints.size() >= 2, "partial path needs usable waypoints");
  Expect(partial.failReason == "partial", "partial reason tag");

  // 1-block climb out of a pit: climb-through must not treat landing solid as
  // headroom (regression for zombie/skeleton stuck in 1-deep holes).
  class USteppedNavigationMock : public cutum::IUWorldNavigation
  {
  public:
    bool IsTerrestrialStandNode(const cutum::NavigationStandNode &node,
                                float /*body_height*/, float /*body_width*/,
                                bool /*reject_fluid_nodes*/) const override
    {
      // Pit floor at y=63 for x<=0; plateau at y=64 for x>=1.
      if (node.x <= 0)
      {
        return node.ground_y == 63;
      }
      return node.ground_y == 64;
    }
    bool CanStepTerrestrial(const cutum::NavigationStandNode &from,
                            const cutum::NavigationStandNode &to,
                            float max_jump, float max_drop,
                            float body_height, float body_width,
                            bool /*reject_fluid_nodes*/) const override
    {
      const int dx = std::abs(to.x - from.x);
      const int dz = std::abs(to.z - from.z);
      if (dx + dz != 1 ||
          !IsTerrestrialStandNode(to, body_height, body_width, false))
      {
        return false;
      }
      const float dy = static_cast<float>(to.ground_y - from.ground_y);
      if (dy > max_jump + 0.01f || dy < -max_drop - 0.01f)
      {
        return false;
      }
      // Correct climb-through: open cells strictly below landing ground_y.
      for (int y = from.ground_y + 1; y < to.ground_y; ++y)
      {
        (void)y;
        return false; // no mid-air solids in this mock
      }
      return true;
    }
  };
  budget.BeginActivityTick();
  USteppedNavigationMock stepped;
  const cutum::NavigationPath climb_path =
      cutum::UNavigationPathfinder::FindTerrestrialPath(
          stepped, glm::vec3(0.0f, 63.5f, 0.0f), glm::vec3(2.0f, 64.5f, 0.0f),
          query, budget, scratch);
  Expect(climb_path.valid, "path should climb one block out of a pit");
  Expect(!climb_path.partial, "reachable plateau should not be partial");

  // Global expand budget: N parallel searches stay within cap.
  budget.SetExpandsPerTick(12);
  budget.BeginActivityTick();
  int searches = 0;
  for (int i = 0; i < 8; ++i)
  {
    cutum::NavigationQuery budget_query = query;
    budget_query.search_distance = 32;
    const cutum::NavigationPath budget_path =
        cutum::UNavigationPathfinder::FindTerrestrialPath(
            navigation, glm::vec3(0.0f, 64.5f, 0.0f),
            glm::vec3(20.0f, 64.5f, 0.0f), budget_query, budget, scratch);
    ++searches;
    (void)budget_path;
  }
  Expect(searches == 8, "should attempt parallel searches");
  Expect(budget.GetExpandsUsed() <= 12,
         "expand use must not exceed tick budget");
  Expect(!budget.HasRemainingBudget() || budget.GetExpandsUsed() > 0,
         "budget should be consumed across searches");

  // Fair shares: ten creatures with unreachable goals, always asked in the
  // same order. Without a queue the last ones would never get a search.
  {
    cutum::UNavigationPathBudget fairBudget;
    fairBudget.SetExpandsPerTick(200);
    fairBudget.BeginActivityTick();
    fairBudget.BeginActivityTick();
    Expect(fairBudget.RequestSearch(1) == 200,
           "a lone creature may use the whole tick budget");
    int lastServed[11];
    std::fill(std::begin(lastServed), std::end(lastServed), -1);
    for (int tick = 0; tick < 12; ++tick)
    {
      fairBudget.BeginActivityTick();
      for (std::uint64_t id = 1; id <= 10; ++id)
      {
        const int expands = fairBudget.RequestSearch(id);
        Expect(tick == 0 || expands <= cutum::UNavigationPathBudget::kMinSearchExpands,
               "one search must not take more than its share");
        if (expands > 0)
        {
          lastServed[id] = tick;
        }
        // Four searches fit a tick, so ten creatures take turns in three.
        Expect(tick - lastServed[id] <= 3,
               "no creature waits longer than one round");
        for (int i = 0; i < expands; ++i)
        {
          fairBudget.TryConsumeExpand();
        }
      }
      Expect(fairBudget.GetExpandsUsed() <= 200, "shares stay within the budget");
    }
  }

  // Door traversal (Nav v2): wall at x == 2 with a closed door at (2, 64, 0).
  {
    class UDoorWallNavigationMock : public cutum::IUWorldNavigation
    {
    public:
      bool IsTerrestrialStandNode(const cutum::NavigationStandNode &node,
                                  float /*body_height*/, float /*body_width*/,
                                  bool /*reject_fluid_nodes*/) const override
      {
        return node.ground_y == 64 && node.x != 2;
      }
      bool CanStepTerrestrial(const cutum::NavigationStandNode &from,
                              const cutum::NavigationStandNode &to,
                              float max_jump, float max_drop,
                              float body_height, float body_width,
                              bool /*reject_fluid_nodes*/) const override
      {
        if (std::abs(to.x - from.x) + std::abs(to.z - from.z) != 1)
          return false;
        if (!IsTerrestrialStandNode(to, body_height, body_width, false))
          return false;
        const float dy = static_cast<float>(to.ground_y - from.ground_y);
        return dy <= max_jump + 0.01f && dy >= -max_drop - 0.01f;
      }
      bool CanTraverseDoorAt(const cutum::NavigationStandNode &node,
                             float /*body_height*/) const override
      {
        return node.ground_y == 64 && node.x == 2 && node.z == 0;
      }
    };

    UDoorWallNavigationMock doorNav;
    budget.SetExpandsPerTick(10000);
    budget.BeginActivityTick();
    cutum::NavigationQuery noDoorQuery = query;
    noDoorQuery.can_open_doors = false;
    const cutum::NavigationPath blocked =
        cutum::UNavigationPathfinder::FindTerrestrialPath(
            doorNav, glm::vec3(0.0f, 64.5f, 0.0f),
            glm::vec3(4.0f, 64.5f, 0.0f), noDoorQuery, budget, scratch);
    Expect(blocked.partial || !blocked.valid,
           "actor without can_open_doors cannot route through closed door");

    budget.BeginActivityTick();
    cutum::NavigationQuery doorQuery = query;
    doorQuery.can_open_doors = true;
    const cutum::NavigationPath thruDoor =
        cutum::UNavigationPathfinder::FindTerrestrialPath(
            doorNav, glm::vec3(0.0f, 64.5f, 0.0f),
            glm::vec3(4.0f, 64.5f, 0.0f), doorQuery, budget, scratch);
    Expect(thruDoor.valid && !thruDoor.partial,
           "actor with can_open_doors routes cleanly through closed door");
    bool steppedThroughDoor = false;
    for (const auto &wp : thruDoor.waypoints)
    {
      if (static_cast<int>(std::round(wp.position.x)) == 2 &&
          static_cast<int>(std::round(wp.position.z)) == 0)
      {
        steppedThroughDoor = true;
      }
    }
    Expect(steppedThroughDoor, "door path must include doorway node (2, 64, 0)");
  }

  // Cobble road step-cost preference (Nav v2): road at z == 1 costs 0.72x.
  {
    class URoadNavigationMock : public UFlatNavigationMock
    {
    public:
      URoadNavigationMock() : UFlatNavigationMock(64) {}
      float StepCostMultiplier(
          const cutum::NavigationStandNode &node) const override
      {
        return (node.z == 1) ? 0.72f : 1.0f;
      }
    };
    URoadNavigationMock roadNav;
    budget.SetExpandsPerTick(10000);
    budget.BeginActivityTick();
    cutum::NavigationQuery roadQuery = query;
    roadQuery.search_distance = 16;
    const cutum::NavigationPath roadPath =
        cutum::UNavigationPathfinder::FindTerrestrialPath(
            roadNav, glm::vec3(0.0f, 64.5f, 0.0f),
            glm::vec3(10.0f, 64.5f, 0.0f), roadQuery, budget, scratch);
    Expect(roadPath.valid && !roadPath.partial, "road path succeeds");
    int roadSteps = 0;
    for (const auto &wp : roadPath.waypoints)
    {
      if (static_cast<int>(std::round(wp.position.z)) == 1)
        ++roadSteps;
    }
    Expect(roadSteps >= 6,
           "A* should prefer lower-cost cobble road over parallel grass");
  }

  std::cout << "navigation_pathfinder_test: OK" << std::endl;
  return 0;
}
