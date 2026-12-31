#pragma once

#include "Render/Mesh/ChunkDirtyIngress.h"
#include "World/Math/ChunkRepairEnvelope.h"
#include "World/Core/RuntimeTuning.h"
#include "World/Mesh/WorldMeshService.h"

namespace cutum
{
// The pruning threshold is also a reserve request. It cannot certify
// how many coordinates can be queued or pinned during streaming.
struct DirtyStreamingReserve
{
  size_t requested{};
  bool under_pressure{};

  static DirtyStreamingReserve Select(const URuntimeTuning &tuning,
                                      int pressure, int pending_async) noexcept
  {
    const bool busy = pressure >= 1 || (tuning.DirtyThrashAsyncMin > 0 &&
                                       pending_async >= tuning.DirtyThrashAsyncMin);
    int cap = tuning.DirtySoftCap;
    if (busy && tuning.DirtyThrashSoftCap > 0)
      cap = std::min(cap, tuning.DirtyThrashSoftCap);
    return {static_cast<size_t>(std::max(cap, 0)), busy};
  }

  static ChunkDirtyIngress::Region Terrain(glm::ivec3 center, int low, int high,
                                            bool neighbors)
  {
    if (low > high) return {center, 0, -1, neighbors};
    return {center, FloorDiv(low, CHUNK_SIZE), FloorDiv(high, CHUNK_SIZE), neighbors};
  }

  // Missing-slice probes admit only residents of the selected column.
  // Read again after removal or replacement, even for the same coordinates.
  static std::optional<ChunkDirtyStorageDomain> Missing(
      const UWorldMeshService &service, ChunkDirtyIngress::Region column, size_t resident)
  {
    const auto height=column.Size();
    if (!height || column.neighbors) return std::nullopt;
    return DirtyStreamingReserve{}.Project(service,std::min(*height,resident));
  }

  void Apply(UWorldMeshService &service) const
  {
    if (requested) service.ReserveDirtyCapacity(requested);
  }

  std::optional<ChunkDirtyStorageDomain> Project(const UWorldMeshService &service,
      std::optional<size_t> additionalCoordinates) const noexcept
  {
    return ChunkDirtyStorageDomain::FromSource(
        service.GetCache().GetDirtyStorageSourceSnapshot(), additionalCoordinates, requested);
  }
};
}
