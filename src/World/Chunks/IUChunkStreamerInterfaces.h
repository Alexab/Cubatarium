#pragma once

#include "World/IO/ChunkStorageTypes.h"

#include <cstdint>
#include <glm/glm.hpp>

namespace cutum
{

/// Narrow terrain I/O interface representing the disk/async terrain contract
/// consumed by chunk streaming (complementing the stored callback slots).
class IUChunkTerrainIO
{
public:
  virtual ~IUChunkTerrainIO() = default;
  virtual TerrainColumnRead LoadColumnSync(glm::ivec3 ground,
                                           uint64_t demand_id) = 0;
  virtual void SaveColumn(glm::ivec3 ground) = 0;
  virtual bool RequestColumnAsync(glm::ivec3 ground, int priority,
                                  uint64_t demand_id) = 0;
  virtual bool IsColumnCommitted(glm::ivec3 ground) const = 0;
  virtual bool IsColumnPending(glm::ivec3 ground) const = 0;
};

/// Narrow residency/invalidation sink for chunk streaming notifications.
class IUChunkResidencySink
{
public:
  virtual ~IUChunkResidencySink() = default;
  virtual void MarkColumnMeshDirty(glm::ivec3 ground) = 0;
  virtual void OnChunkUnloaded(glm::ivec3 coord) = 0;
  virtual bool TryUnloadColumn(glm::ivec3 ground, int max_cy) = 0;
  virtual bool IsColumnPendingLight(glm::ivec3 ground) const = 0;
};

} // namespace cutum
