#pragma once
#include "World/Streaming/ColumnCoarseProducerBound.h"
#include "World/Persistence/ColumnMetadataIoQueueBound.h"
#include "World/Persistence/MarkerColumnAdmissionSource.h"

namespace cutum
{
// Metadata6 and marker4,with the actual coarse retention invocation as context.
// IO is borrowed from that same coarse snapshot and charged once here.
struct ColumnMetadataProducerBound
{
  ColumnCoarseProducerBound coarse;
  ColumnMetadataQueueBound queue;
  DeferredColumnAdmissionSource deferred;
  MarkerColumnAdmissionSource markers;
  unsigned covered{};
  bool bound{};
  std::optional<std::array<uint64_t,6>> MetadataComponents() const noexcept
  {
    const auto &m=queue.metadata;const auto &g=coarse.guard;
    const auto same=[](const auto &a,const auto &b){return !a.owner_before(b)&&!b.owner_before(a);};
    const auto context=[&](const DeferredColumnAdmissionSource &s){
      return s.world==m.world&&s.persistence==m.persistence&&same(s.clock,m.clock)&&
          s.input_revision==m.input_revision&&s.frame==m.frame&&s.folder_revision==m.folder_revision;};
    if(!bound||covered!=15||!coarse.ColumnsUpper()||!queue.Known()||!deferred.ColumnsUpper()||
       !markers.MarkerEntriesUpper()||m.world!=g.world||m.persistence!=g.persistence||
       !same(m.clock,g.clock)||m.input_revision!=g.input_revision||m.frame!=g.frame||
       glm::ivec2(m.ground.x,m.ground.z)!=g.column||!context(deferred)||!context(markers.context))return std::nullopt;
    const ColumnMetadataIoQueueBound indexed{queue,coarse.terrain.handoff.io,true};
    const auto parts=indexed.Components();if(!parts||!indexed.IndexedColumnsUpper())return std::nullopt;
    return std::array<uint64_t,6>{(*parts)[0],(*parts)[1],(*parts)[2],*deferred.ColumnsUpper(),(*parts)[3],(*parts)[4]};
  }
  std::optional<uint64_t> MetadataColumnsUpper() const noexcept
  {
    const auto parts=MetadataComponents();if(!parts)return std::nullopt;
    uint64_t sum=0;for(auto n:*parts){if(n>=UINT64_MAX-sum)return std::nullopt;sum+=n;}return sum;
  }
  std::optional<uint64_t> MarkerColumnsUpper() const noexcept
  {return MetadataComponents()?markers.ColumnsUpper():std::nullopt;}
  std::optional<uint64_t> MarkerEntriesUpper() const noexcept
  {return MetadataComponents()?markers.MarkerEntriesUpper():std::nullopt;}
  std::optional<uint64_t> BookkeepingColumnsUpper() const noexcept
  {
    const auto metadata=MetadataColumnsUpper(),marker=MarkerColumnsUpper();
    if(!metadata||!marker||*marker>=UINT64_MAX-*metadata)return std::nullopt;
    return *metadata+*marker;
  }
};
}
