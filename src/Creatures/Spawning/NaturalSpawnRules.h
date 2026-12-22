#ifndef NATURAL_SPAWN_RULES_H
#define NATURAL_SPAWN_RULES_H

#include <algorithm>
#include <glm/glm.hpp>
#include <optional>

namespace cutum
{

/// Placement rules of the natural spawner that need only a few samples of the
/// world, so they are testable without one.
struct NaturalSpawnRules
{
  /// Hostiles need block light at or below this: a torch keeps its
  /// surroundings free of them.
  static constexpr int HostileMaxLight = 7;
  /// Feet this far below the terrain surface are in a cave: cave biomes and
  /// darkness at any hour. The same depth starts the cave biomes.
  static constexpr int UndergroundDepthBlocks = 5;
  static constexpr int FloorSearchBlocks = 8;
  /// Cosine of the half angle treated as "on screen"; 60 degrees covers a
  /// wide screen with some room for turning.
  static constexpr float ViewConeCos = 0.5f;
  /// Night hostiles left over in daylight vanish only farther than this.
  static constexpr float DaylightDespawnDistance = 24.f;

  static bool IsUnderground(float feetY, float surfaceY)
  {
    return feetY <= surfaceY - static_cast<float>(UndergroundDepthBlocks);
  }

  /// Block to stand on nearest to the candidate height, with `clearance` free
  /// cells above it. Works from inside rock as well as from the air, so a
  /// candidate beside a cave finds the cave and one under the open sky finds
  /// the ground.
  template <typename IsSolid>
  static std::optional<int> FindFloorNear(int candidateY, int clearance,
                                          IsSolid isSolid)
  {
    const auto isFloor = [&](int y)
    {
      if (!isSolid(y))
      {
        return false;
      }
      for (int up = 1; up <= clearance; ++up)
      {
        if (isSolid(y + up))
        {
          return false;
        }
      }
      return true;
    };
    for (int d = 0; d <= FloorSearchBlocks; ++d)
    {
      if (isFloor(candidateY - d))
      {
        return candidateY - d;
      }
      if (d > 0 && isFloor(candidateY + d))
      {
        return candidateY + d;
      }
    }
    return std::nullopt;
  }

  struct CellLight
  {
    int block{0};
    int sky{0};
  };

  /// `light` is empty while the column has no finished light: unknown is not
  /// dark. Sky light is stored for full day, so it matters only by day.
  static bool HostileLightAllows(const std::optional<CellLight> &light,
                                 bool isNight)
  {
    return light && light->block <= HostileMaxLight &&
           (isNight || light->sky <= HostileMaxLight);
  }

  static bool IsInViewCone(const glm::vec3 &eye, const glm::vec3 &front,
                           const glm::vec3 &point)
  {
    const glm::vec3 to = point - eye;
    const float distance = glm::length(to);
    return distance < 1e-3f || glm::dot(to / distance, front) >= ViewConeCos;
  }

  /// Night hostiles do not stay around through the day on the surface. One
  /// that is hunting, close or on screen is left alone.
  static bool ShouldDespawnInDaylight(bool nightHostile, bool isNight,
                                      bool underground, bool hunting,
                                      float distance, bool visible)
  {
    return nightHostile && !isNight && !underground && !hunting && !visible &&
           distance > DaylightDespawnDistance;
  }
};

} // namespace cutum

#endif
