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
  /// Multi-player perception (MP-0 #2): returns all live player creatures
  /// within `radius` of `center`. Defaults to the single controlled creature.
  virtual std::vector<ControlledCreatureInfo>
  QueryPlayersInRadius(const glm::vec3 &center, float radius) const
  {
    std::vector<ControlledCreatureInfo> out;
    if (const auto controlled = QueryControlledCreatureInfo())
    {
      if (glm::distance(controlled->bodyOrigin, center) <= radius)
      {
        out.push_back(*controlled);
      }
    }
    return out;
  }
  /// Multi-player perception (MP-0 #2): returns the nearest live player within
  /// `maxRadius` of `origin` (or nullopt if none).
  virtual std::optional<ControlledCreatureInfo>
  QueryNearestPlayer(const glm::vec3 &origin, float maxRadius) const
  {
    const auto players = QueryPlayersInRadius(origin, maxRadius);
    if (players.empty())
    {
      return std::nullopt;
    }
    const ControlledCreatureInfo *best = &players.front();
    float bestDist = glm::distance(best->bodyOrigin, origin);
    for (size_t i = 1; i < players.size(); ++i)
    {
      const float d = glm::distance(players[i].bodyOrigin, origin);
      if (d < bestDist)
      {
        bestDist = d;
        best = &players[i];
      }
    }
    return *best;
  }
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
  /// Normalized time of day in [0, 1); default daytime for headless tests.
  virtual float GetTimeOfDayNormalized() const { return 0.35f; }
  virtual bool IsNightTime() const { return false; }
  virtual bool IsStormyWeather() const { return false; }
  /// Nearest loose dropped world item within `radius` (for bot looting).
  virtual std::optional<glm::vec3>
  FindNearestDroppedItem(const glm::vec3 & /*origin*/, float /*radius*/) const
  {
    return std::nullopt;
  }
  /// Nearest block whose registry type name is in `blockNames`.
  virtual std::optional<glm::ivec3>
  FindNearestBlockByName(const glm::vec3 & /*origin*/, int /*radiusXZ*/,
                         int /*radiusY*/,
                         const std::vector<std::string> & /*blockNames*/) const
  {
    return std::nullopt;
  }
  /// Nearest solid shoreline / dock stand position adjacent to water (used by
  /// fisherman bots and shoreline checks).
  virtual std::optional<glm::vec3>
  FindNearestWaterShore(const glm::vec3 & /*origin*/, int /*radiusXZ*/) const
  {
    return std::nullopt;
  }
};

} // namespace cutum

#endif
