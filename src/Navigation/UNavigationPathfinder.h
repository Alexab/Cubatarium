#ifndef UNAVIGATIONPATHFINDER_H
#define UNAVIGATIONPATHFINDER_H

#include "Navigation/IUWorldNavigation.h"
#include "Navigation/NavigationTypes.h"
#include <cstddef>
#include <functional>
#include <glm/glm.hpp>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cutum
{

class UNavigationPathBudget;

class UNavigationPathfinder
{
public:
  struct NodeKey
  {
    int X{0};
    int GroundY{0};
    int Z{0};

    bool operator==(const NodeKey &other) const
    {
      return X == other.X && GroundY == other.GroundY && Z == other.Z;
    }

    bool operator!=(const NodeKey &other) const { return !(*this == other); }
  };

  struct NodeKeyHash
  {
    size_t operator()(const NodeKey &key) const
    {
      const size_t hx = std::hash<int>()(key.X);
      const size_t hy = std::hash<int>()(key.GroundY);
      const size_t hz = std::hash<int>()(key.Z);
      return hx ^ (hy << 1) ^ (hz << 2);
    }
  };

  struct OpenEntry
  {
    float F{0.0f};
    NodeKey Key;
  };

  /// Reusable working buffers across consecutive A* calls to eliminate
  /// per-search heap allocations on the simulation thread.
  struct PathfindScratch
  {
    std::vector<OpenEntry> OpenHeap;
    std::unordered_map<NodeKey, NodeKey, NodeKeyHash> CameFrom;
    std::unordered_map<NodeKey, float, NodeKeyHash> GScore;
    std::unordered_set<NodeKey, NodeKeyHash> Closed;
    std::vector<NodeKey> Reversed;

    void Clear()
    {
      OpenHeap.clear();
      CameFrom.clear();
      GScore.clear();
      Closed.clear();
      Reversed.clear();
    }
  };

  static NavigationPath FindTerrestrialPath(const IUWorldNavigation &navigation,
                                            const glm::vec3 &start_body,
                                            const glm::vec3 &goal_body,
                                            const NavigationQuery &query,
                                            UNavigationPathBudget &budget,
                                            PathfindScratch &scratch);

  static NavigationPath FindTerrestrialPath(const IUWorldNavigation &navigation,
                                            const glm::vec3 &start_body,
                                            const glm::vec3 &goal_body,
                                            const NavigationQuery &query,
                                            UNavigationPathBudget &budget);
};

} // namespace cutum

#endif
