#ifndef IUWORLDPERCEPTION_H
#define IUWORLDPERCEPTION_H

#include "Activity/CreatureActivityTypes.h"
#include "Creatures/Core/CreatureCatalogTypes.h"
#include "Creatures/Ecology/PlantFood.h"
#include "Creatures/Locomotion/LocomotionTypes.h"
#include <glm/glm.hpp>
#include <optional>
#include <vector>

namespace cutum
{

class IUWorldPerception
{
public:
  virtual ~IUWorldPerception() = default;
  virtual std::optional<ControlledCreatureInfo>
  QueryControlledCreatureInfo() const = 0;
  virtual std::vector<CreatureId> CreaturesInRadius(const glm::vec3 &center,
                                                    float radius) const = 0;
  virtual std::vector<CreatureNeighborView>
  QueryCreatureNeighborsInRadius(const glm::vec3 &center, float radius,
                                 CreatureId skip_id) const = 0;
  virtual bool CreaturesClearAt(const glm::vec3 &body_origin,
                                const glm::vec3 &size_blocks,
                                CreatureId skip_id) const = 0;
  virtual std::optional<glm::vec3>
  GetCreatureBodyOrigin(CreatureId id) const = 0;
  virtual bool CanCreatureOccupyAt(CreatureHabitat habitat,
                                   const glm::vec3 &bodyOrigin,
                                   const glm::vec3 &sizeBlocks) const = 0;
  virtual bool HabitatAllowsAt(CreatureHabitat habitat,
                               const glm::vec3 &bodyOrigin,
                               const glm::vec3 &sizeBlocks) const = 0;
  virtual bool HabitatAllowsMovementAt(CreatureHabitat habitat,
                                       const glm::vec3 &bodyOrigin,
                                       const glm::vec3 &sizeBlocks) const = 0;
  virtual bool IsWithinActivityRange(const glm::vec3 &body_origin) const = 0;
  /// Queries below have open-world defaults, so a test double implements only
  /// what it is about.
  virtual bool BlocksClearAt(const glm::vec3 &, const glm::vec3 &) const
  {
    return true;
  }
  virtual std::optional<CreatureSurfaceBelow>
  SurfaceBelow(const glm::vec3 &) const
  {
    return std::nullopt;
  }
  virtual CreatureSurroundings SampleSurroundings(const glm::vec3 &,
                                                  const glm::vec3 &) const
  {
    return {};
  }
  /// A plant of the diet near the position, not yet claimed by another animal.
  virtual std::optional<ForageSpot> FindForage(const CreatureDiet &,
                                               const glm::vec3 &,
                                               float /*radius*/) const
  {
    return std::nullopt;
  }
  /// Nearest place of the habitat a creature outside it could reach.
  virtual std::optional<glm::vec3> FindRefuge(CreatureHabitat,
                                              const glm::vec3 &,
                                              const glm::vec3 &) const
  {
    return std::nullopt;
  }
};

} // namespace cutum

#endif
