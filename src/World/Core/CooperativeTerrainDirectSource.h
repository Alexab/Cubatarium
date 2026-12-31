#pragma once
#include "World/Core/CooperativeTerrainBounds.h"
#include <memory>

namespace cutum
{
// Past direct producer declarations, retained independently of the current
// pipeline/configuration. This is not a worker/entry/global residency bound.
struct CooperativeTerrainDirectSource
{
  const void *owner{},*world{};
  std::weak_ptr<const uint64_t> clock;
  TerrainColumnRectangle envelope;
  WorldGenWriteExtent last_extent;
  uintptr_t last_producer{};
  uint64_t epoch{},revision{},attempts{},published{};
  int kind{},phase{};
  bool initialized{},active{},world_bound{},unknown{};
  bool Complete() const noexcept
  {
    if(!owner || !world || clock.expired() || !world_bound || unknown || attempts!=published)return false;
    const auto count=envelope.CheckedCount();
    if(!count || (published && !*count))return false;
    return initialized?epoch!=0:!active && !epoch && !published && !*count;
  }
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {return Complete()?envelope.CheckedCount():std::nullopt;}
};
}
