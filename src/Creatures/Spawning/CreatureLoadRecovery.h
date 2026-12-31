#ifndef CREATURELOADRECOVERY_H
#define CREATURELOADRECOVERY_H

#include <glm/glm.hpp>

#include <cstdint>
#include <optional>
#include <unordered_map>

namespace cutum
{

/// Search nearby positions in deterministic rings. The callbacks keep this
/// policy independent of world storage so the search and unloaded-terrain
/// behavior can be verified without constructing a renderer or UWorld.
template <typename AdjustOrigin, typename IsVolumeLoaded, typename IsSafe>
std::optional<glm::vec3>
FindSafeCreatureOrigin(const glm::vec3 &origin, AdjustOrigin adjustOrigin,
                       IsVolumeLoaded isVolumeLoaded, IsSafe isSafe)
{
  const glm::vec2 directions[] = {
      {1.f, 0.f},  {-1.f, 0.f}, {0.f, 1.f},  {0.f, -1.f},
      {0.707f, 0.707f}, {-0.707f, 0.707f}, {0.707f, -0.707f},
      {-0.707f, -0.707f}};
  auto tryCandidate = [&](const glm::vec3 &candidate)
      -> std::optional<glm::vec3>
  {
    const glm::vec3 adjusted = adjustOrigin(candidate);
    if (!isVolumeLoaded(adjusted) || !isSafe(adjusted))
    {
      return std::nullopt;
    }
    return adjusted;
  };

  if (const auto initial = tryCandidate(origin))
  {
    return initial;
  }
  for (int ring = 1; ring <= 8; ++ring)
  {
    const float distance = static_cast<float>(ring) * 0.5f;
    for (const glm::vec2 &direction : directions)
    {
      for (int verticalStep = 0; verticalStep <= 6; ++verticalStep)
      {
        const float dy = (verticalStep == 0)
                             ? 0.f
                             : ((verticalStep + 1) / 2) * 0.5f *
                                   (verticalStep % 2 == 1 ? 1.f : -1.f);
        const glm::vec3 candidate =
            origin + glm::vec3(direction.x * distance, dy,
                               direction.y * distance);
        if (const auto safe = tryCandidate(candidate))
        {
          return safe;
        }
      }
    }
  }
  return std::nullopt;
}

/// Where a restored or stuck creature belongs. A legal position is returned
/// untouched: the spawn adjustment picks a nice place for a *new* creature
/// (middle of the water column, above the topmost block), and applying it to a
/// living one teleports a fish off the bottom or a bat out of its cave. Free
/// movers therefore look for the nearest legal spot first and use the spawn
/// adjustment only when there is none.
template <typename AdjustOrigin, typename IsVolumeLoaded, typename IsSafe>
std::optional<glm::vec3>
RecoverCreatureOrigin(const glm::vec3 &origin, bool standsOnGround,
                      AdjustOrigin adjustOrigin, IsVolumeLoaded isVolumeLoaded,
                      IsSafe isSafe)
{
  if (!isVolumeLoaded(origin))
  {
    return std::nullopt;
  }
  if (isSafe(origin))
  {
    return origin;
  }
  if (!standsOnGround)
  {
    const auto keep = [](const glm::vec3 &candidate) { return candidate; };
    if (const auto nearest = FindSafeCreatureOrigin(origin, keep,
                                                    isVolumeLoaded, isSafe))
    {
      return nearest;
    }
  }
  return FindSafeCreatureOrigin(origin, adjustOrigin, isVolumeLoaded, isSafe);
}

/// Tells a creature buried in blocks (sand fell on it, a wall was built
/// through it) from one that merely brushes a block while moving: it has to be
/// blocked at the same place on two checks in a row.
class UStuckCreatureWatch
{
public:
  bool Observe(std::uint64_t id, const glm::vec3 &origin, bool blocked)
  {
    if (!blocked)
    {
      Blocked.erase(id);
      return false;
    }
    const auto [entry, inserted] = Blocked.try_emplace(id, origin);
    if (inserted)
    {
      return false;
    }
    const bool stuck = glm::distance(entry->second, origin) < 0.05f;
    entry->second = origin;
    return stuck;
  }
  void Forget(std::uint64_t id) { Blocked.erase(id); }
  void Clear() { Blocked.clear(); }

private:
  std::unordered_map<std::uint64_t, glm::vec3> Blocked;
};

} // namespace cutum

#endif
