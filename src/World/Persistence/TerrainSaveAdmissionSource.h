#pragma once
#include "World/IO/AsyncIoAdmissionSource.h"
#include <cstdint>

namespace cutum
{
// Borrowed producer provenance, not a complete column N or a payload lease.
// The three rows overlap; their sum bounds metadata obligations only.
struct TerrainSaveAdmissionSource
{
  const void *persistence{},*world{};
  std::weak_ptr<const uint64_t> world_identity;
  uint64_t storage_identity{},storage_revision{},folder_revision{};
  AsyncIoAdmissionSource io;
  size_t batches{},markers{},receipts{},batch_limit{},marker_limit{},receipt_limit{};
  unsigned covered{};
  bool world_bound{},io_enabled{},markers_bound{};
  bool Complete() const noexcept
  {
    if(!persistence || !world || !world_bound || world_identity.expired() || !storage_identity ||
       covered!=7 || !batch_limit || !marker_limit || !receipt_limit || !markers_bound ||
       batches>batch_limit || markers>marker_limit || receipts>receipt_limit)return false;
    return io_enabled?io.Complete():!batches&&!markers&&!receipts;
  }
  std::optional<size_t> SaveObligationsUpper() const noexcept
  {
    if(!Complete() || marker_limit>SIZE_MAX-batch_limit)return std::nullopt;
    const auto combined=batch_limit+marker_limit;
    if(receipt_limit>SIZE_MAX-combined)return std::nullopt;
    return combined+receipt_limit;
  }
};
}
