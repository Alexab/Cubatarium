#pragma once
#include "Core/Settings/RenderSettings.h"
#include "World/Core/BlockWorld.h"
#include <vector>

namespace cutum
{
// One source column for one physics tick. The geometry clock excludes
// packed fluid levels, but includes block ID and residency changes.
struct FluidEditLightBatch
{
  std::vector<glm::ivec3> positions;
  bool geometry_changed{false};

  void Add(glm::ivec3 position, bool changed)
  {
    positions.push_back(position);
    geometry_changed |= changed;
  }

  bool CanReuse(const UBlockWorld &world, LightingMode mode,
                const std::shared_ptr<const BlockDefinitionCatalog> &catalog) const
  {
    if (geometry_changed || mode != LightingMode::Full || !catalog || positions.empty())
      return false;
    glm::ivec3 previous{};
    bool first = true;
    for (const auto position : positions)
    {
      const auto section = UChunkManager::WorldToChunk(position);
      if ((first || section != previous) &&
          !world.HasCompleteLightSamplingCalculation(section, catalog))
        return false;
      first = false;
      previous = section;
    }
    return true;
  }
};
}
