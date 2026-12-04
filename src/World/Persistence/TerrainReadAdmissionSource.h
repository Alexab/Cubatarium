#pragma once
#include "World/IO/AsyncIoAdmissionSource.h"
#include <cstdint>

namespace cutum
{
// Borrowed submitting-world source. Limits are producer caps; counts are
// observations, and neither is the complete column N or an install footprint.
struct TerrainReadAdmissionSource
{
  const void *persistence{},*world{};
  std::weak_ptr<const uint64_t> world_identity;
  uint64_t storage_identity{},folder_revision{};
  AsyncIoAdmissionSource io;
  size_t plans{},cooldowns{},plan_limit{},owner_limit{};
  unsigned covered{};
  bool world_bound{},io_enabled{};
  bool Complete() const noexcept
  {
    if(!persistence || !world || !world_bound || world_identity.expired() || !storage_identity ||
       covered!=3 || !plan_limit || !owner_limit || plan_limit>owner_limit ||
       plans>plan_limit || plans>owner_limit || cooldowns>owner_limit-plans)return false;
    return io_enabled?io.Complete():!plans&&!cooldowns;
  }
  std::optional<size_t> ReadObligationsUpper() const noexcept
  {
    if(!Complete())return std::nullopt;
    const auto physical=io_enabled?io.limits[0]:size_t{0};
    if(physical>SIZE_MAX-owner_limit)return std::nullopt;
    return owner_limit+physical;
  }
};
}
