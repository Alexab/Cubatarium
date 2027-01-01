#ifndef IUWORLDNAVIGATION_H
#define IUWORLDNAVIGATION_H

#include <glm/glm.hpp>

namespace cutum
{

/// Stand node: solid at (x, ground_y, z), feet on top of that block.
struct NavigationStandNode
{
  int x{0};
  int ground_y{0};
  int z{0};
};

class IUWorldNavigation
{
public:
  virtual ~IUWorldNavigation() = default;
  /// `reject_fluid_nodes` (default off, nav-hot path) additionally rejects
  /// stands whose body column touches fluid — set it for terrestrial movers
  /// so A* chase/flee paths never route across water (the post-motor habitat
  /// gate used to revert the walk there, leaving the mob stranded at the
  /// shore or pushed in by feelers).
  virtual bool IsTerrestrialStandNode(const NavigationStandNode &node,
                                      float body_height,
                                      float body_width = 0.6f,
                                      bool reject_fluid_nodes = false) const = 0;
  virtual bool CanStepTerrestrial(const NavigationStandNode &from,
                                  const NavigationStandNode &to,
                                  float max_jump, float max_drop,
                                  float body_height,
                                  float body_width = 0.6f,
                                  bool reject_fluid_nodes = false) const = 0;
  /// True when `node` has solid footing and its body column is blocked only by
  /// door/gate blocks that a door-capable actor can open on approach.
  virtual bool CanTraverseDoorAt(const NavigationStandNode &node,
                                 float body_height) const
  {
    (void)node;
    (void)body_height;
    return false;
  }
  /// Terrain step cost multiplier (e.g. 0.72f on cobble/stone roads, 1.0f default).
  virtual float StepCostMultiplier(const NavigationStandNode &node) const
  {
    (void)node;
    return 1.0f;
  }
};

} // namespace cutum

#endif
