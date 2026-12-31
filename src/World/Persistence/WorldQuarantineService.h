#pragma once

#include <glm/glm.hpp>
#include <string>
#include <unordered_set>

#include "World/Math/GridMath.h"

namespace cutum
{

class UWorld;

// Encapsulates terrain-column quarantine checks and save-eligibility rules
// previously embedded directly in cooperative save/load flows.
class UWorldQuarantineService
{
public:
  static void ClearForWorldReset(UWorld &world);

  static bool IsColumnQuarantined(const UWorld &world, glm::ivec3 coord);

  static bool HasPendingNonQuarantinedEdits(
      const UWorld &world,
      const std::unordered_set<glm::ivec3, IVec3Hash> &modified_chunks);

  static std::string FormatUnreadableColumnSaveError(glm::ivec3 column);
};

} // namespace cutum
