#pragma once

#include "Activity/IUCreatureActivitySink.h"
#include "Activity/IUWorldPerception.h"

#include <cstdlib>

namespace cutum::test
{

/// Default open-world perception stub so activity tests override only the
/// queries relevant to their scenario.
class UWorldPerceptionMockBase : public IUWorldPerception
{
public:
  std::optional<ControlledCreatureInfo>
  QueryControlledCreatureInfo() const override
  {
    return std::nullopt;
  }
  std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &,
                                            float) const override
  {
    return {};
  }
  std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &, float,
                                 CreatureId) const override
  {
    return {};
  }
  bool CreaturesClearAt(const glm::vec3 &, const glm::vec3 &,
                        CreatureId) const override
  {
    return true;
  }
  std::optional<glm::vec3> GetCreatureBodyOrigin(CreatureId) const override
  {
    return std::nullopt;
  }
  bool CanCreatureOccupyAt(CreatureHabitat, const glm::vec3 &,
                           const glm::vec3 &) const override
  {
    return true;
  }
  bool HabitatAllowsAt(CreatureHabitat, const glm::vec3 &,
                       const glm::vec3 &) const override
  {
    return true;
  }
  bool HabitatAllowsMovementAt(CreatureHabitat, const glm::vec3 &,
                               const glm::vec3 &) const override
  {
    return true;
  }
  bool IsWithinActivityRange(const glm::vec3 &) const override { return true; }
};

/// Default activity sink stub so tests override only the methods they verify.
class UCreatureActivitySinkMockBase : public IUCreatureActivitySink
{
public:
  std::optional<CreatureActivityView> GetCreatureView(CreatureId) const override
  {
    return std::nullopt;
  }
  std::optional<CreatureBehaviorSnapshot>
  GetBehaviorSnapshot(CreatureId) const override
  {
    return std::nullopt;
  }
  void SetIntent(CreatureId, const CreatureIntent &) override {}
  const UWorld &GetWorld() const override { std::abort(); }
};

} // namespace cutum::test
