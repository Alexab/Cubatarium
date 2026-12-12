#pragma once
#include "World/Math/ChunkRepairEnvelope.h"

namespace cutum
{
// Shared by queued and synchronous pending-light drains. Invalid coordinates
// stay with their pending owner and never alias a different terrain column.
struct IdleLightBand
{
  int low{}, high{};
  static std::optional<IdleLightBand> Read(int focus_y, int low, int high,
                                          bool water, int sea)
  {
    const auto base = RepairChunkBlockOrigin(focus_y);
    if (!base || low > high) return std::nullopt;
    int first = RepairBlockBandLower(*base, CHUNK_SIZE, low);
    int last = RepairBlockBandUpper(*base, CHUNK_SIZE * 3 - 1, high);
    if (water)
    {
      first = std::min(first, RepairBlockBandLower(sea, CHUNK_SIZE * 4, low));
      last = std::max(last, RepairBlockBandUpper(sea, CHUNK_SIZE * 2, high));
    }
    return IdleLightBand{first, last};
  }

  static bool ShortRange(int first, int last)
  {
    const int64_t span = int64_t(last) - first;
    return span >= 0 && span <= CHUNK_SIZE * 4;
  }

  static std::optional<int> Distance(glm::ivec2 key, glm::ivec3 focus, int radius)
  {
    const auto distance = ChunkRepairHorizontalDistance(key, {focus.x, focus.z});
    if (distance > radius || !RepairChunkBlockOrigin(key.x) ||
        !RepairChunkBlockOrigin(key.y)) return std::nullopt;
    return int(distance);
  }
};
}
