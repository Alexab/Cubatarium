#pragma once
#include "World/Persistence/ColumnMetadataQueueBound.h"
#include "World/Persistence/TerrainIoInstallSource.h"

namespace cutum
{
// Five indexed metadata lanes only. Deferred/marker phase proofs are separate.
struct ColumnMetadataIoQueueBound
{
  ColumnMetadataQueueBound queue;
  TerrainIoInstallSource io;
  bool bound{};
  std::optional<std::array<size_t,5>> Components() const noexcept
  {
    const auto &m=queue.metadata;
    const auto same=[](const auto &a,const auto &b){return !a.owner_before(b)&&!b.owner_before(a);};
    if(!bound||!queue.Known()||!io.Complete()||m.world!=io.reads.world||
       m.persistence!=io.reads.persistence||m.storage_identity!=io.reads.storage_identity||
       m.storage_revision!=io.saves.storage_revision||m.folder_revision!=io.reads.folder_revision||
       !same(m.clock,io.resident.clock)||m.input_revision!=io.resident.revision)return std::nullopt;
    if(!io.CoarseGuardColumnsUpper())return std::nullopt;
    std::array<size_t,5> parts{0,0,0,queue.shared_fifo_limit,queue.visible_limit};
    if(io.reads.io_enabled){parts[0]=io.reads.plan_limit;parts[1]=io.saves.batch_limit;parts[2]=io.saves.marker_limit;}
    return parts;
  }
  std::optional<size_t> IndexedColumnsUpper() const noexcept
  {
    const auto parts=Components();if(!parts)return std::nullopt;
    size_t sum=0;for(auto n:*parts){if(n>=SIZE_MAX-sum)return std::nullopt;sum+=n;}return sum;
  }
};
}
