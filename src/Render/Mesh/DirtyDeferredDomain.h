#pragma once
#include "Render/Mesh/ChunkDirtyStorageDomain.h"

namespace cutum
{
struct DirtyDeferredDomain
{
  static size_t Budget(size_t queued, int requested) noexcept
  {
    if (!queued || requested <= 0) return 0;
    return std::min(size_t(requested), std::max(size_t{1}, queued / 4));
  }

  static auto Read(const UChunkDirtySet &dirty, size_t queued, int requested) noexcept
  {
    return ChunkDirtyStorageDomain::Read(dirty, Budget(queued, requested), 0);
  }
};
}
