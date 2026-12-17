#pragma once
#include "World/Streaming/ColumnRetentionOwnerSource.h"
#include "World/Streaming/ColumnRelightProducerSource.h"
#include "World/Streaming/TerrainAdmittedUnionSource.h"

namespace cutum
{
// Numeric union of the five existing coarse guard domains,for one actual
// column/focus/radius invocation. Other record-only owners remain separate.
struct ColumnCoarseProducerBound
{
  ColumnRetentionOwnerSource guard;
  TerrainAdmittedUnionSource terrain;
  ColumnRelightProducerSource relight;
  unsigned covered{};
  bool bound{};
  std::optional<std::array<uint64_t,5>> Components() const noexcept
  {
    const auto same=[](const auto &a,const auto &b){return !a.owner_before(b)&&!b.owner_before(a);};
    const auto &h=terrain.handoff;
    if(!bound||covered!=31||!guard.Known()||!relight.Known()||
       guard.world!=h.world||guard.streaming!=h.streaming||guard.manager!=h.manager||guard.persistence!=h.persistence||
       !same(guard.clock,h.clock)||guard.frame!=h.frame||guard.streaming_revision!=h.streaming_revision||
       guard.input_revision!=terrain.retained.creation.input_revision||
       relight.world!=guard.world||relight.streaming!=guard.streaming||relight.manager!=guard.manager||
       !same(relight.clock,guard.clock)||relight.frame!=guard.frame||relight.streaming_revision!=guard.streaming_revision||
       relight.input_revision!=guard.input_revision)return std::nullopt;
    const auto interest=guard.InterestColumnsUpper(),data=terrain.ColumnsUpper();
    const auto generation=h.generation_enabled?h.generation.PendingColumnsUpper():std::optional<size_t>{0};
    const auto light=relight.ColumnsUpper(),io=h.io.CoarseGuardColumnsUpper();
    if(!interest||!data||!generation||!light||!io||(!h.generation_enabled&&(guard.owners&4)))return std::nullopt;
    std::array<uint64_t,5> parts{*interest,*data,*generation,*light,*io};
    for(unsigned i=0;i<parts.size();++i)if((guard.owners&(1u<<i))&&!parts[i])return std::nullopt;
    return parts;
  }
  std::optional<uint64_t> ColumnsUpper() const noexcept
  {
    const auto parts=Components();if(!parts)return std::nullopt;
    uint64_t sum=0;for(auto n:*parts){if(n>=UINT64_MAX-sum)return std::nullopt;sum+=n;}return sum;
  }
};
}
